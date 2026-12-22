/* Comprehensive x86 Host Unit Tests for UNLOCK.S1P (Slot 1, DC-S1 V2.40):
 *   1. Slot 2 (B:) SD Bus-Mode Fix & Linux-dfs Diagnostics:
 *      - Unified tab title "UNLOCK" (language-independent)
 *      - Stock prologue fingerprint check for 0x002B3004 (fail-closed on mismatch)
 *      - Deferred uiTSK boot refresh (+400 ms) via dfs cmd 0x21 + cmd 0x4D (0=DS/HS, 1=UHS-I, 2=UHS-II)
 *      - Zero-IPC lazy polling: 0 IPC calls while UNLOCK tab closed; refreshes on uiTSK when rendered
 *      - Manual Refresh action dispatches safely to uiTSK (never blocks KeyTask!)
 *      - 0x002B3004 inline hook: Slot 1 (A: CFexpress) isolation, Bug #5 UHS-I SD_SPEC4 skip,
 *        real UHS-II card Wi-Fi downgrade -> Playback recovery passthrough, Wi-Fi Keep UHS-II toggle
 *   2. Video Recording Time-Limit Unlock (07_postboot3.bin):
 *      - Works in Stock Menu Mode (0x029045B0 / 0x026D1894 NOT needed!)
 *      - Apply/Restore across all 3 %4==0 atomic sites + D/I-cache sync verification
 *      - Pure 3-word dual-sample REC-idle guard (0x026D96BC, 0x026D96C0, 0x026DC700)
 *        refuses active REC & unstable race!
 *      - PB3 readiness & strict fingerprint verification (fail-closed, zero partial writes)
 *      - KV persistence + boot deferred retry via Core s1_sched
 *      - Core v2.3 dram_sleep deinit automatic timer cleanup & stock-word restoration
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "s1_sdk_abi.h"
#include "s1_hook.h"

/* White-box + API-level inclusion of UNLOCK.S1P */
#include "unlock_plugin.c"

extern void s1_kv_host_set_io(
    int (*rd)(const char *path, uint8_t *buf, uint32_t max_len, uint32_t *out_len),
    int (*wr)(const char *path, const uint8_t *buf, uint32_t len));
extern int  s1_ui_init(void);
extern void s1_ui_set_loading_owner(int32_t slot, const char *file_name);
extern void s1_ui_open_menu(void);
extern void s1_ui_close(void);
extern const char *s1_ui_get_toast(uint8_t *out_kind);

/* --- Mock KV backing store --- */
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

/* --- Mock Linux CPU3 dfs + PB3 Video + 3-word REC Guard --- */
static uint32_t g_slot1_cfex_obj = 0xAA01u; /* Slot 1 (A: CFexpress) */
static uint32_t g_slot2_sd_obj   = 0xBB02u; /* Slot 2 (B: SD) */
static uint32_t g_drv_a          = 0x1000A001u;
static uint32_t g_drv_b          = 0x1000B002u;
static int      g_b_mounted      = 1;
static uint8_t  g_b_bus_mode     = SD_BUS_UHS1;
static uint32_t g_b_io_err       = 0u;
static uint32_t g_ipc_mode_calls = 0u;
static uint32_t g_mock_now_ms    = 0u;

static uint32_t g_fw_bus_w0      = S1_FP_SLOT_SET_BUS_W0;
static uint32_t g_pb3_magic      = S1_DOMAIN_PB3_MAGIC;
static uint32_t g_pb3_data_ok    = S1_PB3_DATA_VMA_MAGIC;
static uint32_t g_vid_words[3]   = {
    S1_VID_CAP_MAIN_STOCK, S1_VID_CAP_REGION_STOCK, S1_VID_CAP_C24_STOCK
};
static uint32_t g_rec_flag_a     = 0u;
static uint32_t g_rec_flag_b     = 0u;
static uint32_t g_rec_state      = 0u;
static int      g_rec_unstable_once = 0;

static uint32_t g_dcache_calls        = 0u;
static uint32_t g_icache_calls        = 0u;
static uint32_t g_orig_bus_mode_calls = 0u;
static void    *g_orig_bus_last_obj   = 0;
static uint32_t g_orig_bus_last_mode  = 99u;

static void mock_dcache(uint32_t a, uint32_t b) { (void)a; (void)b; g_dcache_calls++; }
static void mock_icache(uint32_t a, uint32_t b) { (void)a; (void)b; g_icache_calls++; }

