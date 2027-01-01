/* Lutista+ (DC-S1 V2.40 / MC892) Standalone IBIS Sensor-Shift Astrotracer Plugin: ASTRO.S1P
 *
 * Route B (Zero-Phone / Zero-GPS / Zero-Compass Dual-Frame Star Auto-Calibration):
 *   1. User mounts DC-S1 on a tripod, frames the night sky, selects "双帧自动校准 (Auto Cal)".
 *   2. User takes 2 short exposures (~1-3s, high ISO) spaced ~10-20s apart.
 *      - BIS exposure hook (0x002F04C4) records exact shutter-midpoint timestamps t1, t2.
 *      - Read-only s1_photo hook (S1_PHOTO_FLAG_NO_DAG_SERIAL) extracts top-32 sub-pixel stars
 *        from each frame's Y luma plane (rejecting hot pixels & stationary ground foreground).
 *      - RANSAC + closed-form 2D Procrustes solves exact (vx, vy, omega_roll) and auto-arms TRACK!
 *   3. On every subsequent long exposure (30s..300s / Bulb), BIS servo hook smoothly drives
 *      native 3-axis Hall closed-loop target 0x004C5B98(tx, ty, tr) in Mode 1, strictly clamped
 *      within the user-selected safe travel radius (500 / 800 / 1000 um) and +/-1.5 deg roll,
 *      returning cleanly to (0, 0, 0) and restoring previous IBIS mode when shutter closes.
 *
 * Tab Title: "ASTRO" (Slot 5 @ 0x00EA0000, 100% Zero-FPU, Zero-ARM-BLX, zero-libc).
 * Live View Float: Shares unified Core merged-hotkey float!
 */
#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"
#include "astro_math.h"

static const S1SdkApi *s_astro_api = 0;

/* Modes */
#define ASTRO_MODE_OFF       0
#define ASTRO_MODE_AUTO_CAL  1
#define ASTRO_MODE_TRACK     2
#define ASTRO_MODE_COUNT     3u

/* Safe radial travel limits (0.1 um units; real-HW verified soft-limits: X~1372um, Y~1443um, Roll~1.71deg) */
#define ASTRO_TRAVEL_500     0
#define ASTRO_TRAVEL_800     1
#define ASTRO_TRAVEL_1000    2
#define ASTRO_TRAVEL_1200    3
#define ASTRO_TRAVEL_COUNT   4u

static const int32_t k_travel_0p1um[ASTRO_TRAVEL_COUNT] = { 5000, 8000, 10000, 12000 };
#define ASTRO_MAX_ROLL_MDEG  1500 /* Hard safety clamp for tracking: +/-1.500 deg (within 1.71 deg HW limit) */
#define ASTRO_KV_MAGIC       0x31545341u /* "AST1" */
#define ASTRO_OVERWRITE_MS   8000u
/* Velocity-limited Cubic Smoothstep (S-curve) glide to eliminate IBIS mechanical vibration */
#define ASTRO_GLIDE_MIN_MS          500u  /* Minimum smooth glide duration (ms) */
#define ASTRO_GLIDE_MAX_MS          3200u /* Cap full -R <-> +R return at 3.2 s */
#define ASTRO_GLIDE_SPEED_0P1UM_S   5000u /* Gentle 500 um/s avg (750 um/s peak on S-curve) */
#define ASTRO_GLIDE_ROLL_MDEG_S     1000u /* Gentle 1.0 deg/s avg roll rate */

typedef struct {
    uint32_t      magic;
    AstroSolution sol;
} AstroKvBlob;

/* Calibration sub-state */
#define CAL_IDLE             0u
#define CAL_WAIT_SHOT1       1u
#define CAL_WAIT_SHOT2       2u
#define CAL_READY            3u
#define CAL_ERR_FEW_STARS    4u
#define CAL_ERR_MATCH_FAIL   5u
#define CAL_ERR_DT_RANGE     6u

/* Firmware fingerprints (DC-S1 V2.40 verified) */
#define ASTRO_FP_SET_MODE_HW0  0x49C5u
#define ASTRO_FP_SET_MODE_HW1  0x6D89u
#define ASTRO_FP_SET_POS_HW0   0xEE00u
#define ASTRO_FP_SET_POS_HW1   0x0A10u

typedef void (*astro_void_fn)(void);
typedef void (*astro_mode_fn)(uint32_t mode);
typedef void (*astro_pos_fn)(int32_t x_0p1um, int32_t y_0p1um, int32_t roll_mdeg);

/* ========================= HAL Abstraction ========================= */
#ifndef S1_HOST_TEST
static inline uint8_t  astro_rd_u8(uint32_t va)  { return *(const volatile uint8_t  *)(uintptr_t)va; }
static inline uint16_t astro_rd_u16(uint32_t va) { return *(const volatile uint16_t *)(uintptr_t)va; }
static inline uint32_t astro_rd_u32(uint32_t va) { return *(const volatile uint32_t *)(uintptr_t)va; }
static inline uint32_t astro_now_ms(void)        { return *(const volatile uint32_t *)(uintptr_t)S1_VA_RTOS_TICK_MS; }
static inline void astro_call_set_mode(uint32_t m) {
    ((astro_mode_fn)(uintptr_t)(S1_FW_BIS_SET_MODE | 1u))(m);
}
static inline void astro_call_set_pos(int32_t x, int32_t y, int32_t r) {
    ((astro_pos_fn)(uintptr_t)(S1_FW_BIS_SET_POS_0P1UM | 1u))(x, y, r);
}
#else
static uint8_t  astro_rd_u8(uint32_t va);
static uint16_t astro_rd_u16(uint32_t va);
static uint32_t astro_rd_u32(uint32_t va);
static uint32_t astro_now_ms(void);
static void astro_call_set_mode(uint32_t m);
static void astro_call_set_pos(int32_t x, int32_t y, int32_t r);
static const uint8_t *astro_host_map_y(uint32_t y_va);
#endif

/* ========================= Module State ========================= */
static int32_t           s_astro_mode       = ASTRO_MODE_OFF;    /* Always OFF on boot */
static int32_t           s_prev_mode        = ASTRO_MODE_OFF;
static int32_t           s_travel_idx       = ASTRO_TRAVEL_800;  /* Persisted: default 800 um */
static int32_t           s_roll_comp_en     = 1;                 /* Persisted: default ON */
static uint8_t           s_fp_ok            = 0u;
static S1KvHandle        s_kv_h             = S1_KV_INVALID_HANDLE;
static S1HookId          s_hk_bis_tick      = S1_HOOK_INVALID_ID;
static astro_void_fn     s_next_bis_tick    = 0;
static S1PhotoHandle     s_photo_h          = S1_PHOTO_INVALID_HANDLE;

