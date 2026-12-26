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
static uint32_t g_pb1_magic      = S1_DOMAIN_PB1_MAGIC;
static uint32_t g_og3k_60_vals[OG3K_60_U32_COUNT];
static uint32_t g_og3k_50_vals[OG3K_50_U32_COUNT];
static uint32_t g_og3k_tg50_vals[OG3K_TG50_U32_CNT];
static uint16_t g_og3k_detour_hw[OG3K_DETOUR_COUNT][2];
static uint16_t g_og3k_pb1_60[28];
static uint16_t g_og3k_pb1_50[28];
static uint16_t g_og3k_pb1_d60[28];
static uint16_t g_og3k_pb1_d50[28];
static uint32_t g_og3k_lut_2b    = 0x12u;
static uint32_t g_og3k_lut_2c    = 0x12u;
static uint32_t g_og3k_pb3_vcl_w0 = S1_OG3K_PB3_VCL_STOCK_W0;
static uint32_t g_og3k_pb3_vcl_w2 = S1_OG3K_PB3_VCL_STOCK_W2;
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

/* --- Mock Video Spec Unlock State (03_program + 07_postboot3 + 0x026B1390 + 10 HEVC modes) --- */
static uint32_t g_fw_menu_w0       = S1_FP_REC_MENU_BUILD_W0;
static uint32_t g_fw_set_qid_w0    = S1_FP_SET_REC_QUALITY_W0;
static uint32_t g_fw_pb1_sync_w0   = S1_FP_PB1_SYNC_REC_UI_W0;
static uint32_t g_fw_pb3_alli_w0   = S1_FP_PB3_ALLI_BPS_W0;
static uint32_t g_fw_pb3_alli_thr  = VSPEC_ALLI_BPS_400M;
static uint16_t g_pb1_alli_tbl[VSPEC_PB1_ALLI_COUNT][3]; /* [0]=qid, [1]=f1, [2]=f2 */
static uint32_t g_pb1_sync_calls   = 0u;
static uint8_t  g_pal_flag         = 0u;
static uint8_t  g_hdmi_raw_flag    = 0u;
static uint8_t  g_crop_menu_flag   = 0u;
static uint8_t  g_rec_dial_mode    = 0u;
static uint32_t g_rec_file_fmt     = 6u; /* 6=MOV, 5=MP4, 0=AVCHD */
static uint16_t g_cur_qid          = 0x008Du;
static uint32_t g_set_qid_calls    = 0u;
static int      g_special_vid_mode = 0;
static int      g_live_cropping    = 0;
static uint32_t g_fmt_jt[220]; /* Mock writable DRAM 0x0058EB44 jump table (qid 2..221) */
static uint32_t g_lit_ptrs[6]      = {
    S1_STOCK_TPL_NTSC, S1_STOCK_TPL_MIXED, S1_STOCK_TPL_C24,
    S1_STOCK_TPL_PAL,  S1_STOCK_TPL_NTSC,  S1_STOCK_TPL_PAL
};

typedef struct {
    uint16_t qid;
    uint16_t vis;
    uint32_t sub;
} MockMenuEntry;

static MockMenuEntry g_live_menu[S1_LIVE_REC_MENU_MAX + 1u];

typedef struct {
    uint32_t enc_w6;
    uint32_t enc_w7;
    uint32_t enc_w17;
    uint32_t enc_w18;
    uint32_t rc12[3];
    uint32_t vbv2;
} MockHevcSlot;

static MockHevcSlot g_hevc_slots[VSPEC_HEVC_MODE_COUNT];
static const uint16_t k_mock_stock_tpl_ntsc[]  = { 0x008Du, 0x808Du, 0x00A3u, 0x80A3u, 0xFFFFu };
static const uint16_t k_mock_stock_tpl_mixed[] = { 0x008Du, 0x808Du, 0x00C8u, 0x80C8u, 0xFFFFu };
static const uint16_t k_mock_stock_tpl_c24[]   = { 0x0082u, 0x8082u, 0xFFFFu };
static const uint16_t k_mock_stock_tpl_pal[]   = { 0x00C8u, 0x80C8u, 0x00CAu, 0x80CAu, 0xFFFFu };

static uint32_t g_orig_pb3_bps_val = VSPEC_ALLI_BPS_400M;

static uint32_t mock_orig_pb3_bps(uint32_t prof) {
    (void)prof;
    return g_orig_pb3_bps_val;
}

/* Simulate stock 0x004170B8 populating 0x026B1390 with active + dead (vis=1) rows */
static void mock_orig_rec_menu_build(void) {
    memset(g_live_menu, 0, sizeof(g_live_menu));
    if (g_hdmi_raw_flag == 1u) {
        g_live_menu[0] = (MockMenuEntry){ 0x00D4u, 0x0104u, 0u };
        g_live_menu[1] = (MockMenuEntry){ 0xFFFFu, 0x0000u, 0u };
        return;
    }
    uint32_t n = 0u;
    /* Dead stock rows (vis=1) that compaction should reclaim */
    g_live_menu[n++] = (MockMenuEntry){ 0x0000u, 0x0101u, 0u };
    g_live_menu[n++] = (MockMenuEntry){ 0x8000u, 0x0101u, 0u };
    if (g_rec_file_fmt == 6u) {
        g_live_menu[n++] = (MockMenuEntry){ (uint16_t)(0x008Du | (g_crop_menu_flag ? 0x8000u : 0u)), 0x0104u, 0u };
        g_live_menu[n++] = (MockMenuEntry){ (uint16_t)(0x00A3u | (g_crop_menu_flag ? 0x8000u : 0u)), 0x0104u, 0u };
    } else {
        g_live_menu[n++] = (MockMenuEntry){ 0x001Fu, 0x0104u, 0u };
    }
    g_live_menu[n++] = (MockMenuEntry){ 0xFFFFu, 0x0000u, 0u };
}

static const uint16_t *mock_resolve_tpl_ptr(uint32_t va) {
    if (va == S1_STOCK_TPL_NTSC)  return k_mock_stock_tpl_ntsc;
    if (va == S1_STOCK_TPL_MIXED) return k_mock_stock_tpl_mixed;
    if (va == S1_STOCK_TPL_C24)   return k_mock_stock_tpl_c24;
    if (va == S1_STOCK_TPL_PAL)   return k_mock_stock_tpl_pal;
    for (uint32_t s = 0u; s < 4u; ++s) {
        if (va == vspec_tpl_va(s)) return s_vspec_tpl[s];
    }
    return 0;
}

