/* Lutista+ (DC-S1 V2.40) Unified Physical Key, Dial, Long-Press & Screen-State Service.
 *
 * Hooks the two verified 4-byte aligned (%4 == 0) master packet filter callsites
 * (0x004044F4 & 0x00403C8C -> 0x00403B6E), running BEFORE all downstream switch,
 * shutter, button, touch, and dial dispatchers on the same mutable pkt[22].
 */
#include <stdint.h>
#include "s1_key_abi.h"
#include "s1_fw_syms.h"
#include "s1_hook.h"

typedef struct {
    uint8_t  bank; /* 0=b0(pkt[0..3]), 1=b1(pkt[4..7]), 2=b2(pkt[8..11]) */
    uint32_t mask;
} S1KeyDesc;

static const S1KeyDesc S_KEY_MAP[S1_KEY_ID_COUNT] = {
    [S1_KEY_ID_ANY]          = { 0u, 0x00000000u },
    [S1_KEY_ID_LEFT]         = { 0u, 0x00000001u },
    [S1_KEY_ID_RIGHT]        = { 0u, 0x00000002u },
    [S1_KEY_ID_UP]           = { 0u, 0x00000004u },
    [S1_KEY_ID_DOWN]         = { 0u, 0x00000008u },
    [S1_KEY_ID_CENTER]       = { 0u, 0x00000010u },
    [S1_KEY_ID_PLAY]         = { 0u, 0x00000020u },
    [S1_KEY_ID_DISP]         = { 0u, 0x00000040u },
    [S1_KEY_ID_BACK]         = { 0u, 0x00000080u },
    [S1_KEY_ID_SHUTTER_HALF] = { 0u, 0x00000100u },
    [S1_KEY_ID_SHUTTER_FULL] = { 0u, 0x00000200u },
    [S1_KEY_ID_AF_ON]        = { 0u, 0x00000400u },
    [S1_KEY_ID_MOVIE]        = { 0u, 0x00000800u },
    [S1_KEY_ID_Q_MENU]       = { 0u, 0x00002000u },
    [S1_KEY_ID_LVF]          = { 0u, 0x00004000u },
    [S1_KEY_ID_FN1]          = { 0u, 0x00080000u },
    [S1_KEY_ID_FN2]          = { 0u, 0x00100000u },
    [S1_KEY_ID_FN3]          = { 0u, 0x00200000u },
    [S1_KEY_ID_FN4]          = { 0u, 0x00400000u },
    [S1_KEY_ID_ISO]          = { 0u, 0x00800000u },
    [S1_KEY_ID_WB]           = { 0u, 0x01000000u },
    [S1_KEY_ID_EXPOSE]       = { 0u, 0x02000000u },
    [S1_KEY_ID_FRONT_DIAL_L] = { 1u, 0x00000001u },
    [S1_KEY_ID_FRONT_DIAL_R] = { 1u, 0x00000002u },
    [S1_KEY_ID_REAR_DIAL_L]  = { 1u, 0x00000004u },
    [S1_KEY_ID_REAR_DIAL_R]  = { 1u, 0x00000008u },
    [S1_KEY_ID_BACK_ALT]     = { 1u, 0x00004000u },
    [S1_KEY_ID_JOY_LEFT]     = { 2u, 0x00000001u },
    [S1_KEY_ID_JOY_RIGHT]    = { 2u, 0x00000002u },
    [S1_KEY_ID_JOY_UP]       = { 2u, 0x00000004u },
    [S1_KEY_ID_JOY_DOWN]     = { 2u, 0x00000008u },
    [S1_KEY_ID_JOY_CENTER]   = { 2u, 0x00000010u },
    [S1_KEY_ID_CTRL_DIAL_L]  = { 0u, 0x04000000u },
    [S1_KEY_ID_CTRL_DIAL_R]  = { 0u, 0x08000000u },
};