static uint32_t mock_get_drv_handle(uint32_t drv_idx, uint32_t *out_drv) {
    if (!out_drv) return 0xA401u;
    if (drv_idx == 0u) { *out_drv = g_drv_a; return 0u; }
    if (drv_idx == 1u) { *out_drv = g_drv_b; return 0u; }
    return 0xC301u;
}

static uint32_t mock_get_card_mode(uint32_t drv, uint8_t *out_mode, uint32_t *out_err) {
    g_ipc_mode_calls++;
    if (drv != g_drv_b || !g_b_mounted) return 0xB001u;
    if (out_mode) *out_mode = g_b_bus_mode;
    if (out_err)  *out_err  = g_b_io_err;
    return 0u;
}

static uint32_t mock_slot_obj_to_drv(void *slot_obj) {
    if (slot_obj == &g_slot1_cfex_obj) return g_drv_a;
    if (slot_obj == &g_slot2_sd_obj)   return g_drv_b;
    return 0u;
}

static uint32_t mock_orig_bus_mode(void *slot_obj, uint32_t req_mode) {
    g_orig_bus_mode_calls++;
    g_orig_bus_last_obj  = slot_obj;
    g_orig_bus_last_mode = req_mode;
    /* Simulate real stock Wi-Fi downgrade / Playback recovery on Slot 2 */
    if (slot_obj == &g_slot2_sd_obj && g_b_mounted) {
        if (req_mode == 1u && g_b_bus_mode == SD_BUS_UHS2) g_b_bus_mode = SD_BUS_UHS1;
        else if (req_mode == 2u) g_b_bus_mode = SD_BUS_UHS2;
    }
    return 0u;
}

static uint32_t mock_rd_u32(uint32_t va) {
    if (va == S1_FW_SLOT_SET_BUS_MODE) return g_fw_bus_w0;
    if (va == S1_DOMAIN_PB3_BASE)      return g_pb3_magic;
    if (va == S1_PB3_DATA_VMA_CHECK)   return g_pb3_data_ok;
    if (va == S1_VID_CAP_MAIN_VA)      return g_vid_words[0];
    if (va == S1_VID_CAP_REGION_VA)    return g_vid_words[1];
    if (va == S1_VID_CAP_C24_VA)       return g_vid_words[2];
    if (va == S1_RAM_REC_FLAG_A) {
        if (g_rec_unstable_once) { g_rec_unstable_once = 0; return 1u; }
        return g_rec_flag_a;
    }
    if (va == S1_RAM_REC_FLAG_B)       return g_rec_flag_b;
    if (va == S1_RAM_REC_STATE)        return g_rec_state;
    return 0u;
}

static void mock_wr_u32(uint32_t va, uint32_t val) {
    if (va == S1_VID_CAP_MAIN_VA)        g_vid_words[0] = val;
    else if (va == S1_VID_CAP_REGION_VA) g_vid_words[1] = val;
    else if (va == S1_VID_CAP_C24_VA)    g_vid_words[2] = val;
}

static uint32_t mock_now_ms(void) { return g_mock_now_ms; }

static void tick_to(uint32_t ms) {
    g_mock_now_ms = ms;
    s1_sched_host_tick(ms);
}

static void reset_hw_state(void) {
    g_drv_a               = 0x1000A001u;
    g_drv_b               = 0x1000B002u;
    g_b_mounted           = 1;
    g_b_bus_mode          = SD_BUS_UHS1;
    g_b_io_err            = 0u;
    g_ipc_mode_calls      = 0u;
    g_mock_now_ms         = 0u;

    g_fw_bus_w0           = S1_FP_SLOT_SET_BUS_W0;
    g_pb3_magic           = S1_DOMAIN_PB3_MAGIC;
    g_pb3_data_ok         = S1_PB3_DATA_VMA_MAGIC;
    g_vid_words[0]        = S1_VID_CAP_MAIN_STOCK;
    g_vid_words[1]        = S1_VID_CAP_REGION_STOCK;
    g_vid_words[2]        = S1_VID_CAP_C24_STOCK;
    g_rec_flag_a          = 0u;
    g_rec_flag_b          = 0u;
    g_rec_state           = 0u;
    g_rec_unstable_once   = 0;
    g_dcache_calls        = 0u;
    g_icache_calls        = 0u;
    g_orig_bus_mode_calls = 0u;
    g_orig_bus_last_obj   = 0;
    g_orig_bus_last_mode  = 99u;

    s_host_hal.get_drv_handle  = mock_get_drv_handle;
    s_host_hal.get_card_mode   = mock_get_card_mode;
    s_host_hal.slot_obj_to_drv = mock_slot_obj_to_drv;
    s_host_hal.rd_u32          = mock_rd_u32;
    s_host_hal.wr_u32          = mock_wr_u32;
    s_host_hal.now_ms          = mock_now_ms;
}