/* Simulate stock 0x004E4566 scanning whichever whitelist pointer the active literal pool holds! */
static int mock_qid_validator_1(uint32_t qid) {
    uint32_t lit_idx = (g_pal_flag == 1u) ? 3u : 0u; /* PAL vs NTSC */
    const uint16_t *tbl = mock_resolve_tpl_ptr(g_lit_ptrs[lit_idx]);
    if (!tbl) return 0;
    for (uint32_t i = 0u; i < 255u; ++i) {
        if (tbl[i] == 0xFFFFu) break;
        if (tbl[i] == (uint16_t)qid) return 1;
    }
    return 0;
}

static uint8_t mock_rd_u8(uint32_t va) {
    if (va == S1_RAM_PAL_FLAG)       return g_pal_flag;
    if (va == S1_RAM_HDMI_RAW_FLAG)  return g_hdmi_raw_flag;
    if (va == S1_RAM_CROP_MENU_FLAG) return g_crop_menu_flag;
    if (va == S1_RAM_REC_DIAL_MODE)  return g_rec_dial_mode;
    return 0u;
}

static uint16_t mock_rd_u16(uint32_t va) {
    if (va == S1_RAM_CUR_MOV_QID) return g_cur_qid;
    for (uint32_t i = 0u; i < OG3K_DETOUR_COUNT; ++i) {
        if (va == k_og3k_detours[i].va)      return g_og3k_detour_hw[i][0];
        if (va == k_og3k_detours[i].va + 2u) return g_og3k_detour_hw[i][1];
    }
    for (uint32_t i = 0u; i < VSPEC_PB1_ALLI_COUNT; ++i) {
        if (va == k_vspec_pb1_alli[i].va + 0u) return g_pb1_alli_tbl[i][0];
        if (va == k_vspec_pb1_alli[i].va + 2u) return g_pb1_alli_tbl[i][1];
        if (va == k_vspec_pb1_alli[i].va + 4u) return g_pb1_alli_tbl[i][2];
    }
    if (va >= S1_OG3K_PB1_T4_60P_VA && va < S1_OG3K_PB1_T4_60P_VA + 56u)
        return g_og3k_pb1_60[(va - S1_OG3K_PB1_T4_60P_VA) / 2u];
    if (va >= S1_OG3K_PB1_T4_50P_VA && va < S1_OG3K_PB1_T4_50P_VA + 56u)
        return g_og3k_pb1_50[(va - S1_OG3K_PB1_T4_50P_VA) / 2u];
    if (va >= S1_OG3K_PB1_DTL_60P_VA && va < S1_OG3K_PB1_DTL_60P_VA + 56u)
        return g_og3k_pb1_d60[(va - S1_OG3K_PB1_DTL_60P_VA) / 2u];
    if (va >= S1_OG3K_PB1_DTL_50P_VA && va < S1_OG3K_PB1_DTL_50P_VA + 56u)
        return g_og3k_pb1_d50[(va - S1_OG3K_PB1_DTL_50P_VA) / 2u];
    if (va >= S1_RAM_LIVE_REC_MENU && va < S1_RAM_LIVE_REC_MENU + (S1_LIVE_REC_MENU_MAX + 1u) * 8u) {
        uint32_t off = va - S1_RAM_LIVE_REC_MENU;
        uint32_t idx = off / 8u;
        uint32_t rem = off % 8u;
        if (rem == 0u) return g_live_menu[idx].qid;
        if (rem == 2u) return g_live_menu[idx].vis;
    }
    const uint32_t bases[4] = { S1_STOCK_TPL_NTSC, S1_STOCK_TPL_MIXED, S1_STOCK_TPL_C24, S1_STOCK_TPL_PAL };
    const uint16_t *tbls[4] = { k_mock_stock_tpl_ntsc, k_mock_stock_tpl_mixed, k_mock_stock_tpl_c24, k_mock_stock_tpl_pal };
    const uint32_t lens[4]  = { 5u, 5u, 3u, 5u };
    for (uint32_t b = 0u; b < 4u; ++b) {
        if (va >= bases[b] && va < bases[b] + lens[b] * 2u) {
            uint32_t idx = (va - bases[b]) / 2u;
            return tbls[b][idx];
        }
    }
    return 0xFFFFu;
}

static void mock_wr_u16(uint32_t va, uint16_t val) {
    for (uint32_t i = 0u; i < OG3K_DETOUR_COUNT; ++i) {
        if (va == k_og3k_detours[i].va)      { g_og3k_detour_hw[i][0] = val; return; }
        if (va == k_og3k_detours[i].va + 2u) { g_og3k_detour_hw[i][1] = val; return; }
    }
    for (uint32_t i = 0u; i < VSPEC_PB1_ALLI_COUNT; ++i) {
        if (va == k_vspec_pb1_alli[i].va + 4u) { g_pb1_alli_tbl[i][2] = val; return; }
    }
    if (va >= S1_OG3K_PB1_T4_60P_VA && va < S1_OG3K_PB1_T4_60P_VA + 56u) {
        g_og3k_pb1_60[(va - S1_OG3K_PB1_T4_60P_VA) / 2u] = val;
        return;
    }
    if (va >= S1_OG3K_PB1_T4_50P_VA && va < S1_OG3K_PB1_T4_50P_VA + 56u) {
        g_og3k_pb1_50[(va - S1_OG3K_PB1_T4_50P_VA) / 2u] = val;
        return;
    }
    if (va >= S1_OG3K_PB1_DTL_60P_VA && va < S1_OG3K_PB1_DTL_60P_VA + 56u) {
        g_og3k_pb1_d60[(va - S1_OG3K_PB1_DTL_60P_VA) / 2u] = val;
        return;
    }
    if (va >= S1_OG3K_PB1_DTL_50P_VA && va < S1_OG3K_PB1_DTL_50P_VA + 56u) {
        g_og3k_pb1_d50[(va - S1_OG3K_PB1_DTL_50P_VA) / 2u] = val;
        return;
    }
    if (va >= S1_RAM_LIVE_REC_MENU && va < S1_RAM_LIVE_REC_MENU + (S1_LIVE_REC_MENU_MAX + 1u) * 8u) {
        uint32_t off = va - S1_RAM_LIVE_REC_MENU;
        uint32_t idx = off / 8u;
        uint32_t rem = off % 8u;
        if (rem == 0u) g_live_menu[idx].qid = val;
        else if (rem == 2u) g_live_menu[idx].vis = val;
    }
}