typedef struct {
    uint8_t       in_use;
    int8_t        owner_slot;
    S1KeyHookSpec spec;
} S1KeyHookEntry;

typedef struct {
    uint8_t  tracking;
    uint8_t  long_fired;
    uint8_t  deferred;      /* 1 = rising edge swallowed for long-press disambiguation */
    uint8_t  reserved;
    uint32_t start_tick;
} S1KeyHoldTrack;

static S1KeyHookEntry    s_hooks[S1_KEY_MAX_HOOKS];
static S1KeyHoldTrack    s_hold[S1_KEY_ID_COUNT];
static S1KeyRuntimeState s_state;
static int32_t           s_loading_owner = -1;
static volatile uint32_t s_phys_held[3];
static volatile uint32_t s_virt_held[3];
static uint32_t          s_virt_prev[3];

#ifndef S1_HOST_TEST
typedef void (*fw_key_filter_fn)(void *key_pkt);
static fw_key_filter_fn s_next_filt_a = 0;
static fw_key_filter_fn s_next_filt_b = 0;
static S1HookId         s_filt_a_id = S1_HOOK_INVALID_ID;
static S1HookId         s_filt_b_id = S1_HOOK_INVALID_ID;
#endif

static void clear_key_in_pkt(uint32_t *pkt, uint16_t kid) {
    if (kid == 0u || kid >= S1_KEY_ID_COUNT) return;
    uint32_t base = (uint32_t)S_KEY_MAP[kid].bank * 4u;
    uint32_t mask = S_KEY_MAP[kid].mask;
    pkt[base + 0u] &= ~mask; /* held */
    pkt[base + 1u] &= ~mask; /* trig */
    pkt[base + 2u] &= ~mask; /* rep  */
    pkt[base + 3u] &= ~mask; /* rel  */
}

/* Exact bitmasks of mapped user buttons, dials, control wheel, and joystick directions.
 * Unmapped hardware switch bits in pkt[0..11] (ON/OFF power lever, mode dial,
 * drive dial, AF/MF lever, lock switch, card-door switch) MUST NEVER be cleared! */
#define S1_KEY_USER_MASK_B0 0x0FF86FFFu
#define S1_KEY_USER_MASK_B1 0x0000400Fu
#define S1_KEY_USER_MASK_B2 0x0000001Fu

static void clear_all_in_pkt(uint32_t *pkt) {
    for (uint32_t j = 0u; j < 4u; ++j) {
        pkt[0u + j] &= ~S1_KEY_USER_MASK_B0;
        pkt[4u + j] &= ~S1_KEY_USER_MASK_B1;
        pkt[8u + j] &= ~S1_KEY_USER_MASK_B2;
    }
    pkt[19] = 0u;
    pkt[20] = 0u;
}

static int has_long_press_listener(uint16_t kid, uint8_t screen, uint16_t *out_ms) {
    uint16_t best = 0xFFFFu;
    int found = 0;
    for (uint32_t i = 0u; i < S1_KEY_MAX_HOOKS; ++i) {
        if (!s_hooks[i].in_use) continue;
        const S1KeyHookSpec *sp = &s_hooks[i].spec;
        if (!(sp->events & S1_KEY_EV_LONG_PRESS)) continue;
        if (!(sp->scope & screen)) continue;
        if (sp->key_id != kid && sp->key_id != S1_KEY_ID_ANY) continue;
        uint16_t ms = sp->long_press_ms ? sp->long_press_ms : S1_KEY_DEFAULT_LONG_PRESS_MS;
        if (ms < best) best = ms;
        found = 1;
    }
    if (found && out_ms) *out_ms = best;
    return found;
}

