/* TOOLS.S1P Submodule 4: Live View Exposure Monitor (Exact 1-EV Cine EI + False Color + Native ISO Lock).
 *
 * Pure integer Zero-FPU, zero-libc, stack <= 256 B.
 * Registers a S1_AVIO_PRI_MONITOR (100) layer on Core Unified AVIO 9^3 (0xBEEF) arbiter:
 *   - Higher priority than LUT.S1P (S1_AVIO_PRI_LUT = 50); composes TRUE input-space Cine EI
 *     over any active lower-priority LUT via pure-integer trilinear sampling, and auto-recomposes
 *     via on_lower_change when LUTs switch.
 *   - Exact 1.00 EV stops (-2, -1, 0, +1, +2 EV) using precomputed IEEE-754 Q8 OETF/EOTF tables
 *     automatically selected by the camera's active Photo Style:
 *       * V-Log (0x0A / 0x24)          -> Panasonic V-Log OETF/EOTF (Low 640 / High 4000)
 *       * Like2100 HLG (0x0B)          -> ITU-R BT.2100 HLG OETF/EOTF (Low 400 / High 3200)
 *       * Cinelike D / V (0x07 / 0x08) -> Gamma 2.2 + soft shoulder (Low 200 / High 1600)
 *       * Standard & others            -> Gamma 2.2 + soft shoulder (Low 100 / High 800)
 *   - Optional Auto-Lock Native ISO (default ON): saves pre-EI camera ISO (including AUTO=0),
 *     locks camera ISO via verified DC-S1 V2.40 setter 0x004F5588 to the active style's Low/High
 *     native ISO, tracks live Photo Style switches via s1_sched, and restores original ISO on
 *     disable or power-off deinit. Safety-gated against Playback, Video REC, and dB Gain mode.
 *   - Simultaneous 6-band Rec.709 False Color (Video 16-235 / Full 0-255) in one 729-node pass.
 *   - Drives Core's Live View bottom status/legend bar (default ON, toggleable, hidden in Menu/Float).
 *   - Strictly decoupled from LUT.S1P: works identically even if LUT.S1P is disabled.
 */
#ifndef TOOLS_MONITOR_H
#define TOOLS_MONITOR_H

#include <stdint.h>
#include "s1_ui_skin_abi.h"
#include "s1_fw_syms.h"

#define MON_EI_BASE_COUNT  2u /* 0=Low Native, 1=High Native */
#define MON_FLT_MODE_COUNT 3u /* Quick Float: 0=OFF, 1=Low Native, 2=High Native */
#define MON_FC_MODE_COUNT  3u
#define MON_EI_MIN         (-2)
#define MON_EI_MAX         (2)

enum {
    MON_CURVE_G22  = 0u,
    MON_CURVE_VLOG = 1u,
    MON_CURVE_HLG  = 2u,
};

/* Verified DC-S1 V2.40 ISO codes (0x00308828 TBB & 0x004F5588) */
#define MON_ISO_CODE_AUTO  0u
#define MON_ISO_CODE_100   5u
#define MON_ISO_CODE_200   8u
#define MON_ISO_CODE_400   11u
#define MON_ISO_CODE_640   13u
#define MON_ISO_CODE_800   14u
#define MON_ISO_CODE_1600  17u
#define MON_ISO_CODE_3200  20u
#define MON_ISO_CODE_4000  21u

static const char *const k_mon_ei_base_opts[MON_EI_BASE_COUNT] = {
    "低原生 (自动匹配)|Low Native (Auto)",
    "高原生 (自动匹配)|High Native (Auto)",
};

static const char *const k_mon_flt_mode_opts[MON_FLT_MODE_COUNT] = {
    "关闭|OFF",
    "低原生|Low",
    "高原生|High",
};

static const char *const k_mon_fc_opts[MON_FC_MODE_COUNT] = {
    "关闭|OFF",
    "视频范围 (16-235)|Video (16-235)",
    "完整范围 (0-255)|Full (0-255)",
};

static const char *const k_mon_fc_short_opts[MON_FC_MODE_COUNT] = {
    "关闭|OFF",
    "视频|Video",
    "完整|Full",
};

/* Exact IEEE-754 precomputed Q8 9^3 input coordinates [0..2048] (8.0 == 2048) for EV in [-2..+2]:
 *   - Curve 0: Gamma 2.2 linear light * 2^EV + smooth rolloff above 92% on +EV
 *   - Curve 1: Official Panasonic V-Log OETF/EOTF (black floor cleanly anchored at 12.5%)
 *   - Curve 2: Official ITU-R BT.2100 HLG OETF/EOTF */
