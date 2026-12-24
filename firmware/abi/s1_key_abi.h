/* Lutista+ (DC-S1 V2.40) Unified Physical Key, Dial, Long-Press & Screen-State ABI.
 *
 * Hooks the verified 4-byte aligned (%4 == 0) master packet filter callsites
 * (0x004044F4 & 0x00403C8C -> 0x00403B6E), executing BEFORE all downstream
 * switch, button, shutter, touch, and dial dispatchers on the same mutable pkt[].
 *
 * Long-Press Defer-and-Reinject Guarantee:
 *   When a key is bound to EV_LONG_PRESS in LIVEVIEW scope, s1_key swallows
 *   the rising edge (`trig`) so stock does NOT misfire the short-press Fn action
 *   at t=0ms. If held >= long_press_ms (~450ms), EV_LONG_PRESS fires. If released
 *   before threshold, s1_key synthetically re-injects `trig` into pkt[] for 1 tick
 *   so the user's stock short-press Fn function executes transparently!
 */
#ifndef S1_KEY_ABI_H
#define S1_KEY_ABI_H

#include <stdint.h>

typedef int32_t S1KeyHandle;
#define S1_KEY_INVALID_HANDLE        (-1)
#define S1_KEY_MAX_HOOKS             24u
#define S1_KEY_DEFAULT_LONG_PRESS_MS 520u /* 40 ticks * 13 ms (~0.52s on 77.16 Hz hardware UI timer) */
#define S1_KEY_TICK_NOMINAL_MS       13u  /* Verified 0x026D6E2C = 77.16 Hz (~12.96 ms/tick, 0x00298D78) */

/* Callback return values */
#define S1_KEY_PASS                  0
#define S1_KEY_CONSUME               1 /* Clear matched key bits in pkt[]; pass rest */
#define S1_KEY_CONSUME_ALL           2 /* Clear all button/dial/touch edge bits in pkt[] */

/* Screen scope filter flags */
#define S1_KEY_SCOPE_LIVEVIEW        (1u << 0)
#define S1_KEY_SCOPE_MENU            (1u << 1)
#define S1_KEY_SCOPE_PLAYBACK        (1u << 2)
#define S1_KEY_SCOPE_OTHER           (1u << 3)
#define S1_KEY_SCOPE_ALL             0x0Fu

/* Key event flags */
#define S1_KEY_EV_PRESS              (1u << 0) /* Rising edge (trig) */
#define S1_KEY_EV_REPEAT             (1u << 1) /* Auto-repeat (rep) */
#define S1_KEY_EV_RELEASE            (1u << 2) /* Falling edge (rel) */
#define S1_KEY_EV_LONG_PRESS         (1u << 3) /* Held >= long_press_ms */

/* Raw 0x58-byte DC-S1 physical packet banks */
typedef enum {
    S1_KEY_BANK_B0    = 0u, /* pkt[0..3]:  held/trig/rep/rel (+0x00..+0x0C) */
    S1_KEY_BANK_B1    = 1u, /* pkt[4..7]:  held/trig/rep/rel (+0x10..+0x1C) */
    S1_KEY_BANK_B2    = 2u, /* pkt[8..11]: held/trig/rep/rel (+0x20..+0x2C) */
    S1_KEY_BANK_TOUCH = 3u, /* pkt[19]:    touch softkey (+0x4C) */
} S1KeyBank;

