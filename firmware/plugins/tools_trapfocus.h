/* Lutista+ (DC-S1 V2.40 / MC892) Trap Focus (MF Sharpness/Peak Shutter Trigger)
 * Submodule for TOOLS.S1P.
 *
 * Operation Design (User-Confirmed):
 *   - Active ONLY in Live View photo mode, effective MF (body MF lever, lens MF
 *     switch, or manual non-electronic lens), and Drive Dial positions 1..3
 *     (Single / Burst I / Burst II). Blocked during Movie/S&Q, active REC,
 *     Bulb, MF Assist magnification, Playback, or any Stock/Lutista+ menu.
 *   - Half-pressing shutter arms Trap Focus (reuses stock MF IBIS-activate state).
 *   - Full release of half-press immediately disarms & releases virtual shutter.
 *   - Manual full-press ALWAYS passes through with zero latency.
 *   - Single Drive: fires 1 shot (65ms virtual SHUTTER_FULL pulse), then latches
 *     until user releases and re-half-presses shutter.
 *   - Burst I / II Drive: holds virtual SHUTTER_FULL continuously while in-focus;
 *     releases when sharpness drops below 80% hysteresis floor, staying armed.
 *   - Two Trigger Modes:
 *       0 = Peak Threshold (absolute normalized sharpness >= sensitivity threshold)
 *       1 = Intrusion (samples background baseline during half-press settle;
 *           requires sharp jump above baseline AND sensitivity threshold)
 *   - Live View HUD Indicator: tracks stock focus region box position & size,
 *     with a vertical real-time sharpness meter attached to its right edge
 *     (auto-flips left near screen edge).
 *
 * 100% Zero-FPU, Zero-ARM-BLX, zero-libc, stack <= 256 B.
 */
#ifndef TOOLS_TRAPFOCUS_H
#define TOOLS_TRAPFOCUS_H

#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"

/* ========================= Constants & Enums ========================= */

typedef enum {
    TF_MODE_PEAK      = 0, /* Absolute sharpness threshold (focus-peaking style) */
    TF_MODE_INTRUSION = 1, /* Dynamic background baseline + jump trigger */
    TF_MODE_COUNT     = 2
} TfTrigMode;

typedef enum {
    TF_SENS_VERY_LOW  = 0,
    TF_SENS_LOW       = 1,
    TF_SENS_MED       = 2,
    TF_SENS_HIGH      = 3,
    TF_SENS_VERY_HIGH = 4,
    TF_SENS_COUNT     = 5
} TfSensitivity;

typedef enum {
    TF_DRIVE_BLOCKED = 0,
    TF_DRIVE_SINGLE  = 1,
    TF_DRIVE_BURST   = 2
} TfDriveKind;

typedef enum {
    TF_FSM_OFF           = 0,
    TF_FSM_IDLE          = 1,
    TF_FSM_SETTLE        = 2, /* Half-press IBIS settle window (~50ms) + baseline sample */
    TF_FSM_ARMED         = 3, /* Monitoring focus region @ ~60Hz */
    TF_FSM_FIRING_SINGLE = 4, /* Holding virtual SHUTTER_FULL pulse (~65ms) */
    TF_FSM_LATCHED       = 5, /* Single-shot complete; wait for half-press release */
    TF_FSM_FIRING_BURST  = 6  /* Holding virtual SHUTTER_FULL during Burst I/II */
} TfFsmState;

#define TF_SCHED_PERIOD_MS     16u  /* ~62.5 Hz uiTSK polling */
#define TF_SETTLE_MS           50u  /* IBIS activation settle before arming */
#define TF_SINGLE_PULSE_MS     65u  /* Virtual SHUTTER_FULL pulse (>= 4 HW key scans) */
#define TF_CONSEC_HIT_FRAMES   2u   /* 2 consecutive frames above threshold to fire */
#define TF_CONSEC_DROP_FRAMES  2u   /* 2 consecutive frames below hysteresis to stop burst */
#define TF_HYST_PCT            80u  /* Burst release floor = 80% of trigger threshold */
#define TF_IDLE_SAMPLE_DIV     1u   /* Sample every 16ms tick (~62.5 Hz) for instant response */
#define TF_HUD_MIN_REDRAW_MS   25u  /* Smooth ~40 Hz HUD animation */

/* 5-level normalized sharpness thresholds (0..1000 scale) */
static const uint16_t k_tf_thresh[TF_SENS_COUNT] = {
    660u, /* Very Low  */
    520u, /* Low       */
    380u, /* Medium    */
    260u, /* High      */
    160u  /* Very High */
};

/* Additional jump above background baseline required in Intrusion mode */
static const uint16_t k_tf_jump[TF_SENS_COUNT] = {
    200u, /* Very Low  */
    160u, /* Low       */
    120u, /* Medium    */
    85u,  /* High      */
    55u   /* Very High */
};

static const char *const k_tf_mode_opts[TF_MODE_COUNT] = {
    "峰值触发|Peak",
    "闯入触发|Intrusion"
};

static const char *const k_tf_sens_opts[TF_SENS_COUNT] = {
    "极低|Very Low",
    "低|Low",
    "中|Medium",
    "高|High",
    "极高|Very High"
};

/* ========================= Persistent Settings & Runtime State ========================= */

static int32_t s_tf_enabled = 0;            /* KV persist_id=2: Master switch (default OFF) */
static int32_t s_tf_mode    = TF_MODE_PEAK; /* KV persist_id=3: 0=Peak, 1=Intrusion */
static int32_t s_tf_sens    = TF_SENS_MED;  /* KV persist_id=4: 0..4 (default Medium) */
static int32_t s_tf_hud_en  = 1;            /* KV persist_id=5: Live View indicator ON */

typedef struct TfRuntime {
    uint8_t   fsm;
    uint8_t   drive_kind;
    uint8_t   virt_shutter_on;
    uint8_t   consec_hits;
    uint8_t   consec_drops;
    uint8_t   idle_div_cnt;
    uint8_t   base_valid;
    uint8_t   base_samples;
    uint32_t  base_accum;
    uint16_t  base_score;
    uint16_t  cur_score;
    uint16_t  eff_thresh;
    int16_t   box_x1;
    int16_t   box_y1;
    int16_t   box_x2;
    int16_t   box_y2;
    uint32_t  state_enter_ms;
    uint32_t  last_hud_redraw_ms;
    uint16_t  last_hud_score;
    uint8_t   last_hud_state;
    uint8_t   last_hud_vis;
    int16_t   last_hud_bx1;
    int16_t   last_hud_by1;
    int16_t   last_hud_bx2;
    int16_t   last_hud_by2;
    uint8_t   last_blk_code;   /* 0=OK, 1=OFF, 2=SCR, 3=REC, 4=VID, 5=BULB, 6=ZOOM, 7=AF, 8=DRV */
    uint8_t   lv_snap_valid;   /* 1 once we have seen at least 1 Live View tick while enabled */
    uint8_t   lv_blk_code;     /* Last gate result specifically in Live View (preserved in Menu!) */
    uint8_t   lv_fsm;
    uint16_t  lv_score;
    uint16_t  lv_thresh;
    uint8_t   last_y_ok;
    uint8_t   last_y_tag;      /* 0..3=AVIO V0/P0/V1/P1, 4=L5, 5=L4, 6=LC, 7=LB, 8=LA */
    uint16_t  last_y_w;
    uint16_t  last_y_h;
    uint16_t  last_y_stride;
    uint16_t  last_y_fmt;
    uint8_t   last_y_pxstep;   /* 1=8-bit linear/tiled/3in4, 2=16-bit/YUYV */
    uint8_t   last_y_tiled;    /* 0=linear, 2=8x8 uncompressed tiled, 3=10-bit 3px/4B (L5) */
    uint8_t   last_y_pack;     /* 0..3 auto-detected 3-in-4 bit layout for L5 */
    uint32_t  last_y_dma;
    uint32_t  last_y_sreg;
    uint32_t  shots_triggered;
    S1SchedId sched_id;
} TfRuntime;

static TfRuntime s_tf;

/* ========================= Hardware / Host-Test Abstraction ========================= */

#ifdef S1_HOST_TEST
typedef struct TfMockHw {
    uint32_t now_ms;
    uint8_t  screen_state;
    uint8_t  rec_busy;
    uint8_t  rec_mode;
    uint8_t  bulb_a;
    uint8_t  bulb_b;
    uint8_t  mf_assist_a;
    uint8_t  mf_assist_b;
    uint8_t  raw_drive;      /* 2=Single, 0=Burst1, 7=Burst2, 5/6=6K, 3=PostFocus, 4=Self, 1=Int */
    uint8_t  logical_drive;  /* 0=Single, 1=Burst1, 11=Burst2 */
    uint8_t  focus_mode;     /* 0x02906DC8+5 (0x0059B844): 3=MF, 4=AF-S, 5=AF-C, 6=AF-F */
    uint8_t  mf_offcenter;   /* 0x02904D67 (0x004B2D64): 0=centered (160,120), !=0=moved */
    uint8_t  box_sel;        /* +0xDC6: 0=1-Area/MF, 1=AF track */
    uint16_t box_mf[4];      /* +0xEEA..+0xEF0: MF box cx, cy, w, h in 320x240 */
    uint16_t box_1area[4];   /* +0xEF8..+0xEFE: AF 1-Area cx, cy, w, h in 320x240 */
    uint16_t box320[4];      /* 0x02904212: active AF/OSD box cx, cy, w, h in 320x240 */
    const uint8_t *y_buf;
    uint32_t y_stride;
    uint32_t frame_w;
    uint32_t frame_h;
    uint32_t y_tiled;        /* 0=linear 8-bit, 3=10-bit 3px/4B (L5) */
    uint8_t  phys_half;
    uint8_t  phys_full;
    uint8_t  virt_full;
    uint32_t virt_full_rises;
    uint32_t hud_invalidates;
} TfMockHw;

static TfMockHw *s_tf_mock = 0;

