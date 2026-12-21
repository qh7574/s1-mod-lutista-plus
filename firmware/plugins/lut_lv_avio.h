/* Lutista+ (DC-S1 V2.40) AVIO 9^3 Hardware Live View 3D-LUT State Machine.
 *
 * Uses verified %4 == 0 BL callsites inside lv_lut_update_all (0x004A4B02):
 *   - S1_SITE_LV_STYLE_GATE (0x004A4B24 -> BL 0x004A552E is_vlog_style)
 *   - S1_SITE_LV_LUT_APPLY  (0x004A4C00 -> BL 0x004A4AD2 lv_lut_apply)
 *
 * Guarantees:
 *   - Zero NVRAM writes (hijacks RAM lut_slot_ptrs[1] @ 0x026CE0FC only)
 *   - Survives ISO / shutter / aperture / WB / Photo Style resets
 *   - Playback / Auto Review HOLD (disp_mode @ 0x026D1C64 == 2): ALWAYS
 *     restores stock Slot 1 and suppresses AVIO LUT to prevent double-LUT
 *   - Suppression guard (0x004C1FC8() != 0): defers push/disable cleanly
 */
#ifndef S1_LUT_LV_AVIO_H
#define S1_LUT_LV_AVIO_H

#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"
#include "lut_math.h"

typedef int      (*s1_lv_style_fn)(uint32_t style);
typedef void     (*s1_lv_apply_fn)(uint32_t slot, uint32_t lcd_en, uint32_t hdmi_en);
typedef uint32_t (*s1_lv_suppress_fn)(void);

#ifdef S1_HOST_TEST
typedef struct S1LvMockHw {
    uint32_t       slot_ptrs[8];
    uint32_t       lcd_force;
    uint32_t       hdmi_force;
    uint8_t        disp_mode;
    uint8_t        suppress;
    uint8_t        photo_style;
    s1_lv_apply_fn direct_apply_fn;
} S1LvMockHw;
#endif

typedef struct S1LvAvioState {
    const S1SdkApi *api;
    const uint16_t *beef_buf;
    uint32_t        beef_addr;
    uint32_t        saved_slot1;
    uint32_t        apply_hits;
    uint32_t        defer_hits;
    uint8_t         applied;
    uint8_t         pending_dirty;
    uint8_t         pending_disable;
    uint8_t         boot_sync;
#ifdef S1_HOST_TEST
    S1LvMockHw     *mock_hw;
#endif
} S1LvAvioState;

static inline void s1_lv_avio_init(S1LvAvioState *st, const S1SdkApi *api,
                                   const uint16_t *beef_buf) {
    if (!st) return;
    st->api             = api;
    st->beef_buf        = beef_buf;
    st->beef_addr       = (uint32_t)(uintptr_t)beef_buf;
    st->saved_slot1     = 0u;
    st->apply_hits      = 0u;
    st->defer_hits      = 0u;
    st->applied         = 0u;
    st->pending_dirty   = 0u;
    st->pending_disable = 0u;
    st->boot_sync       = 1u;
#ifdef S1_HOST_TEST
    st->mock_hw         = 0;
#endif
}

static inline int s1_lv_beef_valid(const S1LvAvioState *st) {
    return st && st->beef_buf && st->beef_buf[0] == 0xBEEFu && st->beef_buf[1] == 1u;
}

static inline uint8_t s1_lv_disp_mode(const S1LvAvioState *st) {
#ifdef S1_HOST_TEST
    return (st && st->mock_hw) ? st->mock_hw->disp_mode : 0u;
#else
    (void)st;
    return *(const volatile uint8_t *)(uintptr_t)S1_RAM_LV_DISP_MODE;
#endif
}

static inline uint32_t s1_lv_is_suppressed(const S1LvAvioState *st) {
#ifdef S1_HOST_TEST
    return (st && st->mock_hw) ? st->mock_hw->suppress : 0u;
#else
    (void)st;
    return ((s1_lv_suppress_fn)(uintptr_t)(S1_FW_LV_SUPPRESS_FN | 1u))();
#endif
}

static inline volatile uint32_t *s1_lv_slot_ptrs(S1LvAvioState *st) {
#ifdef S1_HOST_TEST
    return (st && st->mock_hw) ? st->mock_hw->slot_ptrs : 0;
#else
    (void)st;
    return (volatile uint32_t *)(uintptr_t)S1_RAM_LV_SLOT_PTRS;
#endif
}

static inline void s1_lv_mark_force_dirty(S1LvAvioState *st) {
#ifdef S1_HOST_TEST
    if (st && st->mock_hw) {
        st->mock_hw->lcd_force  = 1u;
        st->mock_hw->hdmi_force = 1u;
    }
#else
    (void)st;
    *(volatile uint32_t *)(uintptr_t)S1_RAM_LV_LCD_FORCE  = 1u;
    *(volatile uint32_t *)(uintptr_t)S1_RAM_LV_HDMI_FORCE = 1u;
#endif
}

static inline void s1_lv_avio_set_buf(S1LvAvioState *st, const uint16_t *beef_buf) {
    if (!st) return;
    st->beef_buf  = beef_buf;
    st->beef_addr = (uint32_t)(uintptr_t)beef_buf;
}