static S1SdkApi build_host_api(void) {
    S1SdkApi api;
    memset(&api, 0, sizeof(api));
    api.abi_major           = 2u;
    api.abi_minor           = 3u;
    api.struct_size         = (uint32_t)sizeof(api);
    api.hook_bl             = s1_hook_bl;
    api.hook_inline         = s1_hook_inline;
    api.hook_remove         = s1_hook_remove;
    api.dcache_clean        = mock_dcache;
    api.dcache_clean_inv    = mock_dcache;
    api.icache_sync_smp     = mock_icache;
    api.kv_open_self        = s1_kv_open_self;
    api.kv_get_i32          = s1_kv_get_i32;
    api.kv_set_i32          = s1_kv_set_i32;
    api.kv_flush            = s1_kv_flush;
    api.ui_register_plugin  = s1_ui_register_plugin;
    api.ui_show_toast       = s1_ui_show_toast;
    api.ui_invalidate       = s1_ui_invalidate;
    api.deinit_register     = s1_deinit_register;
    api.sched_add_timer     = s1_sched_add_timer;
    api.sched_del_timer     = s1_sched_del_timer;
    api.sched_post_deferred = s1_sched_post_deferred;
    return api;
}

static void boot_core_and_unlock(S1SdkApi *api_out) {
    s1_hook_init(0);
    s1_deinit_init();
    assert(s1_sched_init() == 0);
    s1_kv_host_set_io(kv_rd, kv_wr);
    s1_kv_init(0u);
    assert(s1_key_init() == 0);
    assert(s1_ui_init() == 0);

    *api_out = build_host_api();
    s1_hook_set_loading_owner(1);
    s1_kv_set_loading_owner("UNLOCK.S1P");
    s1_ui_set_loading_owner(1, "UNLOCK.S1P");
    s1_sched_set_loading_owner(1);
    s1_deinit_set_loading_owner(1);
    assert(plugin_init(api_out) == 0);
    /* Wire mock original for inline-hook host invocations */
    s_next_bus_mode = mock_orig_bus_mode;
}