static int dispatch_event(const S1KeyEventInfo *ev) {
    /* Priority-ordered dispatch (255 down to 0, zero heap allocation) */
    uint8_t visited[S1_KEY_MAX_HOOKS];
    for (uint32_t i = 0u; i < S1_KEY_MAX_HOOKS; ++i) visited[i] = 0u;

    int verdict = S1_KEY_PASS;
    for (;;) {
        int32_t best_idx = -1;
        uint32_t best_pri = 0u;
        for (uint32_t i = 0u; i < S1_KEY_MAX_HOOKS; ++i) {
            if (visited[i] || !s_hooks[i].in_use) continue;
            const S1KeyHookSpec *sp = &s_hooks[i].spec;
            if (!(sp->scope & ev->screen)) continue;
            if (!(sp->events & ev->ev_type)) continue;
            if (sp->key_id != S1_KEY_ID_ANY && sp->key_id != ev->key_id) continue;
            if (best_idx < 0 || sp->priority > best_pri) {
                best_idx = (int32_t)i;
                best_pri = sp->priority;
            }
        }
        if (best_idx < 0) break;
        visited[best_idx] = 1u;

        s_state.events_dispatched++;
        s_state.last_key_id = ev->key_id;
        int rc = s_hooks[best_idx].spec.cb(ev, s_hooks[best_idx].spec.ctx);
        if (rc == S1_KEY_CONSUME_ALL) {
            s_state.events_consumed++;
            return S1_KEY_CONSUME_ALL;
        }
        if (rc == S1_KEY_CONSUME) {
            s_state.events_consumed++;
            verdict = S1_KEY_CONSUME;
            break;
        }
    }
    return verdict;
}

