/* Host-side End-to-End Test Suite for TOOLS.S1P (Power-Off Shutter Curtain + Merged Float). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"
#include "s1_hook.h"

/* Include TOOLS.S1P directly in S1_HOST_TEST mode */
#include "tools_plugin.c"

extern void s1_kv_host_set_io(
    int (*rd)(const char *path, uint8_t *buf, uint32_t max_len, uint32_t *out_len),
    int (*wr)(const char *path, const uint8_t *buf, uint32_t len));
extern int  s1_ui_init(void);
extern void s1_ui_set_loading_owner(int32_t slot, const char *file_name);
extern const S1UiRuntimeState *s1_ui_get_state(void);
extern uint16_t s1_ui_get_active_items(const S1UiItem **out_ptrs, uint16_t max_ptrs);
extern uint16_t s1_ui_get_active_cursor(void);

/* ========================= Mock Hardware State ========================= */
static uint8_t  g_kv_a[S1_KV_WIRE_BUF_BYTES];
static uint32_t g_kv_a_len = 0u;
static uint8_t  g_kv_b[S1_KV_WIRE_BUF_BYTES];
static uint32_t g_kv_b_len = 0u;

static int kv_rd(const char *path, uint8_t *buf, uint32_t max_len, uint32_t *out_len) {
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
static int kv_wr(const char *path, const uint8_t *buf, uint32_t len) {
    if (len > S1_KV_WIRE_BUF_BYTES) return -1;
    if (strstr(path, "S1_UD_A.BIN")) { memcpy(g_kv_a, buf, len); g_kv_a_len = len; return 0; }
    if (strstr(path, "S1_UD_B.BIN")) { memcpy(g_kv_b, buf, len); g_kv_b_len = len; return 0; }
    return -1;
}

static uint32_t g_now_ms         = 100u;
static uint32_t g_poff_reason    = SHTO_POFF_SWITCH;
static uint32_t g_low_batt_flag  = 0u;
static uint16_t g_batt_adc       = 820u;
static uint16_t g_ac_dc_adc      = 0u;
static uint16_t g_grip_adc       = 0u;
static uint16_t g_eep_t1         = 512u;
static uint16_t g_eep_dt         = 768u;
static uint16_t g_eep_sim        = 0u;
static uint16_t g_eep_flags      = 0x000Fu;
static int16_t  g_eep_t2_off     = -200;
static uint32_t g_mshut_invalid  = 0u;
static uint32_t g_mshut_err      = 0u;
static uint32_t g_mshut_disabled = 0u;
static uint32_t g_mshut_lockout  = 0u;
static uint32_t g_rec_state      = 0u;
static uint32_t g_ev_type        = SHTO_EV_SENTINEL;
static uint16_t g_ev_err         = 0u;
static S1MshutSlot g_slots[SHTO_MSHUT_SLOT_COUNT];

static uint32_t g_sw0 = 0u, g_sw1 = 0u, g_sw2 = 0u, g_is_open = 1u;
static uint32_t g_s1_calls = 0u, g_s2_calls = 0u, g_emerg_calls = 0u, g_leaf_calls = 0u;
static S1MshutStage1Arg g_last_s1;
static S1MshutStage2Arg g_last_s2;
static int g_sim_s1_fail_ev8 = 0;
static int g_sim_s2_timeout  = 0;
static int g_sim_bad_fp      = 0;

static uint16_t shto_rd_u16(uint32_t va) {
    if (va == S1_SITE_POFF_S4_BL || va == S1_SITE_POFF_S6_BL) return g_sim_bad_fp ? 0x0000u : 0xF000u;
    if (va == S1_SITE_POFF_S4_BL + 2u || va == S1_SITE_POFF_S6_BL + 2u) return 0xF800u;
    if (va == S1_FW_MSHUT_INVALID_GET)      return SHTO_FP_INV_GET_HW0;
    if (va == S1_FW_MSHUT_INVALID_GET + 2u) return SHTO_FP_INV_GET_HW1;
    if (va == S1_FW_MSHUT_EMIT)             return SHTO_FP_EMIT_HW0;
    if (va == S1_FW_MSHUT_EMIT + 2u)        return SHTO_FP_EMIT_HW1;
    if (va == S1_FW_MSHUT_STAGE1)           return SHTO_FP_STAGE1_HW0;
    if (va == S1_FW_MSHUT_STAGE1 + 2u)      return SHTO_FP_STAGE1_HW1;
    if (va == S1_FW_MSHUT_STAGE2)           return SHTO_FP_STAGE2_HW0;
    if (va == S1_FW_MSHUT_STAGE2 + 2u)      return SHTO_FP_STAGE2_HW1;
    if (va == S1_FW_MSHUT_EMERG_STOP)       return SHTO_FP_EMERG_HW0;
    if (va == S1_FW_MSHUT_EMERG_STOP + 2u)  return SHTO_FP_EMERG_HW1;
    if (va == S1_FW_MSHUT_EMERG_LEAF)       return SHTO_FP_EMERG_LEAF_HW0;
    if (va == S1_FW_MSHUT_EMERG_LEAF + 2u)  return SHTO_FP_EMERG_LEAF_HW1;
    if (va == S1_VA_BATT_ADC_U16)           return g_batt_adc;
    if (va == S1_VA_AC_DC_ADC_U16)          return g_ac_dc_adc;
    if (va == S1_VA_GRIP_BATT_ADC_U16)      return g_grip_adc;
    if (va == S1_VA_EEP_MSHUT_T1_U16)       return g_eep_t1;
    if (va == S1_VA_EEP_MSHUT_DT_U16)       return g_eep_dt;
    if (va == S1_VA_EEP_MSHUT_SIM_U16)      return g_eep_sim;
    if (va == S1_VA_EEP_MSHUT_FLAGS_U16)    return g_eep_flags;
    if (va == S1_VA_MSHUT_EV_ERR_U16)       return g_ev_err;
    return 0u;
}
static int16_t  shto_rd_s16(uint32_t va) { return (va == S1_VA_EEP_MSHUT_T2_OFF_S16) ? g_eep_t2_off : 0; }
static uint32_t shto_rd_u32(uint32_t va) {
    if (va == S1_VA_POFF_REASON_U32)    return g_poff_reason;
    if (va == S1_VA_LOW_BATT_FLAG_U32)  return g_low_batt_flag;
    if (va == S1_VA_MSHUT_INVALID_U32)  return g_mshut_invalid;
    if (va == S1_VA_MSHUT_ERR_U32)      return g_mshut_err;
    if (va == S1_VA_MSHUT_DISABLED_U32) return g_mshut_disabled;
    if (va == S1_VA_MSHUT_LOCKOUT_U32)  return g_mshut_lockout;
    if (va == S1_VA_MSHUT_EV_TYPE_U32)  return g_ev_type;
    if (va == S1_RAM_REC_STATE)         return g_rec_state;
    if (va >= S1_VA_MSHUT_SLOTS_BASE && va < S1_VA_MSHUT_SLOTS_BASE + sizeof(g_slots)) {
        uint32_t off = va - S1_VA_MSHUT_SLOTS_BASE;
        uint32_t idx = off / (uint32_t)sizeof(S1MshutSlot);
        uint32_t rem = off % (uint32_t)sizeof(S1MshutSlot);
        if (rem == 0u) return g_slots[idx].fn;
        if (rem == 4u) return g_slots[idx].active;
    }
    return 0u;
}
static void shto_wr_u16(uint32_t va, uint16_t v) { if (va == S1_VA_MSHUT_EV_ERR_U16) g_ev_err = v; }
static void shto_wr_u32(uint32_t va, uint32_t v) { if (va == S1_VA_MSHUT_EV_TYPE_U32) g_ev_type = v; }
static void shto_dmb(void) {}
static uint32_t shto_now_ms(void) { return g_now_ms; }
static void shto_delay_ms(uint32_t ms) { g_now_ms += ms; }
static void shto_call_stage1(const S1MshutStage1Arg *a) {
    g_s1_calls++;
    g_last_s1 = *a;
    if (g_sim_s1_fail_ev8) {
        g_ev_type = 8u;
        g_ev_err  = 0x0303u;
    } else {
        g_ev_type = 3u;
    }
}
static void shto_call_stage2(const S1MshutStage2Arg *a) {
    g_s2_calls++;
    g_last_s2 = *a;
    if (g_sim_s2_timeout) {
        g_slots[0].fn = 0x002D74BBu;
        g_slots[0].active = 1u;
    } else {
        g_sw0 = 1u; g_sw1 = 0u; g_sw2 = 1u; g_is_open = 0u;
    }
}
static void shto_call_pi_on(void)      {}
static void shto_call_pi_off(void)     {}
static uint32_t shto_call_sw0(void)    { return g_sw0; }
static uint32_t shto_call_sw1(void)    { return g_sw1; }
static uint32_t shto_call_sw2(void)    { return g_sw2; }
static uint32_t shto_call_is_open(void){ return g_is_open; }
static void shto_call_emerg_stop(void) { g_emerg_calls++; g_mshut_lockout = 1u; g_slots[0].active = 0u; }
static void shto_call_mg_all_off(void) {}
static void shto_call_motor_off(void)  {}
static void shto_call_motor_v(uint32_t v) { (void)v; }
static void shto_call_mg_hw(uint32_t c, uint32_t e) { (void)c; (void)e; }
static void shto_call_emerg_leaf(void) { g_leaf_calls++; }
static void shto_call_motor_hw(uint32_t m) { (void)m; }
static void shto_call_motorv_lo_a(void) {}
static void shto_call_motorv_lo_b(void) {}

static int mock_hook_bl(uint32_t addr, void *rep, S1HookId *out_id, void **next_slot) {
    (void)addr; (void)rep;
    if (out_id) *out_id = 1;
    if (next_slot) *next_slot = 0;
    return S1_HOOK_OK;
}
static int mock_hook_remove(S1HookId id) { (void)id; return S1_HOOK_OK; }

static void reset_hw(void) {
    g_now_ms = 100u; g_poff_reason = SHTO_POFF_SWITCH; g_low_batt_flag = 0u;
    g_batt_adc = 820u; g_ac_dc_adc = 0u; g_grip_adc = 0u;
    g_eep_t1 = 512u; g_eep_dt = 768u; g_eep_sim = 0u; g_eep_flags = 0x000Fu; g_eep_t2_off = -200;
    g_mshut_invalid = 0u; g_mshut_err = 0u; g_mshut_disabled = 0u; g_mshut_lockout = 0u;
    g_rec_state = 0u; g_ev_type = SHTO_EV_SENTINEL; g_ev_err = 0u;
    memset(g_slots, 0, sizeof(g_slots));
    g_sw0 = 0u; g_sw1 = 0u; g_sw2 = 0u; g_is_open = 1u;
    g_s1_calls = 0u; g_s2_calls = 0u; g_emerg_calls = 0u; g_leaf_calls = 0u;
    g_sim_s1_fail_ev8 = 0; g_sim_s2_timeout = 0; g_sim_bad_fp = 0;
}

static void boot_tools(S1SdkApi *api) {
    memset(api, 0, sizeof(*api));
    api->abi_major          = 2u;
    api->abi_minor          = 4u;
    api->struct_size        = (uint32_t)sizeof(*api);
    api->hook_bl            = mock_hook_bl;
    api->hook_remove        = mock_hook_remove;
    api->ui_register_plugin = s1_ui_register_plugin;
    api->ui_show_toast      = s1_ui_show_toast;
    api->ui_invalidate      = s1_ui_invalidate;
    api->ui_open_text_input = s1_ui_open_text_input;
    api->kv_open_self       = s1_kv_open_self;
    api->kv_get_blob        = s1_kv_get_blob;
    api->kv_set_blob        = s1_kv_set_blob;
    api->kv_flush           = s1_kv_flush;
    api->deinit_register    = s1_deinit_register;
    api->sched_add_timer    = s1_sched_add_timer;
    api->sched_del_timer    = s1_sched_del_timer;
    api->key_get_screen_state = s1_key_get_screen_state;
    api->key_set_virtual    = s1_key_set_virtual;
    api->key_is_phys_held   = s1_key_is_phys_held;
    api->ui_register_lv_hud = s1_ui_register_lv_hud;

    (void)s1_sched_init();
    s1_kv_host_set_io(kv_rd, kv_wr);
    s1_kv_init(0u);
    s1_kv_set_loading_owner("TOOLS.S1P");
    (void)s1_key_init();
    (void)s1_ui_init();
    s1_ui_set_loading_owner(2, "TOOLS.S1P");
    assert(plugin_init(api) == 0);
}

static void test_shutoff_state_machine_and_guards(void) {
    g_kv_a_len = 0u; g_kv_b_len = 0u;
    reset_hw();
    S1SdkApi api;
    boot_tools(&api);

    /* 1. Default OFF: power-off passes straight through with 0 MSHUT calls */
    assert(s_shto_fp_ok == 1u && s_shto_mode == SHTO_MODE_OFF && s_shto_state == SHTO_ST_OFF);
    (void)hook_poff_s4(0, 0, 0, 0);
    assert(g_s1_calls == 0u && g_s2_calls == 0u);

    /* 2. Arm ONCE -> reject unsafe reasons (AutoOff 0x02, LowBatt 0x04, ForcedS6 0x40) WITHOUT disarming! */
    on_shto_mode_chg(SHTO_MODE_ONCE);
    assert(s_shto_state == SHTO_ST_ARMED_ONCE);
    g_poff_reason = SHTO_POFF_AUTO_OFF;
    (void)hook_poff_s4(0, 0, 0, 0);
    assert(s_shto_diag.last_rc == SHTO_RC_SKIP_AUTO_OFF && s_shto_state == SHTO_ST_ARMED_ONCE);
    g_poff_reason = 0x04u;
    (void)hook_poff_s4(0, 0, 0, 0);
    assert(s_shto_diag.last_rc == SHTO_RC_SKIP_REASON && s_shto_state == SHTO_ST_ARMED_ONCE);
    g_poff_reason = 0x41u; /* Forced S6 */
    (void)hook_poff_s6(0, 0, 0, 0);
    assert(s_shto_diag.last_rc == SHTO_RC_SKIP_REASON && s_shto_state == SHTO_ST_ARMED_ONCE);

    /* 3. Low battery refuses close; AC/DC coupler (>963) permits close! */
    g_poff_reason = SHTO_POFF_SWITCH;
    g_batt_adc = 620u;
    (void)hook_poff_s4(0, 0, 0, 0);
    assert(s_shto_diag.last_rc == SHTO_RC_SKIP_LOW_BATT && g_s1_calls == 0u);

    g_ac_dc_adc = 980u;
    (void)hook_poff_s4(0, 0, 0, 0);
    assert(s_shto_diag.last_rc == SHTO_RC_CLOSED_OK && g_s1_calls == 1u && g_s2_calls == 1u);
    assert(g_last_s1.cb_thumb == 0u && g_last_s1.actuate_hw == 1u && g_last_s1.efcs_pre == 1u);
    assert(g_last_s2.t1_us == 512u && g_last_s2.t2_us == (uint32_t)(512 + 768 + 100 - 200) && g_last_s2.mode == 2u);
    /* ONCE auto-consumes back to OFF! */
    assert(s_shto_mode == SHTO_MODE_OFF && s_shto_state == SHTO_ST_OFF);

    /* 4. ALWAYS mode: persists across reboot, blocks double-fire between S4 & S6! */
    reset_hw();
    s1_ui_open_menu();
    on_shto_mode_chg(SHTO_MODE_ALWAYS);
    s1_ui_close(); /* Saves KV! */

    boot_tools(&api);
    assert(s_shto_mode == SHTO_MODE_ALWAYS && s_shto_state == SHTO_ST_ARMED_ALWAYS);
    (void)hook_poff_s4(0, 0, 0, 0);
    (void)hook_poff_s6(0, 0, 0, 0);
    assert(g_s1_calls == 1u && g_s2_calls == 1u && s_shto_state == SHTO_ST_DONE_ALWAYS);

    /* 5. Emergency cutoff on Stage 1 ev=8 error & Stage 2 timeout */
    reset_hw();
    g_sim_s1_fail_ev8 = 1;
    on_shto_mode_chg(SHTO_MODE_ONCE);
    (void)hook_poff_s4(0, 0, 0, 0);
    assert(s_shto_diag.last_rc == SHTO_RC_ERR_MSHUT && g_emerg_calls == 1u && g_leaf_calls == 1u);

    reset_hw();
    g_sim_s2_timeout = 1;
    on_shto_mode_chg(SHTO_MODE_ONCE);
    (void)hook_poff_s4(0, 0, 0, 0);
    assert(s_shto_diag.last_rc == SHTO_RC_ERR_TIMEOUT && g_emerg_calls == 1u && g_leaf_calls == 1u);

    s1_deinit_run_all(S1_DEINIT_POWER_OFF);
    assert(s_shto_state == SHTO_ST_DEINIT);

    printf("[PASS] test_shutoff_state_machine_and_guards\n");
}

static void test_merged_float_hotkey(void) {
    g_kv_a_len = 0u; g_kv_b_len = 0u;
    reset_hw();

    (void)s1_sched_init();
    s1_kv_host_set_io(kv_rd, kv_wr);
    s1_kv_init(0u);
    (void)s1_key_init();
    (void)s1_ui_init();

    /* Register mock LUT (Slot 0, default_float_en=1, EXPOSE) + TOOLS (Slot 1, EXPOSE) */
    static int32_t lut_en = 1;
    static const S1UiItem lut_flt[] = {
        { .label = "LUT 开关", .type = S1_UI_TOGGLE, .u.toggle = { &lut_en, 0 } },
    };
    static const S1UiPluginDesc lut_desc = {
        .tab_title = "LUT", .main_items = lut_flt, .main_count = 1u,
        .float_items = lut_flt, .float_count = 1u,
        .default_hotkey = S1_UI_HOTKEY_EXPOSE, .default_float_en = 1u,
    };
    static const S1UiPluginDesc tools_desc_flt = {
        .tab_title = "TOOLS", .main_items = s_tools_menu_items, .main_count = 4u,
        .float_items = s_tools_float_items, .float_count = 4u,
        .default_hotkey = S1_UI_HOTKEY_EXPOSE, .default_float_en = 1u,
    };
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(s1_ui_register_plugin(&lut_desc) == 0);
    s1_ui_set_loading_owner(1, "TOOLS.S1P");
    assert(s1_ui_register_plugin(&tools_desc_flt) == 1);

    /* Simulate long-press on EXPOSE (b0=0x02000000, held 600ms) -> opens ONE merged float with LUT[0] then TOOLS[0..3]! */
    uint32_t pkt[22];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x02000000u; pkt[1] = 0x02000000u;
    s1_key_process_packet(pkt, 100u, S1_KEY_SCOPE_LIVEVIEW);
    s1_key_process_packet(pkt, 700u, S1_KEY_SCOPE_LIVEVIEW);

    const S1UiRuntimeState *st = s1_ui_get_state();
    assert(st->mode == S1_UI_MODE_FLOAT);
    const S1UiItem *items[8];
    uint16_t cnt = s1_ui_get_active_items(items, 8u);
    assert(cnt == 5u);
    assert(items[0] == &lut_flt[0]);
    assert(items[1] == &s_tools_float_items[0]);
    assert(items[2] == &s_tools_float_items[1]);
    assert(items[3] == &s_tools_float_items[2]);
    assert(items[4] == &s_tools_float_items[3]);
    assert(st->active_float_idx == 0u); /* Hovering item 0 -> LUT */

    /* Release EXPOSE then press RIGHT (b0=0x00000002) -> moves to item 1, active_float_idx switches to TOOLS (1)! */
    pkt[0] = 0u; pkt[1] = 0u;
    s1_key_process_packet(pkt, 710u, S1_KEY_SCOPE_LIVEVIEW);
    pkt[0] = 0x00000002u; pkt[1] = 0x00000002u;
    s1_key_process_packet(pkt, 720u, S1_KEY_SCOPE_LIVEVIEW);
    assert(s1_ui_get_active_cursor() == 1u);
    assert(st->active_float_idx == 1u);

    printf("[PASS] test_merged_float_hotkey\n");
}

/* ========================= Trap Focus Comprehensive Host Tests ========================= */
#define TF_TEST_W 320u
#define TF_TEST_H 240u
static uint8_t g_tf_y_blur[TF_TEST_W * TF_TEST_H];
static uint8_t g_tf_y_mid[TF_TEST_W * TF_TEST_H];
static uint8_t g_tf_y_sharp[TF_TEST_W * TF_TEST_H];
static uint8_t g_tf_y_dark_noisy[TF_TEST_W * TF_TEST_H];

static void tf_build_test_frames(void) {
    /* 1. Out-of-focus smooth gradient (low sharpness) */
    for (uint32_t y = 0u; y < TF_TEST_H; ++y)
        for (uint32_t x = 0u; x < TF_TEST_W; ++x)
            g_tf_y_blur[y * TF_TEST_W + x] = (uint8_t)(80u + (x * 40u) / TF_TEST_W);

    /* 2. Soft/moderate background texture (for Intrusion mode baseline test) */
    for (uint32_t y = 0u; y < TF_TEST_H; ++y)
        for (uint32_t x = 0u; x < TF_TEST_W; ++x)
            g_tf_y_mid[y * TF_TEST_W + x] = (uint8_t)(100u + (((x / 8u) ^ (y / 8u)) & 1u ? 32u : 0u));

    /* 3. Crisp in-focus high-contrast bars inside focus box */
    for (uint32_t y = 0u; y < TF_TEST_H; ++y)
        for (uint32_t x = 0u; x < TF_TEST_W; ++x)
            g_tf_y_sharp[y * TF_TEST_W + x] = (((x / 4u) ^ (y / 4u)) & 1u) ? 235u : 20u;

    /* 4. Dark high-ISO speckle noise (single-pixel +-10 jitter on flat dark background -> MUST NOT trigger!) */
    uint32_t seed = 0x12345678u;
    for (uint32_t i = 0u; i < TF_TEST_W * TF_TEST_H; ++i) {
        seed = seed * 1664525u + 1013904223u;
        int32_t n = (int32_t)((seed >> 24) % 21u) - 10;
        int32_t v = 24 + n;
        if (v < 0) v = 0;
        g_tf_y_dark_noisy[i] = (uint8_t)v;
    }
}

static void tf_init_mock(TfMockHw *m) {
    memset(m, 0, sizeof(*m));
    m->now_ms        = 1000u;
    m->screen_state  = S1_KEY_SCOPE_LIVEVIEW;
    m->raw_drive     = 2u; /* Single (verified 0x004AB642: raw=2, log=0) */
    m->logical_drive = 0u;
    m->focus_mode    = 3u; /* Official 0x02906DC8+5 (0x0059B844): 3=MF, 4=AF-S, 5=AF-C, 6=AF-F */
    m->mf_offcenter  = 1u; /* 0x02904D67: 0=centered (160,120), 1=off-center */
    m->box_sel       = 0u;
    m->box_mf[0]     = 160u; m->box_mf[1]    = 120u; /* cx=160, cy=120, w=64, h=48 -> 400..600 permille */
    m->box_mf[2]     = 64u;  m->box_mf[3]    = 48u;
    m->box_1area[0]  = 160u; m->box_1area[1] = 120u;
    m->box_1area[2]  = 64u;  m->box_1area[3] = 48u;
    m->box320[0]     = 160u; m->box320[1]    = 120u;
    m->box320[2]     = 64u;  m->box320[3]    = 48u;
    m->y_buf         = g_tf_y_blur;
    m->y_stride      = TF_TEST_W;
    m->frame_w       = TF_TEST_W;
    m->frame_h       = TF_TEST_H;
}

static void tf_step(TfMockHw *m, uint32_t dt_ms) {
    m->now_ms += dt_ms;
    tf_tick(0);
}

static void test_trapfocus_gates_and_sharpness(void) {
    tf_build_test_frames();
    g_kv_a_len = 0u; g_kv_b_len = 0u;
    reset_hw();
    TfMockHw m;
    tf_init_mock(&m);
    s_tf_mock = &m;

    S1SdkApi api;
    boot_tools(&api);

    /* Verify sharpness ranking: blur < dark_noisy < sharp */
    uint16_t sc_blur = 0u, sc_noise = 0u, sc_sharp = 0u;
    m.y_buf = g_tf_y_blur;       assert(tf_eval_roi_sharpness(400, 400, 600, 600, &sc_blur) == 1);
    m.y_buf = g_tf_y_dark_noisy; assert(tf_eval_roi_sharpness(400, 400, 600, 600, &sc_noise) == 1);
    m.y_buf = g_tf_y_sharp;      assert(tf_eval_roi_sharpness(400, 400, 600, 600, &sc_sharp) == 1);
    assert(sc_blur < 50u);
    assert(sc_noise < 150u);
    assert(sc_sharp >= 750u);

    /* Master switch OFF -> gates fail */
    assert(s_tf_enabled == 0);
    assert(tf_gates_ready(0) == 0);

    /* Enable Trap Focus -> check ALL safety gates */
    on_tf_enabled_chg(1);
    TfDriveKind drv = TF_DRIVE_BLOCKED;
    assert(tf_gates_ready(&drv) == 1 && drv == TF_DRIVE_SINGLE);

    /* Drive Dial (verified 0x004AB642): Single(2/0), Burst I(0/1), Burst II(7/11) allowed;
     * 6K(5/9, 6/10), PostFocus(3/3), Self(4/5), Interval(1/2) blocked! */
    m.raw_drive = 0u; m.logical_drive = 1u;  assert(tf_gates_ready(&drv) == 1 && drv == TF_DRIVE_BURST);
    m.raw_drive = 7u; m.logical_drive = 11u; assert(tf_gates_ready(&drv) == 1 && drv == TF_DRIVE_BURST);
    m.raw_drive = 5u; m.logical_drive = 9u;  assert(tf_gates_ready(&drv) == 0);
    m.raw_drive = 6u; m.logical_drive = 10u; assert(tf_gates_ready(&drv) == 0);
    m.raw_drive = 3u; m.logical_drive = 3u;  assert(tf_gates_ready(&drv) == 0);
    m.raw_drive = 4u; m.logical_drive = 5u;  assert(tf_gates_ready(&drv) == 0);
    m.raw_drive = 1u; m.logical_drive = 2u;  assert(tf_gates_ready(&drv) == 0);
    m.raw_drive = 2u; m.logical_drive = 0u;

    /* Official effective MF detection (0x0059B844 -> 0x02906DC8+5: 3 == MF, 4=AFS, 5=AFC, 6=AFF): */
    m.focus_mode = 4u; assert(tf_gates_ready(0) == 0); /* AF-S */
    m.focus_mode = 5u; assert(tf_gates_ready(0) == 0); /* AF-C */
    m.focus_mode = 6u; assert(tf_gates_ready(0) == 0); /* AF-F */
    m.focus_mode = 3u; assert(tf_gates_ready(0) == 1); /* Effective MF */

    /* Video / REC / Bulb / MF Assist / Playback all blocked */
    m.rec_mode = 39u;     assert(tf_gates_ready(0) == 0); m.rec_mode = 0u;
    m.rec_busy = 1u;      assert(tf_gates_ready(0) == 0); m.rec_busy = 0u;
    m.bulb_b = 1u; m.bulb_a = 0u; assert(tf_gates_ready(0) == 0); m.bulb_b = 0u;
    m.mf_assist_a = 1u;   assert(tf_gates_ready(0) == 0); m.mf_assist_a = 0u;
    m.screen_state = S1_KEY_SCOPE_PLAYBACK; assert(tf_gates_ready(0) == 0);
    m.screen_state = S1_KEY_SCOPE_LIVEVIEW;

    /* Focus box sync tracks +0xEEA..+0xEF0 (MF box cx,cy,w,h in 320x240 -> permille) including move, resize, & recenter! */
    m.y_buf = g_tf_y_blur;
    tf_step(&m, 16u);
    S1UiLvHudBox hud;
    assert(s1_ui_query_lv_hud(&hud) == 1);
    assert(hud.x1_permille == 400 && hud.y1_permille == 400 && hud.x2_permille == 600 && hud.y2_permille == 600);
    assert(hud.state == S1_LV_HUD_ST_IDLE);

    /* Move & shrink MF focus box to upper-left (cx=80, cy=60, w=32, h=24 -> x=200..300, y=200..300) */
    m.box_mf[0] = 80u; m.box_mf[1] = 60u; m.box_mf[2] = 32u; m.box_mf[3] = 24u;
    tf_step(&m, 16u);
    assert(s1_ui_query_lv_hud(&hud) == 1);
    assert(hud.x1_permille == 200 && hud.y1_permille == 200 && hud.x2_permille == 300 && hud.y2_permille == 300);

    /* Joystick center-click recenter (0x02904D67 == 0) immediately snaps back to center keeping live resized w/h! */
    m.mf_offcenter = 0u;
    tf_step(&m, 16u);
    assert(s1_ui_query_lv_hud(&hud) == 1);
    assert(hud.x1_permille == 450 && hud.y1_permille == 450 && hud.x2_permille == 550 && hud.y2_permille == 550);
    m.mf_offcenter = 1u;

    /* Switch to AF-S -> HUD immediately disappears! */
    m.focus_mode = 4u;
    tf_step(&m, 16u);
    assert(s1_ui_query_lv_hud(&hud) == 0);
    m.focus_mode = 3u;

    printf("[PASS] test_trapfocus_gates_and_sharpness\n");
}

static void test_trapfocus_single_burst_intrusion_and_persist(void) {
    tf_build_test_frames();
    g_kv_a_len = 0u; g_kv_b_len = 0u;
    reset_hw();
    TfMockHw m;
    tf_init_mock(&m);
    s_tf_mock = &m;

    S1SdkApi api;
    boot_tools(&api);
    on_tf_enabled_chg(1);

    /* 1. Single Shot: half-press -> 50ms settle -> blur stays armed -> sharp (2 frames) fires 65ms pulse -> latches! */
    m.raw_drive = 2u; m.logical_drive = 0u;
    m.y_buf = g_tf_y_blur;
    tf_step(&m, 16u);
    tf_step(&m, 240u); /* Clear initial LV entry cooldown */
    assert(s_tf.fsm == TF_FSM_IDLE);

    m.phys_half = 1u;
    tf_step(&m, 16u); assert(s_tf.fsm == TF_FSM_SETTLE && m.virt_full == 0u);
    tf_step(&m, 50u); assert(s_tf.fsm == TF_FSM_ARMED  && m.virt_full == 0u);

    /* Subject enters focus */
    m.y_buf = g_tf_y_sharp;
    tf_step(&m, 16u); assert(s_tf.fsm == TF_FSM_ARMED && m.virt_full == 0u); /* 1st hit */
    tf_step(&m, 16u); assert(s_tf.fsm == TF_FSM_FIRING_SINGLE && m.virt_full == 1u && m.virt_full_rises == 1u); /* 2nd hit -> FIRE! */

    /* Real-HW regression test: shutter blackout / postview interrupts mid-pulse while half-press stays held!
     * Must release virtual shutter immediately AND stay strictly LATCHED after returning to Live View! */
    m.screen_state = S1_KEY_SCOPE_OTHER;
    tf_step(&m, 32u);
    assert(s_tf.fsm == TF_FSM_OFF && m.virt_full == 0u && s_tf.single_latched == 1u);
    m.screen_state = S1_KEY_SCOPE_LIVEVIEW;
    tf_step(&m, 300u);
    tf_step(&m, 240u); /* Wait past TF_LV_RETURN_GUARD_MS while still holding half-press */
    tf_step(&m, 16u); tf_step(&m, 16u); tf_step(&m, 16u);
    assert(s_tf.fsm == TF_FSM_LATCHED && m.virt_full == 0u && m.virt_full_rises == 1u); /* NEVER re-fires! */

    /* Releasing half-press disarms cleanly back to IDLE & clears single_latched */
    m.phys_half = 0u;
    tf_step(&m, 16u); assert(s_tf.fsm == TF_FSM_IDLE && m.virt_full == 0u && s_tf.single_latched == 0u);

    /* 2. Burst I/II: holds virtual SHUTTER_FULL continuously while in-focus, stops below 80% hysteresis, re-fires on next subject! */
    m.raw_drive = 0u; m.logical_drive = 1u;
    m.y_buf = g_tf_y_blur;
    m.phys_half = 1u;
    tf_step(&m, 16u); tf_step(&m, 55u); assert(s_tf.fsm == TF_FSM_ARMED);
    m.y_buf = g_tf_y_sharp;
    tf_step(&m, 16u); tf_step(&m, 16u);
    assert(s_tf.fsm == TF_FSM_FIRING_BURST && m.virt_full == 1u && m.virt_full_rises == 2u);
    tf_step(&m, 100u); assert(s_tf.fsm == TF_FSM_FIRING_BURST && m.virt_full == 1u); /* Keeps bursting! */

    /* Subject leaves focus -> 2 frames below hysteresis -> stops burst, remains ARMED */
    m.y_buf = g_tf_y_blur;
    tf_step(&m, 16u); tf_step(&m, 16u); tf_step(&m, 16u);
    assert(s_tf.fsm == TF_FSM_ARMED && m.virt_full == 0u);

    /* Second subject enters while still holding half-press -> bursts again! */
    m.y_buf = g_tf_y_sharp;
    tf_step(&m, 16u); tf_step(&m, 16u);
    assert(s_tf.fsm == TF_FSM_FIRING_BURST && m.virt_full == 1u && m.virt_full_rises == 3u);

    /* Releasing half-press mid-burst IMMEDIATELY releases virtual full shutter! */
    m.phys_half = 0u;
    tf_step(&m, 16u);
    assert(s_tf.fsm == TF_FSM_IDLE && m.virt_full == 0u);

    /* 3. Intrusion Mode: textured background sampled as baseline does NOT misfire; crisp intruder DOES fire! */
    on_tf_mode_chg(TF_MODE_INTRUSION);
    on_tf_sens_chg(TF_SENS_HIGH); /* thresh=310, jump=105 */
    m.raw_drive = 2u; m.logical_drive = 0u;
    m.y_buf = g_tf_y_mid;
    m.phys_half = 1u;
    tf_step(&m, 16u); tf_step(&m, 20u); tf_step(&m, 35u);
    assert(s_tf.fsm == TF_FSM_ARMED && s_tf.base_valid == 1u);
    /* Staying on mid background must NOT fire because score < base + jump */
    tf_step(&m, 16u); tf_step(&m, 16u); tf_step(&m, 16u);
    assert(s_tf.fsm == TF_FSM_ARMED && m.virt_full == 0u);
    /* Crisp subject enters -> jumps above base + jump -> FIRES! */
    m.y_buf = g_tf_y_sharp;
    tf_step(&m, 16u); tf_step(&m, 16u);
    assert(s_tf.fsm == TF_FSM_FIRING_SINGLE && m.virt_full == 1u && m.virt_full_rises == 4u);
    m.phys_half = 0u; tf_step(&m, 16u);

    /* 4. Manual physical full-press immediately cancels virtual hold & yields to user */
    m.raw_drive = 7u; m.logical_drive = 11u;
    m.phys_half = 1u; m.y_buf = g_tf_y_blur;
    tf_step(&m, 16u); tf_step(&m, 55u);
    m.y_buf = g_tf_y_sharp;
    tf_step(&m, 16u); tf_step(&m, 16u);
    assert(m.virt_full == 1u);
    m.phys_full = 1u;
    tf_step(&m, 16u);
    assert(m.virt_full == 0u);
    m.phys_full = 0u; m.phys_half = 0u; tf_step(&m, 16u);

    /* 5. KV Persistence of master switch, mode, sensitivity, and indicator across cold reboot! */
    s1_ui_open_menu();
    on_tf_enabled_chg(1);
    on_tf_mode_chg(TF_MODE_INTRUSION);
    on_tf_sens_chg(TF_SENS_VERY_HIGH);
    on_tf_hud_chg(0);
    s1_ui_close(); /* Recursively flushes main + Trap Focus subpage KV items! */

    boot_tools(&api);
    assert(s_tf_enabled == 1);
    assert(s_tf_mode == TF_MODE_INTRUSION);
    assert(s_tf_sens == TF_SENS_VERY_HIGH);
    assert(s_tf_hud_en == 0);

    /* 6. Deinit clears virtual shutter & unregisters HUD */
    s1_deinit_run_all(S1_DEINIT_POWER_OFF);
    assert(s_tf.fsm == TF_FSM_OFF && m.virt_full == 0u);
    S1UiLvHudBox hud;
    assert(s1_ui_query_lv_hud(&hud) == 0);
    s_tf_mock = 0;

    printf("[PASS] test_trapfocus_single_burst_intrusion_and_persist\n");
}

static void test_trapfocus_l5_10bit_3in4(void) {
    /* Verify ISP L5 10-bit 3-pixels-in-4-bytes (48px/64B) unpacking across all 4 bit layouts (M0..M3):
     *   - Smooth defocused gradient must score < 40 (vs ~900 if read as raw 8-bit bytes!)
     *   - Crisp high-contrast pattern must score >= 500 */
    enum { W = 192, H = 128, ST = 256 }; /* 192 * 4 / 3 = 256 bytes/row */
    static uint8_t buf_blur[H * ST];
    static uint8_t buf_sharp[H * ST];

    TfMockHw m;
    tf_init_mock(&m);
    m.frame_w = W; m.frame_h = H; m.y_stride = ST; m.y_tiled = 3u;
    s_tf_mock = &m;

    for (uint32_t mode = 0u; mode < 4u; ++mode) {
        for (uint32_t y = 0u; y < H; ++y) {
            for (uint32_t wi = 0u; wi < W / 3u; ++wi) {
                uint32_t x0 = wi * 3u;
                /* Realistic 10-bit smooth gradient (60..220 in 8-bit, non-zero LSBs like real sensor!) */
                uint32_t b0 = ((60u + ((x0 + 0u) * 160u) / W) << 2) | ((x0 + 1u) & 3u);
                uint32_t b1 = ((60u + ((x0 + 1u) * 160u) / W) << 2) | ((x0 + 2u) & 3u);
                uint32_t b2 = ((60u + ((x0 + 2u) * 160u) / W) << 2) | ((x0 + 3u) & 3u);
                /* Sharp high-contrast vertical stripes (in-focus) */
                uint32_t s0 = ((((x0 + 0u) / 2u) & 1u) ? 220u : 25u) << 2 | 1u;
                uint32_t s1 = ((((x0 + 1u) / 2u) & 1u) ? 220u : 25u) << 2 | 2u;
                uint32_t s2 = ((((x0 + 2u) / 2u) & 1u) ? 220u : 25u) << 2 | 3u;

                uint32_t wb = ((mode & 1u) == 0u)
                    ? ((b0 & 0x3FFu) | ((b1 & 0x3FFu) << 10) | ((b2 & 0x3FFu) << 20))
                    : (((b0 & 0x3FFu) << 2) | ((b1 & 0x3FFu) << 12) | ((b2 & 0x3FFu) << 22));
                uint32_t ws = ((mode & 1u) == 0u)
                    ? ((s0 & 0x3FFu) | ((s1 & 0x3FFu) << 10) | ((s2 & 0x3FFu) << 20))
                    : (((s0 & 0x3FFu) << 2) | ((s1 & 0x3FFu) << 12) | ((s2 & 0x3FFu) << 22));
                if (mode >= 2u) { wb = tf_bswap32(wb); ws = tf_bswap32(ws); }

                uint8_t *pb = buf_blur  + y * ST + wi * 4u;
                uint8_t *ps = buf_sharp + y * ST + wi * 4u;
                pb[0] = (uint8_t)(wb); pb[1] = (uint8_t)(wb >> 8);
                pb[2] = (uint8_t)(wb >> 16); pb[3] = (uint8_t)(wb >> 24);
                ps[0] = (uint8_t)(ws); ps[1] = (uint8_t)(ws >> 8);
                ps[2] = (uint8_t)(ws >> 16); ps[3] = (uint8_t)(ws >> 24);
            }
        }
        uint16_t sc_blur = 999u, sc_sharp = 0u;
        m.y_buf = buf_blur;
        assert(tf_eval_roi_sharpness(350, 350, 650, 650, &sc_blur) == 1);
        assert(s_tf.last_y_pack == mode);
        assert(sc_blur < 40u);

        m.y_buf = buf_sharp;
        assert(tf_eval_roi_sharpness(350, 350, 650, 650, &sc_sharp) == 1);
        assert(s_tf.last_y_pack == mode);
        assert(sc_sharp >= 500u);
    }
    s_tf_mock = 0;
    printf("[PASS] test_trapfocus_l5_10bit_3in4 (M0..M3)\n");
}

static void test_trapfocus_steepness_texture_invariance(void) {
    /* Verify the two core properties of the Top-K MTF edge-steepness engine:
     *   1) Slightly defocused HIGH-CONTRAST dense texture (full-box 20..235 ramp over 6 px)
     *      must score LOW (< 320) so dense high-contrast scenes do NOT misfire early!
     *   2) Dead-on in-focus SPARSE single low-contrast edge (delta=42, <5% area in blank box)
     *      must score HIGH (>= 460) so sparse subjects trigger reliably without area penalty! */
    static uint8_t buf_defocus_dense[TF_TEST_W * TF_TEST_H];
    static uint8_t buf_sparse_sharp[TF_TEST_W * TF_TEST_H];

    /* 1. Dense high-contrast periodic triangle ramp (period=14 px, 7 px rise 20->235, 7 px fall) */
    for (uint32_t y = 0u; y < TF_TEST_H; ++y) {
        for (uint32_t x = 0u; x < TF_TEST_W; ++x) {
            uint32_t ph = x % 14u;
            uint32_t ramp = (ph <= 7u) ? ph : (14u - ph);
            buf_defocus_dense[y * TF_TEST_W + x] = (uint8_t)(20u + (ramp * 215u) / 7u);
        }
    }
    /* 2. 95% blank gray box with ONE single sharp low-contrast vertical edge (100 -> 142) */
    for (uint32_t y = 0u; y < TF_TEST_H; ++y) {
        for (uint32_t x = 0u; x < TF_TEST_W; ++x) {
            buf_sparse_sharp[y * TF_TEST_W + x] = (x >= 160u) ? 142u : 100u;
        }
    }

    TfMockHw m;
    tf_init_mock(&m);
    s_tf_mock = &m;

    uint16_t sc_defocus_dense = 999u, sc_sparse_sharp = 0u;
    m.y_buf = buf_defocus_dense;
    assert(tf_eval_roi_sharpness(350, 350, 650, 650, &sc_defocus_dense) == 1);
    m.y_buf = buf_sparse_sharp;
    assert(tf_eval_roi_sharpness(350, 350, 650, 650, &sc_sparse_sharp) == 1);
    assert(sc_defocus_dense < 320u);
    assert(sc_sparse_sharp >= 460u);
    assert(sc_sparse_sharp > sc_defocus_dense + 200u);

    s_tf_mock = 0;
    printf("[PASS] test_trapfocus_steepness_texture_invariance (defocus_dense=%u, sparse_sharp=%u)\n",
           sc_defocus_dense, sc_sparse_sharp);
}

extern int s1_ui_get_text_input_state(const char **out_title, const char **out_buf,
                                      uint8_t *out_max, uint8_t *out_row, uint8_t *out_col);

static void test_trapfocus_custom_thresh_and_hud_keepalive(void) {
    tf_build_test_frames();
    g_kv_a_len = 0u; g_kv_b_len = 0u;
    reset_hw();
    TfMockHw m;
    tf_init_mock(&m);
    s_tf_mock = &m;

    S1SdkApi api;
    boot_tools(&api);

    /* 1. Initially 5 built-in presets; Edit/Delete rows are hidden */
    assert(tf_get_sens_count(0) == 5u);
    assert((s_tf_subpage_items[TF_SI_EDIT_CUSTOM].flags & S1_UI_FLAG_HIDDEN) != 0u);
    assert((s_tf_subpage_items[TF_SI_DEL_CUSTOM].flags  & S1_UI_FLAG_HIDDEN) != 0u);

    /* 2. Add Custom Sensitivity via full-screen keyboard (numeric-only, NAME-VAL, NAME_VAL, trailing digits) */
    s1_ui_open_menu();
    assert(act_tf_add_custom(0) == 0);
    const char *t_title = 0, *t_buf = 0;
    assert(s1_ui_get_text_input_state(&t_title, &t_buf, 0, 0, 0) == 1);
    assert(t_buf[0] == '\0');

    /* Invalid inputs rejected cleanly */
    on_tf_add_custom_done(1, "ABC", 0);      assert(s_tf_custom_cnt == 0u);
    on_tf_add_custom_done(1, "2060-", 0);    assert(s_tf_custom_cnt == 0u);
    on_tf_add_custom_done(0, "520", 0);      assert(s_tf_custom_cnt == 0u);

    /* Preset #1: numeric-only "520" -> auto C1 520, selected immediately, Edit/Delete become visible! */
    on_tf_add_custom_done(1, "520", 0);
    assert(s_tf_custom_cnt == 1u && tf_get_sens_count(0) == 6u);
    assert(s_tf_sens == 5 && tf_compute_eff_thresh() == 520u);
    assert((s_tf_subpage_items[TF_SI_EDIT_CUSTOM].flags & S1_UI_FLAG_HIDDEN) == 0u);
    assert((s_tf_subpage_items[TF_SI_DEL_CUSTOM].flags  & S1_UI_FLAG_HIDDEN) == 0u);
    char lbl[64];
    tf_get_sens_label(5u, lbl, sizeof(lbl), 0);
    assert(strstr(lbl, "520") != 0 && strstr(lbl, "C1") != 0);

    /* Preset #2: named "2060-540" -> "2060 540" */
    on_tf_add_custom_done(1, "2060-540", 0);
    assert(s_tf_custom_cnt == 2u && s_tf_sens == 6 && tf_compute_eff_thresh() == 540u);
    tf_get_sens_label(6u, lbl, sizeof(lbl), 0);
    assert(strcmp(lbl, "2060 540") == 0);

    /* Preset #3: underscore + upper clamp "50F14_999" -> "50F14 950" */
    on_tf_add_custom_done(1, "50F14_999", 0);
    assert(s_tf_custom_cnt == 3u && s_tf_sens == 7 && tf_compute_eff_thresh() == 950u);
    tf_get_sens_label(7u, lbl, sizeof(lbl), 0);
    assert(strcmp(lbl, "50F14 950") == 0);

    /* 3. Edit active custom preset #3 in-place -> keyboard pre-fills "50F14-950", update to "50F14-660" */
    assert(act_tf_edit_custom(0) == 0);
    assert(s1_ui_get_text_input_state(&t_title, &t_buf, 0, 0, 0) == 1);
    assert(strcmp(t_buf, "50F14-950") == 0);
    on_tf_edit_custom_done(1, "50F14-660", 0);
    assert(tf_compute_eff_thresh() == 660u);
    tf_get_sens_label(7u, lbl, sizeof(lbl), 0);
    assert(strcmp(lbl, "50F14 660") == 0);

    /* 4. Cold reboot KV persistence restores all 3 custom presets AND active selection (index 7 = 50F14 660)! */
    s1_ui_close();
    boot_tools(&api);
    assert(s_tf_custom_cnt == 3u && tf_get_sens_count(0) == 8u);
    assert(s_tf_sens == 7 && tf_compute_eff_thresh() == 660u);
    assert((s_tf_subpage_items[TF_SI_EDIT_CUSTOM].flags & S1_UI_FLAG_HIDDEN) == 0u);

    /* 5. Switching back to built-in preset hides Edit/Delete; deleting custom preset shifts list cleanly */
    on_tf_sens_chg(TF_SENS_LOW);
    assert(tf_compute_eff_thresh() == 580u);
    assert((s_tf_subpage_items[TF_SI_EDIT_CUSTOM].flags & S1_UI_FLAG_HIDDEN) != 0u);
    on_tf_sens_chg(6); /* 2060 540 */
    assert(tf_compute_eff_thresh() == 540u);
    assert(act_tf_del_custom(0) == 0); /* Deletes 2060 540 -> 50F14 660 shifts into slot 6 */
    assert(s_tf_custom_cnt == 2u && s_tf_sens == 6 && tf_compute_eff_thresh() == 660u);

    /* Fill up to 16 max presets & verify 17th is safely rejected */
    while (s_tf_custom_cnt < TF_MAX_CUSTOM_PRESETS)
        on_tf_add_custom_done(1, "400", 0);
    assert(s_tf_custom_cnt == TF_MAX_CUSTOM_PRESETS);
    assert(act_tf_add_custom(0) == -1);

    /* 6. Post-shot HUD keep-alive: static scene after capture blackout STILL re-invalidates HUD! */
    on_tf_enabled_chg(1);
    m.y_buf = g_tf_y_blur;
    m.screen_state = S1_KEY_SCOPE_OTHER;
    tf_step(&m, 16u);
    m.screen_state = S1_KEY_SCOPE_LIVEVIEW;
    tf_step(&m, 16u);
    uint32_t inv0 = m.hud_invalidates;
    tf_step(&m, 140u);
    assert(m.hud_invalidates > inv0);
    tf_step(&m, 1100u);
    uint32_t inv1 = m.hud_invalidates;
    tf_step(&m, 420u);
    assert(m.hud_invalidates > inv1);

    s_tf_mock = 0;
    printf("[PASS] test_trapfocus_custom_thresh_and_hud_keepalive (16-slot presets + KV + HUD)\n");
}

int main(void) {
    test_shutoff_state_machine_and_guards();
    test_merged_float_hotkey();
    test_trapfocus_gates_and_sharpness();
    test_trapfocus_single_burst_intrusion_and_persist();
    test_trapfocus_l5_10bit_3in4();
    test_trapfocus_steepness_texture_invariance();
    test_trapfocus_custom_thresh_and_hud_keepalive();
    printf("[ALL TOOLS.S1P HOST TESTS PASSED]\n");
    return 0;
}
