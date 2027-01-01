/* Lutista+ Core Unified AVIO 9^3 (0xBEEF) Live View 3D-LUT Priority Arbiter.
 *
 * 100% Zero-FPU, zero-libc. Owns the 4 verified %4 == 0 AVIO Live View hooks:
 *   - S1_SITE_LV_STYLE_GATE    (0x004A4B24 -> BL 0x004A552E)
 *   - S1_SITE_LV_LUT_APPLY     (0x004A4C00 -> BL 0x004A4AD2)
 *   - S1_SITE_AVIO_HW_LUT_PUSH (0x0056C558 -> BL 0x002BEBC0)
 *   - S1_SITE_PLAYBACK_ENTER   (0x004BC3A4 -> BL 0x0056596C)
 *
 * Maintains a Core-owned 64B-aligned ping-pong DMA buffer so AVIO DMA never reads
 * freed/unloaded plugin memory, and arbitrates up to S1_AVIO_MAX_LAYERS by priority
 * (higher overrides lower; automatic fallback on disable or plugin teardown).
 */
#include <stdint.h>
#include "s1_avio_abi.h"
#include "s1_fw_syms.h"
#include "s1_hook.h"
#include "s1_sched_abi.h"

typedef int      (*avio_style_fn)(uint32_t style);
typedef void     (*avio_apply_fn)(uint32_t slot, uint32_t lcd_en, uint32_t hdmi_en);
typedef uint32_t (*avio_suppress_fn)(void);
typedef uint32_t (*avio_hw_push_fn)(uint32_t output, uint32_t layer, const void *cfg68);
typedef void     (*avio_va_set_fn)(uint32_t output, uint32_t type, uint32_t slot);
typedef void     (*avio_pb_enter_fn)(uint32_t arg);

typedef struct AvioLayerRec {
    uint8_t             in_use;
    uint8_t             active;
    uint8_t             priority;
    uint8_t             reserved;
    int32_t             owner_slot;
    const uint16_t     *beef_src;
    s1_avio_lower_cb_fn on_lower_change;
    void               *ctx;
} AvioLayerRec;

static AvioLayerRec s_layers[S1_AVIO_MAX_LAYERS];
static int32_t      s_loading_owner = -1;
static int32_t      s_active_idx    = -1;

/* Core-owned 64B-aligned double ping-pong hardware DMA buffer (zero tearing, zero UAF) */
static uint16_t s_hw_beef[2][S1_AVIO_BEEF9_WORDS] __attribute__((aligned(64)));
static uint8_t  s_hw_idx       = 0u;
static uint8_t  s_hw_valid     = 0u;
static uint8_t  s_in_notify    = 0u;

/* Hardware AVIO state machine (identical verified semantics to lut_lv_avio.h) */
static uint32_t s_saved_slot1     = 0u;
static uint8_t  s_saved_valid     = 0u;
static uint8_t  s_applied         = 0u;
static uint8_t  s_hw_lut_on       = 0u;
static uint8_t  s_pending_dirty   = 0u;
static uint8_t  s_pending_disable = 0u;
static uint8_t  s_boot_sync       = 1u;
static uint8_t  s_pb_entering     = 0u;

/* Native 0x002BEBC0 returns 2 if no free message was available. The
 * factory UI caches the requested type even on refusal. Observe the
 * LCD result independently and let only the scheduler retry a request. */
enum { AVIO_LCD_RETRIES = 3 };
static struct {
    uint32_t          due;
    uint8_t           failures;
    uint8_t           enable;
    volatile uint8_t  collecting;
    volatile uint32_t result;
    S1AvioLcdStats    stats;
} s_lcd;

static void avio_clear_receipts(void) {
    s_lcd.failures   = 0u;
    s_lcd.collecting = 0u;
    volatile S1AvioLcdStats *p = &s_lcd.stats;
    p->requests = p->unconfirmed = p->retries = p->recovered = p->last_error = 0u;
}

void s1_avio_lcd_stats(S1AvioLcdStats *out) {
    if (out) *out = s_lcd.stats;
}