static inline uint32_t tf_now_ms(void) { return s_tf_mock ? s_tf_mock->now_ms : 0u; }
static inline uint8_t  tf_screen_state(void) { return s_tf_mock ? s_tf_mock->screen_state : S1_KEY_SCOPE_LIVEVIEW; }
static inline int      tf_is_rec_idle(void) { return s_tf_mock ? (s_tf_mock->rec_busy == 0u) : 1; }
static inline uint8_t  tf_rd_rec_mode(void) { return s_tf_mock ? s_tf_mock->rec_mode : 0u; }
static inline int      tf_is_bulb(void) { return s_tf_mock ? (s_tf_mock->bulb_b == 1u && s_tf_mock->bulb_a == 0u) : 0; }
static inline int      tf_is_mf_assist(void) { return s_tf_mock ? (s_tf_mock->mf_assist_a != 0u || s_tf_mock->mf_assist_b != 0u) : 0; }
static inline uint8_t  tf_rd_raw_drive(void) { return s_tf_mock ? s_tf_mock->raw_drive : 2u; }
static inline uint8_t  tf_rd_logical_drive(void) { return s_tf_mock ? s_tf_mock->logical_drive : 0u; }
static inline uint8_t  tf_rd_focus_mode(void) { return s_tf_mock ? s_tf_mock->focus_mode : 3u; }
static inline uint8_t  tf_rd_mf_offcenter(void) { return s_tf_mock ? s_tf_mock->mf_offcenter : 1u; }
static inline int      tf_is_phys_half(void) { return s_tf_mock ? (int)s_tf_mock->phys_half : 0; }
static inline int      tf_is_phys_full(void) { return s_tf_mock ? (int)s_tf_mock->phys_full : 0; }

static inline void tf_set_virt_full(int pressed) {
    uint8_t want = pressed ? 1u : 0u;
    if (want && !s_tf.virt_shutter_on && s_tf_mock) s_tf_mock->virt_full_rises++;
    s_tf.virt_shutter_on = want;
    if (s_tf_mock) s_tf_mock->virt_full = want;
    if (s_tools_api && s_tools_api->key_set_virtual)
        (void)s_tools_api->key_set_virtual(S1_KEY_ID_SHUTTER_FULL, (int)want);
}

static inline void tf_ui_invalidate(void) {
    if (s_tf_mock) s_tf_mock->hud_invalidates++;
    if (s_tools_api && s_tools_api->ui_invalidate) s_tools_api->ui_invalidate();
}

static int tf_get_lv_y_plane(const uint8_t **out_y, uint32_t *out_stride,
                             uint32_t *out_w, uint32_t *out_h,
                             uint32_t *out_pxstep, uint32_t *out_tiled) {
    if (!s_tf_mock || !s_tf_mock->y_buf || s_tf_mock->y_stride < 64u ||
        s_tf_mock->frame_w < 64u || s_tf_mock->frame_h < 48u)
        return 0;
    *out_y      = s_tf_mock->y_buf;
    *out_stride = s_tf_mock->y_stride;
    *out_w      = s_tf_mock->frame_w;
    *out_h      = s_tf_mock->frame_h;
    *out_pxstep = 1u;
    *out_tiled  = s_tf_mock->y_tiled;
    return 1;
}

static inline uint8_t tf_rd_box_sel(void) { return s_tf_mock ? s_tf_mock->box_sel : 0u; }
static void tf_rd_box_mf(uint16_t out[4]) {
    for (uint32_t i = 0u; i < 4u; ++i) out[i] = s_tf_mock ? s_tf_mock->box_mf[i] : 0u;
}
static void tf_rd_box_1area(uint16_t out[4]) {
    for (uint32_t i = 0u; i < 4u; ++i) out[i] = s_tf_mock ? s_tf_mock->box_1area[i] : 0u;
}
static void tf_rd_box320(uint16_t out[4]) {
    for (uint32_t i = 0u; i < 4u; ++i) out[i] = s_tf_mock ? s_tf_mock->box320[i] : 0u;
}
#else
static inline uint32_t tf_rd32(uint32_t va) { return *(const volatile uint32_t *)(uintptr_t)va; }
static inline uint16_t tf_rd16(uint32_t va) { return *(const volatile uint16_t *)(uintptr_t)va; }
static inline uint8_t  tf_rd8(uint32_t va)  { return *(const volatile uint8_t  *)(uintptr_t)va; }

static inline uint32_t tf_now_ms(void) { return tf_rd32(S1_VA_RTOS_TICK_MS); }

static inline uint8_t tf_screen_state(void) {
    return (s_tools_api && s_tools_api->key_get_screen_state)
           ? s_tools_api->key_get_screen_state() : S1_KEY_SCOPE_OTHER;
}

static int tf_is_rec_idle(void) {
    uint32_t a0 = tf_rd32(S1_RAM_REC_FLAG_A);
    uint32_t a1 = tf_rd32(S1_RAM_REC_FLAG_B);
    uint32_t a2 = tf_rd32(S1_RAM_REC_STATE);
    if (a0 != 0u || a1 != 0u || a2 != 0u) return 0;
    uint32_t b0 = tf_rd32(S1_RAM_REC_FLAG_A);
    uint32_t b1 = tf_rd32(S1_RAM_REC_FLAG_B);
    uint32_t b2 = tf_rd32(S1_RAM_REC_STATE);
    return (b0 == 0u && b1 == 0u && b2 == 0u) ? 1 : 0;
}

static inline uint8_t  tf_rd_rec_mode(void)      { return tf_rd8(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_REC_MODE_U8); }
static inline int      tf_is_bulb(void)          { return (tf_rd8(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_BULB_B_U8) == 1u && tf_rd8(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_BULB_A_U8) == 0u) ? 1 : 0; }
static inline int      tf_is_mf_assist(void)     { return (tf_rd8(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_MF_ASSIST_A_U8) != 0u || tf_rd8(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_MF_ASSIST_B_U8) != 0u) ? 1 : 0; }
static inline uint8_t  tf_rd_raw_drive(void)     { return (uint8_t)((tf_rd32(S1_VA_HW_PKT_MIRROR + 0x30u) >> 4) & 0x0Fu); }
static inline uint8_t  tf_rd_logical_drive(void) { return tf_rd8(S1_VA_AF_STATUS_BASE + S1_AF_OFF_LOG_DRIVE_U8); }
static inline uint8_t  tf_rd_focus_mode(void)    { return tf_rd8(S1_VA_AF_STATUS_BASE + S1_AF_OFF_FOCUS_MODE_U8); }
static inline uint8_t  tf_rd_mf_offcenter(void)  { return tf_rd8(S1_VA_MF_OFFCENTER_U8); }

static inline int tf_is_phys_half(void) {
    if (s_tools_api && s_tools_api->key_is_phys_held &&
        s_tools_api->key_is_phys_held(S1_KEY_ID_SHUTTER_HALF))
        return 1;
    if ((tf_rd32(S1_VA_LAST_HW_PKT_B0) & 0x100u) != 0u)
        return 1;
    if (!s_tf.virt_shutter_on && ((tf_rd32(S1_VA_SHUTTER_STATE_U32) & 0x100u) != 0u))
        return 1;
    return 0;
}
static inline int tf_is_phys_full(void) {
    if (s_tools_api && s_tools_api->key_is_phys_held &&
        s_tools_api->key_is_phys_held(S1_KEY_ID_SHUTTER_FULL))
        return 1;
    if ((tf_rd32(S1_VA_LAST_HW_PKT_B0) & 0x200u) != 0u)
        return 1;
    return 0;
}

static inline void tf_set_virt_full(int pressed) {
    uint8_t want = pressed ? 1u : 0u;
    if (s_tf.virt_shutter_on == want) return;
    s_tf.virt_shutter_on = want;
    if (s_tools_api && s_tools_api->key_set_virtual)
        (void)s_tools_api->key_set_virtual(S1_KEY_ID_SHUTTER_FULL, (int)want);
}

static inline void tf_ui_invalidate(void) {
    if (s_tools_api && s_tools_api->ui_invalidate) s_tools_api->ui_invalidate();
}

/* Convert AVIO DMA address to safe CPU VA (verified MMU table @ 0x00D18358) */
static uint32_t tf_dma_to_uncached_va(uint32_t dma_addr) {
    if (dma_addr >= 0x96100000u && dma_addr <= 0xEFFFFFFFu)
        return dma_addr - 0x80000000u; /* Bank 0 Uncached CPU VA: 0x16100000..0x6FFFFFFF */
    if (dma_addr >= 0x85000000u && dma_addr < 0x96100000u)
        return dma_addr - 0x80000000u; /* Bank 0 Low DRAM buffer: 0x05000000..0x160FFFFF */
    if (dma_addr >= 0x02000000u && dma_addr <= 0x7FFFFFFFu)
        return dma_addr + 0x80000000u; /* Bank 1 Uncached CPU VA: 0x82000000..0xFFFFFFFF */
    if (dma_addr >= 0xF0000000u)
        return dma_addr;               /* Bank 1 High Uncached CPU VA */
    return 0u;
}