void s1_key_process_packet_ex(uint32_t *pkt, uint32_t tick, uint8_t screen, int is_hw_stream) {
    if (!pkt) return;
    s_state.poll_calls++;
    s_state.last_screen = screen;

    /* Snapshot raw physical held state on the primary hardware key stream BEFORE
     * any plugin consumption or virtual injection so plugins can reliably read
     * physical SHUTTER_HALF / SHUTTER_FULL regardless of virtual injection. */
    uint32_t phys_b0 = pkt[0];
    uint32_t phys_b1 = pkt[4];
    uint32_t phys_b2 = pkt[8];
    if (is_hw_stream) {
        s_phys_held[0] = phys_b0;
        s_phys_held[1] = phys_b1;
        s_phys_held[2] = phys_b2;
    }

    uint32_t raw_b0 = pkt[1];
    uint32_t raw_b1 = pkt[5];
    uint32_t raw_b2 = pkt[9];
    int consume_all = 0;

    for (uint16_t kid = 1u; kid < S1_KEY_ID_COUNT; ++kid) {
        uint32_t base = (uint32_t)S_KEY_MAP[kid].bank * 4u;
        uint32_t mask = S_KEY_MAP[kid].mask;
        if (mask == 0u) continue;

        uint32_t is_held = (pkt[base + 0u] & mask) ? 1u : 0u;
        uint32_t is_trig = (pkt[base + 1u] & mask) ? 1u : 0u;
        uint32_t is_rep  = (pkt[base + 2u] & mask) ? 1u : 0u;
        uint32_t is_rel  = (pkt[base + 3u] & mask) ? 1u : 0u;

        /* Synthetic 1-key injections (KEY_FILTER_B @ 0x004044F4) carry an all-zero
         * held bitmap for every other button! Never let them touch or abort the
         * hardware long-press state machine tracked on KEY_FILTER_A (0x00403C8C). */
        if (!is_hw_stream) {
            if (is_trig && !consume_all) {
                S1KeyEventInfo ev = { kid, S1_KEY_EV_PRESS, screen, tick, 0u, raw_b0, raw_b1, raw_b2 };
                int rc = dispatch_event(&ev);
                if (rc == S1_KEY_CONSUME_ALL) consume_all = 1;
                else if (rc == S1_KEY_CONSUME) clear_key_in_pkt(pkt, kid);
            }
            if (is_rep && !consume_all) {
                S1KeyEventInfo ev = { kid, S1_KEY_EV_REPEAT, screen, tick, 0u, raw_b0, raw_b1, raw_b2 };
                int rc = dispatch_event(&ev);
                if (rc == S1_KEY_CONSUME_ALL) consume_all = 1;
                else if (rc == S1_KEY_CONSUME) clear_key_in_pkt(pkt, kid);
            }
            if (is_rel && !consume_all) {
                S1KeyEventInfo ev = { kid, S1_KEY_EV_RELEASE, screen, tick, 0u, raw_b0, raw_b1, raw_b2 };
                int rc = dispatch_event(&ev);
                if (rc == S1_KEY_CONSUME_ALL) consume_all = 1;
                else if (rc == S1_KEY_CONSUME) clear_key_in_pkt(pkt, kid);
            }
            continue;
        }

        uint16_t lp_ms = S1_KEY_DEFAULT_LONG_PRESS_MS;
        int want_lp = has_long_press_listener(kid, screen, &lp_ms);

        /* 1. Rising edge (PRESS) */
        if (is_trig) {
            s_hold[kid].tracking = 1u;
            s_hold[kid].long_fired = 0u;
            s_hold[kid].start_tick = tick;

            S1KeyEventInfo ev = { kid, S1_KEY_EV_PRESS, screen, tick, 0u, raw_b0, raw_b1, raw_b2 };
            int rc = dispatch_event(&ev);
            if (rc == S1_KEY_CONSUME_ALL) {
                consume_all = 1;
                s_hold[kid].deferred = 0u;
            } else if (rc == S1_KEY_CONSUME) {
                clear_key_in_pkt(pkt, kid);
                s_hold[kid].deferred = 0u;
            } else if (want_lp) {
                /* Defer stock short-press until release < lp_ms! */
                s_hold[kid].deferred = 1u;
                pkt[base + 1u] &= ~mask; /* swallow rising trig */
                pkt[base + 0u] &= ~mask; /* hide held from stock until resolved */
            } else {
                s_hold[kid].deferred = 0u;
            }
        }

        /* 2. Held / Long-Press evaluation */
        if (s_hold[kid].tracking && is_held && !is_rel) {
            uint32_t dt_ticks = (uint32_t)(tick - s_hold[kid].start_tick);
            uint32_t held_ms = dt_ticks * S1_KEY_TICK_NOMINAL_MS;

            if (s_hold[kid].deferred) {
                pkt[base + 0u] &= ~mask;
                pkt[base + 2u] &= ~mask;
            }
            if (want_lp && !s_hold[kid].long_fired && held_ms >= (uint32_t)lp_ms) {
                s_hold[kid].long_fired = 1u;
                s_state.long_press_fired++;
                S1KeyEventInfo ev = { kid, S1_KEY_EV_LONG_PRESS, screen, tick, held_ms, raw_b0, raw_b1, raw_b2 };
                int rc = dispatch_event(&ev);
                if (rc == S1_KEY_CONSUME_ALL) consume_all = 1;
                else if (rc == S1_KEY_CONSUME || s_hold[kid].deferred) clear_key_in_pkt(pkt, kid);
            }
        }

        /* 3. Auto-repeat */
        if (is_rep && !s_hold[kid].deferred && !consume_all) {
            uint32_t dt_ticks = s_hold[kid].tracking ? (uint32_t)(tick - s_hold[kid].start_tick) : 0u;
            S1KeyEventInfo ev = { kid, S1_KEY_EV_REPEAT, screen, tick, dt_ticks * S1_KEY_TICK_NOMINAL_MS, raw_b0, raw_b1, raw_b2 };
            int rc = dispatch_event(&ev);
            if (rc == S1_KEY_CONSUME_ALL) consume_all = 1;
            else if (rc == S1_KEY_CONSUME) clear_key_in_pkt(pkt, kid);
        }

        /* 4. Falling edge (RELEASE) */
        if (is_rel || (s_hold[kid].tracking && !is_held && !is_trig)) {
            uint32_t dt_ticks = s_hold[kid].tracking ? (uint32_t)(tick - s_hold[kid].start_tick) : 0u;
            uint32_t held_ms = dt_ticks * S1_KEY_TICK_NOMINAL_MS;
            uint8_t was_deferred = s_hold[kid].deferred;
            uint8_t was_long = s_hold[kid].long_fired;

            s_hold[kid].tracking = 0u;
            s_hold[kid].long_fired = 0u;
            s_hold[kid].deferred = 0u;

            if (was_deferred && !was_long && want_lp && held_ms >= (uint32_t)lp_ms) {
                /* Event-driven filter (no intermediate repeat polls): held >= lp_ms on release -> LONG_PRESS! */
                s_state.long_press_fired++;
                S1KeyEventInfo ev = { kid, S1_KEY_EV_LONG_PRESS, screen, tick, held_ms, raw_b0, raw_b1, raw_b2 };
                int rc = dispatch_event(&ev);
                if (rc == S1_KEY_CONSUME_ALL) consume_all = 1;
                else clear_key_in_pkt(pkt, kid);
            } else if (was_deferred && !was_long && !consume_all) {
                /* Short press completed before long_press_ms -> re-inject trig to stock! */
                pkt[base + 1u] |= mask;
                pkt[base + 0u] |= mask;
                pkt[base + 3u] &= ~mask;
                s_state.short_reinjected++;
            } else if (was_deferred && was_long) {
                /* Suppress trailing release after long-press already handled */
                clear_key_in_pkt(pkt, kid);
            } else if (is_rel && !consume_all) {
                S1KeyEventInfo ev = { kid, S1_KEY_EV_RELEASE, screen, tick, held_ms, raw_b0, raw_b1, raw_b2 };
                int rc = dispatch_event(&ev);
                if (rc == S1_KEY_CONSUME_ALL) consume_all = 1;
                else if (rc == S1_KEY_CONSUME) clear_key_in_pkt(pkt, kid);
            }
        }
    }

    if (consume_all) {
        clear_all_in_pkt(pkt);
    } else if (s_state.ui_intercept_active) {
        /* Scrub touch/remote softkeys on idle packets whenever Main Menu / Progress modal is active */
        pkt[19] = 0u;
        pkt[20] = 0u;
    }

    /* Synthesize plugin virtual key injections ONLY on the primary hardware stream
     * (KEY_FILTER_A) and NEVER while Core UI intercept is active. Physical presses
     * always take priority: if a physical key is already held, never clear it or
     * fabricate a spurious release edge on top of it. */
    if (is_hw_stream) {
        uint32_t phys_arr[3] = { phys_b0, phys_b1, phys_b2 };
        for (uint32_t b = 0u; b < 3u; ++b) {
            uint32_t want = (consume_all || s_state.ui_intercept_active) ? 0u : s_virt_held[b];
            uint32_t prev = s_virt_prev[b];
            uint32_t rise = want & ~prev;
            uint32_t fall = ~want & prev;
            uint32_t base = b * 4u;
            if (want) {
                pkt[base + 0u] |= want;
                pkt[base + 3u] &= ~want;
            }
            if (rise) {
                uint32_t new_rise = rise & ~phys_arr[b];
                pkt[base + 1u] |= new_rise;
            }
            if (fall) {
                uint32_t new_fall = fall & ~phys_arr[b];
                pkt[base + 0u] &= ~new_fall;
                pkt[base + 1u] &= ~new_fall;
                pkt[base + 3u] |= new_fall;
            }
            s_virt_prev[b] = want;
        }
    }
}