static inline void s1_lv_bind_slot1(S1LvAvioState *st) {
    if (!st || !st->beef_buf) return;
    volatile uint32_t *ptrs = s1_lv_slot_ptrs(st);
    if (!ptrs) return;
    if (st->api && st->api->dcache_clean)
        st->api->dcache_clean(st->beef_addr, S1L_BEEF9_BYTES);
    /* Save stock Slot 1 pointer ONCE (never overwrite with our own ping-pong buffer!) */
    if (st->saved_slot1 == 0u && ptrs[1] != 0u && ptrs[1] != st->beef_addr)
        st->saved_slot1 = ptrs[1];
    ptrs[1] = st->beef_addr;
}

static inline void s1_lv_restore_slot1(S1LvAvioState *st) {
    if (!st) return;
    volatile uint32_t *ptrs = s1_lv_slot_ptrs(st);
    if (!ptrs) return;
    if (st->saved_slot1 != 0u && ptrs[1] != st->saved_slot1)
        ptrs[1] = st->saved_slot1;
}

static inline void s1_lv_call_fw_apply(S1LvAvioState *st, uint32_t slot,
                                       uint32_t lcd_en, uint32_t hdmi_en) {
#ifdef S1_HOST_TEST
    if (st && st->mock_hw && st->mock_hw->direct_apply_fn)
        st->mock_hw->direct_apply_fn(slot, lcd_en, hdmi_en);
#else
    (void)st;
    ((s1_lv_apply_fn)(uintptr_t)(S1_FW_LV_LUT_APPLY | 1u))(slot, lcd_en, hdmi_en);
#endif
}

static inline void s1_lv_avio_sync(S1LvAvioState *st, int want_enable) {
    if (!st) return;
    volatile uint32_t *ptrs = s1_lv_slot_ptrs(st);
    uint8_t  dm  = s1_lv_disp_mode(st);
    uint32_t sup = s1_lv_is_suppressed(st);

    if (!want_enable || !s1_lv_beef_valid(st)) {
        int was_active = (st->applied != 0u) ||
                         (ptrs && ptrs[1] == st->beef_addr) ||
                         (st->pending_disable != 0u);
        s1_lv_restore_slot1(st);
        st->applied       = 0u;
        st->pending_dirty = 0u;
        if (was_active) {
            if (dm != 2u && sup == 0u) {
                st->pending_disable = 0u;
                s1_lv_mark_force_dirty(st);
                s1_lv_call_fw_apply(st, 0u, 0u, 0u);
            } else {
                st->pending_disable = 1u;
                st->defer_hits++;
            }
        }
        return;
    }

    st->pending_disable = 0u;
    s1_lv_bind_slot1(st);
    st->applied = 1u;

    if (dm != 2u && sup == 0u) {
        s1_lv_mark_force_dirty(st);
        st->pending_dirty = 0u;
        s1_lv_call_fw_apply(st, 1u, 1u, 1u);
    } else {
        st->pending_dirty = 1u;
        st->defer_hits++;
    }
}

static inline int s1_lv_avio_on_style_gate(S1LvAvioState *st, uint32_t style,
                                           int want_enable, s1_lv_style_fn next_style) {
    if (want_enable && s1_lv_beef_valid(st))
        return 1;
    if (st && st->pending_disable && s1_lv_disp_mode(st) != 2u && s1_lv_is_suppressed(st) == 0u) {
        s1_lv_restore_slot1(st);
        s1_lv_mark_force_dirty(st);
        st->pending_disable = 0u;
    }
    return next_style ? next_style(style) : 0;
}

static inline void s1_lv_avio_on_apply(S1LvAvioState *st,
                                       uint32_t slot, uint32_t lcd_en, uint32_t hdmi_en,
                                       int want_enable, s1_lv_apply_fn next_apply) {
    uint8_t dm = s1_lv_disp_mode(st);
    if (dm != 2u) {
        if (st && want_enable && s1_lv_beef_valid(st)) {
            s1_lv_bind_slot1(st);
            if (s1_lv_is_suppressed(st) == 0u) {
                if (st->pending_dirty || st->boot_sync) {
                    s1_lv_mark_force_dirty(st);
                    st->pending_dirty = 0u;
                    st->boot_sync     = 0u;
                }
            } else {
                st->pending_dirty = 1u;
                st->defer_hits++;
            }
            st->pending_disable = 0u;
            st->applied = 1u;
            st->apply_hits++;
            if (next_apply) next_apply(1u, 1u, 1u);
            return;
        }
        if (st && (st->applied || st->pending_disable)) {
            s1_lv_restore_slot1(st);
            st->applied = 0u;
            if (s1_lv_is_suppressed(st) == 0u) {
                s1_lv_mark_force_dirty(st);
                st->pending_disable = 0u;
            }
        }
        if (next_apply) next_apply(slot, lcd_en, hdmi_en);
        return;
    }

    /* Playback / Auto Review HOLD: ALWAYS restore stock Slot 1 and suppress AVIO LUT
     * while our plugin is enabled (SOOC JPEGs are already baked!). */
    if (st) {
        if (st->applied)
            st->pending_dirty = 1u;
        s1_lv_restore_slot1(st);
        st->applied = 0u;
    }
    if (want_enable && (lcd_en != 0u || hdmi_en != 0u)) {
        if (next_apply) next_apply(0u, 0u, 0u);
        return;
    }
    if (next_apply) next_apply(slot, lcd_en, hdmi_en);
}

#endif /* S1_LUT_LV_AVIO_H */