int s1_avio_lcd_status(void) {
    if (s_lcd.failures > AVIO_LCD_RETRIES) return S1_AVIO_LCD_STALLED;
    if (s_lcd.failures || s_pending_disable || (s_pending_dirty && s_active_idx >= 0))
        return S1_AVIO_LCD_WAIT;
    return S1_AVIO_LCD_IDLE;
}

static S1HookId        s_hid_style = S1_HOOK_INVALID_ID;
static S1HookId        s_hid_apply = S1_HOOK_INVALID_ID;
static S1HookId        s_hid_push  = S1_HOOK_INVALID_ID;
static S1HookId        s_hid_pb    = S1_HOOK_INVALID_ID;
static avio_style_fn   s_next_style = 0;
static avio_apply_fn   s_next_apply = 0;
static avio_hw_push_fn s_next_push  = 0;
static avio_pb_enter_fn s_next_pb   = 0;
static S1SchedId       s_sched_id   = S1_SCHED_INVALID_ID;

#ifdef S1_HOST_TEST
static uint8_t  s_host_disp_mode = 1u;
static uint8_t  s_host_suppress  = 0u;
static uint32_t s_host_slot_ptrs[8];
void s1_avio_host_set_hw(uint8_t disp_mode, uint8_t suppress) {
    s_host_disp_mode = disp_mode;
    s_host_suppress  = suppress;
}
int32_t s1_avio_host_get_active_handle(void) { return s_active_idx; }
const uint16_t *s1_avio_host_get_hw_beef(void) { return s_hw_valid ? s_hw_beef[s_hw_idx] : 0; }
#endif

static inline int avio_table_valid(const uint16_t *buf) {
    return buf && buf[0] == 0xBEEFu && buf[1] == 1u;
}

static inline uint8_t avio_disp_mode(void) {
#ifdef S1_HOST_TEST
    return s_host_disp_mode;
#else
    return *(const volatile uint8_t *)(uintptr_t)S1_RAM_LV_DISP_MODE;
#endif
}

static inline int avio_is_playback(void) {
    return (avio_disp_mode() == 2u) ? 1 : 0;
}

static inline uint32_t avio_is_suppressed(void) {
#ifdef S1_HOST_TEST
    return s_host_suppress;
#else
    return ((avio_suppress_fn)(uintptr_t)(S1_FW_LV_SUPPRESS_FN | 1u))();
#endif
}

static inline int avio_fw_cache_vlog_on(void) {
#ifdef S1_HOST_TEST
    return 0;
#else
    uint8_t lcd_t  = *(const volatile uint8_t *)(uintptr_t)S1_RAM_LV_LCD_TYPE;
    uint8_t hdmi_t = *(const volatile uint8_t *)(uintptr_t)S1_RAM_LV_HDMI_TYPE;
    const volatile uint32_t *ct = (const volatile uint32_t *)(uintptr_t)S1_RAM_LV_CACHED_TYPE;
    return (lcd_t == 1u || hdmi_t == 1u || ct[0] == 1u || ct[1] == 1u);
#endif
}

static inline volatile uint32_t *avio_slot_ptrs(void) {
#ifdef S1_HOST_TEST
    return s_host_slot_ptrs;
#else
    return (volatile uint32_t *)(uintptr_t)S1_RAM_LV_SLOT_PTRS;
#endif
}

static inline void avio_mark_lcd_dirty(void) {
#ifndef S1_HOST_TEST
    *(volatile uint32_t *)(uintptr_t)S1_RAM_LV_LCD_FORCE    = 1u;
    *(volatile uint32_t *)(uintptr_t)S1_RAM_LV_FORCE_REPUSH = 1u;
#endif
}

static inline void avio_mark_force_dirty(void) {
#ifndef S1_HOST_TEST
    avio_mark_lcd_dirty();
    *(volatile uint32_t *)(uintptr_t)S1_RAM_LV_HDMI_FORCE = 1u;
    ((volatile uint32_t *)(uintptr_t)S1_RAM_LV_FORCE_REPUSH)[1] = 1u;
#endif
}