/* Overwrite double-confirmation guard for Auto-Cal when valid cal already exists */
static uint8_t           s_cal_ow_armed     = 0u;
static uint32_t          s_cal_ow_t0_ms     = 0u;

/* Unified smooth silent glide & symmetric pre-shift (-R -> +R) state */
static volatile uint8_t  s_bis_owned        = 0u; /* 1 while ASTRO holds IBIS in Mode 1 */
static volatile uint8_t  s_glide_active     = 0u;
static volatile uint8_t  s_glide_release    = 0u; /* 1 = restore stock IBIS mode once glide hits (0,0,0) */
static volatile uint32_t s_glide_t0_ms      = 0u;
static volatile uint32_t s_glide_dur_ms     = ASTRO_GLIDE_MIN_MS;
static volatile int32_t  s_glide_x0         = 0;
static volatile int32_t  s_glide_y0         = 0;
static volatile int32_t  s_glide_r0         = 0;
static volatile int32_t  s_glide_x1         = 0;
static volatile int32_t  s_glide_y1         = 0;
static volatile int32_t  s_glide_r1         = 0;
static volatile int32_t  s_cur_tx           = 0;
static volatile int32_t  s_cur_ty           = 0;
static volatile int32_t  s_cur_tr           = 0;
static volatile int32_t  s_exp_x0           = 0;
static volatile int32_t  s_exp_y0           = 0;
static volatile int32_t  s_exp_r0           = 0;

/* Exposure tracking telemetry (updated in BIS task) */
static volatile uint32_t s_bis_ticks        = 0u;
static volatile uint8_t  s_in_exp           = 0u;
static volatile uint8_t  s_tracking_this_exp= 0u;
static volatile uint8_t  s_hit_limit        = 0u;
static volatile uint32_t s_saved_dsp_mode   = 3u;
static volatile uint32_t s_exp_t0_ms        = 0u;
static volatile uint32_t s_exp_seq          = 0u;
static volatile uint32_t s_last_exp_mid_ms  = 0u;
static volatile uint32_t s_last_track_ms    = 0u;
static volatile int32_t  s_last_tx_um       = 0;
static volatile int32_t  s_last_ty_um       = 0;
static volatile int32_t  s_last_tr_mdeg     = 0;
static volatile uint32_t s_track_cnt        = 0u;

/* Calibration state (static .bss — zero stack bloat!) */
static volatile uint32_t s_cal_state        = CAL_IDLE;
static volatile uint32_t s_last_cal_seq     = 0u;
static uint32_t          s_shot1_mid_ms     = 0u;
static uint16_t          s_shot1_nstars     = 0u;
static uint16_t          s_shot2_nstars     = 0u;
static AstroStar         s_shot1_stars[ASTRO_MAX_STARS];
static AstroStar         s_shot2_stars[ASTRO_MAX_STARS];
static AstroSolution     s_sol;

/* Thread-safe deferred toast, KV save & photo-hook sync (CDU/BIS -> uiTSK via s1_sched) */
static char              s_pending_toast[96];
static uint8_t           s_pending_toast_kind = S1_UI_TOAST_INFO;
static volatile uint8_t  s_pending_toast_reps = 0u;
static volatile uint8_t  s_pending_photo_sync = 0u;
static volatile uint8_t  s_pending_kv_save    = 0u;

static const char *const k_mode_opts[ASTRO_MODE_COUNT] = {
    "关|Off",
    "双帧自动校准|Auto Cal (2 Shots)",
    "追踪曝光|Track Active",
};

static const char *const k_travel_opts[ASTRO_TRAVEL_COUNT] = {
    "500 um (保守)|500 um (Safe)",
    "800 um (推荐)|800 um (Default)",
    "1000 um (高)|1000 um (High)",
    "1200 um (极限)|1200 um (Max)",
};

/* ========================= String Helpers (Zero-libc) ========================= */

static void astr_cat(char *buf, uint32_t *pos, uint32_t cap, const char *s) {
    while (*s && *pos + 1u < cap) buf[(*pos)++] = *s++;
    buf[*pos] = '\0';
}

static void astr_u32(char *buf, uint32_t *pos, uint32_t cap, uint32_t v) {
    char tmp[12];
    uint32_t n = 0u;
    if (v == 0u) tmp[n++] = '0';
    else while (v > 0u && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n > 0u && *pos + 1u < cap) buf[(*pos)++] = tmp[--n];
    buf[*pos] = '\0';
}

static void astr_s32(char *buf, uint32_t *pos, uint32_t cap, int32_t v) {
    if (v < 0) {
        astr_cat(buf, pos, cap, "-");
        astr_u32(buf, pos, cap, (uint32_t)(-v));
    } else {
        astr_u32(buf, pos, cap, (uint32_t)v);
    }
}

static void astro_sync_photo_active(void);

static void astro_kv_save_solution(void) {
    if (!s_astro_api || s_kv_h == S1_KV_INVALID_HANDLE || !s_astro_api->kv_set_blob)
        return;
    AstroKvBlob blob;
    blob.magic = ASTRO_KV_MAGIC;
    blob.sol   = s_sol;
    if (s_astro_api->kv_set_blob(s_kv_h, "cal", &blob, (uint32_t)sizeof(blob)) == 0 &&
        s_astro_api->kv_flush) {
        (void)s_astro_api->kv_flush();
    }
}

static void astro_kv_load_solution(void) {
    if (!s_astro_api || s_kv_h == S1_KV_INVALID_HANDLE || !s_astro_api->kv_get_blob)
        return;
    AstroKvBlob blob;
    uint32_t out_len = 0u;
    if (s_astro_api->kv_get_blob(s_kv_h, "cal", &blob, (uint32_t)sizeof(blob), &out_len) == 0 &&
        out_len == (uint32_t)sizeof(blob) && blob.magic == ASTRO_KV_MAGIC && blob.sol.valid == 1) {
        s_sol = blob.sol;
        s_cal_state = CAL_READY;
    }
}

static void astro_deferred_ui_cb(void *ctx) {
    (void)ctx;
    if (s_pending_photo_sync) {
        s_pending_photo_sync = 0u;
        astro_sync_photo_active();
    }
    if (s_pending_kv_save) {
        s_pending_kv_save = 0u;
        astro_kv_save_solution();
    }
    if (s_pending_toast_reps > 0u) {
        s_pending_toast_reps--;
        if (s_astro_api && s_astro_api->ui_show_toast)
            s_astro_api->ui_show_toast(s_pending_toast, s_pending_toast_kind);
        if (s_pending_toast_reps > 0u && s_astro_api && s_astro_api->sched_post_deferred)
            (void)s_astro_api->sched_post_deferred(900u, astro_deferred_ui_cb, 0);
    }
}

