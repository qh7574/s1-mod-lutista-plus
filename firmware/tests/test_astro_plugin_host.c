/* Host-side End-to-End Synthetic Starfield Test Suite for ASTRO.S1P (Route B Dual-Frame Auto-Cal + 3-Axis IBIS Tracking). */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"
#include "s1_hook.h"

/* Include ASTRO.S1P directly in S1_HOST_TEST mode */
#include "astro_plugin.c"

extern void s1_kv_host_set_io(
    int (*rd)(const char *path, uint8_t *buf, uint32_t max_len, uint32_t *out_len),
    int (*wr)(const char *path, const uint8_t *buf, uint32_t len));
extern int  s1_ui_init(void);
extern void s1_ui_set_loading_owner(int32_t slot, const char *file_name);

/* ========================= Mock Hardware State ========================= */
static uint32_t g_now_ms         = 1000u;
static uint16_t g_bis_exp_flags  = 0u;
static uint32_t g_bis_dsp_mode   = 3u;
static uint8_t  g_lv_disp_mode   = 1u; /* 1=LiveView, 2=Playback */
static uint32_t g_poff_reason    = 0u; /* 0=Running, 1=PowerSwitch OFF */
static int32_t  g_bis_last_x     = 0;
static int32_t  g_bis_last_y     = 0;
static int32_t  g_bis_last_r     = 0;
static uint32_t g_bis_pos_calls  = 0u;
static uint32_t g_bis_mode_calls = 0u;
static uint8_t  g_kv_a[S1_KV_WIRE_BUF_BYTES];
static uint32_t g_kv_a_len       = 0u;
static uint8_t  g_kv_b[S1_KV_WIRE_BUF_BYTES];
static uint32_t g_kv_b_len       = 0u;
static int      g_photo_active   = 0;
static int      g_in_cdu_lock    = 0;
static s1_sched_cb_fn g_def_cb   = 0;
static void    *g_def_ctx        = 0;
static char     g_last_toast[128];

static uint8_t astro_rd_u8(uint32_t va) {
    if (va == S1_RAM_LV_DISP_MODE) return g_lv_disp_mode;
    return 0u;
}
static uint16_t astro_rd_u16(uint32_t va) {
    if (va == S1_SITE_BIS_TICK_BL)          return 0xF000u;
    if (va == S1_SITE_BIS_TICK_BL + 2u)     return 0xF800u;
    if (va == S1_FW_BIS_SET_MODE)           return ASTRO_FP_SET_MODE_HW0;
    if (va == S1_FW_BIS_SET_MODE + 2u)      return ASTRO_FP_SET_MODE_HW1;
    if (va == S1_FW_BIS_SET_POS_0P1UM)      return ASTRO_FP_SET_POS_HW0;
    if (va == S1_FW_BIS_SET_POS_0P1UM + 2u) return ASTRO_FP_SET_POS_HW1;
    if (va == S1_VA_BIS_EXP_FLAGS_U16)      return g_bis_exp_flags;
    return 0u;
}
static uint32_t astro_rd_u32(uint32_t va) {
    if (va == S1_VA_BIS_DSP_RAM_PTR)   return 0x20000000u;
    if (va == 0x20000030u)             return g_bis_dsp_mode;
    if (va == S1_VA_POFF_REASON_U32)   return g_poff_reason;
    return 0u;
}
static uint32_t astro_now_ms(void) { return g_now_ms; }
static void astro_call_set_mode(uint32_t m) { g_bis_dsp_mode = m; g_bis_mode_calls++; }
static void astro_call_set_pos(int32_t x, int32_t y, int32_t r) {
    g_bis_last_x = x; g_bis_last_y = y; g_bis_last_r = r; g_bis_pos_calls++;
}

static int mock_hook_bl(uint32_t addr, void *rep, S1HookId *out_id, void **next_slot) {
    (void)addr; (void)rep;
    if (out_id) *out_id = 1;
    if (next_slot) *next_slot = 0;
    return S1_HOOK_OK;
}
static int mock_hook_remove(S1HookId id) { (void)id; return S1_HOOK_OK; }
static S1PhotoHandle mock_photo_reg(const S1PhotoEffectSpec *spec) { (void)spec; return 1; }
static int mock_photo_unreg(S1PhotoHandle h) { (void)h; g_photo_active = 0; return 0; }
static int mock_photo_set_active(S1PhotoHandle h, int active) {
    (void)h;
    /* Guard against s_cdu_lock self-deadlock: NEVER call photo_set_active inside CDU callback! */
    assert(g_in_cdu_lock == 0);
    g_photo_active = active;
    return 0;
}
static void mock_toast(const char *msg, uint8_t kind) {
    (void)kind;
    snprintf(g_last_toast, sizeof(g_last_toast), "%s", msg ? msg : "");
}
static S1SchedId mock_sched_post(uint32_t delay_ms, s1_sched_cb_fn cb, void *ctx) {
    (void)delay_ms;
    g_def_cb  = cb;
    g_def_ctx = ctx;
    return 1;
}
static void flush_deferred_ui(void) {
    while (g_def_cb) {
        s1_sched_cb_fn cb = g_def_cb;
        void *ctx = g_def_ctx;
        g_def_cb = 0; g_def_ctx = 0;
        cb(ctx);
    }
}