static const uint16_t k_mon_ei_q8[3][5][9] = {
    [MON_CURVE_G22] = {
        {    0u, 136u, 273u,  409u,  545u,  682u,  818u,  954u, 1091u }, /* -2 EV */
        {    0u, 187u, 374u,  560u,  747u,  934u, 1121u, 1308u, 1495u }, /* -1 EV */
        {    0u, 256u, 512u,  768u, 1024u, 1280u, 1536u, 1792u, 2048u }, /*  0 EV */
        {    0u, 351u, 702u, 1052u, 1403u, 1754u, 2016u, 2048u, 2048u }, /* +1 EV */
        {    0u, 481u, 961u, 1442u, 1919u, 2048u, 2048u, 2048u, 2048u }, /* +2 EV */
    },
    [MON_CURVE_VLOG] = {
        {    0u, 256u, 335u,  513u,  740u,  987u, 1240u, 1495u, 1750u }, /* -2 EV */
        {    0u, 256u, 410u,  634u,  880u, 1133u, 1388u, 1643u, 1899u }, /* -1 EV */
        {    0u, 256u, 512u,  768u, 1024u, 1280u, 1536u, 1792u, 2048u }, /*  0 EV */
        {    0u, 256u, 633u,  909u, 1170u, 1428u, 1685u, 1941u, 2048u }, /* +1 EV */
        {    0u, 256u, 767u, 1054u, 1318u, 1577u, 1833u, 2048u, 2048u }, /* +2 EV */
    },
    [MON_CURVE_HLG] = {
        {    0u, 128u, 256u,  384u,  512u,  672u,  913u, 1226u, 1513u }, /* -2 EV */
        {    0u, 181u, 362u,  543u,  724u,  951u, 1244u, 1520u, 1785u }, /* -1 EV */
        {    0u, 256u, 512u,  768u, 1024u, 1280u, 1536u, 1792u, 2048u }, /*  0 EV */
        {    0u, 362u, 724u, 1083u, 1344u, 1568u, 1807u, 2048u, 2048u }, /* +1 EV */
        {    0u, 512u,1024u, 1394u, 1627u, 1838u, 2048u, 2048u, 2048u }, /* +2 EV */
    },
};

static const char *const k_mon_ev_str[5] = { "-2", "-1", "0", "+1", "+2" };

#ifdef S1_HOST_TEST
typedef struct MonMockHw {
    uint8_t  fw_style;     /* 0x00=STD, 0x07=CNED, 0x08=CNEV, 0x0A=VLOG, 0x0B=HLG */
    uint8_t  iso_code;     /* 0=AUTO, 5=100, 8=200, 11=400, 13=640, 14=800, 17=1600, 20=3200, 21=4000 */
    uint8_t  db_mode;      /* 0=ISO mode, 1=dB Gain mode */
    uint8_t  disp_mode;    /* 1=LV, 2=PB */
    uint8_t  rec_busy;     /* 1=Video REC active */
    uint8_t  bad_fp;       /* 1=simulate fingerprint mismatch */
    uint32_t set_iso_calls;
} MonMockHw;
static MonMockHw *s_mon_mock = 0;
#endif

static int32_t      s_mon_enabled    = 0;
static int32_t      s_mon_ei_base    = 0; /* 0=Low Native, 1=High Native */
static int32_t      s_mon_flt_mode   = 0; /* Quick Float mirror: 0=OFF, 1=Low, 2=High */
static int32_t      s_mon_ei_ev      = 0; /* -2..+2 exact 1-EV stops */
static int32_t      s_mon_lock_iso   = 1; /* Default ON: auto-lock camera ISO to native base */
static int32_t      s_mon_fc_mode    = 0; /* 0=OFF, 1=Video 16-235, 2=Full 0-255 */
static int32_t      s_mon_bar_en      = 1; /* Default ON */
static int32_t      s_mon_float_en    = 0; /* Default OFF: opt-in EI to TOOLS Quick Float */
static int32_t      s_mon_fc_float_en = 0; /* Default OFF: opt-in False Color to TOOLS Quick Float */
static S1AvioHandle s_mon_avio_h     = S1_AVIO_INVALID_HANDLE;
static S1SchedId    s_mon_sched_id   = S1_SCHED_INVALID_ID;
static uint8_t      s_mon_in_sync    = 0u;
static uint8_t      s_mon_iso_locked = 0u;
static uint8_t      s_mon_saved_valid = 0u;
static uint8_t      s_mon_iso_sent   = 0u;
static uint8_t      s_mon_iso_seen   = 0u;
static uint8_t      s_mon_saved_iso  = MON_ISO_CODE_AUTO;
static uint8_t      s_mon_iso_pending = 0u;
static uint8_t      s_mon_last_style = 0xFFu;