void s1_key_set_ui_intercept(uint8_t active) {
    s_state.ui_intercept_active = active ? 1u : 0u;
}

void s1_key_process_packet(uint32_t *pkt, uint32_t tick, uint8_t screen) {
    s1_key_process_packet_ex(pkt, tick, screen, 1);
}

uint8_t s1_key_get_screen_state(void) {
#ifdef S1_HOST_TEST
    return s_state.last_screen ? s_state.last_screen : S1_KEY_SCOPE_LIVEVIEW;
#else
    uint32_t route = *(const volatile uint32_t *)(uintptr_t)S1_RAM_UI_ROUTE;
    uint32_t sel   = *(const volatile uint32_t *)(uintptr_t)S1_RAM_UI_SELECTOR;
    uint32_t modal = *(const volatile uint32_t *)(uintptr_t)S1_RAM_UI_MODAL;

    /* Verified DC-S1 V2.40 UI route/selector classification:
     *   Live View HUD: selector == 0x1001 && route == 1 && modal == 0
     *   Menu / Setup:  route == 32 (0x20) || modal != 0 || selector == 0x70DB
     *   Playback:      route == 2 || route == 3
     */
    if (sel == 0x1001u && route == 1u && modal == 0u)
        return S1_KEY_SCOPE_LIVEVIEW;
    if (route == 2u || route == 3u)
        return S1_KEY_SCOPE_PLAYBACK;
    if (route == 32u || modal != 0u || sel == 0x70DBu)
        return S1_KEY_SCOPE_MENU;
    return S1_KEY_SCOPE_OTHER;
#endif
}