static void test_sd_dfs_diagnostics_and_hooks(void) {
    g_kv_a_len = 0u; g_kv_b_len = 0u;
    reset_hw_state();

    S1SdkApi api;
    boot_core_and_unlock(&api);

    /* Unified tab title regardless of language! */
    assert(strcmp(s_unlock_ui_desc.tab_title, "UNLOCK") == 0);
    assert(s_bus_hooked == 1u && s_sd_pb_en == 1 && s_sd_wifi_en == 0 && s_vid_unlim_en == 0);

    /* 1. Boot deferred refresh runs at +400 ms on uiTSK (0 IPC during plugin_init!) */
    assert(g_ipc_mode_calls == 0u);
    tick_to(250u);
    assert(g_ipc_mode_calls == 0u); /* Tab not open -> lazy timer does ZERO IPC! */
    tick_to(400u);
    assert(g_ipc_mode_calls == 1u && s_sd_mounted == 1u && s_sd_bus_mode == SD_BUS_UHS1);

    /* Zero IPC while tab stays closed for 10 seconds! */
    for (uint32_t t = 650u; t <= 5000u; t += 250u) tick_to(t);
    assert(g_ipc_mode_calls == 1u);

    char st[64];
    fmt_sd_status(st, sizeof(st));
    assert(strcmp(st, "UHS-I SD") == 0);
    /* Rendering fmt_sd_status marked dirty -> next uiTSK tick (>1.5s elapsed) refreshes! */
    g_b_bus_mode = SD_BUS_UHS2;
    g_b_io_err   = 0u;
    tick_to(5250u);
    assert(g_ipc_mode_calls == 2u);
    fmt_sd_status(st, sizeof(st));
    assert(strcmp(st, "UHS-II SD") == 0);

    /* 2. Slot 1 (A: CFexpress) passes straight through untouched! */
    assert(hook_slot_set_bus_mode(&g_slot1_cfex_obj, 2u) == 0u);
    assert(g_orig_bus_mode_calls == 1u && g_orig_bus_last_obj == &g_slot1_cfex_obj && s_cnt_pb_skip == 0u);

    /* 3. Slot 2 UHS-I card (never downgraded from UHS-II): req_mode==2 SKIPPED (Bug #5 fixed)! */
    g_b_bus_mode = SD_BUS_UHS1;
    s_sd_was_uhs2 = 0u;
    assert(hook_slot_set_bus_mode(&g_slot2_sd_obj, 2u) == 0u);
    assert(g_orig_bus_mode_calls == 1u && s_cnt_pb_skip == 1u);

    /* 4. Slot 2 real UHS-II card downgraded by Wi-Fi (req_mode==1, Wi-Fi keep OFF):
     *    tracks s_sd_was_uhs2=1 so subsequent Playback recovery (req_mode==2) PASSES THROUGH! */
    g_b_bus_mode = SD_BUS_UHS2;
    assert(hook_slot_set_bus_mode(&g_slot2_sd_obj, 1u) == 0u);
    assert(g_orig_bus_mode_calls == 2u && g_b_bus_mode == SD_BUS_UHS1 && s_sd_was_uhs2 == 1u);
    assert(hook_slot_set_bus_mode(&g_slot2_sd_obj, 2u) == 0u);
    assert(g_orig_bus_mode_calls == 3u && g_b_bus_mode == SD_BUS_UHS2 && s_sd_was_uhs2 == 0u);
    assert(s_cnt_pb_skip == 1u);

    /* 5. Opt-in Wi-Fi Keep UHS-II ON -> skips req_mode==1 downgrade! */
    on_sd_wifi_chg(1);
    assert(hook_slot_set_bus_mode(&g_slot2_sd_obj, 1u) == 0u);
    assert(g_orig_bus_mode_calls == 3u && g_b_bus_mode == SD_BUS_UHS2 && s_cnt_wifi_skip == 1u);
    fmt_sd_counters(st, sizeof(st));
    assert(strcmp(st, "PB:1 WF:1") == 0);

    /* 6. Manual Refresh Action dispatches to uiTSK & detects hot-removed / re-inserted card! */
    g_b_mounted = 0;
    uint32_t before_ipc = g_ipc_mode_calls;
    assert(act_sd_refresh(0) == 0);
    assert(g_ipc_mode_calls == before_ipc); /* Deferred to uiTSK, zero KeyTask blocking! */
    tick_to(5251u);
    assert(g_ipc_mode_calls == before_ipc + 1u && s_sd_mounted == 0u);
    fmt_sd_status(st, sizeof(st));
    assert(strcmp(st, "无卡|No Card") == 0);

    /* Re-insert DS/HS card with err count = 2 */
    g_b_mounted  = 1;
    g_b_bus_mode = SD_BUS_DS_HS;
    g_b_io_err   = 2u;
    assert(act_sd_refresh(0) == 0);
    tick_to(5252u);
    fmt_sd_status(st, sizeof(st));
    assert(strcmp(st, "DS/HS SD E2") == 0);

    /* 7. Fingerprint mismatch fails closed without hooking */
    reset_hw_state();
    g_fw_bus_w0 = 0xBAD0F00Du;
    boot_core_and_unlock(&api);
    assert(s_bus_hooked == 0u);
    fmt_sd_counters(st, sizeof(st));
    assert(strstr(st, "[NO-HOOK]") != 0);

    printf("[PASS] test_sd_dfs_diagnostics_and_hooks\n");
}