static uint16_t s_mon_beef[S1_AVIO_BEEF9_WORDS] __attribute__((aligned(64)));

static void tools_sync_mon_float_visibility(void);

/* --- Hardware Accessors (Host-Mockable, Fingerprint-Guarded) --- */
static uint8_t mon_hw_get_style(void) {
#ifdef S1_HOST_TEST
    return s_mon_mock ? s_mon_mock->fw_style : 0x00u;
#else
    return *(const volatile uint8_t *)(uintptr_t)S1_RAM_PHOTO_STYLE;
#endif
}

static uint8_t mon_hw_get_iso(void) {
#ifdef S1_HOST_TEST
    return s_mon_mock ? s_mon_mock->iso_code : MON_ISO_CODE_AUTO;
#else
    return *(const volatile uint8_t *)(uintptr_t)S1_RAM_ISO_CODE;
#endif
}

static int mon_hw_iso_can_touch(void) {
#ifdef S1_HOST_TEST
    if (s_mon_mock) {
        if (s_mon_mock->bad_fp || s_mon_mock->db_mode ||
            s_mon_mock->disp_mode == 2u || s_mon_mock->rec_busy)
            return 0;
    }
    return 1;
#else
    if (*(const volatile uint16_t *)(uintptr_t)S1_FW_SET_ISO != S1_FP_SET_ISO_HW0 ||
        *(const volatile uint16_t *)(uintptr_t)(S1_FW_SET_ISO + 2u) != S1_FP_SET_ISO_HW1)
        return 0;
    if (*(const volatile uint8_t *)(uintptr_t)S1_RAM_LV_DISP_MODE == 2u)
        return 0;
    if (*(const volatile uint32_t *)(uintptr_t)S1_RAM_REC_STATE != 0u ||
        *(const volatile uint32_t *)(uintptr_t)S1_RAM_REC_FLAG_A != 0u ||
        *(const volatile uint32_t *)(uintptr_t)S1_RAM_REC_FLAG_B != 0u)
        return 0;
    if (*(const volatile uint8_t *)(uintptr_t)S1_RAM_ISO_DB_MODE != 0u)
        return 0;
    return 1;
#endif
}

static void mon_hw_set_iso(uint8_t iso_code) {
#ifdef S1_HOST_TEST
    if (s_mon_mock) {
        s_mon_mock->iso_code = iso_code;
        s_mon_mock->set_iso_calls++;
    }
#else
    typedef void (*fw_set_iso_fn)(uint32_t code);
    ((fw_set_iso_fn)(uintptr_t)(S1_FW_SET_ISO | 1u))((uint32_t)iso_code);
#endif
}

/* Resolve DC-S1 Dual Native ISO & OETF curve for the active Photo Style:
 *   V-Log (0x0A/0x24): 640 / 4000, V-Log curve
 *   HLG   (0x0B)     : 400 / 3200, BT.2100 HLG curve
 *   CineD/V (07/08)  : 200 / 1600, Gamma 2.2 curve
 *   Standard & other : 100 / 800,  Gamma 2.2 curve */
static void mon_resolve_style(uint8_t fw_style, uint16_t *out_base_iso,
                              uint8_t *out_iso_code, uint8_t *out_curve) {
    uint16_t lo_iso = 100u, hi_iso = 800u;
    uint8_t  lo_cd  = MON_ISO_CODE_100, hi_cd = MON_ISO_CODE_800;
    uint8_t  curve  = MON_CURVE_G22;

    if (fw_style == 0x0Au || fw_style == 0x24u) {
        lo_iso = 640u; hi_iso = 4000u;
        lo_cd  = MON_ISO_CODE_640; hi_cd = MON_ISO_CODE_4000;
        curve  = MON_CURVE_VLOG;
    } else if (fw_style == 0x0Bu) {
        lo_iso = 400u; hi_iso = 3200u;
        lo_cd  = MON_ISO_CODE_400; hi_cd = MON_ISO_CODE_3200;
        curve  = MON_CURVE_HLG;
    } else if (fw_style == 0x07u || fw_style == 0x08u) {
        lo_iso = 200u; hi_iso = 1600u;
        lo_cd  = MON_ISO_CODE_200; hi_cd = MON_ISO_CODE_1600;
        curve  = MON_CURVE_G22;
    }

    int high = (s_mon_ei_base != 0) ? 1 : 0;
    if (out_base_iso) *out_base_iso = high ? hi_iso : lo_iso;
    if (out_iso_code) *out_iso_code = high ? hi_cd  : lo_cd;
    if (out_curve)    *out_curve    = curve;
}