#ifndef S1_HOST_TEST
static void key_on_filter_a(void *key_pkt) {
    uint32_t tick = *(const volatile uint32_t *)(uintptr_t)S1_RAM_UI_TICK;
    s1_key_process_packet_ex((uint32_t *)key_pkt, tick, s1_key_get_screen_state(), 1);
    s_next_filt_a(key_pkt);
}

static void key_on_filter_b(void *key_pkt) {
    uint32_t tick = *(const volatile uint32_t *)(uintptr_t)S1_RAM_UI_TICK;
    s1_key_process_packet_ex((uint32_t *)key_pkt, tick, s1_key_get_screen_state(), 0);
    s_next_filt_b(key_pkt);
}
#endif

int s1_key_init(void) {
    for (uint32_t i = 0u; i < S1_KEY_MAX_HOOKS; ++i) s_hooks[i].in_use = 0u;
    for (uint32_t i = 0u; i < S1_KEY_ID_COUNT; ++i) {
        s_hold[i].tracking = 0u;
        s_hold[i].long_fired = 0u;
        s_hold[i].deferred = 0u;
        s_hold[i].start_tick = 0u;
    }
    s_state.poll_calls = 0u;
    s_state.events_dispatched = 0u;
    s_state.events_consumed = 0u;
    s_state.long_press_fired = 0u;
    s_state.short_reinjected = 0u;
    s_state.active_hooks = 0u;
    s_state.last_screen = S1_KEY_SCOPE_OTHER;
    s_state.ui_intercept_active = 0u;
    s_state.last_key_id = 0u;
    for (uint32_t b = 0u; b < 3u; ++b) {
        s_phys_held[b] = 0u;
        s_virt_held[b] = 0u;
        s_virt_prev[b] = 0u;
    }

#ifndef S1_HOST_TEST
    s1_hook_set_loading_owner(-1);
    int rc = s1_hook_bl(S1_SITE_KEY_FILTER_B, (void *)key_on_filter_b,
                        &s_filt_b_id, (void **)&s_next_filt_b);
    if (rc != S1_HOOK_OK) return rc;
    rc = s1_hook_bl(S1_SITE_KEY_FILTER_A, (void *)key_on_filter_a,
                    &s_filt_a_id, (void **)&s_next_filt_a);
    if (rc != S1_HOOK_OK) {
        (void)s1_hook_remove(s_filt_b_id);
        s_filt_b_id = S1_HOOK_INVALID_ID;
        return rc;
    }
#endif
    return 0;
}