static uint32_t mock_get_rec_file_fmt(void)        { return g_rec_file_fmt; }
static uint16_t mock_get_cur_qid(void)             { return g_cur_qid; }
static void     mock_set_rec_quality(uint16_t qid) { g_cur_qid = qid; g_set_qid_calls++; }
static int      mock_is_special_vid_mode(void)     { return g_special_vid_mode; }
static int      mock_is_live_cropping(uint32_t d)  { (void)d; return g_live_cropping; }
static void     mock_trigger_rec_menu_build(void)  { hook_rec_menu_build(); }
static void     mock_pb1_sync_rec_ui(void)         { g_pb1_sync_calls++; }

static uint32_t mock_rd_u32(uint32_t va) {
    if (va == S1_FW_SLOT_SET_BUS_MODE) return g_fw_bus_w0;
    if (va == S1_FW_REC_MENU_BUILD)    return g_fw_menu_w0;
    if (va == S1_FW_SET_REC_QUALITY)   return g_fw_set_qid_w0;
    if (va == S1_FW_PB1_SYNC_REC_UI)   return g_fw_pb1_sync_w0;
    if (va == S1_SITE_PB3_ALLI_BPS)    return g_fw_pb3_alli_w0;
    if (va == S1_VA_PB3_ALLI_THRESH)   return g_fw_pb3_alli_thr;
    if (va == S1_LIT_TPL_NTSC_VA)      return g_lit_ptrs[0];
    if (va == S1_LIT_TPL_MIXED_VA)     return g_lit_ptrs[1];
    if (va == S1_LIT_TPL_C24_VA)       return g_lit_ptrs[2];
    if (va == S1_LIT_TPL_PAL_VA)       return g_lit_ptrs[3];
    if (va == S1_LIT_TPL_NTSC2_VA)     return g_lit_ptrs[4];
    if (va == S1_LIT_TPL_PAL2_VA)      return g_lit_ptrs[5];
    if (va >= S1_JT_QID_TO_FMT_BASE && va < S1_JT_QID_TO_FMT_BASE + 220u * 4u)
        return g_fmt_jt[(va - S1_JT_QID_TO_FMT_BASE) / 4u];
    if (va == S1_DOMAIN_PB1_BASE)      return g_pb1_magic;
    if (va == S1_OG3K_SENSOR_LUT_VA + 0x2Bu * 4u) return g_og3k_lut_2b;
    if (va == S1_OG3K_SENSOR_LUT_VA + 0x2Cu * 4u) return g_og3k_lut_2c;
    for (uint32_t i = 0u; i < OG3K_DETOUR_COUNT; ++i) {
        if (va == k_og3k_detours[i].va)
            return ((uint32_t)g_og3k_detour_hw[i][1] << 16u) | (uint32_t)g_og3k_detour_hw[i][0];
    }
    for (uint32_t i = 0u; i < OG3K_60_U32_COUNT; ++i)
        if (va == k_og3k_60_u32[i].va) return g_og3k_60_vals[i];
    for (uint32_t i = 0u; i < OG3K_50_U32_COUNT; ++i)
        if (va == k_og3k_50_u32[i].va) return g_og3k_50_vals[i];
    for (uint32_t i = 0u; i < OG3K_TG50_U32_CNT; ++i)
        if (va == k_og3k_tg50_u32[i].va) return g_og3k_tg50_vals[i];
    if (va == S1_DOMAIN_PB3_BASE)      return g_pb3_magic;
    if (va == S1_OG3K_PB3_VCL_C4K_VA)      return g_og3k_pb3_vcl_w0;
    if (va == S1_OG3K_PB3_VCL_C4K_VA + 8u) return g_og3k_pb3_vcl_w2;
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
    if (va >= S1_RAM_LIVE_REC_MENU && va < S1_RAM_LIVE_REC_MENU + (S1_LIVE_REC_MENU_MAX + 1u) * 8u) {
        uint32_t off = va - S1_RAM_LIVE_REC_MENU;
        uint32_t idx = off / 8u;
        if ((off % 8u) == 4u) return g_live_menu[idx].sub;
    }
    for (uint32_t i = 0u; i < VSPEC_HEVC_MODE_COUNT; ++i) {
        const VspecHevcMode *m = &k_vspec_hevc_modes[i];
        if (va == m->enc_va + 0x18u)  return g_hevc_slots[i].enc_w6;
        if (va == m->enc_va + 0x1Cu)  return g_hevc_slots[i].enc_w7;
        if (va == m->enc_va + 0x44u)  return g_hevc_slots[i].enc_w17;
        if (va == m->enc_va + 0x48u)  return g_hevc_slots[i].enc_w18;
        if (va == m->rc12_va + 0x00u) return g_hevc_slots[i].rc12[0];
        if (va == m->rc12_va + 0x04u) return g_hevc_slots[i].rc12[1];
        if (va == m->rc12_va + 0x08u) return g_hevc_slots[i].rc12[2];
        if (va == m->vbv2_va)         return g_hevc_slots[i].vbv2;
    }
    return 0u;
}