static uint16_t mon_effective_ei_iso(uint8_t fw_style) {
    uint16_t base = 100u;
    mon_resolve_style(fw_style, &base, 0, 0);
    if (s_mon_ei_ev >= 0) return (uint16_t)(base << s_mon_ei_ev);
    return (uint16_t)(base >> (-s_mon_ei_ev));
}

static void mon_clamp_state(void) {
    s_mon_enabled  = s_mon_enabled  ? 1 : 0;
    s_mon_lock_iso = s_mon_lock_iso ? 1 : 0;
    s_mon_bar_en      = s_mon_bar_en      ? 1 : 0;
    s_mon_float_en    = s_mon_float_en    ? 1 : 0;
    s_mon_fc_float_en = s_mon_fc_float_en ? 1 : 0;
    if (s_mon_ei_base < 0) s_mon_ei_base = 0;
    if (s_mon_ei_base >= (int32_t)MON_EI_BASE_COUNT) s_mon_ei_base = (int32_t)MON_EI_BASE_COUNT - 1;
    if (s_mon_ei_ev < MON_EI_MIN) s_mon_ei_ev = MON_EI_MIN;
    if (s_mon_ei_ev > MON_EI_MAX) s_mon_ei_ev = MON_EI_MAX;
    if (s_mon_fc_mode < 0 || s_mon_fc_mode >= (int32_t)MON_FC_MODE_COUNT) s_mon_fc_mode = 0;
    s_mon_flt_mode = s_mon_enabled ? (s_mon_ei_base ? 2 : 1) : 0;
}

static void mon_decode_beef_node(const uint16_t *tbl, uint32_t ri, uint32_t gi, uint32_t bi,
                                 uint32_t *out_r, uint32_t *out_g, uint32_t *out_b) {
    uint32_t slot = s1_avio_beef9_slot_off(ri, gi, bi);
    uint16_t lo = tbl[2u + slot * 2u];
    uint16_t hi = tbl[3u + slot * 2u];
    uint32_t r6 = (uint32_t)(lo & 63u);
    uint32_t b6 = (uint32_t)((lo >> 6) & 63u);
    uint32_t g6 = (uint32_t)(((lo >> 12) & 15u) | ((hi & 3u) << 4));
    *out_r = (r6 * 255u + 31u) / 63u;
    *out_g = (g6 * 255u + 31u) / 63u;
    *out_b = (b6 * 255u + 31u) / 63u;
}

/* Pure-integer trilinear sampler over a 9^3 0xBEEF table at Q8 coordinates (0..2048 == 0.0..8.0). */
static void mon_sample_lower_trilinear(const uint16_t *lower,
                                       uint32_t uq8, uint32_t vq8, uint32_t wq8,
                                       int32_t *out_r, int32_t *out_g, int32_t *out_b) {
    uint32_t r0 = uq8 >> 8, fr = uq8 & 255u;
    uint32_t g0 = vq8 >> 8, fg = vq8 & 255u;
    uint32_t b0 = wq8 >> 8, fb = wq8 & 255u;
    if (r0 >= 8u) { r0 = 7u; fr = 256u; }
    if (g0 >= 8u) { g0 = 7u; fg = 256u; }
    if (b0 >= 8u) { b0 = 7u; fb = 256u; }
    uint32_t ir = 256u - fr, ig = 256u - fg, ib = 256u - fb;

    uint32_t cr[8], cg[8], cb[8];
    for (uint32_t k = 0u; k < 8u; ++k) {
        mon_decode_beef_node(lower, r0 + (k & 1u), g0 + ((k >> 1) & 1u), b0 + ((k >> 2) & 1u),
                             &cr[k], &cg[k], &cb[k]);
    }
    uint32_t acc[3];
    const uint32_t *ch[3] = { cr, cg, cb };
    for (uint32_t c = 0u; c < 3u; ++c) {
        const uint32_t *p = ch[c];
        uint32_t x00 = (p[0] * ir + p[1] * fr + 128u) >> 8;
        uint32_t x10 = (p[2] * ir + p[3] * fr + 128u) >> 8;
        uint32_t x01 = (p[4] * ir + p[5] * fr + 128u) >> 8;
        uint32_t x11 = (p[6] * ir + p[7] * fr + 128u) >> 8;
        uint32_t y0  = (x00 * ig + x10 * fg + 128u) >> 8;
        uint32_t y1  = (x01 * ig + x11 * fg + 128u) >> 8;
        acc[c] = (y0 * ib + y1 * fb + 128u) >> 8;
    }
    *out_r = (int32_t)acc[0];
    *out_g = (int32_t)acc[1];
    *out_b = (int32_t)acc[2];
}