void s1_key_set_loading_owner(int32_t owner_slot) {
    s_loading_owner = owner_slot;
}

uint32_t s1_key_remove_owner(int32_t owner_slot) {
    uint32_t removed = 0u;
    for (uint32_t i = 0u; i < S1_KEY_MAX_HOOKS; ++i) {
        if (s_hooks[i].in_use && s_hooks[i].owner_slot == (int8_t)owner_slot) {
            s_hooks[i].in_use = 0u;
            if (s_state.active_hooks > 0u) s_state.active_hooks--;
            removed++;
        }
    }
    return removed;
}

S1KeyHandle s1_key_register(const S1KeyHookSpec *spec) {
    if (!spec || !spec->cb || spec->key_id >= S1_KEY_ID_COUNT || spec->events == 0u || spec->scope == 0u)
        return S1_KEY_INVALID_HANDLE;
    for (uint32_t i = 0u; i < S1_KEY_MAX_HOOKS; ++i) {
        if (!s_hooks[i].in_use) {
            s_hooks[i].in_use = 1u;
            s_hooks[i].owner_slot = (int8_t)s_loading_owner;
            s_hooks[i].spec = *spec;
            if (s_hooks[i].spec.priority == 0u)
                s_hooks[i].spec.priority = 100u;
            s_state.active_hooks++;
            return (S1KeyHandle)i;
        }
    }
    return S1_KEY_INVALID_HANDLE;
}

int s1_key_unregister(S1KeyHandle h) {
    if (h < 0 || (uint32_t)h >= S1_KEY_MAX_HOOKS || !s_hooks[h].in_use)
        return -1;
    s_hooks[h].in_use = 0u;
    if (s_state.active_hooks > 0u) s_state.active_hooks--;
    return 0;
}

const S1KeyRuntimeState *s1_key_get_state(void) {
    return &s_state;
}

int s1_key_set_virtual(uint16_t key_id, int pressed) {
    if (key_id == 0u || key_id >= S1_KEY_ID_COUNT) return -1;
    uint32_t bank = S_KEY_MAP[key_id].bank;
    uint32_t mask = S_KEY_MAP[key_id].mask;
    if (bank >= 3u || mask == 0u) return -1;

    uint32_t was_on = (s_virt_held[bank] & mask) ? 1u : 0u;
    uint32_t want   = (pressed && !s_state.ui_intercept_active) ? 1u : 0u;

    if (want) s_virt_held[bank] |= mask;
    else      s_virt_held[bank] &= ~mask;

#ifndef S1_HOST_TEST
    /* KEY_FILTER_A (0x00403C8C) is event-driven on real hardware (fires only on
     * physical key transitions). Immediately push Bank-0 virtual edges (such as
     * SHUTTER_FULL 0x200) through Panasonic's native uiTSK synthetic key injector
     * (0x00404470, action 0=PRESS / 2=RELEASE) so triggers fire with zero latency
     * even while physical SHUTTER_HALF is held steady! */
    if (bank == 0u && want != was_on && (s_phys_held[0] & mask) == 0u) {
        typedef void (*fw_inject_key_b0_fn)(uint32_t b0_mask, uint32_t action);
        fw_inject_key_b0_fn inject_fn =
            (fw_inject_key_b0_fn)(uintptr_t)(S1_FW_INJECT_KEY_B0 | 1u);
        inject_fn(mask, want ? 0u : 2u);
    }
#else
    (void)was_on;
#endif
    return 0;
}

int s1_key_is_phys_held(uint16_t key_id) {
    if (key_id == 0u || key_id >= S1_KEY_ID_COUNT) return 0;
    uint32_t bank = S_KEY_MAP[key_id].bank;
    uint32_t mask = S_KEY_MAP[key_id].mask;
    if (bank >= 3u || mask == 0u) return 0;
    return (s_phys_held[bank] & mask) ? 1 : 0;
}