static void astro_post_toast_async(const char *msg, uint8_t kind, int sync_photo_hook, int save_kv) {
    uint32_t p = 0u;
    s_pending_toast[0] = '\0';
    astr_cat(s_pending_toast, &p, sizeof(s_pending_toast), msg);
    s_pending_toast_kind = kind;
    s_pending_toast_reps = 3u; /* ~2.8s total visibility across post-shot OSD redraws */
    if (sync_photo_hook) s_pending_photo_sync = 1u;
    if (save_kv)         s_pending_kv_save    = 1u;
    if (s_astro_api && s_astro_api->sched_post_deferred)
        (void)s_astro_api->sched_post_deferred(120u, astro_deferred_ui_cb, 0);
}

static int32_t astro_max_travel_0p1um(void) {
    int32_t idx = s_travel_idx;
    if (idx < 0 || idx >= (int32_t)ASTRO_TRAVEL_COUNT) idx = ASTRO_TRAVEL_800;
    return k_travel_0p1um[idx];
}

/* Compute synchronized symmetric pre-shift start point (-R -> 0 -> +R) so all 3 axes cross
 * optical center together and reach safe limits together, doubling usable exposure duration!
 * Returns half-duration t_half_ms (full symmetric tracking duration = 2 * t_half_ms). */
static uint32_t astro_compute_preshift(int32_t *out_x0, int32_t *out_y0, int32_t *out_r0) {
    *out_x0 = 0; *out_y0 = 0; *out_r0 = 0;
    if (!s_sol.valid) return 0u;

    int32_t rmax = astro_max_travel_0p1um();
    int64_t vx = (int64_t)s_sol.vx_0p1um_per_1000s;
    int64_t vy = (int64_t)s_sol.vy_0p1um_per_1000s;
    int64_t vr = (s_roll_comp_en && s_sol.roll_valid) ? (int64_t)s_sol.vr_mdeg_per_1000s : 0LL;

    uint32_t spd_v = astro_isqrt64((uint64_t)(vx * vx + vy * vy));
    int64_t abs_vr = (vr < 0) ? -vr : vr;
    if (spd_v == 0u && abs_vr == 0) return 0u;

    uint32_t t_half_ms = 600000u; /* Cap at 600s half (1200s full) */
    if (spd_v > 0u) {
        uint64_t t_xy = astro_udiv64((uint64_t)(uint32_t)rmax * 1000000ULL, (uint64_t)spd_v);
        if (t_xy < (uint64_t)t_half_ms) t_half_ms = (uint32_t)t_xy;
    }
    if (abs_vr > 0) {
        uint64_t t_r = astro_udiv64((uint64_t)ASTRO_MAX_ROLL_MDEG * 1000000ULL, (uint64_t)abs_vr);
        if (t_r < (uint64_t)t_half_ms) t_half_ms = (uint32_t)t_r;
    }

    int32_t x0 = (int32_t)astro_sdiv64(-vx * (int64_t)t_half_ms, 1000000LL);
    int32_t y0 = (int32_t)astro_sdiv64(-vy * (int64_t)t_half_ms, 1000000LL);
    int32_t r0 = (int32_t)astro_sdiv64(-vr * (int64_t)t_half_ms, 1000000LL);

    int64_t r2 = (int64_t)x0 * (int64_t)x0 + (int64_t)y0 * (int64_t)y0;
    int64_t m2 = (int64_t)rmax * (int64_t)rmax;
    if (r2 > m2) {
        uint32_t r = astro_isqrt64((uint64_t)r2);
        if (r > 0u) {
            x0 = (int32_t)astro_sdiv64((int64_t)x0 * (int64_t)rmax, (int64_t)r);
            y0 = (int32_t)astro_sdiv64((int64_t)y0 * (int64_t)rmax, (int64_t)r);
        }
    }
    if (r0 >  ASTRO_MAX_ROLL_MDEG) r0 =  ASTRO_MAX_ROLL_MDEG;
    if (r0 < -ASTRO_MAX_ROLL_MDEG) r0 = -ASTRO_MAX_ROLL_MDEG;

    *out_x0 = x0;
    *out_y0 = y0;
    *out_r0 = r0;
    return t_half_ms;
}

static uint32_t astro_est_max_sec(void) {
    int32_t x0, y0, r0;
    uint32_t t_half_ms = astro_compute_preshift(&x0, &y0, &r0);
    if (t_half_ms == 0u) return 999u;
    uint32_t full_s = (t_half_ms * 2u) / 1000u;
    return (full_s > 999u) ? 999u : full_s;
}

static void astro_sync_photo_active(void) {
    if (!s_astro_api || !s_astro_api->photo_set_active || s_photo_h == S1_PHOTO_INVALID_HANDLE)
        return;
    int need = (s_astro_mode == ASTRO_MODE_AUTO_CAL &&
                (s_cal_state == CAL_WAIT_SHOT1 || s_cal_state == CAL_WAIT_SHOT2)) ? 1 : 0;
    (void)s_astro_api->photo_set_active(s_photo_h, need);
}

/* ========================= Fingerprint & IBIS Servo Control ========================= */

static int astro_is_thumb_bl(uint32_t va) {
    uint16_t hw0 = astro_rd_u16(va);
    uint16_t hw1 = astro_rd_u16(va + 2u);
    return (((hw0 & 0xF800u) == 0xF000u) && ((hw1 & 0xD000u) == 0xD000u)) ? 1 : 0;
}

static int astro_verify_fingerprints(void) {
    if (!astro_is_thumb_bl(S1_SITE_BIS_TICK_BL)) return 0;
    if (astro_rd_u16(S1_FW_BIS_SET_MODE) != ASTRO_FP_SET_MODE_HW0 ||
        astro_rd_u16(S1_FW_BIS_SET_MODE + 2u) != ASTRO_FP_SET_MODE_HW1)
        return 0;
    if (astro_rd_u16(S1_FW_BIS_SET_POS_0P1UM) != ASTRO_FP_SET_POS_HW0 ||
        astro_rd_u16(S1_FW_BIS_SET_POS_0P1UM + 2u) != ASTRO_FP_SET_POS_HW1)
        return 0;
    return 1;
}

static void astro_release_to_center_immediate(void) {
    if (!s_bis_owned && !s_tracking_this_exp && !s_glide_active) return;
    uint32_t dsp_ram = astro_rd_u32(S1_VA_BIS_DSP_RAM_PTR);
    if (dsp_ram != 0u) {
        astro_call_set_pos(0, 0, 0);
        astro_call_set_mode(s_saved_dsp_mode);
    }
    s_bis_owned         = 0u;
    s_tracking_this_exp = 0u;
    s_glide_active      = 0u;
    s_glide_release     = 0u;
    s_cur_tx = 0; s_cur_ty = 0; s_cur_tr = 0;
}