static int tf_validate_linear_buf(uint32_t dma_addr, uint32_t stride, uint32_t w, uint32_t h,
                                  uint32_t fmt, uint8_t tag, uint32_t tiled,
                                  const uint8_t **out_y, uint32_t *out_stride,
                                  uint32_t *out_w, uint32_t *out_h,
                                  uint32_t *out_pxstep, uint32_t *out_tiled) {
    if (dma_addr == 0u || stride < 128u || stride > 16384u || h < 64u || h > 2400u)
        return 0;

    uint32_t y_va = tf_dma_to_uncached_va(dma_addr);
    if (y_va == 0u) return 0;

    uint32_t pxstep = 1u;
    uint32_t eff_w  = w;
    uint32_t span   = 0u;

    if (tiled == 2u) {
        /* 8x8 uncompressed tiled YUV (\M_YC_ NOCMP): (h/8) tile rows * stride bytes */
        if (eff_w < 128u || eff_w > 4096u || stride < (eff_w * 4u)) return 0;
        span = (h >> 3) * stride;
    } else if (tiled == 3u) {
        /* ISP L5 10-bit packed 3 pixels per 4 bytes (48 px / 64 B, 0x0056AB14):
         * eff_w is in pixels (e.g. 864), stride is in bytes (e.g. 1152 = 864 * 4 / 3). */
        if (eff_w == 0u) eff_w = (stride * 3u) / 4u;
        if (eff_w < 96u || eff_w > 4096u) return 0;
        if (((eff_w + 2u) / 3u) * 4u > stride) eff_w = (stride / 4u) * 3u;
        span = stride * h;
    } else {
        if (eff_w == 0u) {
            /* Derive active width from 3:2 aspect ratio & 1B vs 2B/px stride */
            if (stride >= (h * 5u) / 2u) {
                pxstep = 2u;
                eff_w  = h * 3u;
                if (eff_w > stride) eff_w = stride;
            } else {
                pxstep = 1u;
                eff_w  = (h * 3u) / 2u;
                if (eff_w > stride) eff_w = stride;
            }
        } else {
            if (stride >= (eff_w * 2u - 64u) && stride <= (eff_w * 2u + 128u)) {
                pxstep = 2u;
                eff_w  = eff_w * 2u;
                if (eff_w > stride) eff_w = stride;
            } else if (eff_w > stride) {
                eff_w = stride;
            }
        }
        if (eff_w < 64u) return 0;
        span = stride * h;
    }

    if (span == 0u || (y_va + span) < y_va) return 0;
    if (y_va < 0x16100000u && (y_va + span) > 0x16100000u) return 0;
    if (y_va >= 0x16100000u && y_va < 0x70000000u && (y_va + span) > 0x70000000u) return 0;

    s_tf.last_y_dma    = dma_addr;
    s_tf.last_y_sreg   = stride;
    s_tf.last_y_stride = (uint16_t)stride;
    s_tf.last_y_fmt    = (uint16_t)fmt;
    s_tf.last_y_pxstep = (uint8_t)pxstep;
    s_tf.last_y_tiled  = (uint8_t)tiled;
    s_tf.last_y_tag    = tag;
    *out_y      = (const uint8_t *)(uintptr_t)y_va;
    *out_stride = stride;
    *out_w      = eff_w;
    *out_h      = h;
    *out_pxstep = pxstep;
    *out_tiled  = tiled;
    return 1;
}

static int tf_probe_lv_desc(uint32_t base,
                            const uint8_t **out_y, uint32_t *out_stride,
                            uint32_t *out_w, uint32_t *out_h,
                            uint32_t *out_pxstep, uint32_t *out_tiled) {
    /* 1. Stream L4 (+0x188..+0x194): 200 KiB 12-frame ring, 0x0056AB3A: 64 px/64 B = pure 8-bit linear (432x288, S640)! */
    {
        uint32_t dma = tf_rd32(base + 0x188u);
        uint32_t sz  = tf_rd32(base + 0x18Cu);
        uint32_t st  = tf_rd32(base + 0x190u);
        uint32_t fmt = tf_rd8(base + 0x194u);
        if (dma != 0u && s_tf.last_y_dma == 0u) { s_tf.last_y_dma = dma; s_tf.last_y_sreg = st; }
        if (st >= 128u && st <= 8192u && sz >= st * 64u && sz <= 0x100000u) {
            uint32_t h = sz / st;
            uint32_t w = 0u;
            uint32_t cw = tf_rd16(S1_VA_ISP_L4_CFG + 4u);
            uint32_t ch = tf_rd16(S1_VA_ISP_L4_CFG + 6u);
            if (cw >= 128u && cw <= st && ch >= 64u && ch <= h) { w = cw; h = ch; }
            if (tf_validate_linear_buf(dma, st, w, h, fmt, 5u, 0u,
                                       out_y, out_stride, out_w, out_h, out_pxstep, out_tiled))
                return 1;
        }
    }
    /* 2. Stream L5 (+0x1A0..+0x1AC): 1.25 MiB 12-frame ring, 0x0056AB14: 48 px/64 B = 10-bit 3px/4B (864x576, S1152)! */
    {
        uint32_t dma = tf_rd32(base + 0x1A0u);
        uint32_t sz  = tf_rd32(base + 0x1A4u);
        uint32_t st  = tf_rd32(base + 0x1A8u);
        uint32_t fmt = tf_rd8(base + 0x1ACu);
        if (dma != 0u && s_tf.last_y_dma == 0u) { s_tf.last_y_dma = dma; s_tf.last_y_sreg = st; }
        if (st >= 128u && st <= 8192u && sz >= st * 64u && sz <= 0x200000u) {
            uint32_t h = sz / st;
            uint32_t w = 0u;
            uint32_t cw = tf_rd16(S1_VA_ISP_L5_CFG + 4u);
            uint32_t ch = tf_rd16(S1_VA_ISP_L5_CFG + 6u);
            if (cw >= 128u && cw <= (st * 3u) / 4u && ch >= 64u && ch <= h) { w = cw; h = ch; }
            if (tf_validate_linear_buf(dma, st, w, h, fmt, 4u, 3u,
                                       out_y, out_stride, out_w, out_h, out_pxstep, out_tiled))
                return 1;
        }
    }
    /* 3. Stream LC (+0x130..+0x144): Tertiary Live View YUV (64B linear stride) */
    {
        uint32_t en  = tf_rd32(base + 0x130u);
        uint32_t w   = tf_rd32(base + 0x134u);
        uint32_t h   = tf_rd32(base + 0x138u);
        uint32_t st  = tf_rd32(base + 0x13Cu);
        uint32_t dma = tf_rd32(base + 0x140u);
        if (en != 0u && dma != 0u && w >= 128u && h >= 96u && st >= w && st <= 8192u) {
            if (tf_validate_linear_buf(dma, st, w, h, 0u, 6u, 0u,
                                       out_y, out_stride, out_w, out_h, out_pxstep, out_tiled))
                return 1;
        }
    }
    /* 4. Stream LB (+0xA0..+0xB0): Secondary Live View YUV */
    {
        uint32_t w   = tf_rd32(base + 0xA0u);
        uint32_t h   = tf_rd32(base + 0xA4u);
        uint32_t st  = tf_rd32(base + 0xA8u);
        uint32_t dma = tf_rd32(base + 0xACu);
        if (dma != 0u && w >= 128u && h >= 96u && st >= w && st <= 8192u) {
            if (tf_validate_linear_buf(dma, st, w, h, 0u, 7u, 0u,
                                       out_y, out_stride, out_w, out_h, out_pxstep, out_tiled))
                return 1;
        }
    }
    /* 5. Stream LA (\M_YC_, +0x74..+0x84): ONLY if NOCMP (is_cmp == 0 && bit_size == 8) */
    {
        uint32_t bits   = tf_rd32(base + 0x30u);
        uint32_t is_cmp = tf_rd32(base + 0x34u);
        uint32_t w      = tf_rd32(base + 0x74u);
        uint32_t h      = tf_rd32(base + 0x78u);
        uint32_t st     = tf_rd32(base + 0x7Cu);
        uint32_t dma    = tf_rd32(base + 0x80u);
        if (is_cmp == 0u && bits == 8u && dma != 0u && w >= 128u && h >= 96u) {
            uint32_t t = (st >= w * 4u) ? 2u : 0u;
            if (tf_validate_linear_buf(dma, st, w, h, 0u, 8u, t,
                                       out_y, out_stride, out_w, out_h, out_pxstep, out_tiled))
                return 1;
        }
    }
    return 0;
}

static int tf_validate_avio_plane(uint32_t y_dma, uint32_t uv_dma, uint32_t s_reg,
                                  uint32_t d_reg, uint32_t fmt_reg, int is_v_plane, int require_uv,
                                  const uint8_t **out_y, uint32_t *out_stride,
                                  uint32_t *out_w, uint32_t *out_h,
                                  uint32_t *out_pxstep, uint32_t *out_tiled) {
    if (y_dma == 0u) return 0;
    if (require_uv && (uv_dma == 0u || uv_dma == y_dma)) return 0;

    /* STRICTLY reject Panasonic 32x2 hardware-compressed format (fmt == 0x2002, 0x00487148):
     * running pixel Sobel on compressed bitstream yields high-entropy false triggers! */
    uint32_t fmt16 = fmt_reg & 0xFFFFu;
    if (fmt16 == 0x2002u) return 0;

    uint32_t stride = (s_reg & 0xFFFFu) * 64u;
    if (stride < 320u || stride > 8192u) return 0;

    uint32_t w = 0u, h = 0u;
    if (is_v_plane) {
        uint32_t a = d_reg & 0x1FFFu;
        uint32_t b = (d_reg >> 16) & 0x1FFFu;
        if (a >= 320u && a <= stride && b >= 200u && b <= 3072u) { w = a; h = b; }
        else if (b >= 320u && b <= stride && a >= 200u && a <= 3072u) { w = b; h = a; }
    } else {
        uint32_t a = (d_reg >> 16) & 0x1FFFu;
        uint32_t b = d_reg & 0x0FFFu;
        if (a >= 320u && a <= stride && b >= 200u && b <= 3072u) { w = a; h = b; }
    }
    if (w < 320u || w > stride || h < 200u || h > 3072u) {
        w = (stride > 1600u) ? 1600u : stride;
        h = (w * 2u) / 3u;
        if (h < 200u) h = 200u;
        if (h > 1080u) h = 1080u;
    }
    if (stride >= (w * 3u)) return 0; /* Reject unknown packed/compressed planes */

    return tf_validate_linear_buf(y_dma, stride, w, h, fmt16, 0u, 0u,
                                  out_y, out_stride, out_w, out_h, out_pxstep, out_tiled);
}