static void test_video_unlimit_guards_and_deinit(void) {
    g_kv_a_len = 0u; g_kv_b_len = 0u;
    reset_hw_state();

    S1SdkApi api;
    boot_core_and_unlock(&api);
    assert(s_vid_unlim_en == 0 && s_vid_applied == 0u);
    assert(g_vid_words[0] == S1_VID_CAP_MAIN_STOCK);
    assert(g_vid_words[1] == S1_VID_CAP_REGION_STOCK);
    assert(g_vid_words[2] == S1_VID_CAP_C24_STOCK);

    /* 1. Toggle ON in Stock Menu mode (no dependency on Live-View-only 0x029045B0 / 0x026D1894!) */
    on_vid_unlim_chg(1);
    assert(s_vid_unlim_en == 1 && s_vid_applied == 1u && s_vid_status == VID_ST_UNLIMITED);
    assert(g_vid_words[0] == S1_VID_CAP_MAIN_PATCH);
    assert(g_vid_words[1] == S1_VID_CAP_REGION_PATCH);
    assert(g_vid_words[2] == S1_VID_CAP_C24_PATCH);
    assert(g_dcache_calls == 3u && g_icache_calls == 3u);

    /* 2. Active recording on ANY of the 3 pure RTOS flags REFUSES mutation! */
    g_rec_flag_a = 1u;
    on_vid_unlim_chg(0);
    assert(s_vid_applied == 1u && s_vid_unlim_en == 1 && s_vid_status == VID_ST_LOCKED_REC);
    assert(g_vid_words[0] == S1_VID_CAP_MAIN_PATCH);

    g_rec_flag_a = 0u; g_rec_flag_b = 1u;
    on_vid_unlim_chg(0);
    assert(s_vid_applied == 1u && s_vid_unlim_en == 1 && s_vid_status == VID_ST_LOCKED_REC);

    g_rec_flag_b = 0u; g_rec_state = 2u;
    on_vid_unlim_chg(0);
    assert(s_vid_applied == 1u && s_vid_unlim_en == 1 && s_vid_status == VID_ST_LOCKED_REC);

    /* Dual-sample transient race also REFUSES mutation! */
    g_rec_state = 0u;
    g_rec_unstable_once = 1;
    on_vid_unlim_chg(0);
    assert(s_vid_applied == 1u && s_vid_unlim_en == 1 && s_vid_status == VID_ST_LOCKED_REC);

    /* 3. Back to strictly idle -> Toggle OFF cleanly restores all 3 stock words! */
    on_vid_unlim_chg(0);
    assert(s_vid_applied == 0u && s_vid_unlim_en == 0 && s_vid_status == VID_ST_STOCK);
    assert(g_vid_words[0] == S1_VID_CAP_MAIN_STOCK);
    assert(g_vid_words[1] == S1_VID_CAP_REGION_STOCK);
    assert(g_vid_words[2] == S1_VID_CAP_C24_STOCK);

    /* 4. Firmware mismatch refuses to write ANY byte! */
    g_vid_words[2] = 0x12345678u;
    on_vid_unlim_chg(1);
    assert(s_vid_applied == 0u && s_vid_unlim_en == 0 && s_vid_status == VID_ST_FW_MISMATCH);
    assert(g_vid_words[0] == S1_VID_CAP_MAIN_STOCK);
    assert(g_vid_words[1] == S1_VID_CAP_REGION_STOCK);
    assert(g_vid_words[2] == 0x12345678u);

    /* 5. Persist ON via UI close -> dram_sleep restores stock -> reboot with PB3 wait + retry! */
    g_vid_words[2] = S1_VID_CAP_C24_STOCK;
    s1_ui_open_menu();
    on_vid_unlim_chg(1);
    assert(s_vid_unlim_en == 1 && s_vid_applied == 1u);
    s1_ui_close(); /* Automatically persists _u2.._u4 to KV! */

    /* dram_sleep teardown restores all 3 stock words & cancels poll timer */
    s1_deinit_run_all(S1_DEINIT_POWER_OFF);
    assert(s_vid_applied == 0u && s_sd_poll_tid == S1_SCHED_INVALID_ID);
    assert(g_vid_words[0] == S1_VID_CAP_MAIN_STOCK);
    assert(g_vid_words[1] == S1_VID_CAP_REGION_STOCK);
    assert(g_vid_words[2] == S1_VID_CAP_C24_STOCK);

    /* Reboot with PB3 not ready yet + active REC state */
    g_pb3_magic = 0u;
    g_rec_state = 1u;
    boot_core_and_unlock(&api);
    assert(s_vid_unlim_en == 1); /* Loaded from KV (_u4)! */
    assert(s_vid_applied == 0u);

    tick_to(150u);
    assert(s_vid_applied == 0u && s_vid_status == VID_ST_WAIT_PB3);

    g_pb3_magic = S1_DOMAIN_PB3_MAGIC;
    tick_to(550u);
    assert(s_vid_applied == 0u && s_vid_status == VID_ST_LOCKED_REC);

    g_rec_state = 0u;
    tick_to(950u);
    assert(s_vid_applied == 1u && s_vid_status == VID_ST_UNLIMITED);
    assert(g_vid_words[0] == S1_VID_CAP_MAIN_PATCH);
    assert(g_vid_words[1] == S1_VID_CAP_REGION_PATCH);
    assert(g_vid_words[2] == S1_VID_CAP_C24_PATCH);

    /* Power-off deinit restores stock even if REC flag is non-zero during shutdown */
    g_rec_flag_a = 1u;
    s1_deinit_run_all(S1_DEINIT_POWER_OFF);
    assert(s_vid_applied == 0u && g_vid_words[0] == S1_VID_CAP_MAIN_STOCK);

    printf("[PASS] test_video_unlimit_guards_and_deinit\n");
}

int main(void) {
    test_sd_dfs_diagnostics_and_hooks();
    test_video_unlimit_guards_and_deinit();
    printf("[ALL UNLOCK.S1P HOST TESTS PASSED]\n");
    return 0;
}