static void astro_start_glide(uint32_t now_ms, int32_t x1, int32_t y1, int32_t r1, uint8_t release_on_done) {
    int64_t dx = (int64_t)x1 - (int64_t)s_cur_tx;
    int64_t dy = (int64_t)y1 - (int64_t)s_cur_ty;
    int64_t dr = (int64_t)r1 - (int64_t)s_cur_tr;
    if (dr < 0) dr = -dr;

    uint32_t dist_xy = astro_isqrt64((uint64_t)(dx * dx + dy * dy));
    uint32_t dur_xy  = (uint32_t)astro_udiv64((uint64_t)dist_xy * 1000ULL, ASTRO_GLIDE_SPEED_0P1UM_S);
    uint32_t dur_r   = (uint32_t)astro_udiv64((uint64_t)dr * 1000ULL, ASTRO_GLIDE_ROLL_MDEG_S);
    uint32_t dur     = (dur_xy > dur_r) ? dur_xy : dur_r;
    if (dur < ASTRO_GLIDE_MIN_MS) dur = ASTRO_GLIDE_MIN_MS;
    if (dur > ASTRO_GLIDE_MAX_MS) dur = ASTRO_GLIDE_MAX_MS;

    s_glide_x0      = s_cur_tx;
    s_glide_y0      = s_cur_ty;
    s_glide_r0      = s_cur_tr;
    s_glide_x1      = x1;
    s_glide_y1      = y1;
    s_glide_r1      = r1;
    s_glide_t0_ms   = now_ms;
    s_glide_dur_ms  = dur;
    s_glide_release = release_on_done;
    s_glide_active  = 1u;
}