static const uint8_t *g_host_y_f1 = 0;
static const uint8_t *g_host_y_f2 = 0;
static const uint8_t *astro_host_map_y(uint32_t y_va) {
    if (y_va == 1u) return g_host_y_f1;
    if (y_va == 2u) return g_host_y_f2;
    return 0;
}
static int kv_rd_mem(const char *path, uint8_t *buf, uint32_t max_len, uint32_t *out_len) {
    if (strstr(path, "S1_UD_A.BIN") && g_kv_a_len > 0u) {
        uint32_t n = g_kv_a_len < max_len ? g_kv_a_len : max_len;
        memcpy(buf, g_kv_a, n); *out_len = n; return 0;
    }
    if (strstr(path, "S1_UD_B.BIN") && g_kv_b_len > 0u) {
        uint32_t n = g_kv_b_len < max_len ? g_kv_b_len : max_len;
        memcpy(buf, g_kv_b, n); *out_len = n; return 0;
    }
    return -1;
}
static int kv_wr_mem(const char *path, const uint8_t *buf, uint32_t len) {
    if (len > S1_KV_WIRE_BUF_BYTES) return -1;
    if (strstr(path, "S1_UD_A.BIN")) { memcpy(g_kv_a, buf, len); g_kv_a_len = len; return 0; }
    if (strstr(path, "S1_UD_B.BIN")) { memcpy(g_kv_b, buf, len); g_kv_b_len = len; return 0; }
    return -1;
}

/* Render a realistic synthetic night sky luma frame (Gaussian PSF stars + hot pixels + stationary foreground blobs) */
static void render_gaussian_star(uint8_t *img, uint32_t w, uint32_t h, double cx, double cy, double amp, double sigma) {
    int x0 = (int)floor(cx - 4.0 * sigma);
    int x1 = (int)ceil (cx + 4.0 * sigma);
    int y0 = (int)floor(cy - 4.0 * sigma);
    int y1 = (int)ceil (cy + 4.0 * sigma);
    for (int y = y0; y <= y1; ++y) {
        if (y < 0 || y >= (int)h) continue;
        for (int x = x0; x <= x1; ++x) {
            if (x < 0 || x >= (int)w) continue;
            double dx = (double)x - cx;
            double dy = (double)y - cy;
            double val = amp * exp(-(dx * dx + dy * dy) / (2.0 * sigma * sigma));
            int nv = (int)img[y * (int)w + x] + (int)llround(val);
            if (nv > 255) nv = 255;
            img[y * (int)w + x] = (uint8_t)nv;
        }
    }
}

static void add_noise_and_artifacts(uint8_t *img, uint32_t w, uint32_t h, uint32_t seed) {
    uint32_t s = seed;
    for (uint32_t i = 0u; i < w * h; ++i) {
        s = s * 1664525u + 1013904223u;
        img[i] = (uint8_t)(12u + ((s >> 24) % 5u)); /* sky background 12..16 */
    }
    /* 15 bright single-pixel hot pixels (stationary!) */
    for (int k = 0; k < 15; ++k) {
        uint32_t hx = 300u + (uint32_t)(k * 97);
        uint32_t hy = 200u + (uint32_t)((k * 61) % 850);
        img[hy * w + hx] = 252u;
    }
    /* 3 stationary ground streetlights / extended blobs (radius ~14 px!) */
    for (int b = 0; b < 3; ++b) {
        int bx = 420 + b * 480;
        int by = 1040;
        for (int dy = -14; dy <= 14; ++dy) {
            for (int dx = -14; dx <= 14; ++dx) {
                if (dx * dx + dy * dy <= 14 * 14)
                    img[(by + dy) * (int)w + (bx + dx)] = 235u;
            }
        }
    }
}