/* Pure-integer single-pass 9^3 0xBEEF builder:
 *   Step 1: Exact 1-EV shift in camera signal space (V-Log / HLG / Gamma 2.2)
 *   Step 2: Trilinear composition through lower AVIO LUT (if active) or identity
 *   Step 3: Optional 6-band Rec.709 False Color mapping -> 6-bit 0xBEEF pack */
static void mon_build_beef9(uint16_t *dst, const uint16_t *lower,
                            int apply_ei, int32_t ei_ev, uint8_t curve, int32_t fc_mode) {
    int use_lower = (lower != 0 && lower[0] == 0xBEEFu) ? 1 : 0;
    int32_t ev_idx = ei_ev + 2;
    if (ev_idx < 0) ev_idx = 0;
    if (ev_idx > 4) ev_idx = 4;
    if (curve > MON_CURVE_HLG) curve = MON_CURVE_G22;
    const uint16_t *ei_lut = apply_ei ? k_mon_ei_q8[curve][ev_idx] : k_mon_ei_q8[MON_CURVE_G22][2];

    int32_t black = (fc_mode == 1) ? 16 : 0;
    int32_t span  = (fc_mode == 1) ? 219 : 255;

    dst[0] = 0xBEEFu;
    dst[1] = 1u;

    for (uint32_t bi = 0u; bi < 9u; ++bi) {
        uint32_t wq8 = ei_lut[bi];
        for (uint32_t gi = 0u; gi < 9u; ++gi) {
            uint32_t vq8 = ei_lut[gi];
            for (uint32_t ri = 0u; ri < 9u; ++ri) {
                uint32_t uq8 = ei_lut[ri];
                int32_t r, g, b;
                if (use_lower) {
                    mon_sample_lower_trilinear(lower, uq8, vq8, wq8, &r, &g, &b);
                } else {
                    r = (int32_t)((uq8 * 255u + 1024u) >> 11);
                    g = (int32_t)((vq8 * 255u + 1024u) >> 11);
                    b = (int32_t)((wq8 * 255u + 1024u) >> 11);
                }

                if (fc_mode != 0) {
                    int32_t y = (54 * r + 183 * g + 19 * b + 128) >> 8;
                    if (y < 0) y = 0;
                    if (y > 255) y = 255;
                    int32_t yn = y - black;
                    if (yn < 0) yn = 0;
                    int32_t level = yn * 100;
                    if (level < 5 * span) {
                        r = 0x8B; g = 0x45; b = 0xFF; /* <5%: Purple */
                    } else if (level < 15 * span) {
                        r = 0x25; g = 0x80; b = 0xFF; /* 5-15%: Blue */
                    } else if (level >= 36 * span && level < 46 * span) {
                        r = 0x28; g = 0xD6; b = 0x6B; /* 36-46%: Green (18% gray) */
                    } else if (level >= 55 * span && level < 70 * span) {
                        r = 0xFF; g = 0x80; b = 0xB8; /* 55-70%: Pink (skin) */
                    } else if (level >= 98 * span) {
                        r = 0xFF; g = 0x30; b = 0x30; /* 98+%: Red (clip) */
                    } else if (level >= 86 * span) {
                        r = 0xFF; g = 0xDA; b = 0x28; /* 86-98%: Yellow */
                    } else {
                        r = y; g = y; b = y;          /* Grayscale context */
                    }
                }

                uint32_t slot = s1_avio_beef9_slot_off(ri, gi, bi);
                uint32_t r6 = ((uint32_t)r * 63u + 127u) / 255u;
                uint32_t g6 = ((uint32_t)g * 63u + 127u) / 255u;
                uint32_t b6 = ((uint32_t)b * 63u + 127u) / 255u;
                dst[2u + slot * 2u] = (uint16_t)(r6 | (b6 << 6) | ((g6 & 15u) << 12));
                dst[3u + slot * 2u] = (uint16_t)(g6 >> 4);
            }
        }
    }
    for (uint32_t i = 2u + 729u * 2u; i < S1_AVIO_BEEF9_WORDS; ++i)
        dst[i] = 0u;
}