static void hook_bis_tick(void) {
    if (s_next_bis_tick)
        s_next_bis_tick();

    s_bis_ticks++;

    uint32_t exp_active  = (astro_rd_u16(S1_VA_BIS_EXP_FLAGS_U16) & 1u);
    uint32_t now_ms      = astro_now_ms();
    int32_t  mode        = s_astro_mode;
    uint32_t dsp_ram     = astro_rd_u32(S1_VA_BIS_DSP_RAM_PTR);
    int      in_poweroff = (astro_rd_u32(S1_VA_POFF_REASON_U32) != 0u) ? 1 : 0;
    int      in_playback = (astro_rd_u8(S1_RAM_LV_DISP_MODE) == 2u) ? 1 : 0;

    /* Power-off guard: release IBIS cleanly inside the live VFP-owning BIS task thread BEFORE
     * stock BIS power-down, mechanical shutter curtain close, and dram_sleep teardown! */
    if (in_poweroff) {
        if (s_bis_owned || s_tracking_this_exp || s_glide_active)
            astro_release_to_center_immediate();
        s_astro_mode = ASTRO_MODE_OFF;
        s_prev_mode  = ASTRO_MODE_OFF;
        s_in_exp     = 0u;
        return;
    }

    /* Exposure rising edge (0 -> 1) */
    if (exp_active && !s_in_exp) {
        s_in_exp       = 1u;
        s_exp_t0_ms    = now_ms;
        s_exp_seq++;
        s_hit_limit    = 0u;
        s_glide_active = 0u;
        s_glide_release= 0u;

        if (s_fp_ok && dsp_ram != 0u && mode == ASTRO_MODE_TRACK && s_sol.valid) {
            if (!s_bis_owned) {
                uint32_t cur_m = astro_rd_u32(dsp_ram + 0x30u);
                s_saved_dsp_mode = (cur_m <= 3u) ? cur_m : 3u;
                s_bis_owned      = 1u;
                s_cur_tx = 0; s_cur_ty = 0; s_cur_tr = 0;
            }
            /* Latch exact current position (normally parked at -R) -> zero step jump at shutter open! */
            s_exp_x0 = s_cur_tx;
            s_exp_y0 = s_cur_ty;
            s_exp_r0 = s_cur_tr;
            s_tracking_this_exp = 1u;
            s_track_cnt++;
            astro_call_set_pos(s_exp_x0, s_exp_y0, s_exp_r0);
            astro_call_set_mode(1u);
        } else if (s_fp_ok && dsp_ram != 0u && mode == ASTRO_MODE_AUTO_CAL) {
            /* Lock sensor still at (0,0,0) during Auto-Cal shots so handheld IBIS never corrupts measurement */
            if (!s_bis_owned) {
                uint32_t cur_m = astro_rd_u32(dsp_ram + 0x30u);
                s_saved_dsp_mode = (cur_m <= 3u) ? cur_m : 3u;
                s_bis_owned      = 1u;
            }
            s_cur_tx = 0; s_cur_ty = 0; s_cur_tr = 0;
            s_tracking_this_exp = 1u;
            astro_call_set_pos(0, 0, 0);
            astro_call_set_mode(1u);
        }
    } else if (!exp_active && s_in_exp) {
        /* Exposure falling edge (1 -> 0): record exact shutter midpoint */
        uint32_t dur = (uint32_t)(now_ms - s_exp_t0_ms);
        s_last_exp_mid_ms   = s_exp_t0_ms + (dur / 2u);
        s_in_exp            = 0u;
        s_tracking_this_exp = 0u;
    }

    /* Idle (non-exposure) servo management: pre-shift park (-R) when TRACK armed, else smooth return to (0,0,0) */
    if (!exp_active) {
        if (!s_fp_ok || dsp_ram == 0u) {
            s_bis_owned = 0u; s_glide_active = 0u; s_glide_release = 0u;
            s_cur_tx = 0; s_cur_ty = 0; s_cur_tr = 0;
            return;
        }

        int want_preshift = (mode == ASTRO_MODE_TRACK && s_sol.valid && !in_playback) ? 1 : 0;
        if (want_preshift) {
            int32_t px = 0, py = 0, pr = 0;
            (void)astro_compute_preshift(&px, &py, &pr);

            if (!s_bis_owned) {
                uint32_t cur_m = astro_rd_u32(dsp_ram + 0x30u);
                if (cur_m == 0u) return; /* Never hijack parked / unpowered stock BIS */
                s_saved_dsp_mode = (cur_m <= 3u) ? cur_m : 3u;
                s_bis_owned      = 1u;
                s_cur_tx = 0; s_cur_ty = 0; s_cur_tr = 0;
                astro_call_set_pos(0, 0, 0);
                astro_call_set_mode(1u);
                if (px != 0 || py != 0 || pr != 0)
                    astro_start_glide(now_ms, px, py, pr, 0u);
            } else if (!s_glide_active) {
                if (s_cur_tx != px || s_cur_ty != py || s_cur_tr != pr)
                    astro_start_glide(now_ms, px, py, pr, 0u);
            } else if (s_glide_release || s_glide_x1 != px || s_glide_y1 != py || s_glide_r1 != pr) {
                astro_start_glide(now_ms, px, py, pr, 0u);
            }
        } else if (s_bis_owned) {
            if (!s_glide_active || !s_glide_release) {
                if (s_cur_tx == 0 && s_cur_ty == 0 && s_cur_tr == 0) {
                    astro_call_set_pos(0, 0, 0);
                    astro_call_set_mode(s_saved_dsp_mode);
                    s_bis_owned     = 0u;
                    s_glide_active  = 0u;
                    s_glide_release = 0u;
                    return;
                }
                astro_start_glide(now_ms, 0, 0, 0, 1u);
            }
        } else {
            return;
        }

        if (s_glide_active) {
            uint32_t dt  = (uint32_t)(now_ms - s_glide_t0_ms);
            uint32_t dur = s_glide_dur_ms;
            if (dur < ASTRO_GLIDE_MIN_MS) dur = ASTRO_GLIDE_MIN_MS;
            if (dt >= dur) {
                int32_t fx = s_glide_x1, fy = s_glide_y1, fr = s_glide_r1;
                uint8_t rel = s_glide_release;
                s_glide_active  = 0u;
                s_glide_release = 0u;
                s_cur_tx = fx; s_cur_ty = fy; s_cur_tr = fr;
                astro_call_set_pos(fx, fy, fr);
                if (rel) {
                    astro_call_set_mode(s_saved_dsp_mode);
                    s_bis_owned = 0u;
                } else if (astro_rd_u32(dsp_ram + 0x30u) != 1u) {
                    astro_call_set_mode(1u);
                }
            } else {
                /* Cubic Hermite Smoothstep S-curve: s(u) = 3u^2 - 2u^3 (Q10 fixed-point, Zero-FPU).
                 * Zero velocity & zero jerk at both start and end -> silent, vibration-free IBIS glide! */
                uint32_t u = (uint32_t)astro_udiv64((uint64_t)dt * 1024ULL, (uint64_t)dur);
                if (u > 1024u) u = 1024u;
                uint64_t s_q10 = ((uint64_t)u * (uint64_t)u * (uint64_t)(3072u - 2u * u) + 524288ULL) >> 20;
                int32_t gx = s_glide_x0 + (int32_t)astro_sdiv64((int64_t)(s_glide_x1 - s_glide_x0) * (int64_t)s_q10, 1024LL);
                int32_t gy = s_glide_y0 + (int32_t)astro_sdiv64((int64_t)(s_glide_y1 - s_glide_y0) * (int64_t)s_q10, 1024LL);
                int32_t gr = s_glide_r0 + (int32_t)astro_sdiv64((int64_t)(s_glide_r1 - s_glide_r0) * (int64_t)s_q10, 1024LL);
                s_cur_tx = gx; s_cur_ty = gy; s_cur_tr = gr;
                astro_call_set_pos(gx, gy, gr);
                if (astro_rd_u32(dsp_ram + 0x30u) != 1u)
                    astro_call_set_mode(1u);
            }
        } else if (s_bis_owned) {
            /* Quietly hold pre-shift position in Mode 1 */
            astro_call_set_pos(s_cur_tx, s_cur_ty, s_cur_tr);
            if (astro_rd_u32(dsp_ram + 0x30u) != 1u)
                astro_call_set_mode(1u);
        }
        return;
    }

    /* Active exposure tracking */
    if (!s_in_exp || !s_tracking_this_exp || dsp_ram == 0u)
        return;

    uint32_t elapsed = (uint32_t)(now_ms - s_exp_t0_ms);

    if (mode == ASTRO_MODE_AUTO_CAL) {
        astro_call_set_pos(0, 0, 0);
        if (astro_rd_u32(dsp_ram + 0x30u) != 1u)
            astro_call_set_mode(1u);
        return;
    }

    int32_t tx = 0, ty = 0, tr = 0;

    if (mode == ASTRO_MODE_TRACK && s_sol.valid) {
        tx = s_exp_x0 + (int32_t)astro_sdiv64((int64_t)s_sol.vx_0p1um_per_1000s * (int64_t)elapsed, 1000000LL);
        ty = s_exp_y0 + (int32_t)astro_sdiv64((int64_t)s_sol.vy_0p1um_per_1000s * (int64_t)elapsed, 1000000LL);
        if (s_roll_comp_en && s_sol.roll_valid)
            tr = s_exp_r0 + (int32_t)astro_sdiv64((int64_t)s_sol.vr_mdeg_per_1000s * (int64_t)elapsed, 1000000LL);

        /* Strict circular safe travel clamp (freezes smoothly at +R boundary, never snaps!) */
        int32_t rmax = astro_max_travel_0p1um();
        int64_t r2   = (int64_t)tx * (int64_t)tx + (int64_t)ty * (int64_t)ty;
        int64_t m2   = (int64_t)rmax * (int64_t)rmax;
        if (r2 > m2) {
            uint32_t r = astro_isqrt64((uint64_t)r2);
            if (r > 0u) {
                tx = (int32_t)astro_sdiv64((int64_t)tx * (int64_t)rmax, (int64_t)r);
                ty = (int32_t)astro_sdiv64((int64_t)ty * (int64_t)rmax, (int64_t)r);
            }
            s_hit_limit = 1u;
        }
        if (tr >  ASTRO_MAX_ROLL_MDEG) { tr =  ASTRO_MAX_ROLL_MDEG; s_hit_limit = 1u; }
        if (tr < -ASTRO_MAX_ROLL_MDEG) { tr = -ASTRO_MAX_ROLL_MDEG; s_hit_limit = 1u; }
    } else {
        s_tracking_this_exp = 0u;
        return;
    }

    astro_call_set_pos(tx, ty, tr);
    s_cur_tx = tx; s_cur_ty = ty; s_cur_tr = tr;
    if (astro_rd_u32(dsp_ram + 0x30u) != 1u)
        astro_call_set_mode(1u);

    s_last_track_ms = elapsed;
    s_last_tx_um    = tx / 10;
    s_last_ty_um    = ty / 10;
    s_last_tr_mdeg  = tr;
}

/* ========================= Read-Only Photo Hook (Auto-Cal Star Capture) ========================= */