static void mock_wr_u32(uint32_t va, uint32_t val) {
    for (uint32_t i = 0u; i < OG3K_DETOUR_COUNT; ++i) {
        if (va == k_og3k_detours[i].va) {
            g_og3k_detour_hw[i][0] = (uint16_t)(val & 0xFFFFu);
            g_og3k_detour_hw[i][1] = (uint16_t)(val >> 16u);
            return;
        }
    }
    for (uint32_t i = 0u; i < OG3K_60_U32_COUNT; ++i)
        if (va == k_og3k_60_u32[i].va) { g_og3k_60_vals[i] = val; return; }
    for (uint32_t i = 0u; i < OG3K_50_U32_COUNT; ++i)
        if (va == k_og3k_50_u32[i].va) { g_og3k_50_vals[i] = val; return; }
    for (uint32_t i = 0u; i < OG3K_TG50_U32_CNT; ++i)
        if (va == k_og3k_tg50_u32[i].va) { g_og3k_tg50_vals[i] = val; return; }
    if (va == S1_VID_CAP_MAIN_VA)        { g_vid_words[0] = val; return; }
    if (va == S1_OG3K_PB3_VCL_C4K_VA)    { g_og3k_pb3_vcl_w0 = val; return; }
    if (va == S1_VID_CAP_REGION_VA)      { g_vid_words[1] = val; return; }
    if (va == S1_VID_CAP_C24_VA)         { g_vid_words[2] = val; return; }
    if (va == S1_LIT_TPL_NTSC_VA)        { g_lit_ptrs[0] = val; return; }
    if (va == S1_LIT_TPL_MIXED_VA)       { g_lit_ptrs[1] = val; return; }
    if (va == S1_LIT_TPL_C24_VA)         { g_lit_ptrs[2] = val; return; }
    if (va == S1_LIT_TPL_PAL_VA)         { g_lit_ptrs[3] = val; return; }
    if (va == S1_LIT_TPL_NTSC2_VA)       { g_lit_ptrs[4] = val; return; }
    if (va == S1_LIT_TPL_PAL2_VA)        { g_lit_ptrs[5] = val; return; }
    if (va >= S1_JT_QID_TO_FMT_BASE && va < S1_JT_QID_TO_FMT_BASE + 220u * 4u) {
        g_fmt_jt[(va - S1_JT_QID_TO_FMT_BASE) / 4u] = val;
        return;
    }
    if (va >= S1_RAM_LIVE_REC_MENU && va < S1_RAM_LIVE_REC_MENU + (S1_LIVE_REC_MENU_MAX + 1u) * 8u) {
        uint32_t off = va - S1_RAM_LIVE_REC_MENU;
        uint32_t idx = off / 8u;
        if ((off % 8u) == 0u) { g_live_menu[idx].qid = (uint16_t)val; g_live_menu[idx].vis = (uint16_t)(val >> 16); }
        else if ((off % 8u) == 4u) g_live_menu[idx].sub = val;
        return;
    }
    for (uint32_t i = 0u; i < VSPEC_HEVC_MODE_COUNT; ++i) {
        const VspecHevcMode *m = &k_vspec_hevc_modes[i];
        if (va == m->enc_va + 0x18u)  { g_hevc_slots[i].enc_w6  = val; return; }
        if (va == m->enc_va + 0x1Cu)  { g_hevc_slots[i].enc_w7  = val; return; }
        if (va == m->enc_va + 0x44u)  { g_hevc_slots[i].enc_w17 = val; return; }
        if (va == m->enc_va + 0x48u)  { g_hevc_slots[i].enc_w18 = val; return; }
        if (va == m->rc12_va + 0x00u) { g_hevc_slots[i].rc12[0] = val; return; }
        if (va == m->rc12_va + 0x04u) { g_hevc_slots[i].rc12[1] = val; return; }
        if (va == m->rc12_va + 0x08u) { g_hevc_slots[i].rc12[2] = val; return; }
        if (va == m->vbv2_va)         { g_hevc_slots[i].vbv2    = val; return; }
    }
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
    g_fw_menu_w0          = S1_FP_REC_MENU_BUILD_W0;
    g_fw_set_qid_w0       = S1_FP_SET_REC_QUALITY_W0;
    g_fw_pb1_sync_w0      = S1_FP_PB1_SYNC_REC_UI_W0;
    g_pb1_sync_calls      = 0u;
    for (uint32_t i = 0u; i < VSPEC_PB1_ALLI_COUNT; ++i) {
        g_pb1_alli_tbl[i][0] = k_vspec_pb1_alli[i].qid;
        g_pb1_alli_tbl[i][1] = k_vspec_pb1_alli[i].stock_f1;
        g_pb1_alli_tbl[i][2] = k_vspec_pb1_alli[i].stock_f2;
    }
    g_fw_pb3_alli_w0      = S1_FP_PB3_ALLI_BPS_W0;
    g_fw_pb3_alli_thr     = VSPEC_ALLI_BPS_400M;
    g_pal_flag            = 0u;
    g_hdmi_raw_flag       = 0u;
    g_crop_menu_flag      = 0u;
    g_rec_dial_mode       = 0u;
    g_rec_file_fmt        = 6u;
    g_cur_qid             = 0x008Du;
    g_set_qid_calls       = 0u;
    g_special_vid_mode    = 0;
    g_live_cropping       = 0;
    g_orig_pb3_bps_val    = VSPEC_ALLI_BPS_400M;
    for (uint32_t i = 0u; i < 220u; ++i) g_fmt_jt[i] = S1_JT_QID_FMT_STOCK_AVCHD;
    g_fmt_jt[0x85u - 2u]  = S1_JT_QID_FMT_MOV;
    g_fmt_jt[0x82u - 2u]  = S1_JT_QID_FMT_MOV;
    g_fmt_jt[0x94u - 2u]  = S1_JT_QID_FMT_MOV;
    g_fmt_jt[0xADu - 2u]  = S1_JT_QID_FMT_MOV;
    g_lit_ptrs[0]         = S1_STOCK_TPL_NTSC;
    g_lit_ptrs[1]         = S1_STOCK_TPL_MIXED;
    g_lit_ptrs[2]         = S1_STOCK_TPL_C24;
    g_lit_ptrs[3]         = S1_STOCK_TPL_PAL;
    g_lit_ptrs[4]         = S1_STOCK_TPL_NTSC;
    g_lit_ptrs[5]         = S1_STOCK_TPL_PAL;
    for (uint32_t i = 0u; i < VSPEC_HEVC_MODE_COUNT; ++i) {
        g_hevc_slots[i].enc_w6  = VSPEC_STOCK_BPS;
        g_hevc_slots[i].enc_w7  = VSPEC_STOCK_BPS;
        g_hevc_slots[i].enc_w17 = 1u;
        g_hevc_slots[i].enc_w18 = VSPEC_STOCK_BPS_W18;
        g_hevc_slots[i].rc12[0] = VSPEC_STOCK_RC12_0;
        g_hevc_slots[i].rc12[1] = VSPEC_STOCK_RC12_1;
        g_hevc_slots[i].rc12[2] = 0u;
        g_hevc_slots[i].vbv2    = VSPEC_STOCK_VBV2;
    }
    mock_orig_rec_menu_build();

    g_pb1_magic           = S1_DOMAIN_PB1_MAGIC;
    g_og3k_lut_2b         = 0x12u;
    g_og3k_lut_2c         = 0x12u;
    g_og3k_pb3_vcl_w0     = S1_OG3K_PB3_VCL_STOCK_W0;
    g_og3k_pb3_vcl_w2     = S1_OG3K_PB3_VCL_STOCK_W2;
    for (uint32_t i = 0u; i < OG3K_60_U32_COUNT; ++i) g_og3k_60_vals[i] = k_og3k_60_u32[i].stock_val;
    for (uint32_t i = 0u; i < OG3K_50_U32_COUNT; ++i) g_og3k_50_vals[i] = k_og3k_50_u32[i].stock_val;
    for (uint32_t i = 0u; i < OG3K_TG50_U32_CNT; ++i) g_og3k_tg50_vals[i] = k_og3k_tg50_u32[i].stock_val;
    for (uint32_t i = 0u; i < OG3K_DETOUR_COUNT; ++i) {
        g_og3k_detour_hw[i][0] = k_og3k_detours[i].stock_hw1;
        g_og3k_detour_hw[i][1] = k_og3k_detours[i].stock_hw2;
    }
    {
        const char *s60  = "4096x2160,60p,420/10bit";
        const char *s50  = "4096x2160,50p,420/10bit";
        const char *sd60 = "4096x2160,60p";
        const char *sd50 = "4096x2160,50p";
        memset(g_og3k_pb1_60,  0, sizeof(g_og3k_pb1_60));
        memset(g_og3k_pb1_50,  0, sizeof(g_og3k_pb1_50));
        memset(g_og3k_pb1_d60, 0, sizeof(g_og3k_pb1_d60));
        memset(g_og3k_pb1_d50, 0, sizeof(g_og3k_pb1_d50));
        for (uint32_t i = 0u; s60[i];  ++i) g_og3k_pb1_60[i]  = (uint16_t)(uint8_t)s60[i];
        for (uint32_t i = 0u; s50[i];  ++i) g_og3k_pb1_50[i]  = (uint16_t)(uint8_t)s50[i];
        for (uint32_t i = 0u; sd60[i]; ++i) g_og3k_pb1_d60[i] = (uint16_t)(uint8_t)sd60[i];
        for (uint32_t i = 0u; sd50[i]; ++i) g_og3k_pb1_d50[i] = (uint16_t)(uint8_t)sd50[i];
    }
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

    s_host_hal.get_drv_handle         = mock_get_drv_handle;
    s_host_hal.get_card_mode          = mock_get_card_mode;
    s_host_hal.slot_obj_to_drv        = mock_slot_obj_to_drv;
    s_host_hal.rd_u8                  = mock_rd_u8;
    s_host_hal.rd_u16                 = mock_rd_u16;
    s_host_hal.wr_u16                 = mock_wr_u16;
    s_host_hal.rd_u32                 = mock_rd_u32;
    s_host_hal.wr_u32                 = mock_wr_u32;
    s_host_hal.get_rec_file_fmt       = mock_get_rec_file_fmt;
    s_host_hal.get_cur_qid            = mock_get_cur_qid;
    s_host_hal.set_rec_quality        = mock_set_rec_quality;
    s_host_hal.is_special_vid_mode    = mock_is_special_vid_mode;
    s_host_hal.is_live_cropping       = mock_is_live_cropping;
    s_host_hal.qid_validator_1        = mock_qid_validator_1;
    s_host_hal.trigger_rec_menu_build = mock_trigger_rec_menu_build;
    s_host_hal.pb1_sync_rec_ui        = mock_pb1_sync_rec_ui;
    s_host_hal.now_ms                 = mock_now_ms;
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
    /* Wire mock originals for inline & BL hook host invocations */
    s_next_bus_mode = mock_orig_bus_mode;
    s_next_rec_menu = mock_orig_rec_menu_build;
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

static int live_menu_has(uint16_t qid, uint16_t *out_vis) {
    for (uint32_t i = 0u; i < S1_LIVE_REC_MENU_MAX; ++i) {
        if (g_live_menu[i].qid == 0xFFFFu) break;
        if (g_live_menu[i].qid == qid) {
            if (out_vis) *out_vis = g_live_menu[i].vis;
            return 1;
        }
    }
    return 0;
}

static uint32_t live_menu_count(void) {
    uint32_t n = 0u;
    while (n < S1_LIVE_REC_MENU_MAX && g_live_menu[n].qid != 0xFFFFu) n++;
    return n;
}

static void test_video_spec_unlock_subpage_and_subsets(void) {
    g_kv_a_len = 0u; g_kv_b_len = 0u;
    reset_hw_state();

    S1SdkApi api;
    boot_core_and_unlock(&api);

    /* 0. Subpage placement right below UI_VID_UNLIM: 3K Open Gate sits directly below ALL-I! */
    assert(s_unlock_items[UI_VID_UNLIM].type == S1_UI_TOGGLE);
    assert(s_unlock_items[UI_VID_SPEC].type == S1_UI_SUBPAGE);
    assert(UI_VID_SPEC == UI_VID_UNLIM + 1);
    assert(s_unlock_items[UI_VID_SPEC].u.subpage.page == &s_vspec_page);
    assert(s_vspec_page.count == 4u);
    assert(s_vspec_items[VSPEC_UI_ALLI].type == S1_UI_TOGGLE);
    assert(s_vspec_items[VSPEC_UI_OG3K].type == S1_UI_TOGGLE);
    assert(VSPEC_UI_OG3K == VSPEC_UI_ALLI + 1);
    assert(s_vspec_items[VSPEC_UI_HEVC_BR].type == S1_UI_PICKER);
    assert(s_vspec_items[VSPEC_UI_STAT].type == S1_UI_INFO);
    assert(s_vspec_menu_hooked == 1u && s_og3k_anchors_ok == 1u &&
           s_vspec_lit_ok == 1u && s_vspec_fmt_jt_ok == 1u && s_vspec_hevc_ok == 1u);

    char sbuf[64];
    fmt_vspec_summary(sbuf, sizeof(sbuf));
    assert(strcmp(sbuf, "原厂|Stock") == 0);

    /* 1. Subset 1 — ALL-I 10-bit Pack: HARD PB3 safety gate + 0x0058EB44 MOV patch (zero AVCHD / zero garbled!) */
    g_pb3_magic = 0u;
    on_vspec_alli_chg(1);
    assert(s_vspec_alli_en == 0 && s_vspec_pb3_hooked == 0u);
    assert(g_fmt_jt[0x84u - 2u] == S1_JT_QID_FMT_STOCK_AVCHD);

    g_pb3_magic = S1_DOMAIN_PB3_MAGIC;
    g_fw_pb3_alli_thr = 12345u; /* Mismatch! */
    on_vspec_alli_chg(1);
    assert(s_vspec_alli_en == 0 && s_vspec_pb3_hooked == 0u);

    /* Valid PB3 -> installs 0x013F36C4 BL hook (400M -> 200M) AND patches ONLY the 7 clean ALL-I QIDs to MOV! */
    g_fw_pb3_alli_thr = VSPEC_ALLI_BPS_400M;
    on_vspec_alli_chg(1);
    assert(s_vspec_alli_en == 1 && s_vspec_pb3_hooked == 1u);
    assert(g_pb1_sync_calls == 0u); /* Must NOT call PB1 0x01015480 synchronously on KeyTask! */
    assert(g_fmt_jt[0x84u - 2u] == S1_JT_QID_FMT_MOV && g_fmt_jt[0x8Au - 2u] == S1_JT_QID_FMT_MOV &&
           g_fmt_jt[0x8Fu - 2u] == S1_JT_QID_FMT_MOV && g_fmt_jt[0x93u - 2u] == S1_JT_QID_FMT_MOV &&
           g_fmt_jt[0xA2u - 2u] == S1_JT_QID_FMT_MOV && g_fmt_jt[0xA5u - 2u] == S1_JT_QID_FMT_MOV &&
           g_fmt_jt[0xA8u - 2u] == S1_JT_QID_FMT_MOV);
    /* Excluded 4K-A 400M (0x9B, 0x9E) and non-ALL-I 100M LongGOP (0xA9) MUST stay untouched stock! */
    assert(g_fmt_jt[0x9Bu - 2u] == S1_JT_QID_FMT_STOCK_AVCHD &&
           g_fmt_jt[0x9Eu - 2u] == S1_JT_QID_FMT_STOCK_AVCHD &&
           g_fmt_jt[0xA9u - 2u] == S1_JT_QID_FMT_STOCK_AVCHD);
    assert(g_lit_ptrs[0] == vspec_tpl_va(VSPEC_TPL_NTSC));
    assert(g_lit_ptrs[1] == vspec_tpl_va(VSPEC_TPL_MIXED));
    assert(g_lit_ptrs[2] == vspec_tpl_va(VSPEC_TPL_C24));
    assert(g_lit_ptrs[3] == vspec_tpl_va(VSPEC_TPL_PAL));
    assert(g_lit_ptrs[4] == vspec_tpl_va(VSPEC_TPL_NTSC));
    assert(g_lit_ptrs[5] == vspec_tpl_va(VSPEC_TPL_PAL));

    s_next_pb3_alli = mock_orig_pb3_bps;
    g_orig_pb3_bps_val = VSPEC_ALLI_BPS_400M;
    assert(hook_pb3_alli_bps(0u) == VSPEC_ALLI_BPS_200M);
    g_orig_pb3_bps_val = 150000000u;
    assert(hook_pb3_alli_bps(0u) == 150000000u);

    /* uiTSK deferred tick syncs all 42 PB1 f2->f1 entries, calls 0x01015480, and injects all 7 clean ALL-I QIDs! */
    g_pal_flag = 0u;
    g_rec_file_fmt = 6u;
    tick_to(10u);
    uint16_t vis = 0u;
    assert(s_vspec_pb1_synced == 1u && g_pb1_sync_calls == 1u);
    for (uint32_t i = 0u; i < VSPEC_PB1_ALLI_COUNT; ++i)
        assert(g_pb1_alli_tbl[i][2] == k_vspec_pb1_alli[i].patch_f2);
    assert(s_vspec_last_injected == 7u);
    assert(live_menu_has(0x0084u, &vis) && vis == 0x0104u);
    assert(live_menu_has(0x008Au, &vis) && vis == 0x0104u);
    assert(live_menu_has(0x008Fu, &vis) && vis == 0x0104u);
    assert(live_menu_has(0x0093u, &vis) && vis == 0x0104u);
    assert(live_menu_has(0x00A2u, &vis) && vis == 0x0104u);
    assert(live_menu_has(0x00A5u, &vis) && vis == 0x0104u);
    assert(live_menu_has(0x00A8u, &vis) && vis == 0x0104u);
    assert(!live_menu_has(0x00A9u, 0) && !live_menu_has(0x009Bu, 0) && !live_menu_has(0x009Eu, 0));
    assert(!live_menu_has(0x00CCu, 0) && !live_menu_has(0x00CDu, 0) && !live_menu_has(0x00CEu, 0));

    /* PAL_FLAG == 1 ALSO gets all 7 clean 30p/60p/24p ALL-I modes because PB1 f2 is synced to f1! */
    g_pal_flag = 1u;
    hook_rec_menu_build();
    assert(s_vspec_last_injected == 7u);
    assert(live_menu_has(0x0084u, &vis) && vis == 0x0104u);
    assert(live_menu_has(0x008Au, &vis) && vis == 0x0104u);
    assert(live_menu_has(0x0093u, &vis) && vis == 0x0104u);
    assert(live_menu_has(0x00A8u, &vis) && vis == 0x0104u);
    assert(!live_menu_has(0x00A9u, 0));

    /* PB1 reload self-heal: simulate PB1 reloading entry 0 back to stock f2 -> hook_rec_menu_build heals it! */
    g_pb1_alli_tbl[0][2] = k_vspec_pb1_alli[0].stock_f2;
    hook_rec_menu_build();
    assert(g_pb1_alli_tbl[0][2] == k_vspec_pb1_alli[0].patch_f2 && g_pb1_sync_calls == 2u);

    /* Fail-closed: if PB1 sync fails (e.g. PB1 not loaded), fall back to safe-4 {84,8F,A2,A5} (zero 0x3045!) */
    g_pb1_magic = 0u;
    s_vspec_pb1_synced = 0u;
    hook_rec_menu_build();
    assert(s_vspec_last_injected == 4u);
    assert(live_menu_has(0x0084u, 0) && live_menu_has(0x008Fu, 0) &&
           live_menu_has(0x00A2u, 0) && live_menu_has(0x00A5u, 0));
    assert(!live_menu_has(0x008Au, 0) && !live_menu_has(0x0093u, 0) && !live_menu_has(0x00A8u, 0));
    g_pb1_magic = S1_DOMAIN_PB1_MAGIC;
    hook_rec_menu_build();
    assert(s_vspec_pb1_synced == 1u && s_vspec_last_injected == 7u);
    g_pal_flag = 0u;

    /* AVCHD (fmt == 0) & MP4 (fmt == 5): strictly untouched! */
    g_rec_file_fmt = 0u;
    hook_rec_menu_build();
    assert(s_vspec_last_injected == 0u);
    g_rec_file_fmt = 5u;
    hook_rec_menu_build();
    assert(s_vspec_last_injected == 0u);
    g_rec_file_fmt = 6u;

    /* Crop menu flag (0x029041D4 == 1) sets bit 0x8000 on injected entries */
    g_crop_menu_flag = 1u;
    hook_rec_menu_build();
    assert(live_menu_has(0x8084u, &vis) && vis == 0x0104u);
    g_crop_menu_flag = 0u;

    /* HDMI RAW / Special Mode / Live Cropping strictly bail without touching LIVE_MENU */
    g_hdmi_raw_flag = 1u;
    hook_rec_menu_build();
    assert(live_menu_count() == 1u && live_menu_has(0x00D4u, 0));
    g_hdmi_raw_flag = 0u;

    g_special_vid_mode = 1;
    hook_rec_menu_build();
    assert(!live_menu_has(0x0084u, 0));
    g_special_vid_mode = 0;

    g_live_cropping = 1;
    hook_rec_menu_build();
    assert(!live_menu_has(0x0084u, 0));
    g_live_cropping = 0;

    /* 2. Subset 2 — HEVC Bitrate Cap: 250M Stable & 265M Max Safe (25p strictly capped at 210M!) */
    on_vspec_hevc_br_chg((int32_t)VSPEC_BR_250);
    assert(s_vspec_hevc_applied == 250u);
    assert(g_hevc_slots[0].enc_w6 == 250000000u && g_hevc_slots[0].enc_w7 == 250000000u);
    assert(g_hevc_slots[0].enc_w17 == 0u && g_hevc_slots[0].enc_w18 == 250000000u);
    assert(g_hevc_slots[0].rc12[0] == 257811u && g_hevc_slots[0].rc12[1] == 232030u);
    assert(g_hevc_slots[0].vbv2 == 244250u);
    /* Slot 1 = 0x1055 (5.4K 25p, cap 210) -> strictly capped at 210M! */
    assert(g_hevc_slots[1].enc_w6 == 210000000u && g_hevc_slots[1].rc12[0] == 216561u && g_hevc_slots[1].vbv2 == 205170u);

    on_vspec_hevc_br_chg((int32_t)VSPEC_BR_265);
    assert(s_vspec_hevc_applied == 265u);
    assert(g_hevc_slots[0].enc_w6 == 265000000u && g_hevc_slots[0].rc12[0] == 273280u &&
           g_hevc_slots[0].rc12[1] == 245952u && g_hevc_slots[0].vbv2 == 258905u);
    /* Slot 3 = 0x1057 (5.9K 25p, cap 210) -> STILL capped at 210M! */
    assert(g_hevc_slots[3].enc_w6 == 210000000u && g_hevc_slots[3].vbv2 == 205170u);

    fmt_vspec_summary(sbuf, sizeof(sbuf));
    assert(strcmp(sbuf, "ALL-I 265M") == 0);

    /* 3. Active REC (3-word guard) REFUSES all subsets & reverts UI value cleanly! */
    g_rec_state = 2u;
    on_vspec_alli_chg(0);
    on_vspec_hevc_br_chg((int32_t)VSPEC_BR_200);
    assert(s_vspec_alli_en == 1 && s_vspec_hevc_br == (int32_t)VSPEC_BR_265);
    assert(g_hevc_slots[0].enc_w6 == 265000000u);
    g_rec_state = 0u;

    /* 4. Nested Subpage Picker KV persistence (_u6, _u8) -> dram_sleep full stock restore -> reboot auto-apply! */
    s1_ui_open_menu();
    s1_ui_close(); /* Core recursively saves _u6, _u8 inside s_vspec_page! */

    s1_deinit_run_all(S1_DEINIT_POWER_OFF);
    assert(s_vspec_pb1_synced == 0u);
    for (uint32_t i = 0u; i < VSPEC_PB1_ALLI_COUNT; ++i)
        assert(g_pb1_alli_tbl[i][2] == k_vspec_pb1_alli[i].stock_f2);
    assert(g_fmt_jt[0x84u - 2u] == S1_JT_QID_FMT_STOCK_AVCHD &&
           g_fmt_jt[0xA8u - 2u] == S1_JT_QID_FMT_STOCK_AVCHD);
    assert(g_lit_ptrs[0] == S1_STOCK_TPL_NTSC && g_lit_ptrs[1] == S1_STOCK_TPL_MIXED &&
           g_lit_ptrs[2] == S1_STOCK_TPL_C24  && g_lit_ptrs[3] == S1_STOCK_TPL_PAL &&
           g_lit_ptrs[4] == S1_STOCK_TPL_NTSC && g_lit_ptrs[5] == S1_STOCK_TPL_PAL);
    assert(g_hevc_slots[0].enc_w6 == VSPEC_STOCK_BPS && g_hevc_slots[0].enc_w17 == 1u &&
           g_hevc_slots[0].enc_w18 == VSPEC_STOCK_BPS_W18 && g_hevc_slots[0].rc12[0] == VSPEC_STOCK_RC12_0 &&
           g_hevc_slots[0].vbv2 == VSPEC_STOCK_VBV2);

    /* Cold reboot with PB3 delayed -> verifies auto-load from KV + deferred retry at 180 ms -> 580 ms! */
    g_pb3_magic = 0u;
    boot_core_and_unlock(&api);
    assert(s_vspec_alli_en == 1 && s_vspec_hevc_br == (int32_t)VSPEC_BR_265);
    tick_to(180u);
    assert(s_vspec_pb3_hooked == 0u && g_hevc_slots[0].enc_w6 == 265000000u);
    assert(g_fmt_jt[0x84u - 2u] == S1_JT_QID_FMT_STOCK_AVCHD);
    g_pb3_magic = S1_DOMAIN_PB3_MAGIC;
    tick_to(580u);
    assert(s_vspec_pb3_hooked == 1u && s_vspec_pb1_synced == 1u && g_fmt_jt[0x84u - 2u] == S1_JT_QID_FMT_MOV);
    assert(live_menu_has(0x0084u, 0) && live_menu_has(0x00A8u, 0) &&
           !live_menu_has(0x00A9u, 0) && !live_menu_has(0x009Bu, 0) && !live_menu_has(0x009Eu, 0));

    /* Clean up via power-off deinit */
    s1_deinit_run_all(S1_DEINIT_POWER_OFF);
    assert(g_hevc_slots[0].enc_w6 == VSPEC_STOCK_BPS &&
           g_fmt_jt[0x84u - 2u] == S1_JT_QID_FMT_STOCK_AVCHD);

    /* 5. Orphaned ALL-I QID auto-heal (prevents empty black-box menu when switching ALL-I -> Stock!):
     *    a) User selected 0x84 (C4K 30p 400M ALL-I), then toggles ALL-I OFF -> top-level uiTSK calls
     *       0x0058EEC4(stock_mov_qid) to reset cur_qid to a valid stock MOV entry (0x008D)! */
    g_kv_a_len = 0u; g_kv_b_len = 0u;
    reset_hw_state();
    boot_core_and_unlock(&api);
    on_vspec_alli_chg(1);
    tick_to(10u);
    g_cur_qid = 0x0084u; /* User selected ALL-I C4K 30p 400M */
    g_set_qid_calls = 0u;
    on_vspec_alli_chg(0);
    assert(g_set_qid_calls == 0u); /* Must NOT call 0x0058EEC4 synchronously on KeyTask! */
    tick_to(11u);
    assert(g_set_qid_calls == 1u && g_cur_qid == 0x008Du);
    assert(live_menu_has(g_cur_qid, &vis) && vis == 0x0104u);

    /*    b) Cold boot with ALL-I OFF while NVRAM still holds orphaned QID 0x00A9 -> +180 ms
     *       boot pass self-heals cur_qid cleanly back to stock MOV 0x008D! */
    reset_hw_state();
    g_cur_qid = 0x00A9u;
    boot_core_and_unlock(&api);
    assert(s_vspec_alli_en == 0 && g_set_qid_calls == 0u);
    tick_to(180u);
    assert(g_set_qid_calls == 1u && g_cur_qid == 0x008Du);

    /* 6. 3K Open Gate (2880x1920 59.94p / 50.00p): NTSC/PAL dynamic sync, detours, PB1 T4 strings,
     *    REC-idle lock, KV persistence (_u7), and 100% stock restore on OFF / dram_sleep! */
    g_kv_a_len = 0u; g_kv_b_len = 0u;
    reset_hw_state();
    boot_core_and_unlock(&api);
    assert(s_og3k_anchors_ok == 1u && s_og3k_en == 0 && s_og3k_active_mask == 0u);

    /* Enable in Mixed/NTSC (PAL_FLAG == 0) -> patches BOTH 60p AND 50p ENC/TILE/PB1 simultaneously!
     * Shared TG mode 0x07 stays 60p while QID != 0x00D9, then flips to 50p when user selects 0x00D9! */
    g_pal_flag = 0u;
    g_cur_qid  = 0x00D8u;
    on_vspec_og3k_chg(1);
    assert(s_og3k_en == 1 && s_og3k_active_mask == OG3K_BIT_ALL && s_og3k_mask == OG3K_BIT_ALL);
    assert(g_og3k_60_vals[0] == 2880u && g_og3k_60_vals[1] == 1920u && g_og3k_60_vals[4] == 10800u);
    assert(g_og3k_50_vals[0] == 2880u && g_og3k_50_vals[1] == 1920u && g_og3k_50_vals[4] == 10800u);
    assert(s_og3k_tg50_active == 0u && g_og3k_tg50_vals[0] == 60u && g_og3k_tg50_vals[4] == 5994u);
    assert(g_og3k_pb1_60[0] == (uint16_t)'2' && g_og3k_pb1_50[0] == (uint16_t)'2');
    /* Verify detour 0 (0x002F7024) holds valid Thumb-2 B.W opcode & PB3 VCL (0x01699348) holds ARM32 B! */
    assert((g_og3k_detour_hw[0][0] & 0xF800u) == 0xF000u && (g_og3k_detour_hw[0][1] & 0xD000u) == 0x9000u);
    assert(s_og3k_pb3_ok == 1u && (g_og3k_pb3_vcl_w0 & 0xFF000000u) == 0xEA000000u);

    /* PB3 VCL reload self-heal: simulate PB3 reloading back to stock mov r3,#4096 -> heal tick re-patches! */
    g_og3k_pb3_vcl_w0 = S1_OG3K_PB3_VCL_STOCK_W0;
    tick_to(100u);
    assert((g_og3k_pb3_vcl_w0 & 0xFF000000u) == 0xEA000000u);

    /* User picks MOV C4K 50p 10-bit (0x00D9) even while PAL_FLAG == 0 -> heal timer flips TG 0x07 to 50p! */
    g_cur_qid = 0x00D9u;
    tick_to(200u);
    assert(s_og3k_tg50_active == 1u && g_og3k_tg50_vals[0] == 50u && g_og3k_tg50_vals[4] == 5000u);

    /* PB1 reload self-heal: simulate PB1 resetting 50p label back to '4' -> next heal tick restores '2'! */
    g_og3k_pb1_50[0] = (uint16_t)'4';
    g_og3k_pb1_50[1] = (uint16_t)'0';
    g_og3k_pb1_50[2] = (uint16_t)'9';
    g_og3k_pb1_50[3] = (uint16_t)'6';
    g_og3k_pb1_50[5] = (uint16_t)'2';
    g_og3k_pb1_50[6] = (uint16_t)'1';
    g_og3k_pb1_50[7] = (uint16_t)'6';
    g_og3k_pb1_50[8] = (uint16_t)'0';
    tick_to(300u);
    assert(g_og3k_pb1_50[0] == (uint16_t)'2' && g_og3k_pb1_50[1] == (uint16_t)'8');

    /* Active REC guard refuses toggling 3K Open Gate OFF */
    g_rec_state = 2u;
    on_vspec_og3k_chg(0);
    assert(s_og3k_en == 1 && s_og3k_active_mask == OG3K_BIT_ALL);
    g_rec_state = 0u;

    /* Persist _u7 via UI close -> dram_sleep restores all detours + PB3 VCL + TG/ENC/TILE + PB1 back to 100% stock! */
    s1_ui_open_menu();
    s1_ui_close();
    s1_deinit_run_all(S1_DEINIT_POWER_OFF);
    assert(s_og3k_active_mask == 0u && s_og3k_mask == 0u && s_og3k_heal_tid == S1_SCHED_INVALID_ID);
    assert(g_og3k_tg50_vals[0] == 60u && g_og3k_50_vals[0] == 4096u && g_og3k_pb1_50[0] == (uint16_t)'4');
    assert(g_og3k_pb3_vcl_w0 == S1_OG3K_PB3_VCL_STOCK_W0);
    assert(g_og3k_detour_hw[0][0] == k_og3k_detours[0].stock_hw1 &&
           g_og3k_detour_hw[0][1] == k_og3k_detours[0].stock_hw2);

    /* Cold reboot reloads _u7 = 1 and auto-applies at +180 ms! */
    boot_core_and_unlock(&api);
    assert(s_og3k_en == 1 && s_og3k_active_mask == 0u);
    tick_to(180u);
    assert(s_og3k_active_mask == OG3K_BIT_ALL && g_og3k_50_vals[0] == 2880u && g_og3k_tg50_vals[0] == 50u);
    s1_deinit_run_all(S1_DEINIT_POWER_OFF);

    printf("[PASS] test_video_spec_unlock_subpage_and_subsets\n");
}

int main(void) {
    test_sd_dfs_diagnostics_and_hooks();
    test_video_unlimit_guards_and_deinit();
    test_video_spec_unlock_subpage_and_subsets();
    printf("[ALL UNLOCK.S1P HOST TESTS PASSED]\n");
    return 0;
}