static int tf_probe_avio_ch(uint32_t ch, int require_uv,
                            const uint8_t **out_y, uint32_t *out_stride,
                            uint32_t *out_w, uint32_t *out_h,
                            uint32_t *out_pxstep, uint32_t *out_tiled) {
    static const uint32_t k_m20[4] = {
        S1_MMIO_AVIO_CH0_M20, S1_MMIO_AVIO_CH1_M20, S1_MMIO_AVIO_CH2_M20, S1_MMIO_AVIO_CH3_M20
    };
    static const uint32_t k_m24[4] = {
        S1_MMIO_AVIO_CH0_M24, S1_MMIO_AVIO_CH1_M24, S1_MMIO_AVIO_CH2_M24, S1_MMIO_AVIO_CH3_M24
    };
    uint32_t m20 = k_m20[ch];
    uint32_t m24 = k_m24[ch];
    uint32_t ram = S1_VA_AVIO_CH0_BASE + ch * S1_VA_AVIO_CH_STRIDE;

    /* 1. Primary YUV Plane P0 (0x00487E02: m24+0x00 Y, +0x08 UV, +0x20 stride, +0x24 dim, +0x38 fmt) */
    uint32_t y_dma  = tf_rd32(m24 + 0x00u);
    uint32_t uv_dma = tf_rd32(m24 + 0x08u);
    uint32_t s_reg  = tf_rd32(m24 + 0x20u);
    uint32_t d_reg  = tf_rd32(m24 + 0x24u);
    uint32_t f_reg  = tf_rd32(m24 + 0x38u);
    if (y_dma == 0u)             y_dma  = tf_rd32(ram + 0x830u);
    if (uv_dma == 0u)            uv_dma = tf_rd32(ram + 0x838u);
    if ((s_reg & 0xFFFFu) == 0u) s_reg  = tf_rd32(ram + 0x850u);
    if (d_reg == 0u)             d_reg  = tf_rd32(ram + 0x854u);
    if (f_reg == 0u)             f_reg  = tf_rd32(ram + 0x868u);
    if (y_dma != 0u && s_tf.last_y_dma == 0u) { s_tf.last_y_dma = y_dma; s_tf.last_y_sreg = s_reg; }
    if (tf_validate_avio_plane(y_dma, uv_dma, s_reg, d_reg, f_reg, 0, require_uv,
                               out_y, out_stride, out_w, out_h, out_pxstep, out_tiled)) {
        s_tf.last_y_dma = y_dma; s_tf.last_y_sreg = s_reg; s_tf.last_y_tag = (uint8_t)((ch << 4) | 1u);
        return 1;
    }

    /* 2. Secondary YUV Plane P1 (0x00487D52: m20+0x220 Y, +0x228 UV, +0x240 stride, +0x244 dim, +0x258 fmt) */
    y_dma  = tf_rd32(m20 + 0x220u);
    uv_dma = tf_rd32(m20 + 0x228u);
    s_reg  = tf_rd32(m20 + 0x240u);
    d_reg  = tf_rd32(m20 + 0x244u);
    f_reg  = tf_rd32(m20 + 0x258u);
    if (y_dma == 0u)             y_dma  = tf_rd32(ram + 0x258u);
    if (uv_dma == 0u)            uv_dma = tf_rd32(ram + 0x260u);
    if ((s_reg & 0xFFFFu) == 0u) s_reg  = tf_rd32(ram + 0x278u);
    if (d_reg == 0u)             d_reg  = tf_rd32(ram + 0x27Cu);
    if (f_reg == 0u)             f_reg  = tf_rd32(ram + 0x290u);
    if (y_dma != 0u && s_tf.last_y_dma == 0u) { s_tf.last_y_dma = y_dma; s_tf.last_y_sreg = s_reg; }
    if (tf_validate_avio_plane(y_dma, uv_dma, s_reg, d_reg, f_reg, 0, require_uv,
                               out_y, out_stride, out_w, out_h, out_pxstep, out_tiled)) {
        s_tf.last_y_dma = y_dma; s_tf.last_y_sreg = s_reg; s_tf.last_y_tag = (uint8_t)((ch << 4) | 3u);
        return 1;
    }

    /* 3. Video Plane V0 (0x0048836E: m20+0x00 Y, +0x20 UV, +0x08 stride, +0x0C dim, +0x40 fmt) */
    y_dma  = tf_rd32(m20 + 0x00u);
    uv_dma = tf_rd32(m20 + 0x20u);
    s_reg  = tf_rd32(m20 + 0x08u);
    d_reg  = tf_rd32(m20 + 0x0Cu);
    f_reg  = tf_rd32(m20 + 0x40u);
    if (y_dma == 0u)             y_dma  = tf_rd32(ram + 0x38u);
    if (uv_dma == 0u)            uv_dma = tf_rd32(ram + 0x58u);
    if ((s_reg & 0xFFFFu) == 0u) s_reg  = tf_rd32(ram + 0x40u);
    if (d_reg == 0u)             d_reg  = tf_rd32(ram + 0x44u);
    if (f_reg == 0u)             f_reg  = tf_rd32(ram + 0x78u);
    if (y_dma != 0u && s_tf.last_y_dma == 0u) { s_tf.last_y_dma = y_dma; s_tf.last_y_sreg = s_reg; }
    if (tf_validate_avio_plane(y_dma, uv_dma, s_reg, d_reg, f_reg, 1, require_uv,
                               out_y, out_stride, out_w, out_h, out_pxstep, out_tiled)) {
        s_tf.last_y_dma = y_dma; s_tf.last_y_sreg = s_reg; s_tf.last_y_tag = (uint8_t)((ch << 4) | 0u);
        return 1;
    }

    /* 4. Video Plane V1 (0x00488402: m20+0x60 Y, +0x80 UV, +0x68 stride, +0x6C dim, +0xA0 fmt) */
    y_dma  = tf_rd32(m20 + 0x60u);
    uv_dma = tf_rd32(m20 + 0x80u);
    s_reg  = tf_rd32(m20 + 0x68u);
    d_reg  = tf_rd32(m20 + 0x6Cu);
    f_reg  = tf_rd32(m20 + 0xA0u);
    if (y_dma == 0u)             y_dma  = tf_rd32(ram + 0x98u);
    if (uv_dma == 0u)            uv_dma = tf_rd32(ram + 0xB8u);
    if ((s_reg & 0xFFFFu) == 0u) s_reg  = tf_rd32(ram + 0xA0u);
    if (d_reg == 0u)             d_reg  = tf_rd32(ram + 0xA4u);
    if (f_reg == 0u)             f_reg  = tf_rd32(ram + 0xD8u);
    if (y_dma != 0u && s_tf.last_y_dma == 0u) { s_tf.last_y_dma = y_dma; s_tf.last_y_sreg = s_reg; }
    if (tf_validate_avio_plane(y_dma, uv_dma, s_reg, d_reg, f_reg, 1, require_uv,
                               out_y, out_stride, out_w, out_h, out_pxstep, out_tiled)) {
        s_tf.last_y_dma = y_dma; s_tf.last_y_sreg = s_reg; s_tf.last_y_tag = (uint8_t)((ch << 4) | 2u);
        return 1;
    }
    return 0;
}

static int tf_get_lv_y_plane(const uint8_t **out_y, uint32_t *out_stride,
                             uint32_t *out_w, uint32_t *out_h,
                             uint32_t *out_pxstep, uint32_t *out_tiled) {
    s_tf.last_y_dma    = 0u;
    s_tf.last_y_sreg   = 0u;
    s_tf.last_y_stride = 0u;

    /* Primary: Monitor Live View Master Descriptor (0x03EB0FD0 / 0x02894B5C)
     * Provides true uncompressed linear 8-bit YUV rings (L5 1.25MiB / L4 200KiB / LC / LB / LA NOCMP) */
    if (tf_probe_lv_desc(S1_VA_LV_FRAME_DESC, out_y, out_stride, out_w, out_h, out_pxstep, out_tiled))
        return 1;
    if (tf_probe_lv_desc(S1_VA_LV_FRAME_SRC, out_y, out_stride, out_w, out_h, out_pxstep, out_tiled))
        return 1;

    /* Fallback: Non-compressed AVIO planes (strictly rejects fmt == 0x2002 compressed!) */
    uint32_t gui_mode = tf_rd32(S1_PB1_GUI_OUT_MODE_VA);
    uint32_t order[4];
    if (gui_mode == 1u || gui_mode == 12u) {
        order[0] = 1u; order[1] = 0u; order[2] = 3u; order[3] = 2u;
    } else {
        order[0] = 0u; order[1] = 1u; order[2] = 3u; order[3] = 2u;
    }
    for (uint32_t i = 0u; i < 4u; ++i) {
        if (tf_probe_avio_ch(order[i], 1, out_y, out_stride, out_w, out_h, out_pxstep, out_tiled))
            return 1;
    }
    for (uint32_t i = 0u; i < 4u; ++i) {
        if (tf_probe_avio_ch(order[i], 0, out_y, out_stride, out_w, out_h, out_pxstep, out_tiled))
            return 1;
    }
    return 0;
}

static inline uint8_t tf_rd_box_sel(void) {
    return tf_rd8(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_AF_BOX_SEL_U8);
}

static void tf_rd_box_mf(uint16_t out[4]) {
    out[0] = tf_rd16(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_MF_BOX_U16 + 0u);
    out[1] = tf_rd16(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_MF_BOX_U16 + 2u);
    out[2] = tf_rd16(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_MF_BOX_U16 + 4u);
    out[3] = tf_rd16(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_MF_BOX_U16 + 6u);
}

static void tf_rd_box_1area(uint16_t out[4]) {
    out[0] = tf_rd16(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_AF_1AREA_U16 + 0u);
    out[1] = tf_rd16(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_AF_1AREA_U16 + 2u);
    out[2] = tf_rd16(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_AF_1AREA_U16 + 4u);
    out[3] = tf_rd16(S1_VA_CAM_STATE_BASE + S1_CAM_OFF_AF_1AREA_U16 + 6u);
}

static void tf_rd_box320(uint16_t out[4]) {
    out[0] = tf_rd16(S1_VA_AF_BOX_320_U16 + 0u);
    out[1] = tf_rd16(S1_VA_AF_BOX_320_U16 + 2u);
    out[2] = tf_rd16(S1_VA_AF_BOX_320_U16 + 4u);
    out[3] = tf_rd16(S1_VA_AF_BOX_320_U16 + 6u);
}
#endif

/* ========================= Gate Checks & Focus Box Sync ========================= */