static void astro_on_photo_pass(void *ctx, S1PhotoPass *pass) {
    (void)ctx;
    if (!pass || !pass->y_va) return;
    if (s_astro_mode != ASTRO_MODE_AUTO_CAL) return;
    if (s_cal_state != CAL_WAIT_SHOT1 && s_cal_state != CAL_WAIT_SHOT2) return;

    /* Only inspect full (non-decimated, non-estimate) frames with >= 1440x960 resolution */
    if (pass->is_est || pass->decimated) return;
    if (pass->w < 1440u || pass->bake_h < 960u || pass->y_stride < pass->w) return;

    /* Exactly once per physical shutter exposure! */
    uint32_t seq = s_exp_seq;
    if (seq != 0u && seq == s_last_cal_seq) return;
    s_last_cal_seq = seq;

    /* Ensure cached Bank 0 luma is coherent with DMA before reading */
    if (pass->y_cached && s_astro_api && s_astro_api->dcache_clean_inv) {
        uint32_t y0 = pass->bake_h / 10u;
        uint32_t rows = pass->bake_h - 2u * y0;
        s_astro_api->dcache_clean_inv(pass->y_va + y0 * pass->y_stride, rows * pass->y_stride);
    }

#ifndef S1_HOST_TEST
    const uint8_t *y_ptr = (const uint8_t *)(uintptr_t)pass->y_va;
#else
    const uint8_t *y_ptr = astro_host_map_y(pass->y_va);
#endif
    uint32_t mid_ms = (s_last_exp_mid_ms != 0u) ? s_last_exp_mid_ms : astro_now_ms();

    if (s_cal_state == CAL_WAIT_SHOT1) {
        s_shot1_nstars = astro_extract_stars_luma(y_ptr, pass->w, pass->bake_h, pass->y_stride, s_shot1_stars);
        if (s_shot1_nstars < 2u) {
            s_cal_state = CAL_ERR_FEW_STARS;
            astro_post_toast_async("星点不足(<2颗)，请提高ISO或延长短曝重试|Too few stars (<2), retry", S1_UI_TOAST_WARN, 0, 0);
            s_cal_state = CAL_WAIT_SHOT1; /* Keep waiting for a good Shot 1! */
            return;
        }
        s_shot1_mid_ms = mid_ms;
        s_cal_state = CAL_WAIT_SHOT2;

        char msg[88];
        uint32_t p = 0u;
        msg[0] = '\0';
        astr_cat(msg, &p, sizeof(msg), "校准 1/2 完成(");
        astr_u32(msg, &p, sizeof(msg), s_shot1_nstars);
        astr_cat(msg, &p, sizeof(msg), "星)，等10秒拍第2张|Cal 1/2 (");
        astr_u32(msg, &p, sizeof(msg), s_shot1_nstars);
        astr_cat(msg, &p, sizeof(msg), " stars), wait 10s");
        astro_post_toast_async(msg, S1_UI_TOAST_INFO, 0, 0);
    } else if (s_cal_state == CAL_WAIT_SHOT2) {
        uint32_t dt_ms = (uint32_t)(mid_ms - s_shot1_mid_ms);
        if (dt_ms < ASTRO_MIN_DT_MS || dt_ms > ASTRO_MAX_DT_MS) {
            s_cal_state = CAL_ERR_DT_RANGE;
            astro_post_toast_async("两张间隔需在 3~300 秒内，请重拍第2张|Interval must be 3-300s", S1_UI_TOAST_WARN, 0, 0);
            s_cal_state = CAL_WAIT_SHOT2;
            return;
        }
        s_shot2_nstars = astro_extract_stars_luma(y_ptr, pass->w, pass->bake_h, pass->y_stride, s_shot2_stars);
        if (s_shot2_nstars < 2u) {
            astro_post_toast_async("第2张星点不足(<2颗)，请重拍第2张|Shot 2 too few stars", S1_UI_TOAST_WARN, 0, 0);
            return;
        }
        if (!astro_solve_rigid_motion(s_shot1_stars, s_shot1_nstars,
                                      s_shot2_stars, s_shot2_nstars, dt_ms, &s_sol)) {
            s_cal_state = CAL_ERR_MATCH_FAIL;
            astro_post_toast_async("星点匹配失败(请勿碰三脚架并等待>=10s)|Star match failed", S1_UI_TOAST_WARN, 0, 0);
            s_cal_state = CAL_WAIT_SHOT1; /* Restart clean */
            return;
        }

        /* Success! Automatically transition straight into TRACK mode!
         * CRITICAL: NEVER call photo_set_active() or kv_flush() synchronously here because
         * we are inside s1_photo's CDU callback holding s_cdu_lock! Defer both to uiTSK! */
        s_cal_state  = CAL_READY;
#ifndef S1_HOST_TEST
        __asm__ volatile("dmb sy" ::: "memory");
#endif
        s_astro_mode = ASTRO_MODE_TRACK;
        s_prev_mode  = ASTRO_MODE_TRACK;

        uint32_t max_s = astro_est_max_sec();

        char msg[92];
        uint32_t p = 0u;
        msg[0] = '\0';
        astr_cat(msg, &p, sizeof(msg), "校准成功 ");
        astr_u32(msg, &p, sizeof(msg), s_sol.inliers);
        astr_cat(msg, &p, sizeof(msg), "星 | 已保存并切追踪(约");
        astr_u32(msg, &p, sizeof(msg), max_s);
        astr_cat(msg, &p, sizeof(msg), "s)|Cal Saved ");
        astr_u32(msg, &p, sizeof(msg), s_sol.inliers);
        astr_cat(msg, &p, sizeof(msg), "s -> Track");
        astro_post_toast_async(msg, S1_UI_TOAST_OK, 1, 1);
    }
}

/* ========================= UI Callbacks & Formatters ========================= */

static void on_astro_mode_chg(int32_t v) {
    if (!s_fp_ok && v != ASTRO_MODE_OFF) {
        s_astro_mode = ASTRO_MODE_OFF;
        astro_sync_photo_active();
        if (s_astro_api && s_astro_api->ui_show_toast)
            s_astro_api->ui_show_toast("防抖驱动指纹不匹配，已安全拒绝|IBIS FP Mismatch", S1_UI_TOAST_WARN);
        return;
    }
    if (v == ASTRO_MODE_TRACK && !s_sol.valid) {
        s_astro_mode = ASTRO_MODE_AUTO_CAL;
        s_cal_state  = CAL_WAIT_SHOT1;
        s_last_cal_seq = s_exp_seq;
        astro_sync_photo_active();
        if (s_astro_api && s_astro_api->ui_show_toast)
            s_astro_api->ui_show_toast("尚无校准数据，已切至双帧校准：请拍第1张|No cal, shoot 1/2", S1_UI_TOAST_WARN);
        return;
    }
    if (v == ASTRO_MODE_AUTO_CAL && s_sol.valid) {
        uint32_t now = astro_now_ms();
        if (!s_cal_ow_armed || (uint32_t)(now - s_cal_ow_t0_ms) > ASTRO_OVERWRITE_MS) {
            s_cal_ow_armed = 1u;
            s_cal_ow_t0_ms = now;
            s_astro_mode   = s_prev_mode; /* Revert selection until confirmed! */
            if (s_astro_api && s_astro_api->ui_show_toast)
                s_astro_api->ui_show_toast("已有校准数据！再次选择将覆盖并重新校准|Cal exists! Select again to overwrite", S1_UI_TOAST_WARN);
            return;
        }
        s_cal_ow_armed = 0u;
    } else {
        s_cal_ow_armed = 0u;
    }

    if (v < ASTRO_MODE_OFF || v >= (int32_t)ASTRO_MODE_COUNT) v = ASTRO_MODE_OFF;
    s_astro_mode = v;
    s_prev_mode  = v;

    if (v == ASTRO_MODE_AUTO_CAL) {
        s_cal_state    = CAL_WAIT_SHOT1;
        s_last_cal_seq = s_exp_seq;
        s_shot1_nstars = 0u;
        s_shot2_nstars = 0u;
    }
    astro_sync_photo_active();

    if (s_astro_api && s_astro_api->ui_show_toast) {
        const char *msg =
            (v == ASTRO_MODE_AUTO_CAL) ? "双帧校准：间隔10~20s拍2张短曝\n请先关闭LUT光学处理|Auto Cal: 2 shots (10-20s)\nDisable LUT Optics" :
            (v == ASTRO_MODE_TRACK)    ? "赤道仪追踪已就绪，直接拍长曝即可|Tracker Armed" :
                                         "传感器赤道仪：已关闭|Astrotracer: Off";
        uint8_t kind = (v == ASTRO_MODE_AUTO_CAL) ? S1_UI_TOAST_WARN :
                       (v == ASTRO_MODE_TRACK)    ? S1_UI_TOAST_OK : S1_UI_TOAST_INFO;
        s_astro_api->ui_show_toast(msg, kind);
    }
}