#ifndef S1_HOST_TEST
static void avio_issue(avio_apply_fn apply, uint8_t enable, int retry) {
    ++s_lcd.stats.requests;
    if (retry) ++s_lcd.stats.retries;
    s_lcd.result     = 0xFFFFFFFFu; /* No matching LCD receipt yet. */
    s_lcd.collecting = (uint8_t)(enable + 1u);
    if (apply) apply(enable, enable, enable);
    s_lcd.collecting = 0u;
    if (s_lcd.result == 0u) {
        if (retry) ++s_lcd.stats.recovered;
        s_lcd.failures = 0u;
        return;
    }
    ++s_lcd.stats.unconfirmed;
    s_lcd.stats.last_error = s_lcd.result;
    unsigned attempt = retry ? (unsigned)s_lcd.failures : 0u;
    s_lcd.enable = enable;
    if (attempt < AVIO_LCD_RETRIES) {
        uint32_t now = *(const volatile uint32_t *)(uintptr_t)S1_VA_RTOS_TICK_MS;
        s_lcd.due = now + (64u << attempt);
    }
    s_lcd.failures = (uint8_t)(attempt + 1u);
}
#endif

static inline void avio_call_fw_apply(uint8_t enable) {
#ifdef S1_HOST_TEST
    (void)enable;
#else
    avio_issue((avio_apply_fn)(uintptr_t)(S1_FW_LV_LUT_APPLY | 1u), enable, 0);
#endif
}

static void avio_dcache_clean(uint32_t addr, uint32_t len) {
#ifndef S1_HOST_TEST
    uint32_t p = addr & ~31u;
    uint32_t end = addr + len;
    while (p < end) {
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(p) : "memory");
        p += 32u;
    }
    __asm__ volatile("dsb" ::: "memory");
#else
    (void)addr;
    (void)len;
#endif
}

static void avio_bind_slot1(void) {
    if (!s_hw_valid || avio_is_playback()) return;
    volatile uint32_t *ptrs = avio_slot_ptrs();
    if (!ptrs) return;
    uint32_t addr = (uint32_t)(uintptr_t)s_hw_beef[s_hw_idx];
    uint32_t alt  = (uint32_t)(uintptr_t)s_hw_beef[s_hw_idx ^ 1u];
    avio_dcache_clean(addr, S1_AVIO_BEEF9_BYTES);
    if (!s_saved_valid && ptrs[1] != addr && ptrs[1] != alt) {
        s_saved_slot1 = ptrs[1];
        s_saved_valid = 1u;
    }
    ptrs[1] = addr;
}

static void avio_restore_slot1(void) {
    volatile uint32_t *ptrs = avio_slot_ptrs();
    if (!ptrs) return;
    if (s_saved_valid && ptrs[1] != s_saved_slot1)
        ptrs[1] = s_saved_slot1;
}

static inline int avio_want_enable(void) {
    return (s_active_idx >= 0 && s_hw_valid && s_pb_entering == 0u) ? 1 : 0;
}

static void avio_sync_hw(void) {
    int want = avio_want_enable();
    volatile uint32_t *ptrs = avio_slot_ptrs();
    int pb = avio_is_playback();
    uint32_t sup = avio_is_suppressed();
    uint32_t cur_addr = (uint32_t)(uintptr_t)s_hw_beef[s_hw_idx];
    uint32_t alt_addr = (uint32_t)(uintptr_t)s_hw_beef[s_hw_idx ^ 1u];

    if (!want) {
        int was_active = (s_applied != 0u) || (s_hw_lut_on != 0u) ||
                         (ptrs && (ptrs[1] == cur_addr || ptrs[1] == alt_addr)) ||
                         (s_pending_disable != 0u);
        avio_restore_slot1();
        s_applied       = 0u;
        s_pending_dirty = 0u;
        /* A refused clear can outlive the software owner. A later explicit
         * off transition must still clear stale pixels after retry budget expiry. */
        int reset_lcd = (!s_lcd.enable && s_lcd.failures > AVIO_LCD_RETRIES);
        if (was_active || reset_lcd) {
            if (sup == 0u) {
                s_pending_disable = 0u;
                s_hw_lut_on       = 0u;
                if (was_active) avio_mark_force_dirty();
                else avio_mark_lcd_dirty();
                avio_call_fw_apply(0u);
            } else {
                s_pending_disable = 1u;
            }
        }
        return;
    }

    s_pending_disable = 0u;
    if (pb) {
        avio_restore_slot1();
        if (s_applied || s_hw_lut_on || avio_fw_cache_vlog_on()) {
            if (sup == 0u) {
                avio_mark_force_dirty();
                avio_call_fw_apply(0u);
                s_hw_lut_on = 0u;
            }
        }
        s_applied       = 0u;
        s_pending_dirty = 1u;
        return;
    }

    avio_bind_slot1();
    s_applied = 1u;
    if (sup == 0u) {
        avio_mark_force_dirty();
        s_pending_dirty = 0u;
        avio_call_fw_apply(1u);
    } else {
        s_pending_dirty = 1u;
    }
}