static TfDriveKind tf_classify_drive(void) {
    uint8_t raw = tf_rd_raw_drive();
    uint8_t log = tf_rd_logical_drive();
    /* Verified DC-S1 V2.40 (0x004AB5FA / 0x004AB642 / 0x004AB6CC):
     *   Drive Dial Pos 1 (Single)   : raw=2, logical=0
     *   Drive Dial Pos 2 (Burst I)  : raw=0, logical=1
     *   Drive Dial Pos 3 (Burst II) : raw=7, logical=11
     *   Other positions (1=Interval/2, 3=PostFocus/3, 4=SelfTimer/5, 5/6=6K/9,10) -> BLOCKED! */
    if (raw != 2u && raw != 0u && raw != 7u) return TF_DRIVE_BLOCKED;
    if (log == 1u || log == 11u)             return TF_DRIVE_BURST;
    if (log == 0u)                           return TF_DRIVE_SINGLE;
    return TF_DRIVE_BLOCKED;
}

static int tf_is_effective_mf(void) {
    /* Verified DC-S1 V2.40 official Effective Focus Mode byte (0x0059B844 -> 0x0059B998):
     *   *(u8*)(0x02906DC8 + 5) resolves body AF-S/AF-C/MF lever + lens AF/MF switch +
     *   non-electronic/manual lens (checked by 0x004A1E84, 0x004A264A, 0x004B2D64, 0x004A1964).
     *   3 = MF, 4 = AF-S, 5 = AF-C, 6 = AF-F. */
    return (tf_rd_focus_mode() == 3u) ? 1 : 0;
}

static int tf_is_video_mode(void) {
    uint8_t rm = tf_rd_rec_mode();
    /* Verified 0x004C028E: 39 (0x27), 52 (0x34), 73 (0x49) = Creative Video / S&Q / Movie */
    return (rm == 39u || rm == 52u || rm == 73u) ? 1 : 0;
}

static int tf_gates_ready(TfDriveKind *out_drv) {
    if (out_drv) *out_drv = TF_DRIVE_BLOCKED;
    if (!s_tf_enabled)                                   { s_tf.last_blk_code = 1u; return 0; }
    if (tf_screen_state() != S1_KEY_SCOPE_LIVEVIEW)      { s_tf.last_blk_code = 2u; return 0; }
    /* In Live View: record gate outcome into lv_blk_code so Main Menu diag shows real LV state! */
    s_tf.lv_snap_valid = 1u;
    if (!tf_is_rec_idle())                               { s_tf.last_blk_code = s_tf.lv_blk_code = 3u; return 0; }
    if (tf_is_video_mode())                              { s_tf.last_blk_code = s_tf.lv_blk_code = 4u; return 0; }
    if (tf_is_bulb())                                    { s_tf.last_blk_code = s_tf.lv_blk_code = 5u; return 0; }
    if (tf_is_mf_assist())                               { s_tf.last_blk_code = s_tf.lv_blk_code = 6u; return 0; }
    if (!tf_is_effective_mf())                           { s_tf.last_blk_code = s_tf.lv_blk_code = 7u; return 0; }

    TfDriveKind drv = tf_classify_drive();
    if (drv == TF_DRIVE_BLOCKED)                         { s_tf.last_blk_code = s_tf.lv_blk_code = 8u; return 0; }
    s_tf.last_blk_code = s_tf.lv_blk_code = 0u;
    if (out_drv) *out_drv = drv;
    return 1;
}

static int tf_cxcywh320_to_permille(const uint16_t b[4],
                                    int32_t *ox1, int32_t *oy1, int32_t *ox2, int32_t *oy2) {
    uint32_t cx = b[0], cy = b[1], bw = b[2], bh = b[3];
    if (cx > 320u || cy > 240u || bw < 4u || bh < 4u || bw > 320u || bh > 240u)
        return 0;
    int32_t lx1 = (int32_t)cx - (int32_t)(bw / 2u);
    int32_t ly1 = (int32_t)cy - (int32_t)(bh / 2u);
    int32_t lx2 = lx1 + (int32_t)bw;
    int32_t ly2 = ly1 + (int32_t)bh;
    *ox1 = (lx1 * 1000) / 320;
    *oy1 = (ly1 * 1000) / 240;
    *ox2 = (lx2 * 1000) / 320;
    *oy2 = (ly2 * 1000) / 240;
    return 1;
}

static void tf_read_focus_box_permille(int16_t *ox1, int16_t *oy1, int16_t *ox2, int16_t *oy2) {
    int32_t x1 = 440, y1 = 440, x2 = 560, y2 = 560; /* Safe center fallback */

    /* Verified DC-S1 V2.40 MF Focus Box (0x004A1B16 / 0x004B2D64 / 0x00576D46):
     *   - 0x028FF950+0xEEA..+0xEF0 stores live MF focus box (cx, cy, w, h) in 320x240,
     *     tracking touch, joystick move, joystick center-click recenter, AND dial resize!
     *   - 0x02904D67 (checked by 0x004B2D64 in MF): 0 means centered (160, 120) even before
     *     any stale coordinate cache refreshes.
     *   - Fallback to 0x02904212 (active AF/OSD box) -> +0xEF8 (AF 1-Area) if MF box is zero. */
    uint16_t b_mf[4], b_trk[4], b_1area[4];
    tf_rd_box_mf(b_mf);
    tf_rd_box320(b_trk);
    tf_rd_box_1area(b_1area);

    uint8_t offcenter = tf_rd_mf_offcenter();
    if (offcenter == 0u) {
        if (b_mf[2] >= 4u && b_mf[3] >= 4u)       { b_mf[0] = 160u;    b_mf[1] = 120u; }
        if (b_trk[2] >= 4u && b_trk[3] >= 4u)     { b_trk[0] = 160u;   b_trk[1] = 120u; }
        if (b_1area[2] >= 4u && b_1area[3] >= 4u) { b_1area[0] = 160u; b_1area[1] = 120u; }
    }

    if (!tf_cxcywh320_to_permille(b_mf, &x1, &y1, &x2, &y2)) {
        if (tf_rd_box_sel() == 1u) {
            if (!tf_cxcywh320_to_permille(b_trk, &x1, &y1, &x2, &y2))
                (void)tf_cxcywh320_to_permille(b_1area, &x1, &y1, &x2, &y2);
        } else {
            if (!tf_cxcywh320_to_permille(b_1area, &x1, &y1, &x2, &y2))
                (void)tf_cxcywh320_to_permille(b_trk, &x1, &y1, &x2, &y2);
        }
    }

    if (x1 < 20) x1 = 20;
    if (y1 < 20) y1 = 20;
    if (x2 > 980) x2 = 980;
    if (y2 > 980) y2 = 980;
    if (x2 - x1 < 36) {
        int32_t cx = (x1 + x2) / 2;
        x1 = cx - 18; x2 = cx + 18;
    }
    if (y2 - y1 < 36) {
        int32_t cy = (y1 + y2) / 2;
        y1 = cy - 18; y2 = cy + 18;
    }
    *ox1 = (int16_t)x1; *oy1 = (int16_t)y1;
    *ox2 = (int16_t)x2; *oy2 = (int16_t)y2;
}

/* ========================= Pure-Integer Anti-Noise Sharpness Engine ========================= */

static inline uint32_t tf_bswap32(uint32_t v) {
    return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
           ((v & 0x00FF0000u) >> 8)  | ((v & 0xFF000000u) >> 24);
}

/* Unpack 3 x 10-bit pixels from one 32-bit word (ISP L5 48px/64B = 3px/4B format @ 0x0056AB14).
 * Returns top 8 bits of each pixel (0..255). Symmetric Sobel is invariant to p0<->p2 order! */
static inline void tf_unpack_3in4(uint32_t w, uint32_t mode,
                                  uint32_t *p0, uint32_t *p1, uint32_t *p2) {
    if (mode >= 2u) w = tf_bswap32(w);
    if ((mode & 1u) == 0u) {
        *p0 = (w >> 2)  & 0xFFu;
        *p1 = (w >> 12) & 0xFFu;
        *p2 = (w >> 22) & 0xFFu;
    } else {
        *p0 = (w >> 4)  & 0xFFu;
        *p1 = (w >> 14) & 0xFFu;
        *p2 = (w >> 24) & 0xFFu;
    }
}