static int on_clear_cal(void *ctx) {
    (void)ctx;
    s_sol.valid = 0;
    s_sol.inliers = 0u;
    s_cal_state = CAL_IDLE;
    s_cal_ow_armed = 0u;
    s_shot1_nstars = 0u;
    s_shot2_nstars = 0u;
    if (s_astro_mode == ASTRO_MODE_TRACK || s_astro_mode == ASTRO_MODE_AUTO_CAL) {
        s_astro_mode = ASTRO_MODE_OFF;
        s_prev_mode  = ASTRO_MODE_OFF;
    }
    astro_sync_photo_active();
    if (s_astro_api && s_kv_h != S1_KV_INVALID_HANDLE && s_astro_api->kv_del) {
        (void)s_astro_api->kv_del(s_kv_h, "cal");
        if (s_astro_api->kv_flush) (void)s_astro_api->kv_flush();
    }
    if (s_astro_api && s_astro_api->ui_show_toast)
        s_astro_api->ui_show_toast("已清除校准数据|Calibration Cleared", S1_UI_TOAST_INFO);
    return 0;
}

static void fmt_cal_result(char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    uint32_t p = 0u;
    buf[0] = '\0';
    if (!s_fp_ok) {
        astr_cat(buf, &p, cap, "指纹不匹配|FP Mismatch");
        return;
    }
    if (s_astro_mode == ASTRO_MODE_AUTO_CAL) {
        if (s_cal_state == CAL_WAIT_SHOT1) {
            astr_cat(buf, &p, cap, "等待第1张短曝|Wait Shot 1");
            return;
        }
        if (s_cal_state == CAL_WAIT_SHOT2) {
            astr_cat(buf, &p, cap, "1/2已采(");
            astr_u32(buf, &p, cap, s_shot1_nstars);
            astr_cat(buf, &p, cap, "星) 拍第2张|1/2(");
            astr_u32(buf, &p, cap, s_shot1_nstars);
            astr_cat(buf, &p, cap, ") Shoot 2");
            return;
        }
    }
    if (!s_sol.valid) {
        astr_cat(buf, &p, cap, "未校准|Not Calibrated");
        return;
    }
    uint32_t max_s = astro_est_max_sec();
    astr_u32(buf, &p, cap, s_sol.inliers);
    astr_cat(buf, &p, cap, "星 ");
    astr_u32(buf, &p, cap, s_sol.speed_0p01um_s / 100u);
    astr_cat(buf, &p, cap, ".");
    astr_u32(buf, &p, cap, (s_sol.speed_0p01um_s / 10u) % 10u);
    astr_cat(buf, &p, cap, "um/s ~");
    astr_u32(buf, &p, cap, max_s);
    astr_cat(buf, &p, cap, "s");
}

static void fmt_track_status(char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    uint32_t p = 0u;
    buf[0] = '\0';
    uint32_t dsp_ram = astro_rd_u32(S1_VA_BIS_DSP_RAM_PTR);
    uint32_t dm = dsp_ram ? astro_rd_u32(dsp_ram + 0x30u) : 9u;
    if (s_track_cnt == 0u) {
        if (s_bis_owned && s_astro_mode == ASTRO_MODE_TRACK) {
            astr_cat(buf, &p, cap, "PRE X:");
            astr_s32(buf, &p, cap, s_cur_tx / 10);
            astr_cat(buf, &p, cap, " Y:");
            astr_s32(buf, &p, cap, s_cur_ty / 10);
            return;
        }
        astr_cat(buf, &p, cap, "T:");
        astr_u32(buf, &p, cap, s_bis_ticks % 10000u);
        astr_cat(buf, &p, cap, " M:");
        astr_u32(buf, &p, cap, dm);
        return;
    }
    astr_cat(buf, &p, cap, "#");
    astr_u32(buf, &p, cap, s_track_cnt);
    astr_cat(buf, &p, cap, " X:");
    astr_s32(buf, &p, cap, s_last_tx_um);
    astr_cat(buf, &p, cap, " Y:");
    astr_s32(buf, &p, cap, s_last_ty_um);
    if (s_hit_limit) astr_cat(buf, &p, cap, " LIM");
}

/* ========================= Menu & Quick Float Descriptors ========================= */

static const S1UiItem s_astro_menu_items[] = {
    {
        .label      = "赤道仪模式|Astro Mode",
        .type       = S1_UI_PICKER,
        .flags      = 0u,
        .persist_id = 0u,
        .u.picker   = { &s_astro_mode, k_mode_opts, ASTRO_MODE_COUNT, 0, 0, 0, on_astro_mode_chg },
    },
    {
        .label      = "安全行程半径|Max Travel",
        .type       = S1_UI_PICKER,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 1u,
        .u.picker   = { &s_travel_idx, k_travel_opts, ASTRO_TRAVEL_COUNT, 0, 0, 0, 0 },
    },
    {
        .label      = "场旋补偿 (Roll)|Roll Comp",
        .type       = S1_UI_TOGGLE,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 2u,
        .u.toggle   = { &s_roll_comp_en, 0 },
    },
    {
        .label      = "清除校准数据|Clear Cal",
        .type       = S1_UI_ACTION,
        .flags      = S1_UI_FLAG_CONFIRM,
        .persist_id = 0u,
        .u.action   = { "清除|Clear", on_clear_cal, 0 },
    },
    {
        .label      = "校准与星点结果|Cal Result",
        .type       = S1_UI_INFO,
        .flags      = 0u,
        .persist_id = 0u,
        .u.info     = { .refresh_ms = 500u, .fmt_value = fmt_cal_result },
    },
    {
        .label      = "实时追踪状态|Track Status",
        .type       = S1_UI_INFO,
        .flags      = 0u,
        .persist_id = 0u,
        .u.info     = { .refresh_ms = 500u, .fmt_value = fmt_track_status },
    },
};