/* Recompute winning layer (highest priority active layer) and copy into inactive ping-pong buf. */
static void avio_arbitrate(void) {
    int32_t best = -1;
    uint8_t best_pri = 0u;
    for (uint32_t i = 0u; i < S1_AVIO_MAX_LAYERS; ++i) {
        if (!s_layers[i].in_use || !s_layers[i].active || !avio_table_valid(s_layers[i].beef_src))
            continue;
        if (best < 0 || s_layers[i].priority > best_pri) {
            best     = (int32_t)i;
            best_pri = s_layers[i].priority;
        }
    }

    if (best < 0) {
        s_active_idx = -1;
        s_hw_valid   = 0u;
        avio_sync_hw();
        return;
    }

    uint8_t next_idx = (uint8_t)(s_hw_idx ^ 1u);
    uint16_t *dst = s_hw_beef[next_idx];
    const uint16_t *src = s_layers[best].beef_src;
    for (uint32_t w = 0u; w < S1_AVIO_BEEF9_WORDS; ++w)
        dst[w] = src[w];
#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif
    avio_dcache_clean((uint32_t)(uintptr_t)dst, S1_AVIO_BEEF9_BYTES);

    s_hw_idx        = next_idx;
    s_hw_valid      = 1u;
    s_active_idx    = best;
    s_pending_dirty = 1u;
    avio_sync_hw();
}

static void avio_notify_higher(uint8_t changed_pri) {
    if (s_in_notify) return;
    s_in_notify = 1u;
    for (uint32_t i = 0u; i < S1_AVIO_MAX_LAYERS; ++i) {
        if (s_layers[i].in_use && s_layers[i].priority > changed_pri && s_layers[i].on_lower_change)
            s_layers[i].on_lower_change(s_layers[i].ctx);
    }
    s_in_notify = 0u;
}

#ifndef S1_HOST_TEST
/* --- 4 Verified %4 == 0 Firmware Hooks & uiTSK Heartbeat --- */
static int hook_avio_style_gate(uint32_t style) {
    if (avio_want_enable() && !avio_is_playback())
        return 1;
    if (s_pending_disable && !avio_is_playback() && avio_is_suppressed() == 0u) {
        avio_restore_slot1();
        avio_mark_force_dirty();
        s_pending_disable = 0u;
    }
    return s_next_style ? s_next_style(style) : 0;
}

static void hook_avio_lut_apply(uint32_t slot, uint32_t lcd_en, uint32_t hdmi_en) {
    if (!avio_is_playback()) {
        if (avio_want_enable()) {
            avio_bind_slot1();
            int forced = 0;
            if (avio_is_suppressed() == 0u) {
                if (s_pending_dirty || s_boot_sync) {
                    forced = 1;
                    avio_mark_force_dirty();
                    s_pending_dirty = 0u;
                    s_boot_sync     = 0u;
                }
            } else {
                s_pending_dirty = 1u;
            }
            s_pending_disable = 0u;
            s_applied = 1u;
            if (forced) avio_issue(s_next_apply, 1u, 0);
            else if (s_next_apply) s_next_apply(1u, 1u, 1u);
            return;
        }
        if (s_applied || s_pending_disable) {
            avio_restore_slot1();
            s_applied = 0u;
            if (avio_is_suppressed() == 0u) {
                avio_mark_force_dirty();
                s_pending_disable = 0u;
            }
        }
        if (s_next_apply) s_next_apply(slot, lcd_en, hdmi_en);
        return;
    }

    if (s_applied || s_hw_lut_on) s_pending_dirty = 1u;
    avio_restore_slot1();
    s_applied   = 0u;
    s_hw_lut_on = 0u;
    if (avio_want_enable() && (lcd_en != 0u || hdmi_en != 0u)) {
        avio_mark_force_dirty();
        if (s_next_apply) s_next_apply(0u, 0u, 0u);
        return;
    }
    if (s_next_apply) s_next_apply(slot, lcd_en, hdmi_en);
}