static void test_dual_frame_starfield_cal_and_track(void) {
    const uint32_t W = 1920u, H = 1280u;
    uint8_t *f1 = (uint8_t *)malloc(W * H);
    uint8_t *f2 = (uint8_t *)malloc(W * H);
    assert(f1 && f2);

    /* 12 synthetic stars distributed across central 70% of sensor (in 6000x4000 centered coords) */
    const double stars_6k[12][3] = {
        { -1800, -1100, 210 }, { -1200,  -400, 165 }, {  -600, -1250, 190 },
        {   400,  -950, 225 }, {  1500, -1050, 180 }, {  1950,  -200, 155 },
        { -1700,   750, 200 }, {  -850,   980, 170 }, {   150,   350, 230 },
        {   900,  1100, 185 }, {  1650,   820, 215 }, {  -200,  -300, 140 },
    };

    /* Ground-truth rigid star motion over dt = 15.0 seconds:
     *   Center drift: du = +14.70 px (right), dv = -8.30 px (up) in 6000x4000 coords
     *   Field rotation: +0.062 deg CW (+62 mdeg CW -> +4.133 mdeg/s, realistic polar rotation!) */
    const double dt_s = 15.0;
    const double gt_du_6k = +14.70;
    const double gt_dv_6k = -8.30;
    const double gt_dth_cw_deg = +0.062;
    const double gt_dth_rad = gt_dth_cw_deg * 3.141592653589793 / 180.0;

    add_noise_and_artifacts(f1, W, H, 1001u);
    add_noise_and_artifacts(f2, W, H, 2002u);

    for (int i = 0; i < 12; ++i) {
        double u1_6k = stars_6k[i][0];
        double v1_6k = stars_6k[i][1];
        double amp   = stars_6k[i][2];
        /* CW rotation in (u right, v down): u' = u*cos - v*sin, v' = u*sin + v*cos */
        double u2_6k = u1_6k * cos(gt_dth_rad) - v1_6k * sin(gt_dth_rad) + gt_du_6k;
        double v2_6k = u1_6k * sin(gt_dth_rad) + v1_6k * cos(gt_dth_rad) + gt_dv_6k;

        double sx1 = (u1_6k + 3000.0) * (double)W / 6000.0;
        double sy1 = (v1_6k + 2000.0) * (double)H / 4000.0;
        double sx2 = (u2_6k + 3000.0) * (double)W / 6000.0;
        double sy2 = (v2_6k + 2000.0) * (double)H / 4000.0;

        render_gaussian_star(f1, W, H, sx1, sy1, amp, 1.15);
        render_gaussian_star(f2, W, H, sx2, sy2, amp, 1.15);
    }

    /* Boot ASTRO.S1P */
    S1SdkApi api;
    memset(&api, 0, sizeof(api));
    api.abi_major           = 2u;
    api.abi_minor           = 3u;
    api.struct_size         = (uint32_t)sizeof(api);
    api.hook_bl             = mock_hook_bl;
    api.hook_remove         = mock_hook_remove;
    api.ui_register_plugin  = s1_ui_register_plugin;
    api.ui_show_toast       = mock_toast;
    api.deinit_register     = s1_deinit_register;
    api.photo_register      = mock_photo_reg;
    api.photo_unregister    = mock_photo_unreg;
    api.photo_set_active    = mock_photo_set_active;
    api.sched_post_deferred = mock_sched_post;
    api.kv_open_self        = s1_kv_open_self;
    api.kv_get_blob         = s1_kv_get_blob;
    api.kv_set_blob         = s1_kv_set_blob;
    api.kv_del              = s1_kv_del;
    api.kv_flush            = s1_kv_flush;

    g_kv_a_len = 0u; g_kv_b_len = 0u;
    (void)s1_sched_init();
    s1_kv_host_set_io(kv_rd_mem, kv_wr_mem);
    s1_kv_init(0u);
    (void)s1_key_init();
    (void)s1_ui_init();
    s1_kv_set_loading_owner("ASTRO.S1P");
    s1_ui_set_loading_owner(3, "ASTRO.S1P");
    assert(plugin_init(&api) == 0);
    s1_kv_set_loading_owner(0);
    assert(s_fp_ok == 1u && g_photo_active == 0);

    /* Select Auto-Cal mode -> photo hook activates & toast reminds user to turn off LUT Optics! */
    on_astro_mode_chg(ASTRO_MODE_AUTO_CAL);
    assert(s_astro_mode == ASTRO_MODE_AUTO_CAL && s_cal_state == CAL_WAIT_SHOT1 && g_photo_active == 1);
    assert(strstr(g_last_toast, "光学处理") != 0 && strstr(g_last_toast, "Disable LUT Optics") != 0);
    assert(strlen(g_last_toast) < S1_UI_TOAST_MAX - 1u);

    /* Simulate Shot 1: 2s exposure [9000..11000 ms] -> exact midpoint = 10000 ms */
    g_now_ms = 9000u; g_bis_exp_flags = 1u; hook_bis_tick();
    assert(g_bis_dsp_mode == 1u && g_bis_last_x == 0 && g_bis_last_y == 0); /* Locked still during cal! */
    g_now_ms = 11000u; g_bis_exp_flags = 0u; hook_bis_tick();
    assert(s_last_exp_mid_ms == 10000u);

    g_host_y_f1 = f1;
    g_host_y_f2 = f2;

    S1PhotoPass p1;
    memset(&p1, 0, sizeof(p1));
    p1.w = W; p1.h = H; p1.bake_h = H; p1.phys_h = H;
    p1.y_va = 1u;
    p1.y_stride = W;
    g_in_cdu_lock = 1;
    astro_on_photo_pass(0, &p1);
    g_in_cdu_lock = 0;
    flush_deferred_ui();
    printf("  Shot1 extracted: state=%u nstars=%u\n", (unsigned)s_cal_state, (unsigned)s_shot1_nstars);
    assert(s_cal_state == CAL_WAIT_SHOT2 && s_shot1_nstars >= 12u);

    /* Simulate Shot 2: 2s exposure [24000..26000 ms] -> exact midpoint = 25000 ms (dt = 15000 ms) */
    g_now_ms = 24000u; g_bis_exp_flags = 1u; hook_bis_tick();
    g_now_ms = 26000u; g_bis_exp_flags = 0u; hook_bis_tick();
    assert(s_last_exp_mid_ms == 25000u);

    S1PhotoPass p2 = p1;
    p2.y_va = 2u;
    g_in_cdu_lock = 1;
    astro_on_photo_pass(0, &p2);
    g_in_cdu_lock = 0;
    flush_deferred_ui();

    /* Verify solved rigid motion matches ground truth & auto-switched to TRACK! */
    assert(s_cal_state == CAL_READY && s_astro_mode == ASTRO_MODE_TRACK && g_photo_active == 0);
    assert(s_sol.valid == 1 && s_sol.inliers == 12u && s_sol.roll_valid == 1u);

    /* Expected IBIS rates:
     *   vx = -(14.70 * 59.4) / 15.0 * 1000 = -58,212 (0.1 um / 1000s) -> -5.821 um/s
     *   vy = +(-8.30 * 59.4) / 15.0 * 1000 = -32,868 (0.1 um / 1000s) -> -3.287 um/s
     *   vr = +(+62.0)        / 15.0 * 1000 = +4,133  (mdeg / 1000s)   -> +4.133 mdeg/s */
    double exp_vx = -(gt_du_6k * 59.4) / dt_s * 1000.0;
    double exp_vy = +(gt_dv_6k * 59.4) / dt_s * 1000.0;
    double exp_vr = +(gt_dth_cw_deg * 1000.0) / dt_s * 1000.0;

    printf("  Solved: inliers=%u vx=%d (exp %.0f) vy=%d (exp %.0f) vr=%d (exp %.0f)\n",
           s_sol.inliers, s_sol.vx_0p1um_per_1000s, exp_vx,
           s_sol.vy_0p1um_per_1000s, exp_vy, s_sol.vr_mdeg_per_1000s, exp_vr);

    assert(fabs((double)s_sol.vx_0p1um_per_1000s - exp_vx) < fabs(exp_vx) * 0.015);
    assert(fabs((double)s_sol.vy_0p1um_per_1000s - exp_vy) < fabs(exp_vy) * 0.015);
    assert(fabs((double)s_sol.vr_mdeg_per_1000s  - exp_vr) < fabs(exp_vr) * 0.05);

    /* Verify symmetric pre-shift (-R -> +R): once TRACK is armed, BIS smoothly S-curve glides to (-x0, -y0, -r0)! */
    g_bis_dsp_mode = 3u;
    g_bis_exp_flags = 0u;
    g_now_ms = 30000u; hook_bis_tick(); /* Starts velocity-limited (~1.6s for 800um) S-curve glide to -R */
    assert(s_bis_owned == 1u && s_glide_active == 1u && g_bis_dsp_mode == 1u);
    assert(s_glide_dur_ms >= 1500u && s_glide_dur_ms <= 1700u);
    uint32_t pre_dur = s_glide_dur_ms;
    g_now_ms = 30000u + pre_dur / 10u; hook_bis_tick(); /* 10% time -> S-curve easing (< 4% travel, zero jerk!) */
    assert(s_glide_active == 1u && g_bis_last_x > 0 && g_bis_last_x < 350);
    g_now_ms = 30000u + pre_dur / 2u; hook_bis_tick(); /* Halfway to -R (50% travel) */
    assert(s_glide_active == 1u && g_bis_last_x > 2500 && g_bis_last_y > 1400);
    g_now_ms = 30000u + pre_dur + 50u; hook_bis_tick(); /* Parked silently at (-x0, -y0, -r0) on R = 800 um circle! */
    assert(s_glide_active == 0u && s_bis_owned == 1u);
    int32_t pre_x = g_bis_last_x, pre_y = g_bis_last_y, pre_r = g_bis_last_r;
    int64_t pre_r2 = (int64_t)pre_x * pre_x + (int64_t)pre_y * pre_y;
    assert(pre_r2 >= 7990LL * 7990LL && pre_r2 <= 8001LL * 8001LL);
    assert(pre_x > 0 && pre_y > 0 && pre_r < 0); /* Opposite sign of (vx<0, vy<0, vr>0)! */

    /* Expected half-duration T_half ~ 800 um / 6.685 um/s ~ 119.7s -> full symmetric duration ~ 239s! */
    uint32_t est_full_s = astro_est_max_sec();
    assert(est_full_s >= 235u && est_full_s <= 245u);

    /* Simulate tracked long exposure starting seamlessly from (-x0, -y0, -r0)! */
    g_now_ms = 50000u; g_bis_exp_flags = 1u; hook_bis_tick();
    assert(s_tracking_this_exp == 1u && g_bis_dsp_mode == 1u);
    assert(g_bis_last_x == pre_x && g_bis_last_y == pre_y && g_bis_last_r == pre_r); /* Zero jump! */

    /* At t = 120s (midpoint): glides right through optical center (0, 0, 0)! */
    g_now_ms = 170000u; hook_bis_tick();
    assert(abs(g_bis_last_x) < 100 && abs(g_bis_last_y) < 100 && abs(g_bis_last_r) < 15);
    assert(s_hit_limit == 0u);

    /* At t = 230s: still tracking smoothly inside +R without hitting limit (nearly 2x old 120s limit)! */
    g_now_ms = 280000u; hook_bis_tick();
    assert(g_bis_last_x < -6000 && g_bis_last_y < -3400 && g_bis_last_r > 400);
    assert(s_hit_limit == 0u);

    /* At t = 300s: exceeds +800 um radius -> smoothly clamped to R=8000 (800 um)! */
    g_now_ms = 350000u; hook_bis_tick();
    assert(s_hit_limit == 1u);
    int64_t r2 = (int64_t)g_bis_last_x * g_bis_last_x + (int64_t)g_bis_last_y * g_bis_last_y;
    assert(r2 <= 8001LL * 8001LL);

    /* Exposure ends while still in TRACK -> smoothly S-curve glides (~3.2s for 1600um) back to -R for next shot! */
    g_bis_exp_flags = 0u; hook_bis_tick();
    assert(s_tracking_this_exp == 0u && s_glide_active == 1u && s_glide_release == 0u);
    assert(s_glide_dur_ms >= 3000u && s_glide_dur_ms <= ASTRO_GLIDE_MAX_MS);
    g_now_ms += s_glide_dur_ms + 50u; hook_bis_tick();
    assert(s_glide_active == 0u && g_bis_last_x == pre_x && g_bis_last_y == pre_y && g_bis_last_r == pre_r);

    /* Entering Playback (disp_mode==2) smoothly glides back to (0,0,0) & releases IBIS; exiting re-parks at -R! */
    g_lv_disp_mode = 2u;
    g_now_ms += 10u; hook_bis_tick();
    assert(s_glide_active == 1u && s_glide_release == 1u);
    g_now_ms += s_glide_dur_ms + 50u; hook_bis_tick();
    assert(s_bis_owned == 0u && g_bis_last_x == 0 && g_bis_last_y == 0 && g_bis_dsp_mode == 3u);
    g_lv_disp_mode = 1u;
    g_now_ms += 10u; hook_bis_tick();
    g_now_ms += s_glide_dur_ms + 50u; hook_bis_tick();
    assert(s_bis_owned == 1u && g_bis_last_x == pre_x && g_bis_last_y == pre_y && g_bis_dsp_mode == 1u);

    /* Power-Off (POFF_REASON!=0) immediately centers & releases IBIS inside live BIS task, then stops touching BIS! */
    g_poff_reason = 1u;
    g_now_ms += 10u; hook_bis_tick();
    assert(s_bis_owned == 0u && s_astro_mode == ASTRO_MODE_OFF &&
           g_bis_last_x == 0 && g_bis_last_y == 0 && g_bis_last_r == 0 && g_bis_dsp_mode == 3u);
    uint32_t pos_before = g_bis_pos_calls, mode_before = g_bis_mode_calls;
    g_now_ms += 20u; hook_bis_tick();
    assert(g_bis_pos_calls == pos_before && g_bis_mode_calls == mode_before); /* Zero BIS writes after release! */
    g_poff_reason = 0u;

    /* Re-arm TRACK & verify OFF switch glides smoothly to center */
    on_astro_mode_chg(ASTRO_MODE_TRACK);
    g_now_ms += 10u; hook_bis_tick();
    g_now_ms += s_glide_dur_ms + 50u; hook_bis_tick();
    assert(s_bis_owned == 1u && g_bis_last_x == pre_x);

    /* Switch mode to OFF -> smoothly S-curve glides back to (0,0,0) and restores stock Mode 3! */
    on_astro_mode_chg(ASTRO_MODE_OFF);
    g_now_ms += 10u; hook_bis_tick();
    assert(s_glide_active == 1u && s_glide_release == 1u);
    uint32_t off_dur = s_glide_dur_ms;
    g_now_ms += off_dur / 2u; hook_bis_tick(); /* Halfway back to center */
    assert(s_glide_active == 1u && abs(g_bis_last_x) < abs(pre_x));
    g_now_ms += off_dur / 2u + 50u; hook_bis_tick(); /* Finished glide -> (0,0,0) and restores mode 3! */
    assert(s_glide_active == 0u && s_bis_owned == 0u &&
           g_bis_last_x == 0 && g_bis_last_y == 0 && g_bis_last_r == 0 && g_bis_dsp_mode == 3u);

    /* Re-arm TRACK for overwrite guard test */
    on_astro_mode_chg(ASTRO_MODE_TRACK);
    assert(s_astro_mode == ASTRO_MODE_TRACK);

    /* Test overwrite double-confirmation guard when valid calibration already exists! */
    on_astro_mode_chg(ASTRO_MODE_AUTO_CAL);
    assert(s_astro_mode == ASTRO_MODE_TRACK && s_cal_ow_armed == 1u); /* First select warns & keeps TRACK! */
    on_astro_mode_chg(ASTRO_MODE_AUTO_CAL);
    assert(s_astro_mode == ASTRO_MODE_AUTO_CAL && s_cal_ow_armed == 0u && s_cal_state == CAL_WAIT_SHOT1);

    /* CRITICAL REGRESSION GUARD: simulate dram_sleep deinit EVEN if s_bis_owned==1 ->
     * MUST make ZERO VFP (set_pos) and ZERO DSP MMIO (set_mode) calls! */
    s_bis_owned = 1u;
    int32_t saved_vx = s_sol.vx_0p1um_per_1000s;
    int32_t saved_vy = s_sol.vy_0p1um_per_1000s;
    pos_before = g_bis_pos_calls;
    mode_before = g_bis_mode_calls;
    s1_deinit_run_all(S1_DEINIT_POWER_OFF);
    assert(g_bis_pos_calls == pos_before && g_bis_mode_calls == mode_before);
    assert(s_astro_mode == ASTRO_MODE_OFF && s_bis_owned == 0u && s_photo_h == S1_PHOTO_INVALID_HANDLE);

    s1_kv_init(0u);
    (void)s1_key_init();
    (void)s1_ui_init();
    s1_kv_set_loading_owner("ASTRO.S1P");
    s1_ui_set_loading_owner(5, "ASTRO.S1P");
    assert(plugin_init(&api) == 0);
    s1_kv_set_loading_owner(0);
    assert(s_astro_mode == ASTRO_MODE_OFF && s_cal_state == CAL_READY && s_sol.valid == 1);
    assert(s_sol.vx_0p1um_per_1000s == saved_vx && s_sol.vy_0p1um_per_1000s == saved_vy);

    free(f1);
    free(f2);
    printf("[PASS] test_dual_frame_starfield_cal_and_track (incl. symmetric -R->+R pre-shift, KV persist & smooth glide)\n");
}