static const S1UiItem s_astro_float_items[] = {
    {
        .label      = "赤道仪|Astro",
        .type       = S1_UI_PICKER,
        .flags      = 0u,
        .persist_id = 0u,
        .u.picker   = { &s_astro_mode, k_mode_opts, ASTRO_MODE_COUNT, 0, 0, 0, on_astro_mode_chg },
    },
};

static const S1UiPluginDesc s_astro_ui_desc = {
    .tab_title        = "ASTRO",
    .main_items       = s_astro_menu_items,
    .main_count       = (uint16_t)(sizeof(s_astro_menu_items) / sizeof(s_astro_menu_items[0])),
    .float_items      = s_astro_float_items,
    .float_count      = (uint16_t)(sizeof(s_astro_float_items) / sizeof(s_astro_float_items[0])),
    .default_hotkey   = S1_UI_HOTKEY_EXPOSE,
    .default_float_en = 0u,
};

/* ========================= Lifecycle ========================= */

static void astro_reset_state(void) {
    s_astro_mode        = ASTRO_MODE_OFF;
    s_prev_mode         = ASTRO_MODE_OFF;
    s_travel_idx        = ASTRO_TRAVEL_800;
    s_roll_comp_en      = 1;
    s_fp_ok             = 0u;
    s_kv_h              = S1_KV_INVALID_HANDLE;
    s_hk_bis_tick       = S1_HOOK_INVALID_ID;
    s_next_bis_tick     = 0;
    s_photo_h           = S1_PHOTO_INVALID_HANDLE;
    s_cal_ow_armed      = 0u;
    s_cal_ow_t0_ms      = 0u;
    s_bis_owned         = 0u;
    s_glide_active      = 0u;
    s_glide_release     = 0u;
    s_glide_t0_ms       = 0u;
    s_glide_x0 = 0; s_glide_y0 = 0; s_glide_r0 = 0;
    s_glide_x1 = 0; s_glide_y1 = 0; s_glide_r1 = 0;
    s_cur_tx = 0; s_cur_ty = 0; s_cur_tr = 0;
    s_exp_x0 = 0; s_exp_y0 = 0; s_exp_r0 = 0;
    s_bis_ticks         = 0u;
    s_in_exp            = 0u;
    s_tracking_this_exp = 0u;
    s_hit_limit         = 0u;
    s_saved_dsp_mode    = 3u;
    s_exp_t0_ms         = 0u;
    s_exp_seq           = 0u;
    s_last_exp_mid_ms   = 0u;
    s_last_track_ms     = 0u;
    s_last_tx_um        = 0;
    s_last_ty_um        = 0;
    s_last_tr_mdeg      = 0;
    s_track_cnt         = 0u;
    s_cal_state         = CAL_IDLE;
    s_last_cal_seq      = 0u;
    s_shot1_mid_ms      = 0u;
    s_shot1_nstars      = 0u;
    s_shot2_nstars      = 0u;
    s_sol.valid          = 0;
    s_sol.inliers        = 0u;
    s_pending_toast_reps = 0u;
    s_pending_photo_sync = 0u;
    s_pending_kv_save    = 0u;
}

static void astro_on_deinit(void *ctx, uint32_t reason) {
    (void)ctx; (void)reason;
    /* CRITICAL: Runs during power_off_dram_sleep (0x00384BC4) where the BIS DSP hardware bus
     * (0x7B00xxxx) is ALREADY clock-gated/powered down and the calling thread does NOT own VFP!
     * NEVER call 0x004C5B98 (VFP) or 0x004C5B82 (DSP MMIO) here — doing so crashes dram_sleep
     * teardown before env->loaded=0 & hook_remove_all(), causing a hard hang on next warm wake!
     * Live BIS centering/release is performed safely in hook_bis_tick() on Playback / Power-Off. */
    s_astro_mode        = ASTRO_MODE_OFF;
    s_prev_mode         = ASTRO_MODE_OFF;
    s_cal_state         = CAL_IDLE;
    s_bis_owned         = 0u;
    s_tracking_this_exp = 0u;
    s_glide_active      = 0u;
    s_glide_release     = 0u;
    s_cur_tx = 0; s_cur_ty = 0; s_cur_tr = 0;
    s_pending_toast_reps = 0u;
    s_pending_photo_sync = 0u;
    s_pending_kv_save    = 0u;
    astro_sync_photo_active();
    if (s_photo_h != S1_PHOTO_INVALID_HANDLE && s_astro_api && s_astro_api->photo_unregister) {
        (void)s_astro_api->photo_unregister(s_photo_h);
        s_photo_h = S1_PHOTO_INVALID_HANDLE;
    }
    if (s_hk_bis_tick != S1_HOOK_INVALID_ID && s_astro_api && s_astro_api->hook_remove) {
        (void)s_astro_api->hook_remove(s_hk_bis_tick);
        s_hk_bis_tick = S1_HOOK_INVALID_ID;
    }
}

__attribute__((section(".text.plugin_init"), used))
int plugin_init(const S1SdkApi *api) {
    if (!api || api->abi_major != 2u || api->struct_size < sizeof(S1SdkApi))
        return -1;
    s_astro_api = api;

    astro_reset_state();
    if (!api->ui_register_plugin || api->ui_register_plugin(&s_astro_ui_desc) < 0)
        return -2;

    if (api->deinit_register)
        (void)api->deinit_register(astro_on_deinit, 0);

    if (api->kv_open_self) {
        s_kv_h = api->kv_open_self();
        astro_kv_load_solution();
    }

    s_fp_ok = (uint8_t)astro_verify_fingerprints();
    if (s_fp_ok && api->hook_bl) {
        if (api->hook_bl(S1_SITE_BIS_TICK_BL, (void *)hook_bis_tick,
                         &s_hk_bis_tick, (void **)&s_next_bis_tick) != S1_HOOK_OK) {
            s_hk_bis_tick = S1_HOOK_INVALID_ID;
            s_fp_ok = 0u;
        }
    }

    if (s_fp_ok && api->photo_register) {
        static const S1PhotoEffectSpec spec = {
            .plugin_fourcc = 0x52545341u, /* 'ASTR' */
            .flags         = S1_PHOTO_FLAG_NO_DAG_SERIAL | S1_PHOTO_FLAG_NV12,
            .min_w         = 1440u,
            .min_h         = 960u,
            .ctx           = 0,
            .process       = astro_on_photo_pass,
        };
        s_photo_h = api->photo_register(&spec);
        astro_sync_photo_active();
    }

    if (api->log_str) api->log_str("ASTRO_PLUGIN_OK");
    return 0;
}