static uint32_t hook_avio_hw_push(uint32_t output, uint32_t layer, const void *cfg68) {
    uint32_t cfg_type = cfg68 ? *(const uint32_t *)cfg68 : 0u;
    if (cfg_type == 1u) {
        int32_t idx = s_active_idx;
        if (idx >= 0 && avio_is_playback()) {
            uint32_t off_cfg[17];
            for (uint32_t i = 0u; i < 17u; ++i) off_cfg[i] = 0u;
            avio_restore_slot1();
            s_applied       = 0u;
            s_hw_lut_on     = 0u;
            s_pending_dirty = 1u;
            return s_next_push ? s_next_push(output, layer, off_cfg) : 0u;
        }
    }
    uint32_t rc = s_next_push ? s_next_push(output, layer, cfg68) : 2u;
    /* 0x0056C460 selects layer 1 or 2 from the current plane mask. */
    if (!output && (layer == 1u || layer == 2u) && cfg_type <= 1u &&
        s_lcd.collecting == (uint8_t)(cfg_type + 1u))
        s_lcd.result = rc;
    if (!rc && output <= 1u && cfg_type <= 1u) {
        uint8_t bit = (uint8_t)(1u << output);
        if (cfg_type) s_hw_lut_on |= bit;
        else s_hw_lut_on &= (uint8_t)~bit;
    }
    return rc;
}

static void hook_avio_pb_enter(uint32_t arg) {
    s_pb_entering = 16u; /* ~200ms safety latch across 0x4BC3A4 -> 0x4BC3AA set_disp_mode(2) */
    avio_restore_slot1();
    if (s_active_idx >= 0 || s_applied || s_hw_lut_on || avio_fw_cache_vlog_on()) {
        s_applied       = 0u;
        s_hw_lut_on     = 0u;
        s_pending_dirty = (s_active_idx >= 0) ? 1u : 0u;
        avio_mark_force_dirty();
        if (avio_is_suppressed() == 0u) {
            avio_call_fw_apply(0u);
        } else {
#ifndef S1_HOST_TEST
            avio_va_set_fn va_set = (avio_va_set_fn)(uintptr_t)(S1_FW_AVIO_VA_SET | 1u);
            va_set(0u, 0u, 0u);
            va_set(1u, 0u, 0u);
            *(volatile uint8_t *)(uintptr_t)S1_RAM_LV_LCD_TYPE  = 0u;
            *(volatile uint8_t *)(uintptr_t)S1_RAM_LV_HDMI_TYPE = 0u;
#endif
        }
    }
    if (s_next_pb) s_next_pb(arg);
}

static void avio_retry_lcd(void) {
    if (!s_lcd.failures || s_lcd.failures > AVIO_LCD_RETRIES) return;
    if (*(const volatile uint32_t *)(uintptr_t)S1_VA_LOW_BATT_FLAG_U32 ||
        *(const volatile uint32_t *)(uintptr_t)S1_VA_POFF_REASON_U32) return;
    uint32_t now = *(const volatile uint32_t *)(uintptr_t)S1_VA_RTOS_TICK_MS;
    if ((int32_t)(now - s_lcd.due) < 0 || avio_is_suppressed()) return;
    if (s_lcd.enable != (uint8_t)!!avio_want_enable()) return;
    if (s_lcd.enable) avio_bind_slot1();
    else avio_restore_slot1();
    /* Do not force a second upload to an output that already accepted. */
    avio_mark_lcd_dirty();
    avio_issue((avio_apply_fn)(uintptr_t)(S1_FW_LV_LUT_APPLY | 1u), s_lcd.enable, 1);
}