/* Stress test real-sky edge cases:
 *  1. Strong urban light-pollution gradient (Y=18 zenith -> Y=92 horizon) + pitch-black bottom 35%
 *     mountain silhouette (Y=4) + hot pixels + bright streetlights (would break global median/MAD!).
 *  2. Near-Polaris wide-angle field rotation over 24s (corner shift > 4 px in opposing directions!). */
static void test_gradient_horizon_and_polaris_rot(void) {
    const uint32_t W = 1920u, H = 1280u;
    uint8_t *f1 = (uint8_t *)malloc(W * H);
    uint8_t *f2 = (uint8_t *)malloc(W * H);
    assert(f1 && f2);

    /* Case 1: Urban sky gradient + dark bottom silhouette */
    for (int frame = 0; frame < 2; ++frame) {
        uint8_t *img = (frame == 0) ? f1 : f2;
        uint32_t s = (frame == 0) ? 3003u : 4004u;
        for (uint32_t y = 0u; y < H; ++y) {
            for (uint32_t x = 0u; x < W; ++x) {
                s = s * 1664525u + 1013904223u;
                uint32_t noise = (s >> 24) % 4u;
                if (y >= (H * 65u) / 100u) {
                    img[y * W + x] = (uint8_t)(3u + (noise & 1u)); /* Dark mountain silhouette */
                } else {
                    /* Sky gradient: 18 at top -> 92 near horizon */
                    uint32_t sky = 18u + (y * 74u) / ((H * 65u) / 100u);
                    img[y * W + x] = (uint8_t)(sky + noise);
                }
            }
        }
        /* Stationary hot pixels & bright streetlights */
        for (int k = 0; k < 12; ++k) {
            img[(200u + (uint32_t)(k * 47)) * W + (260u + (uint32_t)(k * 113))] = 250u;
        }
        for (int b = 0; b < 3; ++b) {
            int bx = 420 + b * 480, by = 780;
            for (int dy = -14; dy <= 14; ++dy)
                for (int dx = -14; dx <= 14; ++dx)
                    if (dx * dx + dy * dy <= 196)
                        img[(by + dy) * (int)W + (bx + dx)] = 240u;
        }
    }

    const double sky_stars[8][3] = {
        { -1900, -1350, 125 }, { -1100, -900, 110 }, {  -300, -1200, 130 }, {  700, -1300, 115 },
        {  1650,  -950, 120 }, { -1500, -150, 115 }, {   150,  -200, 135 }, { 1450,  -100, 125 },
    };
    const double dt_s = 15.0;
    const double gt_du = -9.6, gt_dv = +5.4;
    for (int i = 0; i < 8; ++i) {
        double u1 = sky_stars[i][0], v1 = sky_stars[i][1], amp = sky_stars[i][2];
        double u2 = u1 + gt_du, v2 = v1 + gt_dv;
        render_gaussian_star(f1, W, H, (u1 + 3000.0) * W / 6000.0, (v1 + 2000.0) * H / 4000.0, amp, 1.15);
        render_gaussian_star(f2, W, H, (u2 + 3000.0) * W / 6000.0, (v2 + 2000.0) * H / 4000.0, amp, 1.15);
    }

    AstroStar st1[ASTRO_MAX_STARS], st2[ASTRO_MAX_STARS];
    uint16_t n1 = astro_extract_stars_luma(f1, W, H, W, st1);
    uint16_t n2 = astro_extract_stars_luma(f2, W, H, W, st2);
    assert(n1 == 8u && n2 == 8u); /* All 8 sky stars found; 0 hot pixels & 0 streetlights leaked! */

    AstroSolution sol;
    assert(astro_solve_rigid_motion(st1, n1, st2, n2, (uint32_t)(dt_s * 1000.0), &sol) == 1);
    double exp_vx = -(gt_du * 59.4) / dt_s * 1000.0;
    double exp_vy = +(gt_dv * 59.4) / dt_s * 1000.0;
    assert(sol.inliers == 8u);
    assert(fabs((double)sol.vx_0p1um_per_1000s - exp_vx) < fabs(exp_vx) * 0.02);
    assert(fabs((double)sol.vy_0p1um_per_1000s - exp_vy) < fabs(exp_vy) * 0.02);

    /* Case 2: Near-Polaris pure field rotation (+0.100 deg CW over 24s, corner arc ~ 4.4 px!) */
    const double pol_stars[10][2] = {
        { -2100, -1400 }, { -1200, -1300 }, {  200, -1450 }, { 1950, -1350 }, { -2050,  200 },
        {  2000,   300 }, { -1950,  1400 }, { -600,  1350 }, {  900,  1400 }, {  2100, 1300 },
    };
    const double pol_dt_s = 24.0;
    const double pol_dth_deg = +0.100; /* +4.167 mdeg/s (Earth sidereal rate at celestial pole!) */
    const double pol_rad = pol_dth_deg * 3.141592653589793 / 180.0;
    for (int i = 0; i < 10; ++i) {
        double u1 = pol_stars[i][0], v1 = pol_stars[i][1];
        double u2 = u1 * cos(pol_rad) - v1 * sin(pol_rad) + 1.5;
        double v2 = u1 * sin(pol_rad) + v1 * cos(pol_rad) - 1.0;
        st1[i].u_q8 = (int32_t)llround(u1 * 256.0);
        st1[i].v_q8 = (int32_t)llround(v1 * 256.0);
        st1[i].flux = 1000u;
        st2[i].u_q8 = (int32_t)llround(u2 * 256.0);
        st2[i].v_q8 = (int32_t)llround(v2 * 256.0);
        st2[i].flux = 1000u;
    }
    assert(astro_solve_rigid_motion(st1, 10u, st2, 10u, (uint32_t)(pol_dt_s * 1000.0), &sol) == 1);
    double exp_vr = +(pol_dth_deg * 1000.0) / pol_dt_s * 1000.0;
    assert(sol.inliers >= 8u && sol.roll_valid == 1u);
    assert(fabs((double)sol.vr_mdeg_per_1000s - exp_vr) < fabs(exp_vr) * 0.03);

    free(f1);
    free(f2);
    printf("[PASS] test_gradient_horizon_and_polaris_rot (inliers=%u, vr=%d exp %.0f)\n",
           (unsigned)sol.inliers, sol.vr_mdeg_per_1000s, exp_vr);
}