static inline uint32_t tf_rd32_unaligned(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Auto-detect the exact 3-in-4 10-bit packing alignment (LE/BE, pad-at-MSB vs pad-at-LSB)
 * by minimizing intra-word + inter-word pixel jumps + non-zero pad-bit penalty. */
static uint32_t tf_detect_3in4_mode(const uint8_t *y_buf, uint32_t stride,
                                    int32_t wi1, int32_t wi2, int32_t ry1, int32_t ry2) {
    const uint8_t *mid = y_buf + (uint32_t)((ry1 + ry2) >> 1) * stride;
    uint32_t best_m = 0u;
    uint32_t best_cost = 0xFFFFFFFFu;
    for (uint32_t m = 0u; m < 4u; ++m) {
        uint32_t cost = 0u;
        uint32_t prev_c = 0u;
        int32_t wi = wi1;
        for (int32_t k = 0; k < 16 && wi <= wi2; ++k, ++wi) {
            uint32_t w = tf_rd32_unaligned(mid + (uint32_t)wi * 4u);
            uint32_t wm = (m >= 2u) ? tf_bswap32(w) : w;
            uint32_t pad = ((m & 1u) == 0u) ? (wm >> 30) : (wm & 3u);
            if (pad != 0u) cost += 16384u;
            uint32_t a, b, c;
            tf_unpack_3in4(w, m, &a, &b, &c);
            int32_t d1 = (int32_t)b - (int32_t)a;
            int32_t d2 = (int32_t)c - (int32_t)b;
            cost += (uint32_t)(d1 < 0 ? -d1 : d1) + (uint32_t)(d2 < 0 ? -d2 : d2);
            if (k > 0) {
                int32_t d3 = (int32_t)a - (int32_t)prev_c;
                cost += (uint32_t)(d3 < 0 ? -d3 : d3);
            }
            prev_c = c;
        }
        if (cost < best_cost) {
            best_cost = cost;
            best_m = m;
        }
    }
    return best_m;
}

/* Computes normalized sharpness score (0..1000) inside focus ROI on Live View Y plane.
 * Uses 3x3 smoothed Sobel gradient + noise deadzone + local luma normalization so high-ISO
 * noise in dark scenes stays suppressed while crisp in-focus edges score cleanly across lighting.
 * Returns 1 on valid frame, 0 if frame buffer unavailable or blacked out (exposure/shutter). */
static int tf_eval_roi_sharpness(int16_t x1_pm, int16_t y1_pm, int16_t x2_pm, int16_t y2_pm,
                                 uint16_t *out_score) {
    const uint8_t *y_buf = 0;
    uint32_t stride = 0u, fw = 0u, fh = 0u, pxstep = 1u, tiled = 0u;
    if (!tf_get_lv_y_plane(&y_buf, &stride, &fw, &fh, &pxstep, &tiled)) {
        s_tf.last_y_ok = 0u;
        return 0;
    }
    s_tf.last_y_ok = 1u;
    s_tf.last_y_w  = (uint16_t)fw;
    s_tf.last_y_h  = (uint16_t)fh;

    int32_t dx = (int32_t)pxstep;
    int32_t byte_off = 0;
    int32_t rx1 = ((int32_t)x1_pm * (int32_t)fw) / 1000;
    int32_t ry1 = ((int32_t)y1_pm * (int32_t)fh) / 1000;
    int32_t rx2 = ((int32_t)x2_pm * (int32_t)fw) / 1000;
    int32_t ry2 = ((int32_t)y2_pm * (int32_t)fh) / 1000;

    if (dx > 1) { rx1 &= ~1; rx2 &= ~1; }
    if (rx1 < dx + 1) rx1 = dx + 1;
    if (ry1 < 2) ry1 = 2;
    if (rx2 > (int32_t)fw - dx - 2) rx2 = (int32_t)fw - dx - 2;
    if (ry2 > (int32_t)fh - 3) ry2 = (int32_t)fh - 3;
    if (rx2 <= rx1 + dx * 2 || ry2 <= ry1 + 4) return 0;

    /* For 2-byte/px buffers (YUYV vs 16-bit LE luma), select the smoother byte lane */
    if (dx == 2 && tiled == 0u) {
        const uint8_t *mid = y_buf + (uint32_t)((ry1 + ry2) >> 1) * stride;
        uint32_t d_even = 0u, d_odd = 0u;
        int32_t sx = rx1;
        for (int32_t k = 0; k < 16 && (sx + 3) < rx2; ++k, sx += 2) {
            int32_t de = (int32_t)mid[sx + 2] - (int32_t)mid[sx];
            int32_t d_o = (int32_t)mid[sx + 3] - (int32_t)mid[sx + 1];
            d_even += (uint32_t)(de < 0 ? -de : de);
            d_odd  += (uint32_t)(d_o < 0 ? -d_o : d_o);
        }
        if (d_odd * 2u < d_even) byte_off = 1;
    }

    uint32_t pack_mode = 0u;
    int32_t wi1 = 0, wi2 = 0, step_wi = 1;
    if (tiled == 3u) {
        wi1 = rx1 / 3;
        wi2 = rx2 / 3;
        int32_t max_wi = (int32_t)(stride / 4u) - 1;
        if (wi1 < 0) wi1 = 0;
        if (wi2 > max_wi) wi2 = max_wi;
        if (wi2 < wi1) return 0;
        pack_mode = tf_detect_3in4_mode(y_buf, stride, wi1, wi2, ry1, ry2);
        s_tf.last_y_pack = (uint8_t)pack_mode;
        step_wi = (wi2 - wi1) / 28;
        if (step_wi < 1) step_wi = 1;
    }

    /* Adaptive stride so total evaluated pixels stay <= ~900 (< 0.15ms on Cortex-A9!) */
    int32_t rw = rx2 - rx1;
    int32_t rh = ry2 - ry1;
    int32_t step_x = rw / 28;
    int32_t step_y = rh / 28;
    if (step_x < dx) step_x = dx;
    if (dx > 1) step_x = (step_x + 1) & ~1;
    if (step_y < 1) step_y = 1;

    uint32_t total_pts  = 0u;
    uint32_t weak_pts   = 0u;
    uint32_t strong_pts = 0u;
    uint32_t edge_sum   = 0u;
    uint32_t strong_sum = 0u;
    uint32_t luma_sum   = 0u;
    uint32_t max_luma   = 0u;

    for (int32_t y = ry1; y <= ry2; y += step_y) {
        const uint8_t *r0 = 0, *r1 = 0, *r2 = 0;
        if (tiled != 2u) {
            r0 = y_buf + (uint32_t)(y - 1) * stride + byte_off;
            r1 = y_buf + (uint32_t)y * stride + byte_off;
            r2 = y_buf + (uint32_t)(y + 1) * stride + byte_off;
        }

        int32_t x_start = (tiled == 3u) ? wi1 : rx1;
        int32_t x_end   = (tiled == 3u) ? wi2 : rx2;
        int32_t x_step  = (tiled == 3u) ? step_wi : step_x;

        for (int32_t x = x_start; x <= x_end; x += x_step) {
            uint32_t p00, p01, p02, p10, p11, p12, p20, p21, p22;
            if (tiled == 3u) {
                /* 10-bit 3 pixels in 4 bytes: one word per row gives all 9 Sobel neighbors! */
                uint32_t off = (uint32_t)x * 4u;
                tf_unpack_3in4(tf_rd32_unaligned(r0 + off), pack_mode, &p00, &p01, &p02);
                tf_unpack_3in4(tf_rd32_unaligned(r1 + off), pack_mode, &p10, &p11, &p12);
                tf_unpack_3in4(tf_rd32_unaligned(r2 + off), pack_mode, &p20, &p21, &p22);
            } else if (tiled == 2u) {
                /* 8x8 uncompressed tiled Y: stay strictly inside each 8x8 tile (1..6) */
                uint32_t lx = (uint32_t)x & 7u;
                uint32_t ly = (uint32_t)y & 7u;
                if (lx == 0u || lx == 7u || ly == 0u || ly == 7u) continue;
                const uint8_t *tb = y_buf + ((uint32_t)y >> 3) * stride + ((uint32_t)x >> 3) * 64u;
                const uint8_t *t0 = tb + (ly - 1u) * 8u;
                const uint8_t *t1 = tb + ly * 8u;
                const uint8_t *t2 = tb + (ly + 1u) * 8u;
                p00 = t0[lx - 1u]; p01 = t0[lx]; p02 = t0[lx + 1u];
                p10 = t1[lx - 1u]; p11 = t1[lx]; p12 = t1[lx + 1u];
                p20 = t2[lx - 1u]; p21 = t2[lx]; p22 = t2[lx + 1u];
            } else {
                p00 = r0[x - dx]; p01 = r0[x]; p02 = r0[x + dx];
                p10 = r1[x - dx]; p11 = r1[x]; p12 = r1[x + dx];
                p20 = r2[x - dx]; p21 = r2[x]; p22 = r2[x + dx];
            }

            luma_sum += p11;
            if (p11 > max_luma) max_luma = p11;
            total_pts++;

            /* 3x3 smoothed Sobel H & V gradients (naturally attenuates single-pixel ISO speckle) */
            int32_t gx = (int32_t)(p02 + 2u * p12 + p22) - (int32_t)(p00 + 2u * p10 + p20);
            int32_t gy = (int32_t)(p20 + 2u * p21 + p22) - (int32_t)(p00 + 2u * p01 + p02);
            if (gx < 0) gx = -gx;
            if (gy < 0) gy = -gy;

            /* Scaled raw gradient (0..~510); balanced deadzone (8) + dark-floor (+64)
             * suppresses dark high-ISO grain while keeping real soft/moderate edges responsive */
            uint32_t raw_g = (uint32_t)(gx + gy) >> 2;
            if (raw_g <= 8u) continue;
            uint32_t adj_g = raw_g - 8u;

            /* Local brightness normalization with dark-floor protection (+64) */
            uint32_t loc_y = (p11 + p10 + p12 + p01 + p21) / 5u;
            uint32_t norm_g = (adj_g * 256u) / (loc_y + 64u);
            if (norm_g > 600u) norm_g = 600u;

            if (norm_g >= 12u) {
                weak_pts++;
                edge_sum += norm_g;
                if (norm_g >= 28u) {
                    strong_pts++;
                    strong_sum += norm_g;
                }
            }
        }
    }

    if (total_pts == 0u) return 0;
    /* Reject blacked-out frames (during mechanical shutter / exposure blackout) */
    if (max_luma < 8u && (luma_sum / total_pts) < 4u) return 0;

    /* Two-tier sharpness score (0..1000):
     *   - Strong edges (norm_g >= 28): full strength (0..700) + coverage (0..300)
     *   - Weak/soft edges only (12..27): gentle low-range meter response (0..120) so the bar
     *     never looks dead/empty on soft focus while high-ISO dark grain stays safely < 120. */
    uint32_t score = 0u;
    if (strong_pts > 0u) {
        uint32_t avg_strong = strong_sum / strong_pts; /* 28..600 */
        uint32_t strength_part = (avg_strong * 700u) / 220u;
        if (strength_part > 700u) strength_part = 700u;

        uint32_t cov_permille = (strong_pts * 1000u) / total_pts;
        uint32_t cov_part = (cov_permille * 300u) / 250u;
        if (cov_part > 300u) cov_part = 300u;

        score = strength_part + cov_part;
        if (cov_permille < 20u)
            score = (score * (cov_permille + 4u)) / 24u;
    } else if (weak_pts > 0u) {
        uint32_t avg_weak = edge_sum / weak_pts; /* 12..27 */
        uint32_t cov_w = (weak_pts * 100u) / total_pts;
        if (cov_w > 40u) cov_w = 40u;
        score = (avg_weak * cov_w) / 10u; /* max ~108 */
        if (score > 110u) score = 110u;
    }
    if (score > 1000u) score = 1000u;

    *out_score = (uint16_t)score;
    return 1;
}

/* ========================= Effective Threshold & HUD Provider ========================= */

static uint16_t tf_compute_eff_thresh(void) {
    int32_t sens = s_tf_sens;
    if (sens < 0) sens = 0;
    if (sens >= TF_SENS_COUNT) sens = TF_SENS_COUNT - 1;

    uint16_t base_th = k_tf_thresh[sens];
    if (s_tf_mode == TF_MODE_INTRUSION && s_tf.base_valid) {
        uint32_t dyn = (uint32_t)s_tf.base_score + (uint32_t)k_tf_jump[sens];
        if (dyn > 950u) dyn = 950u;
        if (dyn > base_th) return (uint16_t)dyn;
    }
    return base_th;
}

static void tf_provide_lv_hud(S1UiLvHudBox *out, void *ctx) {
    (void)ctx;
    if (!out) return;
    if (!s_tf_hud_en || s_tf.fsm == TF_FSM_OFF) {
        out->visible = 0u;
        return;
    }

    out->visible         = 1u;
    out->show_meter      = 1u;
    out->has_baseline    = (s_tf_mode == TF_MODE_INTRUSION && s_tf.base_valid) ? 1u : 0u;
    out->x1_permille     = s_tf.box_x1;
    out->y1_permille     = s_tf.box_y1;
    out->x2_permille     = s_tf.box_x2;
    out->y2_permille     = s_tf.box_y2;
    out->score_permille  = s_tf.cur_score;
    out->thresh_permille = s_tf.eff_thresh;
    out->base_permille   = s_tf.base_score;

    if (s_tf.fsm == TF_FSM_FIRING_SINGLE || s_tf.fsm == TF_FSM_FIRING_BURST)
        out->state = S1_LV_HUD_ST_TRIGGERED;
    else if (s_tf.fsm == TF_FSM_ARMED || s_tf.fsm == TF_FSM_SETTLE)
        out->state = S1_LV_HUD_ST_ARMED;
    else if (s_tf.fsm == TF_FSM_LATCHED)
        out->state = S1_LV_HUD_ST_LOCKED;
    else
        out->state = S1_LV_HUD_ST_IDLE;
}

static void tf_maybe_redraw_hud(uint32_t now_ms) {
    uint8_t cur_vis = (s_tf_hud_en && s_tf.fsm != TF_FSM_OFF) ? 1u : 0u;
    if (!cur_vis && !s_tf.last_hud_vis) return;

    int changed = (cur_vis != s_tf.last_hud_vis) ||
                  (s_tf.fsm != s_tf.last_hud_state) ||
                  (s_tf.box_x1 != s_tf.last_hud_bx1) ||
                  (s_tf.box_y1 != s_tf.last_hud_by1) ||
                  (s_tf.box_x2 != s_tf.last_hud_bx2) ||
                  (s_tf.box_y2 != s_tf.last_hud_by2);
    int32_t diff = (int32_t)s_tf.cur_score - (int32_t)s_tf.last_hud_score;
    if (diff < 0) diff = -diff;

    if (changed || (diff >= 3 && (now_ms - s_tf.last_hud_redraw_ms) >= TF_HUD_MIN_REDRAW_MS)) {
        s_tf.last_hud_vis       = cur_vis;
        s_tf.last_hud_state     = s_tf.fsm;
        s_tf.last_hud_score     = s_tf.cur_score;
        s_tf.last_hud_bx1       = s_tf.box_x1;
        s_tf.last_hud_by1       = s_tf.box_y1;
        s_tf.last_hud_bx2       = s_tf.box_x2;
        s_tf.last_hud_by2       = s_tf.box_y2;
        s_tf.last_hud_redraw_ms = now_ms;
        tf_ui_invalidate();
    }
}

/* ========================= Core 16ms State Machine ========================= */

static void tf_disarm_to_off(uint32_t now_ms) {
    tf_set_virt_full(0);
    s_tf.fsm          = TF_FSM_OFF;
    s_tf.drive_kind   = TF_DRIVE_BLOCKED;
    s_tf.consec_hits  = 0u;
    s_tf.consec_drops = 0u;
    s_tf.base_valid   = 0u;
    s_tf.base_samples = 0u;
    s_tf.base_accum   = 0u;
    tf_maybe_redraw_hud(now_ms);
}

static void tf_disarm_to_idle(uint32_t now_ms) {
    tf_set_virt_full(0);
    s_tf.fsm          = TF_FSM_IDLE;
    s_tf.consec_hits  = 0u;
    s_tf.consec_drops = 0u;
    s_tf.base_valid   = 0u;
    s_tf.base_samples = 0u;
    s_tf.base_accum   = 0u;
    s_tf.eff_thresh   = tf_compute_eff_thresh();
    tf_maybe_redraw_hud(now_ms);
}

static void tf_tick(void *ctx) {
    (void)ctx;
    uint32_t now = tf_now_ms();

    /* 1. Safety gates */
    TfDriveKind drv = TF_DRIVE_BLOCKED;
    if (!tf_gates_ready(&drv)) {
        if (s_tf.fsm != TF_FSM_OFF || s_tf.virt_shutter_on)
            tf_disarm_to_off(now);
        return;
    }
    s_tf.drive_kind = (uint8_t)drv;

    /* 2. Sync stock focus region box */
    tf_read_focus_box_permille(&s_tf.box_x1, &s_tf.box_y1, &s_tf.box_x2, &s_tf.box_y2);

    /* 3. Read raw physical shutter state (unaffected by virtual injection) */
    int phys_half = tf_is_phys_half();
    int phys_full = tf_is_phys_full();

    /* Manual full-press always wins with zero interference */
    if (phys_full) {
        tf_set_virt_full(0);
        if (s_tf.fsm == TF_FSM_SETTLE || s_tf.fsm == TF_FSM_ARMED ||
            s_tf.fsm == TF_FSM_FIRING_SINGLE || s_tf.fsm == TF_FSM_FIRING_BURST) {
            s_tf.fsm = (drv == TF_DRIVE_SINGLE) ? TF_FSM_LATCHED : TF_FSM_ARMED;
            s_tf.consec_hits  = 0u;
            s_tf.consec_drops = 0u;
        }
        tf_maybe_redraw_hud(now);
        return;
    }

    /* Completely releasing shutter immediately disarms */
    if (!phys_half) {
        if (s_tf.fsm != TF_FSM_IDLE)
            tf_disarm_to_idle(now);

        /* In IDLE, sample at ~20Hz only when HUD indicator is enabled */
        if (s_tf_hud_en) {
            s_tf.idle_div_cnt++;
            if (s_tf.idle_div_cnt >= TF_IDLE_SAMPLE_DIV) {
                s_tf.idle_div_cnt = 0u;
                uint16_t raw_sc = 0u;
                if (tf_eval_roi_sharpness(s_tf.box_x1, s_tf.box_y1, s_tf.box_x2, s_tf.box_y2, &raw_sc)) {
                    s_tf.cur_score = (uint16_t)(((uint32_t)raw_sc * 2u + (uint32_t)s_tf.cur_score) / 3u);
                }
            }
            s_tf.eff_thresh = tf_compute_eff_thresh();
            s_tf.lv_score   = s_tf.cur_score;
            s_tf.lv_thresh  = s_tf.eff_thresh;
            s_tf.lv_fsm     = s_tf.fsm;
            tf_maybe_redraw_hud(now);
        }
        return;
    }

    /* 4. Half-press is held -> manage settle / armed / firing / latched transitions */
    if (s_tf.fsm == TF_FSM_OFF || s_tf.fsm == TF_FSM_IDLE) {
        s_tf.fsm            = TF_FSM_SETTLE;
        s_tf.state_enter_ms = now;
        s_tf.consec_hits    = 0u;
        s_tf.consec_drops   = 0u;
        s_tf.base_valid     = 0u;
        s_tf.base_samples   = 0u;
        s_tf.base_accum     = 0u;
        s_tf.eff_thresh     = tf_compute_eff_thresh();
    }

    /* Finish single-shot virtual shutter pulse cleanly */
    if (s_tf.fsm == TF_FSM_FIRING_SINGLE) {
        if ((now - s_tf.state_enter_ms) >= TF_SINGLE_PULSE_MS) {
            tf_set_virt_full(0);
            s_tf.fsm = TF_FSM_LATCHED;
        }
        tf_maybe_redraw_hud(now);
        return;
    }

    /* Evaluate live sharpness inside stock focus box */
    uint16_t raw_sc = 0u;
    int valid = tf_eval_roi_sharpness(s_tf.box_x1, s_tf.box_y1, s_tf.box_x2, s_tf.box_y2, &raw_sc);
    if (valid) {
        /* Fast-response 3:1 blend during active tracking */
        s_tf.cur_score = (uint16_t)(((uint32_t)raw_sc * 3u + (uint32_t)s_tf.cur_score) >> 2);
    }

    if (s_tf.fsm == TF_FSM_LATCHED) {
        s_tf.eff_thresh = tf_compute_eff_thresh();
        tf_maybe_redraw_hud(now);
        return;
    }

    if (s_tf.fsm == TF_FSM_SETTLE) {
        if (valid && s_tf.base_samples < 4u) {
            s_tf.base_accum += raw_sc;
            s_tf.base_samples++;
        }
        if ((now - s_tf.state_enter_ms) >= TF_SETTLE_MS) {
            if (s_tf.base_samples > 0u) {
                s_tf.base_score = (uint16_t)(s_tf.base_accum / (uint32_t)s_tf.base_samples);
                s_tf.base_valid = 1u;
            }
            s_tf.eff_thresh = tf_compute_eff_thresh();
            s_tf.fsm        = TF_FSM_ARMED;
            s_tf.consec_hits  = 0u;
            s_tf.consec_drops = 0u;
        }
        tf_maybe_redraw_hud(now);
        return;
    }

    s_tf.eff_thresh = tf_compute_eff_thresh();

    if (s_tf.fsm == TF_FSM_ARMED) {
        if (valid && s_tf.cur_score >= s_tf.eff_thresh) {
            if (s_tf.consec_hits < 255u) s_tf.consec_hits++;
        } else {
            s_tf.consec_hits = 0u;
        }

        if (s_tf.consec_hits >= TF_CONSEC_HIT_FRAMES) {
            s_tf.consec_hits    = 0u;
            s_tf.consec_drops   = 0u;
            s_tf.state_enter_ms = now;
            s_tf.shots_triggered++;
            tf_set_virt_full(1);
            s_tf.fsm = (drv == TF_DRIVE_BURST) ? TF_FSM_FIRING_BURST : TF_FSM_FIRING_SINGLE;
        }
    } else if (s_tf.fsm == TF_FSM_FIRING_BURST) {
        /* Switch drive dial mid-burst to Single -> stop burst & latch cleanly */
        if (drv != TF_DRIVE_BURST) {
            tf_set_virt_full(0);
            s_tf.fsm = TF_FSM_LATCHED;
        } else {
            uint16_t hyst_low = (uint16_t)(((uint32_t)s_tf.eff_thresh * TF_HYST_PCT) / 100u);
            if (valid && s_tf.cur_score < hyst_low) {
                if (s_tf.consec_drops < 255u) s_tf.consec_drops++;
            } else if (valid) {
                s_tf.consec_drops = 0u;
            }
            if (s_tf.consec_drops >= TF_CONSEC_DROP_FRAMES) {
                tf_set_virt_full(0);
                s_tf.consec_drops = 0u;
                s_tf.consec_hits  = 0u;
                s_tf.fsm          = TF_FSM_ARMED;
            }
        }
    }

    s_tf.lv_score  = s_tf.cur_score;
    s_tf.lv_thresh = s_tf.eff_thresh;
    s_tf.lv_fsm    = s_tf.fsm;
    tf_maybe_redraw_hud(now);
}

/* ========================= UI Callbacks & Lifecycle ========================= */

static void on_tf_enabled_chg(int32_t new_val) {
    s_tf_enabled = new_val ? 1 : 0;
    if (!s_tf_enabled) {
        tf_disarm_to_off(tf_now_ms());
    }
    if (s_tools_api && s_tools_api->ui_show_toast) {
        s_tools_api->ui_show_toast(
            s_tf_enabled ? "陷阱对焦 已开启 (MF半按激活)|Trap Focus ON (Half-Press in MF)"
                         : "陷阱对焦 已关闭|Trap Focus OFF",
            s_tf_enabled ? S1_UI_TOAST_OK : S1_UI_TOAST_INFO);
    }
}

static void on_tf_mode_chg(int32_t new_val) {
    if (new_val < 0 || new_val >= TF_MODE_COUNT) new_val = TF_MODE_PEAK;
    s_tf_mode = new_val;
    s_tf.eff_thresh = tf_compute_eff_thresh();
}

static void on_tf_sens_chg(int32_t new_val) {
    if (new_val < 0 || new_val >= TF_SENS_COUNT) new_val = TF_SENS_MED;
    s_tf_sens = new_val;
    s_tf.eff_thresh = tf_compute_eff_thresh();
}

static void on_tf_hud_chg(int32_t new_val) {
    s_tf_hud_en = new_val ? 1 : 0;
    tf_maybe_redraw_hud(tf_now_ms());
}

static uint32_t tf_str_app(char *dst, uint32_t pos, uint32_t cap, const char *s) {
    while (s && *s && pos + 1u < cap) dst[pos++] = *s++;
    if (cap > 0u) dst[pos] = '\0';
    return pos;
}

static uint32_t tf_u32_app(char *dst, uint32_t pos, uint32_t cap, uint32_t v) {
    char tmp[12];
    uint32_t n = 0u;
    if (v == 0u) tmp[n++] = '0';
    else { while (v > 0u && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; } }
    while (n > 0u && pos + 1u < cap) dst[pos++] = tmp[--n];
    if (cap > 0u) dst[pos] = '\0';
    return pos;
}

static uint32_t tf_hex8_app(char *dst, uint32_t pos, uint32_t cap, uint32_t v) {
    static const char k_hex[16] = "0123456789ABCDEF";
    for (int sh = 28; sh >= 0 && pos + 1u < cap; sh -= 4)
        dst[pos++] = k_hex[(v >> sh) & 0xFu];
    if (cap > 0u) dst[pos] = '\0';
    return pos;
}

static void tf_fmt_live_diag(char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    uint32_t p = 0u;
    if (!s_tf_enabled) {
        (void)tf_str_app(buf, p, cap, "已关闭|OFF");
        return;
    }
    /* Inside Main Menu, screen_state is Stock Menu -> evaluate live hardware state + last LV snapshot! */
    uint8_t blk = s_tf.lv_snap_valid ? s_tf.lv_blk_code : 0u;
    if (!s_tf.lv_snap_valid) {
        if (tf_is_video_mode()) blk = 4u;
        else if (tf_is_bulb())  blk = 5u;
        else if (!tf_is_effective_mf()) blk = 7u;
        else if (tf_classify_drive() == TF_DRIVE_BLOCKED) blk = 8u;
    }
    if (blk == 0u) {
        if (s_tf.lv_snap_valid && !s_tf.last_y_ok) {
            p = tf_str_app(buf, p, cap, "NO Y ");
            p = tf_hex8_app(buf, p, cap, s_tf.last_y_dma);
            p = tf_str_app(buf, p, cap, "/");
            (void)tf_u32_app(buf, p, cap, s_tf.last_y_sreg & 0xFFFFu);
            return;
        }
        p = tf_str_app(buf, p, cap, "就绪 ");
        p = tf_u32_app(buf, p, cap, s_tf.lv_score);
        p = tf_str_app(buf, p, cap, "/");
        p = tf_u32_app(buf, p, cap, s_tf.lv_thresh ? s_tf.lv_thresh : tf_compute_eff_thresh());
        p = tf_str_app(buf, p, cap, " T");
        p = tf_u32_app(buf, p, cap, s_tf.shots_triggered);
        if (s_tf.last_y_ok) {
            static const char *const k_ptag[9] = { "V0", "P0", "V1", "P1", "L5", "L4", "LC", "LB", "LA" };
            uint32_t ti = s_tf.last_y_tag & 0x0Fu;
            if (ti > 8u) ti = 0u;
            p = tf_str_app(buf, p, cap, " ");
            p = tf_str_app(buf, p, cap, k_ptag[ti]);
            if (s_tf.last_y_tiled == 3u) {
                p = tf_str_app(buf, p, cap, "M");
                p = tf_u32_app(buf, p, cap, s_tf.last_y_pack);
            }
            p = tf_str_app(buf, p, cap, " ");
            p = tf_u32_app(buf, p, cap, s_tf.last_y_w);
            p = tf_str_app(buf, p, cap, "x");
            p = tf_u32_app(buf, p, cap, s_tf.last_y_h);
            p = tf_str_app(buf, p, cap, " S");
            p = tf_u32_app(buf, p, cap, s_tf.last_y_stride);
        }
        return;
    }
    switch (blk) {
        case 3u: (void)tf_str_app(buf, p, cap, "录像中暂停|REC"); break;
        case 4u: (void)tf_str_app(buf, p, cap, "视频模式暂停|VIDEO"); break;
        case 5u: (void)tf_str_app(buf, p, cap, "Bulb暂停|BULB"); break;
        case 6u: (void)tf_str_app(buf, p, cap, "MF放大暂停|ZOOM"); break;
        case 7u:
            p = tf_str_app(buf, p, cap, "需切MF(FM=");
            p = tf_u32_app(buf, p, cap, tf_rd_focus_mode());
            (void)tf_str_app(buf, p, cap, ")");
            break;
        case 8u:
            p = tf_str_app(buf, p, cap, "非单/连拍(");
            p = tf_u32_app(buf, p, cap, tf_rd_raw_drive());
            p = tf_str_app(buf, p, cap, "/");
            p = tf_u32_app(buf, p, cap, tf_rd_logical_drive());
            (void)tf_str_app(buf, p, cap, ")");
            break;
        default:
            (void)tf_str_app(buf, p, cap, "待机|IDLE");
            break;
    }
}

static void tf_fmt_settings_summary(char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    int32_t m = (s_tf_mode >= 0 && s_tf_mode < TF_MODE_COUNT) ? s_tf_mode : 0;
    int32_t s = (s_tf_sens >= 0 && s_tf_sens < TF_SENS_COUNT) ? s_tf_sens : TF_SENS_MED;
    static const char *const k_sum[TF_MODE_COUNT][TF_SENS_COUNT] = {
        { "峰值·极低|Peak·VLow", "峰值·低|Peak·Low", "峰值·中|Peak·Med", "峰值·高|Peak·High", "峰值·极高|Peak·VHigh" },
        { "闯入·极低|Intr·VLow", "闯入·低|Intr·Low", "闯入·中|Intr·Med", "闯入·高|Intr·High", "闯入·极高|Intr·VHigh" }
    };
    const char *src = k_sum[m][s];
    uint32_t i = 0u;
    while (src[i] && i + 1u < cap) { buf[i] = src[i]; i++; }
    buf[i] = '\0';
}

static void tf_reset_defaults(void) {
    uint8_t *p = (uint8_t *)&s_tf;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(s_tf); ++i) p[i] = 0u;
    s_tf.sched_id   = S1_SCHED_INVALID_ID;
    s_tf.box_x1     = 440; s_tf.box_y1 = 440;
    s_tf.box_x2     = 560; s_tf.box_y2 = 560;
    s_tf_enabled    = 0;
    s_tf_mode       = TF_MODE_PEAK;
    s_tf_sens       = TF_SENS_MED;
    s_tf_hud_en     = 1;
    s_tf.eff_thresh = tf_compute_eff_thresh();
}

static void tf_init(void) {
    s_tf.eff_thresh = tf_compute_eff_thresh();
    if (s_tools_api && s_tools_api->ui_register_lv_hud)
        (void)s_tools_api->ui_register_lv_hud(tf_provide_lv_hud, 0);
    if (s_tools_api && s_tools_api->sched_add_timer)
        s_tf.sched_id = s_tools_api->sched_add_timer(TF_SCHED_PERIOD_MS, tf_tick, 0);
}

static void tf_on_deinit(uint32_t reason) {
    (void)reason;
    tf_set_virt_full(0);
    if (s_tools_api && s_tools_api->sched_del_timer && s_tf.sched_id != S1_SCHED_INVALID_ID) {
        (void)s_tools_api->sched_del_timer(s_tf.sched_id);
        s_tf.sched_id = S1_SCHED_INVALID_ID;
    }
    if (s_tools_api && s_tools_api->ui_register_lv_hud)
        (void)s_tools_api->ui_register_lv_hud(0, 0);
    s_tf.fsm = TF_FSM_OFF;
}

#endif /* TOOLS_TRAPFOCUS_H */