static void mon_sync_native_iso(uint8_t fw_style) {
    int want = (s_mon_enabled && s_mon_lock_iso) ? 1 : 0;
    s_mon_iso_locked  = 0u;
    s_mon_iso_pending = 0u;
    if (!want && !s_mon_saved_valid) return;
    if (!mon_hw_iso_can_touch()) {
        s_mon_iso_pending = 1u;
        return;
    }
    uint8_t current = mon_hw_get_iso();
    if (!want) {
        if (current != s_mon_saved_iso) mon_hw_set_iso(s_mon_saved_iso);
        s_mon_iso_sent = 0u;
        s_mon_saved_valid = 0u;
        return;
    }
    if (!s_mon_saved_valid) {
        s_mon_saved_iso   = current;
        s_mon_saved_valid = 1u;
    }
    uint8_t target = MON_ISO_CODE_100;
    mon_resolve_style(fw_style, 0, &target, 0);
    /* A request may be deferred or declined. Do not keep sending it from
     * every EV key and timer tick while the same readback is pending. */
    if (current != target && (s_mon_iso_sent != target || s_mon_iso_seen != current)) {
        s_mon_iso_sent = target;
        s_mon_iso_seen = current;
        mon_hw_set_iso(target);
        current = mon_hw_get_iso();
    }
    if (current == target) {
        s_mon_iso_sent   = 0u;
        s_mon_iso_locked = 1u;
    }
}

static void mon_sched_tick(void *ctx);

static void mon_schedule(void) {
    if (!s_tools_api || !s_tools_api->sched_add_timer || !s_tools_api->sched_del_timer) return;
    if (s_mon_enabled || s_mon_iso_pending) {
        if (s_mon_sched_id == S1_SCHED_INVALID_ID)
            s_mon_sched_id = s_tools_api->sched_add_timer(250u, mon_sched_tick, 0);
    } else if (s_mon_sched_id != S1_SCHED_INVALID_ID) {
        (void)s_tools_api->sched_del_timer(s_mon_sched_id);
        s_mon_sched_id = S1_SCHED_INVALID_ID;
    }
}

static void mon_push_core(void) {
    if (s_mon_in_sync) return;
    s_mon_in_sync = 1u;
    mon_clamp_state();

    uint8_t fw_style = mon_hw_get_style();
    s_mon_last_style = fw_style;
    uint8_t curve = MON_CURVE_G22;
    mon_resolve_style(fw_style, 0, 0, &curve);

    /* 1. Auto-lock or restore camera native ISO */
    mon_sync_native_iso(fw_style);
    mon_schedule();

    /* 2. Bottom status / legend bar (default ON; EI and False Color are completely independent) */
    uint16_t eff_iso = s_mon_enabled ? mon_effective_ei_iso(fw_style) : 0u;
    S1UiLvMonitorBar bar;
    bar.visible    = (uint8_t)((s_mon_bar_en && (s_mon_enabled || s_mon_fc_mode != 0)) ? 1u : 0u);
    bar.fc_mode    = (uint8_t)s_mon_fc_mode;
    bar.ei_ev      = s_mon_enabled ? (int8_t)s_mon_ei_ev : 0;
    bar.iso_locked = s_mon_iso_locked;
    bar.ei_iso     = eff_iso;
    bar.reserved   = 0u;
    (void)s1_sdk_set_lv_monitor_bar(s_tools_api, &bar);

    /* 3. Core AVIO 9^3 layer (EI and False Color work independently OR simultaneously in 1 pass!) */
    int apply_ei  = (s_mon_enabled && s_mon_ei_ev != 0) ? 1 : 0;
    int need_avio = (apply_ei || s_mon_fc_mode != 0) ? 1 : 0;
    if (s_mon_avio_h != S1_AVIO_INVALID_HANDLE) {
        if (need_avio) {
            const uint16_t *lower = s1_sdk_avio_get_lower_table(s_tools_api, s_mon_avio_h);
            mon_build_beef9(s_mon_beef, lower, apply_ei, s_mon_ei_ev, curve, s_mon_fc_mode);
            (void)s1_sdk_avio_set_layer(s_tools_api, s_mon_avio_h, 1, s_mon_beef);
        } else {
            (void)s1_sdk_avio_set_layer(s_tools_api, s_mon_avio_h, 0, 0);
        }
    }
    s_mon_in_sync = 0u;
}

static void mon_on_lower_change(void *ctx) {
    (void)ctx;
    int apply_ei = (s_mon_enabled && s_mon_ei_ev != 0) ? 1 : 0;
    if (apply_ei || s_mon_fc_mode != 0)
        mon_push_core();
}