static void test_non_3x2_aspect_crop_isotropy(void) {
    /* Verify isotropic sensor-crop normalization on 16:9 (1920x1080) & 1:1 (1440x1440):
     * physical star drift (+8.0, +6.0) sensor px + +0.080 deg CW roll over 15s MUST yield
     * identical (vx, vy, vr) without aspect-stretching distortion on the cropped axis! */
    const double dt_s = 15.0;
    const double gt_du = +8.0, gt_dv = +6.0, gt_dth_deg = +0.080;
    const double gt_rad = gt_dth_deg * 3.141592653589793 / 180.0;
    const double exp_vx = -(gt_du * 59.4) / dt_s * 1000.0;
    const double exp_vy = +(gt_dv * 59.4) / dt_s * 1000.0;
    const double exp_vr = +(gt_dth_deg * 1000.0) / dt_s * 1000.0;

    static const uint32_t dims[2][2] = { { 1920u, 1080u }, { 1440u, 1440u } };
    const double stars[6][2] = {
        { -1200, -1000 }, { 1100, -950 }, { -1150, 900 },
        {  1250,   850 }, {  150, -900 }, {  -200, 950 },
    };
    for (int ci = 0; ci < 2; ++ci) {
        uint32_t W = dims[ci][0], H = dims[ci][1];
        double sens_per_img = (W * 2u >= H * 3u) ? (6000.0 / (double)W) : (4000.0 / (double)H);
        uint8_t *f1 = (uint8_t *)malloc((size_t)W * H);
        uint8_t *f2 = (uint8_t *)malloc((size_t)W * H);
        assert(f1 && f2);
        memset(f1, 14, (size_t)W * H);
        memset(f2, 14, (size_t)W * H);
        for (int i = 0; i < 6; ++i) {
            double u1 = stars[i][0], v1 = stars[i][1];
            double u2 = u1 * cos(gt_rad) - v1 * sin(gt_rad) + gt_du;
            double v2 = u1 * sin(gt_rad) + v1 * cos(gt_rad) + gt_dv;
            render_gaussian_star(f1, W, H, (double)W * 0.5 + u1 / sens_per_img, (double)H * 0.5 + v1 / sens_per_img, 140.0, 1.35);
            render_gaussian_star(f2, W, H, (double)W * 0.5 + u2 / sens_per_img, (double)H * 0.5 + v2 / sens_per_img, 140.0, 1.35);
        }
        AstroStar st1[ASTRO_MAX_STARS], st2[ASTRO_MAX_STARS];
        uint16_t n1 = astro_extract_stars_luma(f1, W, H, W, st1);
        uint16_t n2 = astro_extract_stars_luma(f2, W, H, W, st2);
        assert(n1 == 6u && n2 == 6u);
        AstroSolution sol;
        assert(astro_solve_rigid_motion(st1, n1, st2, n2, (uint32_t)(dt_s * 1000.0), &sol) == 1);
        assert(sol.valid == 1 && sol.inliers == 6u && sol.roll_valid == 1u);
        assert(fabs((double)sol.vx_0p1um_per_1000s - exp_vx) < fabs(exp_vx) * 0.03);
        assert(fabs((double)sol.vy_0p1um_per_1000s - exp_vy) < fabs(exp_vy) * 0.03);
        assert(fabs((double)sol.vr_mdeg_per_1000s - exp_vr) < fabs(exp_vr) * 0.05);
        free(f1);
        free(f2);
    }
    printf("[PASS] test_non_3x2_aspect_crop_isotropy (16:9 1920x1080 & 1:1 1440x1440 exact isotropic scale)\n");
}

int main(void) {
    test_dual_frame_starfield_cal_and_track();
    test_gradient_horizon_and_polaris_rot();
    test_non_3x2_aspect_crop_isotropy();
    printf("[ALL ASTRO.S1P HOST TESTS PASSED]\n");
    return 0;
}