static void avio_sched_tick(void *ctx) {
    (void)ctx;
    int pb = avio_is_playback();
    if (pb) {
        s_pb_entering = 0u;
        avio_restore_slot1();
        if (s_active_idx >= 0 && (s_applied || s_hw_lut_on || avio_fw_cache_vlog_on())) {
            s_pending_dirty = 1u;
            if (avio_is_suppressed() == 0u) {
                s_applied   = 0u;
                s_hw_lut_on = 0u;
                avio_mark_force_dirty();
                avio_call_fw_apply(0u);
            }
        } else if (s_active_idx < 0 && s_pending_disable && avio_is_suppressed() == 0u) {
            s_pending_disable = 0u;
            s_applied         = 0u;
            s_hw_lut_on       = 0u;
            avio_mark_force_dirty();
            avio_call_fw_apply(0u);
        }
        return;
    }

    if (s_pb_entering > 0u) {
        s_pb_entering--;
        return;
    }

    if (avio_want_enable() && s_pending_dirty) {
        if (avio_is_suppressed() == 0u) {
            avio_bind_slot1();
            avio_mark_force_dirty();
            s_pending_dirty   = 0u;
            s_pending_disable = 0u;
            s_boot_sync       = 0u;
            s_applied         = 1u;
            avio_call_fw_apply(1u);
        }
    } else if (!avio_want_enable() && s_pending_disable) {
        if (avio_is_suppressed() == 0u) {
            avio_restore_slot1();
            avio_mark_force_dirty();
            s_pending_disable = 0u;
            s_applied         = 0u;
            s_hw_lut_on       = 0u;
            avio_call_fw_apply(0u);
        }
    } else {
        avio_retry_lcd();
    }
}
#endif /* !S1_HOST_TEST */

/* --- Public Core Lifecycle & Plugin API --- */
int s1_avio_init(void) {
    for (uint32_t i = 0u; i < S1_AVIO_MAX_LAYERS; ++i) {
        s_layers[i].in_use          = 0u;
        s_layers[i].active          = 0u;
        s_layers[i].priority        = 0u;
        s_layers[i].owner_slot      = -1;
        s_layers[i].beef_src        = 0;
        s_layers[i].on_lower_change = 0;
        s_layers[i].ctx             = 0;
    }
    s_loading_owner   = -1;
    s_active_idx      = -1;
    s_hw_idx          = 0u;
    s_hw_valid        = 0u;
    s_in_notify       = 0u;
    s_saved_slot1     = 0u;
    s_saved_valid     = 0u;
    s_applied         = 0u;
    s_hw_lut_on       = 0u;
    s_pending_dirty   = 0u;
    s_pending_disable = 0u;
    s_boot_sync       = 1u;
    s_pb_entering     = 0u;
    avio_clear_receipts();
    s_hid_style = s_hid_apply = s_hid_push = s_hid_pb = S1_HOOK_INVALID_ID;
    s_next_style = 0;
    s_next_apply = 0;
    s_next_push  = 0;
    s_next_pb    = 0;
    s_sched_id   = S1_SCHED_INVALID_ID;

#ifndef S1_HOST_TEST
    s1_hook_set_loading_owner(-1);
    (void)s1_hook_bl(S1_SITE_LV_STYLE_GATE, (void *)hook_avio_style_gate,
                     &s_hid_style, (void **)&s_next_style);
    (void)s1_hook_bl(S1_SITE_LV_LUT_APPLY, (void *)hook_avio_lut_apply,
                     &s_hid_apply, (void **)&s_next_apply);
    (void)s1_hook_bl(S1_SITE_AVIO_HW_LUT_PUSH, (void *)hook_avio_hw_push,
                     &s_hid_push, (void **)&s_next_push);
    (void)s1_hook_bl(S1_SITE_PLAYBACK_ENTER, (void *)hook_avio_pb_enter,
                     &s_hid_pb, (void **)&s_next_pb);
    s1_sched_set_loading_owner(-1);
    s_sched_id = s1_sched_add_timer(0u, avio_sched_tick, 0);
#endif
    return 0;
}