static void mon_sched_tick(void *ctx) {
    (void)ctx;
    if (!s_mon_enabled && !s_mon_iso_pending) return;
    uint8_t fw_style = mon_hw_get_style();
    if ((s_mon_enabled && fw_style != s_mon_last_style) ||
        (s_mon_iso_pending && mon_hw_iso_can_touch())) {
        mon_push_core();
        return;
    }
    if (s_mon_enabled && s_mon_lock_iso && !s_mon_iso_pending) {
        uint8_t target_code = MON_ISO_CODE_100;
        mon_resolve_style(fw_style, 0, &target_code, 0);
        uint8_t now = mon_hw_get_iso();
        if ((s_mon_iso_locked && now != target_code) ||
            (!s_mon_iso_locked && (now == target_code || now != s_mon_iso_seen)))
            mon_push_core();
    }
}

static uint32_t mon_app(char *dst, uint32_t pos, uint32_t cap, const char *s) {
    if (!dst || !s || cap == 0u) return pos;
    while (*s && pos + 1u < cap) dst[pos++] = *s++;
    dst[pos] = '\0';
    return pos;
}

static uint32_t mon_app_u32(char *dst, uint32_t pos, uint32_t cap, uint32_t v) {
    char tmp[12];
    uint32_t n = 0u;
    if (v == 0u) tmp[n++] = '0';
    else while (v && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n && pos + 1u < cap) dst[pos++] = tmp[--n];
    if (cap) dst[pos] = '\0';
    return pos;
}

static uint32_t mon_fmt_ei_short(char *dst, uint32_t pos, uint32_t cap, uint8_t fw_style) {
    uint16_t iso = mon_effective_ei_iso(fw_style);
    pos = mon_app(dst, pos, cap, "EI ");
    pos = mon_app_u32(dst, pos, cap, iso);
    if (s_mon_ei_ev != 0) {
        pos = mon_app(dst, pos, cap, "(");
        pos = mon_app(dst, pos, cap, k_mon_ev_str[s_mon_ei_ev + 2]);
        pos = mon_app(dst, pos, cap, "EV)");
    }
    return pos;
}

static void mon_fmt_settings_summary(char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    mon_clamp_state();
    uint8_t fw_style = mon_hw_get_style();
    uint32_t p = 0u;
    p = mon_fmt_ei_short(buf, p, cap, fw_style);
    p = mon_app(buf, p, cap, "|");
    (void)mon_fmt_ei_short(buf, p, cap, fw_style);
}

static void mon_fmt_live_ref(char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    mon_clamp_state();
    if (!s_mon_enabled && !s_mon_fc_mode) {
        (void)mon_app(buf, 0u, cap, "未启用|Inactive");
        return;
    }
    uint8_t fw_style = mon_hw_get_style();
    uint32_t p = 0u;
    if (s_mon_enabled) {
        uint16_t base_iso = 100u;
        mon_resolve_style(fw_style, &base_iso, 0, 0);
        uint16_t eff_iso = mon_effective_ei_iso(fw_style);
        if (s_mon_iso_locked) {
            p = mon_app(buf, p, cap, "ISO");
            p = mon_app_u32(buf, p, cap, base_iso);
            p = mon_app(buf, p, cap, "->");
        }
        p = mon_app(buf, p, cap, "EI");
        p = mon_app_u32(buf, p, cap, eff_iso);
        p = mon_app(buf, p, cap, "(");
        p = mon_app(buf, p, cap, k_mon_ev_str[s_mon_ei_ev + 2]);
        p = mon_app(buf, p, cap, "EV)");
        if (s_mon_lock_iso && !s_mon_iso_locked)
            p = mon_app(buf, p, cap, " ISO?");
    }
    if (s_mon_fc_mode) {
        if (s_mon_enabled) p = mon_app(buf, p, cap, " + ");
        (void)mon_app(buf, p, cap, (s_mon_fc_mode == 1) ? "FC 16-235" : "FC 0-255");
    }
}

static void on_mon_enabled_chg(int32_t nv) {
    s_mon_enabled = nv ? 1 : 0;
    mon_clamp_state();
    tools_sync_mon_float_visibility();
    mon_push_core();
}

static void on_mon_param_chg(int32_t nv) {
    (void)nv;
    mon_clamp_state();
    tools_sync_mon_float_visibility();
    mon_push_core();
}