/* Unified Physical Key IDs (DC-S1 V2.40 MC892) */
typedef enum {
    S1_KEY_ID_ANY          = 0u,
    S1_KEY_ID_LEFT         = 1u,  /* b0 0x00000001 */
    S1_KEY_ID_RIGHT        = 2u,  /* b0 0x00000002 */
    S1_KEY_ID_UP           = 3u,  /* b0 0x00000004 */
    S1_KEY_ID_DOWN         = 4u,  /* b0 0x00000008 */
    S1_KEY_ID_CENTER       = 5u,  /* b0 0x00000010 (MENU/SET) */
    S1_KEY_ID_PLAY         = 6u,  /* b0 0x00000020 */
    S1_KEY_ID_DISP         = 7u,  /* b0 0x00000040 */
    S1_KEY_ID_BACK         = 8u,  /* b0 0x00000080 (Delete / Back) */
    S1_KEY_ID_SHUTTER_HALF = 9u,  /* b0 0x00000100 */
    S1_KEY_ID_SHUTTER_FULL = 10u, /* b0 0x00000200 */
    S1_KEY_ID_AF_ON        = 11u, /* b0 0x00000400 */
    S1_KEY_ID_MOVIE        = 12u, /* b0 0x00000800 */
    S1_KEY_ID_Q_MENU       = 13u, /* b0 0x00002000 */
    S1_KEY_ID_LVF          = 14u, /* b0 0x00004000 */
    S1_KEY_ID_FN1          = 15u, /* b0 0x00080000 */
    S1_KEY_ID_FN2          = 16u, /* b0 0x00100000 */
    S1_KEY_ID_FN3          = 17u, /* b0 0x00200000 (AF Mode / Fn3) */
    S1_KEY_ID_FN4          = 18u, /* b0 0x00400000 */
    S1_KEY_ID_ISO          = 19u, /* b0 0x00800000 */
    S1_KEY_ID_WB           = 20u, /* b0 0x01000000 */
    S1_KEY_ID_EXPOSE       = 21u, /* b0 0x02000000 (+/-) */
    S1_KEY_ID_FRONT_DIAL_L = 22u, /* b1 0x00000001 */
    S1_KEY_ID_FRONT_DIAL_R = 23u, /* b1 0x00000002 */
    S1_KEY_ID_REAR_DIAL_L  = 24u, /* b1 0x00000004 */
    S1_KEY_ID_REAR_DIAL_R  = 25u, /* b1 0x00000008 */
    S1_KEY_ID_BACK_ALT     = 26u, /* b1 0x00004000 */
    S1_KEY_ID_JOY_LEFT     = 27u, /* b2 0x00000001 */
    S1_KEY_ID_JOY_RIGHT    = 28u, /* b2 0x00000002 */
    S1_KEY_ID_JOY_UP       = 29u, /* b2 0x00000004 */
    S1_KEY_ID_JOY_DOWN     = 30u, /* b2 0x00000008 */
    S1_KEY_ID_JOY_CENTER   = 31u, /* b2 0x00000010 */
    S1_KEY_ID_CTRL_DIAL_L  = 32u, /* b0 0x04000000 (Rear Control Wheel CCW / Left) */
    S1_KEY_ID_CTRL_DIAL_R  = 33u, /* b0 0x08000000 (Rear Control Wheel CW / Right) */
    S1_KEY_ID_COUNT
} S1KeyId;

typedef struct S1KeyEventInfo {
    uint16_t key_id;      /* S1KeyId */
    uint8_t  ev_type;     /* S1_KEY_EV_* */
    uint8_t  screen;      /* S1_KEY_SCOPE_* (single bit) */
    uint32_t tick;        /* Current uiTSK tick */
    uint32_t held_ms;     /* Approximate hold duration (ms) */
    uint32_t raw_b0_trig;
    uint32_t raw_b1_trig;
    uint32_t raw_b2_trig;
} S1KeyEventInfo;

typedef int (*s1_key_cb_fn)(const S1KeyEventInfo *ev, void *ctx);

typedef struct S1KeyHookSpec {
    uint16_t     key_id;        /* S1KeyId (or S1_KEY_ID_ANY) */
    uint8_t      events;        /* bitmask of S1_KEY_EV_* */
    uint8_t      scope;         /* bitmask of S1_KEY_SCOPE_* */
    uint16_t     long_press_ms; /* 0 -> S1_KEY_DEFAULT_LONG_PRESS_MS (450ms) */
    uint8_t      priority;      /* Higher runs first (Core UI uses 250, plugins default 100) */
    uint8_t      reserved;
    s1_key_cb_fn cb;
    void        *ctx;
} S1KeyHookSpec;

typedef struct S1KeyRuntimeState {
    uint32_t poll_calls;
    uint32_t events_dispatched;
    uint32_t events_consumed;
    uint32_t long_press_fired;
    uint32_t short_reinjected;
    uint32_t active_hooks;
    uint8_t  last_screen;
    uint8_t  ui_intercept_active;
    uint16_t last_key_id;
} S1KeyRuntimeState;

/* Core lifecycle API */
int                      s1_key_init(void);
void                     s1_key_set_loading_owner(int32_t owner_slot);
uint32_t                 s1_key_remove_owner(int32_t owner_slot);
void                     s1_key_process_packet(uint32_t *pkt, uint32_t tick, uint8_t screen);
void                     s1_key_process_packet_ex(uint32_t *pkt, uint32_t tick, uint8_t screen, int is_hw_stream);
void                     s1_key_set_ui_intercept(uint8_t active);
const S1KeyRuntimeState *s1_key_get_state(void);

/* Public plugin-facing Key API */
S1KeyHandle s1_key_register(const S1KeyHookSpec *spec);
int         s1_key_unregister(S1KeyHandle h);
uint8_t     s1_key_get_screen_state(void);
int         s1_key_set_virtual(uint16_t key_id, int pressed);
int         s1_key_is_phys_held(uint16_t key_id);

#endif /* S1_KEY_ABI_H */