void s1_avio_shutdown(void) {
    avio_clear_receipts();
    for (uint32_t i = 0u; i < S1_AVIO_MAX_LAYERS; ++i) {
        s_layers[i].in_use = 0u;
        s_layers[i].active = 0u;
        s_layers[i].beef_src = 0;
    }
    s_active_idx = -1;
    s_hw_valid   = 0u;
    avio_restore_slot1();
    s_applied         = 0u;
    s_hw_lut_on       = 0u;
    s_pending_dirty   = 0u;
    s_pending_disable = 0u;
    if (s_sched_id != S1_SCHED_INVALID_ID) {
        (void)s1_sched_del_timer(s_sched_id);
        s_sched_id = S1_SCHED_INVALID_ID;
    }
}

void s1_avio_set_loading_owner(int32_t owner_slot) {
    s_loading_owner = owner_slot;
}

void s1_avio_remove_owner(int32_t owner_slot) {
    int changed = 0;
    uint8_t min_pri = 255u;
    for (uint32_t i = 0u; i < S1_AVIO_MAX_LAYERS; ++i) {
        if (s_layers[i].in_use && s_layers[i].owner_slot == owner_slot) {
            if (s_layers[i].priority < min_pri) min_pri = s_layers[i].priority;
            s_layers[i].in_use          = 0u;
            s_layers[i].active          = 0u;
            s_layers[i].beef_src        = 0;
            s_layers[i].on_lower_change = 0;
            s_layers[i].ctx             = 0;
            changed = 1;
        }
    }
    if (changed) {
        avio_notify_higher(min_pri);
        avio_arbitrate();
    }
}

S1AvioHandle s1_avio_register(const S1AvioLayerSpec *spec) {
    if (!spec) return S1_AVIO_INVALID_HANDLE;
    for (uint32_t i = 0u; i < S1_AVIO_MAX_LAYERS; ++i) {
        if (!s_layers[i].in_use) {
            s_layers[i].in_use          = 1u;
            s_layers[i].active          = 0u;
            s_layers[i].priority        = spec->priority;
            s_layers[i].owner_slot      = s_loading_owner;
            s_layers[i].beef_src        = 0;
            s_layers[i].on_lower_change = spec->on_lower_change;
            s_layers[i].ctx             = spec->ctx;
            return (S1AvioHandle)i;
        }
    }
    return S1_AVIO_INVALID_HANDLE;
}

int s1_avio_unregister(S1AvioHandle h) {
    if (h < 0 || h >= (int32_t)S1_AVIO_MAX_LAYERS || !s_layers[h].in_use)
        return -1;
    uint8_t pri = s_layers[h].priority;
    s_layers[h].in_use          = 0u;
    s_layers[h].active          = 0u;
    s_layers[h].beef_src        = 0;
    s_layers[h].on_lower_change = 0;
    s_layers[h].ctx             = 0;
    avio_notify_higher(pri);
    avio_arbitrate();
    return 0;
}

int s1_avio_set_layer(S1AvioHandle h, int active, const uint16_t *beef_buf) {
    if (h < 0 || h >= (int32_t)S1_AVIO_MAX_LAYERS || !s_layers[h].in_use)
        return -1;
    if (active && !avio_table_valid(beef_buf))
        return -2;
    if (!active && !s_layers[h].active)
        return 0;
    s_layers[h].active   = active ? 1u : 0u;
    s_layers[h].beef_src = active ? beef_buf : 0;
    avio_notify_higher(s_layers[h].priority);
    avio_arbitrate();
    return 0;
}

const uint16_t *s1_avio_get_lower_table(S1AvioHandle h) {
    if (h < 0 || h >= (int32_t)S1_AVIO_MAX_LAYERS || !s_layers[h].in_use)
        return 0;
    uint8_t my_pri = s_layers[h].priority;
    int32_t best = -1;
    uint8_t best_pri = 0u;
    for (uint32_t i = 0u; i < S1_AVIO_MAX_LAYERS; ++i) {
        if (!s_layers[i].in_use || !s_layers[i].active || !avio_table_valid(s_layers[i].beef_src))
            continue;
        if (s_layers[i].priority >= my_pri)
            continue;
        if (best < 0 || s_layers[i].priority > best_pri) {
            best     = (int32_t)i;
            best_pri = s_layers[i].priority;
        }
    }
    return (best >= 0) ? s_layers[best].beef_src : 0;
}