static void on_mon_flt_mode_chg(int32_t nv) {
    if (nv <= 0) {
        s_mon_flt_mode = 0;
        s_mon_enabled  = 0;
    } else {
        s_mon_flt_mode = (nv >= 2) ? 2 : 1;
        s_mon_enabled  = 1;
        s_mon_ei_base  = (s_mon_flt_mode == 2) ? 1 : 0;
    }
    tools_sync_mon_float_visibility();
    mon_push_core();
}

static void on_mon_float_en_chg(int32_t nv) {
    s_mon_float_en = nv ? 1 : 0;
    tools_sync_mon_float_visibility();
    if (s_tools_api && s_tools_api->ui_show_toast) {
        s_tools_api->ui_show_toast(
            s_mon_float_en ? "EI 已加入 TOOLS 快捷浮窗|EI Added to TOOLS Float"
                           : "EI 已移出 TOOLS 快捷浮窗|EI Removed from TOOLS Float",
            S1_UI_TOAST_INFO);
    }
}

static void on_mon_fc_float_en_chg(int32_t nv) {
    s_mon_fc_float_en = nv ? 1 : 0;
    tools_sync_mon_float_visibility();
    if (s_tools_api && s_tools_api->ui_show_toast) {
        s_tools_api->ui_show_toast(
            s_mon_fc_float_en ? "伪色已加入 TOOLS 快捷浮窗|False Color Added to Float"
                              : "伪色已移出 TOOLS 快捷浮窗|False Color Removed from Float",
            S1_UI_TOAST_INFO);
    }
}

static void mon_reset_defaults(void) {
    s_mon_enabled     = 0;
    s_mon_ei_base     = 0; /* Default Low Native */
    s_mon_flt_mode    = 0; /* OFF */
    s_mon_ei_ev       = 0;
    s_mon_lock_iso    = 1; /* Default ON: lock camera ISO to active style's native ISO */
    s_mon_fc_mode     = 0;
    s_mon_bar_en      = 1; /* Default ON */
    s_mon_float_en    = 0; /* Default OFF */
    s_mon_fc_float_en = 0; /* Default OFF */
    s_mon_avio_h      = S1_AVIO_INVALID_HANDLE;
    s_mon_sched_id    = S1_SCHED_INVALID_ID;
    s_mon_in_sync     = 0u;
    s_mon_iso_locked  = 0u;
    s_mon_saved_valid = 0u;
    s_mon_iso_sent    = 0u;
    s_mon_iso_seen    = 0u;
    s_mon_saved_iso   = MON_ISO_CODE_AUTO;
    s_mon_iso_pending = 0u;
    s_mon_last_style  = 0xFFu;
}

static void mon_init(void) {
    if (s1_sdk_has_avio(s_tools_api)) {
        S1AvioLayerSpec spec;
        spec.priority        = S1_AVIO_PRI_MONITOR;
        spec.reserved[0]     = 0u;
        spec.reserved[1]     = 0u;
        spec.reserved[2]     = 0u;
        spec.on_lower_change = mon_on_lower_change;
        spec.ctx             = 0;
        s_mon_avio_h = s1_sdk_avio_register(s_tools_api, &spec);
    }
    tools_sync_mon_float_visibility();
    mon_push_core();
}

static void mon_on_deinit(uint32_t reason) {
    (void)reason;
    if (s_mon_sched_id != S1_SCHED_INVALID_ID && s_tools_api && s_tools_api->sched_del_timer) {
        (void)s_tools_api->sched_del_timer(s_mon_sched_id);
        s_mon_sched_id = S1_SCHED_INVALID_ID;
    }
    if (s_mon_saved_valid && mon_hw_iso_can_touch()) {
        if (mon_hw_get_iso() != s_mon_saved_iso)
            mon_hw_set_iso(s_mon_saved_iso);
    }
    s_mon_iso_locked  = 0u;
    s_mon_saved_valid = 0u;
    s_mon_iso_sent    = 0u;
    s_mon_iso_seen    = 0u;
    s_mon_iso_pending = 0u;

    S1UiLvMonitorBar off = { 0u, 0u, 0, 0u, 0u, 0u };
    (void)s1_sdk_set_lv_monitor_bar(s_tools_api, &off);
    if (s_mon_avio_h != S1_AVIO_INVALID_HANDLE) {
        (void)s1_sdk_avio_set_layer(s_tools_api, s_mon_avio_h, 0, 0);
        (void)s1_sdk_avio_unregister(s_tools_api, s_mon_avio_h);
        s_mon_avio_h = S1_AVIO_INVALID_HANDLE;
    }
}

#endif /* TOOLS_MONITOR_H */
