/* Comprehensive x86 Host Unit Tests for LUT.S1P (Stage 1):
 *   1. Pure-integer 3D-LUT math: 17^3 & 33^3 exact 0-LSB identity, Q8 Dual-LUT
 *      composition (LUT1 + LUT2), 9^3 0xBEEF 729-node bijection
 *   2. Real filesystem scan (A:\LUT\), .CUB streaming parse -> CACHE\*.S1L
 *      creation & O(1) cache hit
 *   3. Free LUT mode persistence (LUT1/2 + strengths + style), auto-style tag
 *      population, Style Linkage (V-Log -> OFF/Unset reverts to STD, Link=0 no-op)
 *   4. Preset mode: initially EMPTY (0), ASCII modal New/Rename/Edit/Delete + KV reboot
 *   5. Adaptive Main Menu & 2-Row Float visibility
 *   6. AVIO 9^3 Live View state machine (bind Slot 1, Playback double-LUT guard, suppress defer)
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "s1_sdk_abi.h"
#include "s1_hook.h"

/* Include lut_plugin.c directly for white-box + API-level testing on host */
#include "lut_plugin.c"

extern void s1_kv_host_set_io(
    int (*rd)(const char *path, uint8_t *buf, uint32_t max_len, uint32_t *out_len),
    int (*wr)(const char *path, const uint8_t *buf, uint32_t len));
extern void s1_fs_host_set_roots(const char *root_a, const char *root_b);
extern void s1_style_host_reset(uint8_t initial_fw_style);
extern uint32_t s1_style_host_set_calls(void);
extern int  s1_ui_init(void);
extern void s1_ui_set_loading_owner(int32_t slot, const char *file_name);
extern const S1UiRuntimeState *s1_ui_get_state(void);
extern const char *s1_ui_get_toast(uint8_t *out_kind);
extern uint16_t s1_ui_get_active_items(const S1UiItem **out_ptrs, uint16_t max_ptrs);

/* --- Host VFS adapter over temp directory (supports both A: and B: card slots!) --- */
static char g_root_a[256];
static char g_root_b[256];
static uint8_t g_kv_a[S1_KV_WIRE_BUF_BYTES];
static uint32_t g_kv_a_len = 0u;
static uint8_t g_kv_b[S1_KV_WIRE_BUF_BYTES];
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

static int map_cam_to_host(const char *cam, char *out, size_t cap) {
    if (!cam || cam[1] != ':' || cam[2] != '\\') return -1;
    const char *root = 0;
    if (cam[0] == 'A' || cam[0] == 'a') root = g_root_a;
    else if (cam[0] == 'B' || cam[0] == 'b') root = g_root_b;
    if (!root || root[0] == '\0') return -1;
    size_t p = 0u;
    for (const char *s = root; *s && p + 2u < cap; ++s) out[p++] = *s;
    out[p++] = '/';
    for (const char *s = cam + 3; *s && p + 1u < cap; ++s) out[p++] = (*s == '\\') ? '/' : *s;
    out[p] = '\0';
    return 0;
}

static uint32_t g_vfs_open_src_cube = 0u;
static uint32_t g_vfs_open_s1l      = 0u;
static uint32_t g_vfs_read_calls    = 0u;

static void host_vfs_reset_counters(void) {
    g_vfs_open_src_cube = 0u;
    g_vfs_open_s1l      = 0u;
    g_vfs_read_calls    = 0u;
}

static int32_t host_vfs_open64(void *hnd, const char *path, uint32_t disp, uint32_t mode) {
    char hp[512];
    if (map_cam_to_host(path, hp, sizeof(hp)) != 0) return -1;
    const char *fm = (mode == S1_VFS_MODE_WRITE_ONLY || disp == S1_VFS_DISP_CREATE_ALWAYS) ? "wb" : "rb";
    FILE *fp = fopen(hp, fm);
    if (!fp) return -1;
    if (mode == S1_VFS_MODE_READ_ONLY) {
        if (strstr(path, ".S1L") || strstr(path, ".s1l")) g_vfs_open_s1l++;
        else if (strstr(path, ".CUB") || strstr(path, ".cub") || strstr(path, ".VLT") || strstr(path, ".vlt"))
            g_vfs_open_src_cube++;
    }
    *(FILE **)hnd = fp;
    return 0;
}

static int32_t host_vfs_read64(void *hnd, void *buf, uint32_t len) {
    FILE *fp = *(FILE **)hnd;
    if (!fp) return -1;
    g_vfs_read_calls++;
    return (int32_t)fread(buf, 1, len, fp);
}

static int32_t host_vfs_write64(void *hnd, const void *buf, uint32_t len) {
    FILE *fp = *(FILE **)hnd;
    return fp ? (int32_t)fwrite(buf, 1, len, fp) : -1;
}

static int32_t host_vfs_close64(void *hnd) {
    FILE *fp = *(FILE **)hnd;
    if (fp) { fclose(fp); *(FILE **)hnd = 0; }
    return 0;
}

static void host_noop_cache(uint32_t a, uint32_t b) { (void)a; (void)b; }

static S1SdkApi build_host_api(void) {
    S1SdkApi api;
    memset(&api, 0, sizeof(api));
    api.abi_major          = 2u;
    api.abi_minor          = 3u;
    api.struct_size        = (uint32_t)sizeof(api);
    api.hook_bl            = s1_hook_bl;
    api.dcache_clean       = host_noop_cache;
    api.dcache_clean_inv   = host_noop_cache;
    api.icache_sync_smp    = host_noop_cache;
    api.vfs_open64         = host_vfs_open64;
    api.vfs_read64         = host_vfs_read64;
    api.vfs_write64        = host_vfs_write64;
    api.vfs_close64        = host_vfs_close64;
    api.kv_open_self       = s1_kv_open_self;
    api.kv_get_i32         = s1_kv_get_i32;
    api.kv_set_i32         = s1_kv_set_i32;
    api.kv_get_str         = s1_kv_get_str;
    api.kv_set_str         = s1_kv_set_str;
    api.kv_get_blob        = s1_kv_get_blob;
    api.kv_set_blob        = s1_kv_set_blob;
    api.kv_del             = s1_kv_del;
    api.kv_flush           = s1_kv_flush;
    api.key_register       = s1_key_register;
    api.key_unregister     = s1_key_unregister;
    api.key_get_screen_state = s1_key_get_screen_state;
    api.ui_register_plugin = s1_ui_register_plugin;
    api.ui_show_toast      = s1_ui_show_toast;
    api.ui_invalidate      = s1_ui_invalidate;
    api.ui_open_text_input = s1_ui_open_text_input;
    api.fs_dir_list        = s1_fs_dir_list;
    api.fs_mkdir           = s1_fs_mkdir;
    api.fs_file_exists     = s1_fs_file_exists;
    api.fs_dir_exists      = s1_fs_dir_exists;
    api.fs_unlink          = s1_fs_unlink;
    api.vfs_seek64         = s1_fs_vfs_seek64;
    api.vfs_size64         = s1_fs_vfs_size64;
    api.heap_alloc         = s1_heap_alloc;
    api.heap_free          = s1_heap_free;
    api.heap_get_stats     = s1_heap_get_stats;
    api.style_get_fw_raw   = s1_style_get_fw_raw;
    api.style_from_fw_raw  = s1_style_from_fw_raw;
    api.style_to_fw_raw    = s1_style_to_fw_raw;
    api.style_parse_tag    = s1_style_parse_tag;
    api.style_label        = s1_style_label;
    api.style_short_tag    = s1_style_short_tag;
    api.style_apply_safe   = s1_style_apply_safe;
    api.photo_register     = s1_photo_register;
    api.photo_unregister   = s1_photo_unregister;
    api.photo_set_active   = s1_photo_set_active;
    api.photo_bump_cfg_gen = s1_photo_bump_cfg_gen;
    api.photo_get_stats    = s1_photo_get_stats;
    api.yield_ms           = s1_photo_yield_ms;
    api.ui_set_progress    = s1_ui_set_progress;
    api.deinit_register    = s1_deinit_register;
    api.sched_add_timer    = s1_sched_add_timer;
    api.sched_del_timer    = s1_sched_del_timer;
    api.sched_post_deferred = s1_sched_post_deferred;
    return api;
}

static uint32_t g_mock_apply_slot = 99u, g_mock_apply_lcd = 99u, g_mock_apply_hdmi = 99u;
static void mock_lv_apply(uint32_t slot, uint32_t lcd_en, uint32_t hdmi_en) {
    g_mock_apply_slot = slot;
    g_mock_apply_lcd  = lcd_en;
    g_mock_apply_hdmi = hdmi_en;
}

static void test_lut_math_and_dual_compose(void) {
    static uint32_t t1[S1L_YCBCR17_NODES];
    static uint32_t t2[S1L_YCBCR17_NODES];
    static uint32_t comp[S1L_YCBCR17_NODES];
    static uint8_t  y17[S1L_YCBCR17_NODES];
    uint16_t beef[S1L_BEEF9_WORDS];

    /* 1. Verify 729-node BEEF9 bijection + exact DC-S1 V2.40 (0x166000) hardware anchors */
    uint8_t seen[729];
    memset(seen, 0, sizeof(seen));
    for (uint32_t b = 0u; b < 9u; ++b)
        for (uint32_t g = 0u; g < 9u; ++g)
            for (uint32_t r = 0u; r < 9u; ++r) {
                uint32_t sl = s1_beef9_slot_off(r, g, b);
                assert(sl < 729u && seen[sl] == 0u);
                seen[sl] = 1u;
            }
    assert(s1_beef9_slot_off(0u, 0u, 0u) == 0u);
    assert(s1_beef9_slot_off(1u, 0u, 0u) == 125u); /* oct 1 (odd R) */
    assert(s1_beef9_slot_off(2u, 0u, 0u) == 1u);   /* oct 0 core rx=1 */
    assert(s1_beef9_slot_off(8u, 0u, 0u) == 96u);  /* oct 0 R=8 boundary face */
    assert(s1_beef9_slot_off(0u, 0u, 1u) == 225u); /* oct 2 (odd B) */
    assert(s1_beef9_slot_off(1u, 0u, 1u) == 325u); /* oct 3 (odd R,B) */
    assert(s1_beef9_slot_off(0u, 1u, 0u) == 405u); /* oct 4 (odd G) */
    assert(s1_beef9_slot_off(1u, 1u, 0u) == 505u); /* oct 5 (odd R,G) */
    assert(s1_beef9_slot_off(0u, 1u, 1u) == 585u); /* oct 6 (odd G,B) */
    assert(s1_beef9_slot_off(1u, 1u, 1u) == 665u); /* oct 7 (odd R,G,B) */
    assert(s1_beef9_slot_off(0u, 8u, 0u) == 64u);  /* oct 0 G=8 boundary face */
    assert(s1_beef9_slot_off(0u, 0u, 8u) == 80u);  /* oct 0 B=8 boundary face */
    assert(s1_beef9_slot_off(8u, 8u, 8u) == 124u); /* oct 0 corner (8,8,8) */
    assert(s1_beef9_slot_off(7u, 7u, 7u) == 728u); /* oct 7 last core slot */

    /* 2. Exact 0-LSB Identity on 17^3 */
    s1_lut_fill_identity(t1, 17u);
    for (int32_t y = 0; y <= 255; y += 17) {
        int32_t oy, oc, or_;
        s1_lut_eval_tetra_q8(t1, 17u, y << 8, 128 << 8, 128 << 8, &oy, &oc, &or_);
        assert(((oy + 128) >> 8) == y);
        assert(((oc + 128) >> 8) == 128);
        assert(((or_ + 128) >> 8) == 128);
    }

    /* 3. Dual-LUT composition: LUT1 lifts Y by +20, LUT2 desaturates to mono (Cb=Cr=128) */
    for (uint32_t i = 0u; i < S1L_YCBCR17_NODES; ++i) {
        uint32_t y  = t1[i] & 0xFFu;
        uint32_t cb = (t1[i] >> 8) & 0xFFu;
        uint32_t cr = (t1[i] >> 16) & 0xFFu;
        uint32_t y_lift = (y + 20u > 255u) ? 255u : (y + 20u);
        t1[i] = y_lift | (cb << 8) | (cr << 16);
        t2[i] = y | (128u << 8) | (128u << 16);
    }
    uint8_t is_mono = 0u;
    uint32_t og = s1_lut_compose_dual(t1, 17u, 100, t2, 17u, 100, comp, y17, beef, &is_mono);
    assert(og == 17u && is_mono == 1u && beef[0] == 0xBEEFu && beef[1] == 1u);
    /* Mid-gray node (y=128, cb=128, cr=128) -> idx = 8*289 + 8*17 + 8 = 2456 */
    uint32_t mid = comp[8u * 289u + 8u * 17u + 8u];
    assert((mid & 0xFFu) == 148u);       /* 128 + 20 */
    assert(((mid >> 8) & 0xFFu) == 128u);
    assert(((mid >> 16) & 0xFFu) == 128u);

    /* 50% strength on LUT2 -> chroma half-desaturated */
    (void)s1_lut_compose_dual(t1, 17u, 100, t2, 17u, 50, comp, y17, beef, &is_mono);
    assert(is_mono == 0u);

    /* 4. Zero-rebuild 33^3 -> 17^3 fast cap & simultaneous 33^3 + 17^3 extraction (Scheme 1 + Scheme 3) */
    static uint32_t t33[S1L_YCBCR33_NODES];
    static uint32_t comp33[S1L_YCBCR33_NODES];
    static uint32_t comp17_a[S1L_YCBCR17_NODES];
    static uint32_t comp17_b[S1L_YCBCR17_NODES];
    static uint8_t  y17_a[S1L_YCBCR17_NODES];
    static uint8_t  y17_b[S1L_YCBCR17_NODES];
    s1_lut_fill_identity(t33, 33u);
    for (uint32_t i = 0u; i < S1L_YCBCR33_NODES; ++i) {
        uint32_t y  = t33[i] & 0xFFu;
        uint32_t cb = (t33[i] >> 8) & 0xFFu;
        uint32_t cr = (t33[i] >> 16) & 0xFFu;
        uint32_t yo = (y * 9u) / 10u + 15u;
        uint32_t co = (cb * 15u + 128u) / 16u;
        t33[i] = (yo > 255u ? 255u : yo) | ((co & 0xFFu) << 8) | (cr << 16);
    }
    uint32_t g33 = s1_lut_compose_dual_ex(t33, 33u, 80, 0, 0u, 0, 33u,
                                          comp33, comp17_a, y17_a, beef, &is_mono);
    uint32_t g17 = s1_lut_compose_dual_ex(t33, 33u, 80, 0, 0u, 0, 17u,
                                          comp17_b, 0, y17_b, beef, &is_mono);
    assert(g33 == 33u && g17 == 17u);
    /* Simultaneous 17^3 sub-grid extracted during 33^3 compose MUST be 0-LSB identical to direct 17^3 cap! */
    assert(memcmp(comp17_a, comp17_b, sizeof(comp17_a)) == 0);
    assert(memcmp(y17_a, y17_b, sizeof(y17_a)) == 0);
    printf("[PASS] test_lut_math_and_dual_compose\n");
}

static void test_lut_plugin_e2e_and_linkage(const char *sample_sd_root) {
    strncpy(g_root_a, sample_sd_root, sizeof(g_root_a) - 1u);
    g_root_a[sizeof(g_root_a) - 1u] = '\0';
    g_kv_a_len = 0u; g_kv_b_len = 0u;

    s1_hook_init(0);
    s1_deinit_init();
    assert(s1_sched_init() == 0);
    s1_heap_init();
    s1_photo_test_reset();
    s1_kv_host_set_io(kv_rd, kv_wr);
    s1_fs_host_set_roots(g_root_a, 0);
    s1_style_host_reset(0x00u); /* STD */
    s1_kv_init(0u);
    assert(s1_key_init() == 0);
    assert(s1_ui_init() == 0);

    S1SdkApi api = build_host_api();
    s1_kv_set_loading_owner("LUT.S1P");
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(plugin_init(&api) == 0);

    /* Verify AVIO mock hw */
    S1LvMockHw hw;
    memset(&hw, 0, sizeof(hw));
    hw.slot_ptrs[1] = 0x00166000u; /* Stock Slot 1 */
    hw.direct_apply_fn = mock_lv_apply;
    s_lv.mock_hw = &hw;

    /* 1. Catalog scanned 3 sample LUTs, presets initially EMPTY (0)! */
    assert(s_cat_cnt >= 3u);
    assert(s_preset_cnt == 0);

    /* 2. Free LUT mode: remove any stale cache for VLOG709.CUB to verify cache-only live refusal! */
    char cname[16], cpath[96];
    lut_make_cache_name("VLOG709.CUB", S1_LUT_FMT_CUBE, cname);
    lut_build_path(cpath, sizeof(cpath), 0u, "CACHE", cname);
    (void)s1_fs_unlink(cpath);
    assert(s1_fs_file_exists(cpath) == 0);

    int idx_vlog = find_catalog_by_fname("VLOG709.CUB");
    int idx_warm = find_catalog_by_fname("KODAK23.S1L");
    assert(idx_vlog > 0 && idx_warm > 0);
    on_free_l1_chg(idx_vlog);
    assert(s_free_style == (int32_t)S1_STYLE_VLOG);
    /* Still disabled -> style stays STD */
    assert(s1_style_get_fw_raw() == 0x00u);

    /* Enable Master LUT switch on UNCACHED VLOG709.CUB -> MUST REFUSE live preview & pop warning toast! */
    on_enabled_chg(1);
    assert(s_comp_ready == 0u && s_beef_ready == 0u);
    assert(s1_style_get_fw_raw() == 0x00u); /* No style switch when refused */
    assert(s1_fs_file_exists(cpath) == 0);  /* ZERO live cache creation! */
    uint8_t tkind = 0u;
    const char *tmsg = s1_ui_get_toast(&tkind);
    assert(tmsg != 0 && tkind == S1_UI_TOAST_WARN);
    assert(strstr(tmsg, "当前LUT还没有高速缓存，请到Lutista+设置中生成") != 0);
    S1PhotoStats pstats;
    s1_photo_get_stats(&pstats);
    assert(pstats.hooks_installed == 1u && pstats.active_count == 0u && pstats.dag_refcount == 0u);

    /* Verify batch input lockout callback rejects ALL keys while s_batch_busy == 1 */
    s_batch_busy = 1u;
    assert(on_batch_key_hook(0, 0) == S1_KEY_CONSUME_ALL);
    s_batch_busy = 0u;
    assert(on_batch_key_hook(0, 0) == S1_KEY_PASS);

    /* Run Batch Cache Builder (MI_BUILD_CACHE) -> builds CACHE\*.S1L, unlocks keys, activates VLOG709.CUB! */
    assert(act_build_lut_cache(0) == 0);
    assert(s_batch_busy == 0u);
    assert(s1_fs_file_exists(cpath) == 1);
    assert(s_comp_ready == 1u && s_beef_ready == 1u);
    assert(s1_style_get_fw_raw() == 0x0Au);
    assert(hw.slot_ptrs[1] == s_lv.beef_addr);
    assert(g_mock_apply_slot == 1u && g_mock_apply_lcd == 1u);
    s1_photo_get_stats(&pstats);
    assert(pstats.hooks_installed == 1u && pstats.active_count == 1u && pstats.dag_refcount == 1u);

    /* Verify subsequent cache-only load hits CACHE\*.S1L without rebake! */
    uint8_t reb = 1u; uint32_t og = 0u;
    assert(lut_load_entry(&api, &s_mem->catalog[idx_vlog - 1], s_mem->io_buf, s_mem->beef_buf[s_beef_idx ^ 1u],
                          s_mem->lut2_raw, &og, &reb, 0) == 0);
    assert(reb == 0u && og == 17u); /* Instant Cache HIT! */

    /* Stack LUT 2 (KODAK23.S1L @ 65%) -> style stays V-Log (LUT 2 never overrides LUT 1 style!) */
    on_free_l2_chg(idx_warm);
    on_free_str2_chg(65);
    assert(s1_style_get_fw_raw() == 0x0Au);

    /* Playback double-LUT guard: disp_mode=2 MUST restore stock Slot 1 and apply (0,0,0)! */
    hw.disp_mode = 2u;
    s1_lv_avio_on_apply(&s_lv, 1u, 1u, 1u, lv_want_enable(), mock_lv_apply);
    assert(hw.slot_ptrs[1] == 0x00166000u);
    assert(g_mock_apply_slot == 0u && g_mock_apply_lcd == 0u);
    hw.disp_mode = 0u;

    /* Set target style to UNSET -> MUST revert camera to STD (0x00)! */
    on_free_style_chg((int32_t)S1_STYLE_UNSET);
    assert(s1_style_get_fw_raw() == 0x00u);

    /* Switch back to VLOG, verify strength 0% <-> >0% updates Photo Style linkage too! */
    on_free_style_chg((int32_t)S1_STYLE_VLOG);
    assert(s1_style_get_fw_raw() == 0x0Au);
    on_free_str2_chg(0);
    on_free_str1_chg(0);
    assert(s1_style_get_fw_raw() == 0x00u); /* Both LUT strengths 0% -> reverts to STD! */
    on_free_str1_chg(100);
    assert(s1_style_get_fw_raw() == 0x0Au); /* Restoring strength >0% -> back to VLOG! */
    on_free_str2_chg(65);
    on_style_link_chg(0);
    on_enabled_chg(0);
    assert(s1_style_get_fw_raw() == 0x0Au); /* Unchanged because linkage OFF! */
    s1_photo_get_stats(&pstats);
    assert(pstats.active_count == 0u && pstats.dag_refcount == 0u);
    on_style_link_chg(1);
    assert(s1_style_get_fw_raw() == 0x00u); /* Turning linkage back ON while OFF reverts to STD! */

    /* 3. Preset mode: switch mode, verify adaptive visibility, create ASCII preset, rename, delete */
    on_work_mode_chg(LUT_WORK_PRESET);
    s1_ui_open_menu();
    const S1UiItem *vis[24];
    uint16_t mcnt = s1_ui_get_active_items(vis, 24u);
    /* In Preset mode (empty): Enable, Mode, ActivePreset, NewPreset, Optics, StyleLink, Dither, Prec, Exif, Rescan, BuildCache, Status + 2 core float rows = 14 */
    assert(mcnt == 14u);

    /* Create preset "CINEMA_1" via callback */
    on_new_preset_named(1, "CINEMA_1", 0);
    assert(s_preset_cnt == 1 && s_preset_idx == 1);
    assert(strcmp(s_presets[0].name, "CINEMA_1") == 0);
    assert(s_presets[0].str2 == 65u); /* Seeded from Free recipe! */
    /* Now Edit + Delete appear -> 16 items! */
    assert(s1_ui_get_active_items(vis, 24u) == 16u);

    /* Rename -> "KODAK_709" */
    on_rename_preset_done(1, "KODAK_709", 0);
    assert(strcmp(s_presets[0].name, "KODAK_709") == 0);

    /* Toggle Bake Precision (17^3 Fast -> 33^3 Fine) and verify KV persistence + zero-rebuild toast! */
    assert(s_bake_prec == 0); /* Defaults to 17^3 Fast */
    on_prec_chg(1);
    assert(s_bake_prec == 1);
    tmsg = s1_ui_get_toast(&tkind);
    assert(tmsg != 0 && strstr(tmsg, "33^3") != 0);

    /* Flush KV and simulate reboot: verify Free LUT strengths, Precision AND Presets all survive! */
    on_free_str1_chg(80);
    lut_save_kv(1);
    s_free_str1 = 0; s_free_str2 = 0; s_preset_cnt = 0; s_preset_idx = 0; s_bake_prec = 0;
    s_mem = 0;
    s1_heap_init();
    s1_kv_init(0u);
    s1_kv_set_loading_owner("LUT.S1P");
    s_kv = s1_kv_open_self();
    lut_load_kv();
    assert(s_free_str1 == 80 && s_free_str2 == 65 && s_bake_prec == 1);
    assert(s_preset_cnt == 1 && s_preset_idx == 1 && strcmp(s_presets[0].name, "KODAK_709") == 0);
    on_prec_chg(0); /* Restore default 17^3 Fast for downstream tests */

    /* Delete preset -> back to empty (0) */
    assert(act_delete_preset(0) == 0);
    assert(s_preset_cnt == 0 && s_preset_idx == 0);
    s1_ui_close();
    s_lv.mock_hw = 0;

    printf("[PASS] test_lut_plugin_e2e_and_linkage\n");
}

static void test_still_dag_and_mmu(void) {
    /* 1. Verified DC-S1 V2.40 MC892 MMU translation table (0x00D18358 + 02_loader3.bin + pools @ 0x00295D50) */
    int cached = -1;
    assert(s1_photo_test_addr_to_va(0x84000000u, 0x01000000u, &cached) == 0x04000000u && cached == 1);
    assert(s1_photo_test_addr_to_va(0x96100000u, 0x02000000u, &cached) == 0x16100000u && cached == 0);
    assert(s1_photo_test_addr_to_va(0x20000000u, 0x02000000u, &cached) == 0xA0000000u && cached == 0);
    /* Top 256 MiB of Pool 0x2C (DMA PA 0x70000000..0x7FFFFFFF -> Uncached CPU VA 0xF0000000..0xFFFFFFFF)! */
    assert(s1_photo_test_addr_to_va(0x70000000u, 0x02000000u, &cached) == 0xF0000000u && cached == 0);
    assert(s1_photo_test_addr_to_va(0x7C000000u, 0x01800000u, &cached) == 0xFC000000u && cached == 0);
    /* Pool 0x04 high Uncached CPU VA (0xF8000000..0xFFFFFFFF) */
    assert(s1_photo_test_addr_to_va(0xF8000000u, 0x01800000u, &cached) == 0xF8000000u && cached == 0);
    /* Optical distortion / overscan crop_x adds even byte offset to Main YUV (+0x1C0) DMA addresses!
     * Must ACCEPT 2-byte aligned offsets (e.g. +0x10, +0x02) and REJECT odd addresses (+0x01). */
    assert(s1_photo_test_addr_to_va(0x84000010u, 0x1000u, &cached) == 0x04000010u && cached == 1);
    assert(s1_photo_test_addr_to_va(0x20000002u, 0x1000u, &cached) == 0xA0000002u && cached == 0);
    /* Reject low OS RAM, low Bank-1 < 0x02000000, odd unaligned, and bank-crossing */
    assert(s1_photo_test_addr_to_va(0x81000000u, 0x1000u, &cached) == 0u);
    assert(s1_photo_test_addr_to_va(0x01000000u, 0x1000u, &cached) == 0u);
    assert(s1_photo_test_addr_to_va(0x7FFF0000u, 0x20000u, &cached) == 0u);
    assert(s1_photo_test_addr_to_va(0x84000001u, 0x1000u, &cached) == 0u);
    assert(s1_photo_test_addr_to_va(0x960FF000u, 0x2000u, &cached) == 0u);
    assert(s1_photo_test_addr_to_va(0xEFFFE000u, 0x4000u, &cached) == 0u);

    /* 2. Still-DAG 0x110B serialization: CDU (idx 2) precedes Resizer (idx 3) on same y_addr */
    uint8_t ctx_buf[0x40];
    uint8_t stages[5u * S1_DAG_STAGE_STRIDE];
    uint8_t cfg[0x210];
    uint32_t desc_shared[4] = { 1u, 0u, 0x88000000u, 0u };
    uint32_t desc_other[4]  = { 1u, 0u, 0x8C000000u, 0u };
    memset(ctx_buf, 0, sizeof(ctx_buf));
    memset(stages, 0, sizeof(stages));
    memset(cfg, 0, sizeof(cfg));
    *(uint8_t **)(ctx_buf + 0x14u) = stages;
    *(uint8_t **)(ctx_buf + 0x24u) = cfg;

    /* Stage 0: ISP (kind=0), Stage 1: RAW (kind=2, dep=0),
     * Stage 2: CDU (kind=4, dep=bit0, shared Y),
     * Stage 3: Resizer (kind=1, dep=bit0, shared Y),
     * Stage 4: Thumbnail CDU (kind=4, dep=bit3, other Y) */
    const uint32_t kinds[5] = { 0u, 2u, 4u, 1u, 4u };
    const uint32_t deps[5]  = { 0u, 1u, 1u, 1u, (1u << 3) };
    for (uint32_t i = 0u; i < 5u; ++i) {
        uint8_t *st = stages + i * S1_DAG_STAGE_STRIDE;
        *(uint32_t *)(void *)(st + 0x00u)             = 0x100u + i; /* Tag to track permutation */
        *(uint32_t *)(void *)(st + S1_DAG_OFF_DEP)    = deps[i];
        *(uint32_t *)(void *)(st + S1_DAG_OFF_KIND)   = kinds[i];
        if (i == 2u || i == 3u)
            *(const uint8_t **)(void *)(st + S1_DAG_OFF_SRC_DESC) = (const uint8_t *)desc_shared;
        else if (i == 4u)
            *(const uint8_t **)(void *)(st + S1_DAG_OFF_SRC_DESC) = (const uint8_t *)desc_other;
    }
    /* Put stage index 2 (CDU) into cfg+0x1D8, stage index 3 (Resizer) into cfg+0x1F0,
     * and put bitflags = 2 (intentionally < count!) into cfg+0x1F4 which MUST NOT be remapped! */
    *(uint32_t *)(void *)(cfg + 0x1D8u) = 2u;
    *(uint32_t *)(void *)(cfg + 0x1F0u) = 3u;
    *(uint32_t *)(void *)(cfg + 0x1F4u) = 2u; /* Bitflags — MUST STAY 2! */

    uint32_t cnt = 5u;
    uint32_t added = s1_photo_test_dag_serialize(ctx_buf, &cnt);
    assert(added == 1u);

    /* Find new positions of old stage 2 (tag 0x102 = CDU) and old stage 3 (tag 0x103 = Resizer) */
    uint32_t pos_cdu = 99u, pos_rsz = 99u;
    for (uint32_t i = 0u; i < 5u; ++i) {
        const uint8_t *st = stages + i * S1_DAG_STAGE_STRIDE;
        uint32_t tag = *(const uint32_t *)(const void *)(st + 0x00u);
        uint32_t dep = *(const uint32_t *)(const void *)(st + S1_DAG_OFF_DEP);
        uint32_t allowed = (i == 0u) ? 0u : ((1u << i) - 1u);
        assert((dep & ~allowed) == 0u); /* Strict single-pass forward-scan invariant! */
        if (tag == 0x102u) pos_cdu = i;
        if (tag == 0x103u) pos_rsz = i;
    }
    assert(pos_rsz < pos_cdu);
    assert((*(const uint32_t *)(const void *)(stages + pos_cdu * S1_DAG_STAGE_STRIDE + S1_DAG_OFF_DEP) & (1u << pos_rsz)) != 0u);
    assert(*(const uint32_t *)(const void *)(cfg + 0x1D8u) == pos_cdu);
    assert(*(const uint32_t *)(const void *)(cfg + 0x1F0u) == pos_rsz);
    assert(*(const uint32_t *)(const void *)(cfg + 0x1F4u) == 2u); /* Bitflags UNTOUCHED! */

    /* 3. Coupled super-node preservation (0x0025DD4E trig==2/3 & 0x0026785C Resizer +0x40!=0):
     *    Stages 3 (paired Resizer A, +0x40=1, shared Y), 4 (paired Resizer B, trig=3), and
     *    5 (follow-up stage, trig=2) MUST move as ONE atomic contiguous block ahead of CDU 2! */
    uint8_t stages7[7u * S1_DAG_STAGE_STRIDE];
    memset(stages7, 0, sizeof(stages7));
    memset(cfg, 0, sizeof(cfg));
    *(uint8_t **)(ctx_buf + 0x14u) = stages7;
    *(uint8_t **)(ctx_buf + 0x24u) = cfg;

    const uint32_t k7[7]    = { 0u, 2u, 4u, 1u, 1u, 4u, 4u };
    const uint32_t trig7[7] = { 0u, 4u, 4u, 4u, 3u, 2u, 4u };
    const uint32_t dep7[7]  = { 0u, 1u, 1u, 1u, 1u, (1u << 4), (1u << 3) };
    for (uint32_t i = 0u; i < 7u; ++i) {
        uint8_t *st = stages7 + i * S1_DAG_STAGE_STRIDE;
        *(uint32_t *)(void *)(st + 0x00u)             = 0x200u + i;
        *(uint32_t *)(void *)(st + 0x04u)             = trig7[i];
        *(uint32_t *)(void *)(st + S1_DAG_OFF_DEP)    = dep7[i];
        *(uint32_t *)(void *)(st + S1_DAG_OFF_KIND)   = k7[i];
        if (i == 3u) *(uint32_t *)(void *)(st + 0x40u) = 1u; /* Paired Resizer! */
        if (i == 2u || i == 3u)
            *(const uint8_t **)(void *)(st + S1_DAG_OFF_SRC_DESC) = (const uint8_t *)desc_shared;
        else if (i >= 4u)
            *(const uint8_t **)(void *)(st + S1_DAG_OFF_SRC_DESC) = (const uint8_t *)desc_other;
    }
    *(uint32_t *)(void *)(cfg + 0x1D8u) = 2u;
    *(uint32_t *)(void *)(cfg + 0x1DCu) = 3u;
    *(uint32_t *)(void *)(cfg + 0x1E0u) = 4u;
    *(uint32_t *)(void *)(cfg + 0x1E4u) = 5u;
    *(uint32_t *)(void *)(cfg + 0x1F4u) = 3u; /* Flags: MUST STAY 3! */

    uint32_t cnt7 = 7u;
    /* Adds 2 edges: CDU 2 <- Resizer 3 (desc_shared) AND CDU 6 <- Resizer 4 (desc_other) */
    assert(s1_photo_test_dag_serialize(ctx_buf, &cnt7) == 2u);
    uint32_t p2 = 99u, p3 = 99u, p4 = 99u, p5 = 99u, p6 = 99u;
    for (uint32_t i = 0u; i < 7u; ++i) {
        const uint8_t *st = stages7 + i * S1_DAG_STAGE_STRIDE;
        uint32_t tag = *(const uint32_t *)(const void *)(st + 0x00u);
        uint32_t dep = *(const uint32_t *)(const void *)(st + S1_DAG_OFF_DEP);
        uint32_t allowed = (i == 0u) ? 0u : ((1u << i) - 1u);
        assert((dep & ~allowed) == 0u);
        if (tag == 0x202u) p2 = i;
        if (tag == 0x203u) p3 = i;
        if (tag == 0x204u) p4 = i;
        if (tag == 0x205u) p5 = i;
        if (tag == 0x206u) p6 = i;
    }
    assert(p3 < p2 && p4 < p6);
    assert(p4 == p3 + 1u && p5 == p4 + 1u); /* Atomic super-node contiguity preserved! */
    assert((*(const uint32_t *)(const void *)(stages7 + p6 * S1_DAG_STAGE_STRIDE + S1_DAG_OFF_DEP) & (1u << p4)) != 0u);
    assert(*(const uint32_t *)(const void *)(cfg + 0x1D8u) == p2);
    assert(*(const uint32_t *)(const void *)(cfg + 0x1DCu) == p3);
    assert(*(const uint32_t *)(const void *)(cfg + 0x1E0u) == p4);
    assert(*(const uint32_t *)(const void *)(cfg + 0x1E4u) == p5);
    assert(*(const uint32_t *)(const void *)(cfg + 0x1F4u) == 3u);

    /* 4. Intra-chain cycle guard: if CDU (idx 2) is coupled immediately before Resizer (idx 3, trig=3),
     *    adding CDU<-Resizer would break hardware coupling -> MUST safely refuse (added==0)! */
    memset(stages7, 0, sizeof(stages7));
    for (uint32_t i = 0u; i < 4u; ++i) {
        uint8_t *st = stages7 + i * S1_DAG_STAGE_STRIDE;
        *(uint32_t *)(void *)(st + 0x00u)          = 0x300u + i;
        *(uint32_t *)(void *)(st + 0x04u)          = (i == 3u) ? 3u : 4u;
        *(uint32_t *)(void *)(st + S1_DAG_OFF_DEP) = (i > 0u) ? 1u : 0u;
        *(uint32_t *)(void *)(st + S1_DAG_OFF_KIND)= (i == 0u) ? 0u : ((i == 2u) ? 4u : 1u);
        if (i == 2u || i == 3u)
            *(const uint8_t **)(void *)(st + S1_DAG_OFF_SRC_DESC) = (const uint8_t *)desc_shared;
    }
    uint32_t cnt4 = 4u;
    assert(s1_photo_test_dag_serialize(ctx_buf, &cnt4) == 0u);

    printf("[PASS] test_still_dag_and_mmu\n");
}

typedef struct {
    uint8_t  visit[4000];
    uint32_t call_cnt;
    uint32_t fp_val;
    uint8_t  last_from_lv;
} PlannerTrack;

static uint32_t host_fp_cb(void *ctx, int do_inv) {
    (void)do_inv;
    return ((PlannerTrack *)ctx)->fp_val;
}

static void planner_record_cb(void *ctx, S1PhotoPass *pass) {
    PlannerTrack *pt = (PlannerTrack *)ctx;
    pt->call_cnt++;
    pt->last_from_lv = pass->from_lv_capture;
    for (uint32_t s = 0u; s < pass->slice_count; ++s) {
        const S1PhotoSlice *sl = &pass->slices[s];
        for (uint32_t r = 0u; r < sl->h; ++r) {
            uint32_t pr = sl->phys_row0 + r * sl->phys_step;
            assert(pr < 4000u);
            pt->visit[pr]++;
        }
    }
    pt->fp_val = 0xCAFEBABEu;
    pass->modified = 1u;
}

static void fill_cdu_param(uint8_t p[0xD0], uint32_t y_dma, uint32_t c_dma,
                           uint32_t w, uint32_t h, uint32_t ys, uint32_t cs,
                           uint32_t fmt48, uint32_t max_bytes) {
    memset(p, 0, 0xD0);
    *(uint32_t *)(void *)(p + 0x00u) = 0u;
    *(uint32_t *)(void *)(p + 0x04u) = y_dma;
    *(uint32_t *)(void *)(p + 0x08u) = c_dma;
    *(uint32_t *)(void *)(p + 0x20u) = w;
    *(uint32_t *)(void *)(p + 0x24u) = h;
    *(uint32_t *)(void *)(p + 0x28u) = ys;
    *(uint32_t *)(void *)(p + 0x2Cu) = cs;
    *(uint32_t *)(void *)(p + 0x48u) = fmt48;
    *(uint32_t *)(void *)(p + 0x74u) = max_bytes;
}

static void test_cdu_lru_exact_once_planner(void) {
    PlannerTrack pt;
    memset(&pt, 0, sizeof(pt));
    pt.fp_val = 0x11223344u;

    s1_photo_test_reset();
    s1_photo_test_set_fp_cb(host_fp_cb, &pt);
    S1PhotoEffectSpec spec;
    spec.plugin_fourcc = 0x54455354u;
    spec.flags         = S1_PHOTO_FLAG_DECIMATED_NV16 | S1_PHOTO_FLAG_NV12;
    spec.min_w         = 1024u;
    spec.min_h         = 512u;
    spec.ctx           = &pt;
    spec.process       = planner_record_cb;
    S1PhotoHandle h = s1_photo_register(&spec);
    assert(h >= 0 && s1_photo_set_active(h, 1) == 0);

    uint8_t p[0xD0];
    const uint32_t Y_DMA = 0x97000000u; /* Uncached Bank 1 */
    const uint32_t C_DMA = 0x99000000u; /* 32 MiB apart -> roomy */
    const uint32_t W = 6000u, H = 4000u, YS = 6016u;

    /* Pass 1: k=3 decimated estimate (MCU-8 rounded h=1336 -> 4008 > 4000, wait: 1336*3*6016 <= 32 MiB)
     * Use exact tight-pack C_DMA = Y_DMA + H*YS so Pass-1 MCU-8 clamp triggers AND Pass-2 emits phase-0 tail! */
    const uint32_t C_TIGHT = Y_DMA + H * YS; /* Exact 4000-row plane! */
    fill_cdu_param(p, Y_DMA, C_TIGHT, W, 1336u, YS * 3u, YS * 3u, 1u, 0xFFFFFFFFu);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 1u);

    /* Interleaved 160x120 EXIF thumbnail on CH1 — MUST NOT wipe LRU! */
    fill_cdu_param(p, 0x9E000000u, 0x9E010000u, 160u, 120u, 256u, 256u, 1u, 65536u);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 1u);

    /* Pass 2: Full 6000x4000 final encode -> remainder slices (phase 1, phase 2 + phase-0 tail!) */
    fill_cdu_param(p, Y_DMA, C_TIGHT, W, H, YS, YS, 1u, 8000000u);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 2u);

    /* Pass 3: Duplicate retry of exact same frame -> MUST SKIP_DUP! */
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 2u);

    /* Assert EVERY physical row 0..3999 was visited EXACTLY ONCE! */
    for (uint32_t r = 0u; r < H; ++r)
        assert(pt.visit[r] == 1u);

    /* Regression test for DC-S1 Pool 0x2C top 256 MiB (DMA PA 0x70000000..0x7FFFFFFF -> VA 0xF0000000..0xFFFFFFFF):
     * Main 24MP JPEG placed near 0x7D000000 with tight-pack C plane MUST bake cleanly with zero 32-bit wrap! */
    memset(&pt, 0, sizeof(pt));
    pt.fp_val = 0x55667788u;
    const uint32_t Y_TOP = 0x7B000000u;           /* -> CPU VA 0xFB000000 */
    const uint32_t C_TOP = Y_TOP + H * YS;        /* -> CPU VA 0xFC6F2000, ends ~0xFDDE4000 < 0xFFFFFFFF */
    fill_cdu_param(p, Y_TOP, C_TOP, W, 1336u, YS * 3u, YS * 3u, 1u, 0xFFFFFFFFu);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 1u);
    fill_cdu_param(p, Y_TOP, C_TOP, W, H, YS, YS, 1u, 8000000u);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 2u);
    for (uint32_t r = 0u; r < H; ++r)
        assert(pt.visit[r] == 1u);

    /* Regression test for real DC-S1 Main 6000x4000 optical-crop YUV (P1028200.JPG bug):
     * 0x0024BBBA adds crop_y*y_stride + crop_x to y_addr/c_addr where crop_x is even (e.g. +16 B,
     * NOT 32-byte aligned!) and y_stride=6144 > nat_stride=6016.
     * Pass 1 (decimated k=4, h=1000, stride=24576 -> not multiple of nat_stride=6016) cleanly SKIP_EST,
     * Pass 2 (full 6000x4000, stride=6144) MUST bake ALL 4000 rows exactly once with 0 errors! */
    memset(&pt, 0, sizeof(pt));
    pt.fp_val = 0x99AABBCCu;
    const uint32_t YS_CROP = 6144u;
    const uint32_t Y_CROP  = 0x70000000u + 16u * YS_CROP + 16u; /* +16B crop_x (2B aligned, NOT 32B!) */
    const uint32_t C_CROP  = Y_CROP + 4096u * YS_CROP;
    fill_cdu_param(p, Y_CROP, C_CROP, W, 1000u, YS_CROP * 4u, YS_CROP * 4u, 1u, 0xFFFFFFFFu);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 0u); /* Pass 1 cleanly skipped as non-nat_stride estimate */
    fill_cdu_param(p, Y_CROP, C_CROP, W, H, YS_CROP, YS_CROP, 1u, 8000000u);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 1u);
    for (uint32_t r = 0u; r < H; ++r)
        assert(pt.visit[r] == 1u);
    /* Retry of cropped frame MUST SKIP_DUP */
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 1u);

    /* Regression test for real DC-S1 V2.40 MC892 DDRC_1 (0x7C181004) Main 6000x4000 JPEG:
     *   1) Bank-padded contiguous planes: y_stride = c_stride = 12800 (0x3200 >= 2*6016!):
     *      - Decimated Pass 1 (6000x1336, ys=38400, hw_is_est=1) -> SKIP_EST
     *      - Final Pass 2 (6000x4000, ys=12800, hw_is_est=0) -> MUST BAKE ALL 4000 ROWS!
     *   2) Bank-padded full-frame Pass 1 (6000x4000, ys=12800, hw_is_est=1) -> BAKE_FULL,
     *      followed by Final Pass 2 (hw_is_est=0) -> SKIP_DUP (exact-once!)
     *   3) Bank-padded + row-interleaved Y/C inside single allocation:
     *      y_stride = c_stride = 25600 (0x6400 -> y_bytes = 102.38 MiB > 64 MiB!),
     *      c_dma = y_dma + 12800 (disjoint interleaved rows), Pass 1 ys = 102400 (> 65408!) */
    memset(&pt, 0, sizeof(pt));
    pt.fp_val = 0xA1B2C3D4u;
    const uint32_t YS_BANK = 12800u;
    const uint32_t Y_BANK  = 0x20000010u; /* Uncached Pool 0x2C + 16B optical crop_x */
    const uint32_t C_BANK  = Y_BANK + 4096u * YS_BANK;
    fill_cdu_param(p, Y_BANK, C_BANK, W, 1336u, YS_BANK * 3u, YS_BANK * 3u, 1u, 0xFFFFFFFFu);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 0u);
    fill_cdu_param(p, Y_BANK, C_BANK, W, H, YS_BANK, YS_BANK, 1u, 12000000u);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 1u);
    for (uint32_t r = 0u; r < H; ++r) assert(pt.visit[r] == 1u);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 1u);

    memset(&pt, 0, sizeof(pt));
    pt.fp_val = 0xB2C3D4E5u;
    fill_cdu_param(p, Y_BANK, C_BANK, W, H, YS_BANK, YS_BANK, 1u, 0xFFFFFFFFu);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 1u);
    fill_cdu_param(p, Y_BANK, C_BANK, W, H, YS_BANK, YS_BANK, 1u, 12000000u);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 1u);
    for (uint32_t r = 0u; r < H; ++r) assert(pt.visit[r] == 1u);

    memset(&pt, 0, sizeof(pt));
    pt.fp_val = 0xC3D4E5F6u;
    const uint32_t YS_ILV = 25600u;
    const uint32_t Y_ILV  = 0x30000008u;
    const uint32_t C_ILV  = Y_ILV + 12800u; /* Row-interleaved inside same buffer! */
    fill_cdu_param(p, Y_ILV, C_ILV, W, 1000u, YS_ILV * 4u, YS_ILV * 4u, 1u, 0xFFFFFFFFu);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 0u);
    fill_cdu_param(p, Y_ILV, C_ILV, W, H, YS_ILV, YS_ILV, 1u, 16000000u);
    s1_photo_test_dispatch_cdu(p);
    assert(pt.call_cnt == 1u);
    for (uint32_t r = 0u; r < H; ++r) assert(pt.visit[r] == 1u);

    S1PhotoStats pst;
    s1_photo_get_stats(&pst);
    assert(pst.err_addr == 0u && pst.err_geom == 0u);

    /* 10-shot continuous burst simulation: interleaved CH0 6000x4000 Main + CH1 1920x1280 RW2 preview +
     * CH1 160x120 EXIF thumbs across rotating Pool 0x2C ring buffers.
     * Verifies lock-free EXIF thumb fast-skip, zero double-bakes, and zero geometry/addr errors! */
    s1_photo_test_reset();
    s1_photo_test_set_fp_cb(host_fp_cb, &pt);
    h = s1_photo_register(&spec);
    assert(h >= 0 && s1_photo_set_active(h, 1) == 0);
    for (uint32_t shot = 0u; shot < 10u; ++shot) {
        memset(&pt, 0, sizeof(pt));
        pt.fp_val = 0x10000000u + shot;
        uint32_t base_main = 0x10000000u + (shot % 8u) * 0x06800000u; /* Rotating Pool 0x2C slots */
        uint32_t y_m = base_main + 16u;
        uint32_t c_m = y_m + 4096u * YS_BANK;
        uint32_t y_r = 0x62000000u + (shot % 4u) * 0x00800000u;      /* CH1 1920x1280 RW2 preview */
        uint32_t c_r = y_r + 1280u * 1920u;

        /* Pass 1: CH0 decimated estimate -> SKIP_EST */
        fill_cdu_param(p, y_m, c_m, W, 1336u, YS_BANK * 3u, YS_BANK * 3u, 1u, 0xFFFFFFFFu);
        s1_photo_test_dispatch_cdu(p);
        assert(pt.call_cnt == 0u);

        /* Interleaved CH1 160x120 EXIF thumb -> lock-free fast-skip before s_cdu_lock! */
        fill_cdu_param(p, 0x68000000u + shot * 0x10000u, 0x68008000u + shot * 0x10000u, 160u, 120u, 256u, 256u, 1u, 32768u);
        s1_photo_test_dispatch_cdu(p);
        assert(pt.call_cnt == 0u);

        /* Pass 2: CH0 full 6000x4000 Main JPEG -> BAKE_FULL */
        fill_cdu_param(p, y_m, c_m, W, H, YS_BANK, YS_BANK, 1u, 12000000u);
        s1_photo_test_dispatch_cdu(p);
        assert(pt.call_cnt == 1u);
        for (uint32_t r = 0u; r < H; ++r) assert(pt.visit[r] == 1u);

        /* Pass 3: CH1 1920x1280 RW2 embedded preview -> BAKE_FULL */
        memset(pt.visit, 0, sizeof(pt.visit));
        pt.fp_val = 0x20000000u + shot;
        fill_cdu_param(p, y_r, c_r, 1920u, 1280u, 1920u, 1920u, 1u, 1000000u);
        s1_photo_test_dispatch_cdu(p);
        assert(pt.call_cnt == 2u);
        for (uint32_t r = 0u; r < 1280u; ++r) assert(pt.visit[r] == 1u);

        /* Interleaved CH1 160x120 EXIF thumb + CH0 Main retry -> SKIP_DUP (LRU intact!) */
        fill_cdu_param(p, 0x68000000u + shot * 0x10000u, 0x68008000u + shot * 0x10000u, 160u, 120u, 256u, 256u, 1u, 32768u);
        s1_photo_test_dispatch_cdu(p);
        pt.fp_val = 0xCAFEBABEu;
        fill_cdu_param(p, y_m, c_m, W, H, YS_BANK, YS_BANK, 1u, 12000000u);
        s1_photo_test_dispatch_cdu(p);
        assert(pt.call_cnt == 2u);
    }
    s1_photo_get_stats(&pst);
    assert(pst.bakes_run == 20u && pst.skip_dup == 10u && pst.skip_est == 10u);
    assert(pst.err_addr == 0u && pst.err_geom == 0u);

    /* Verify dram_sleep shutdown teardown cleanly disables active effects & drains CDU! */
    extern void s1_photo_shutdown(void);
    s1_photo_shutdown();
    s1_photo_get_stats(&pst);
    assert(pst.active_count == 0u && pst.dag_refcount == 0u && pst.hooks_installed == 0u);

    /* Unused C_DMA silence */
    (void)C_DMA;
    printf("[PASS] test_cdu_lru_exact_once_planner\n");
}

static void test_jpeg_bake_17_33_nv16_nv12_bayer(void) {
    static uint32_t lut17[S1L_YCBCR17_NODES];
    static uint32_t lut33[S1L_YCBCR33_NODES];
    static uint8_t  y17[S1L_YCBCR17_NODES];
    const uint32_t W = 64u, H = 36u;
    uint8_t y_buf[64u * 36u], y_ref[64u * 36u], y_2p[64u * 36u];
    int8_t  c_buf[64u * 36u], c_ref[64u * 36u], c_2p[64u * 36u];

    /* 1. Exact 0-LSB Identity on 17^3 & 33^3 (NV16 & NV12) with DITHER_OFF */
    s1_lut_fill_identity(lut17, 17u);
    s1_lut_fill_identity(lut33, 33u);
    for (uint32_t i = 0u; i < S1L_YCBCR17_NODES; ++i) y17[i] = (uint8_t)(lut17[i] & 0xFFu);

    for (uint32_t r = 0u; r < H; ++r) {
        for (uint32_t x = 0u; x < W; ++x) {
            y_ref[r * W + x] = (uint8_t)((r * 7u + x * 4u) & 0xFFu);
            c_ref[r * W + x] = (int8_t)((((r * 5u + x * 3u) & 0x7Fu) - 64));
        }
    }

    for (uint32_t gi = 0u; gi < 2u; ++gi) {
        uint8_t grid = gi ? 33u : 17u;
        const uint32_t *lt = gi ? lut33 : lut17;
        memcpy(y_buf, y_ref, sizeof(y_buf));
        memcpy(c_buf, c_ref, sizeof(c_buf));
        s1_lut_bake_host_slice(y_buf, c_buf, W, H, W, W, 0u, 1u, 1u, grid, 0u, S1_LUT_DITHER_OFF, y17, lt);
        assert(memcmp(y_buf, y_ref, sizeof(y_buf)) == 0);
        assert(memcmp(c_buf, c_ref, sizeof(c_buf)) == 0);

        memcpy(y_buf, y_ref, sizeof(y_buf));
        memcpy(c_buf, c_ref, sizeof(c_buf));
        s1_lut_bake_host_slice(y_buf, c_buf, W, H, W, W, 0u, 1u, 0u, grid, 0u, S1_LUT_DITHER_OFF, y17, lt);
        assert(memcmp(y_buf, y_ref, sizeof(y_buf)) == 0);
        assert(memcmp(c_buf, c_ref, W * (H / 2u)) == 0);
    }

    /* 2. Cross-pass bit-exactness with 4x4 Bayer STD & STRONG on non-trivial LUT (k=3 2-pass == 1-pass!) */
    for (uint32_t i = 0u; i < S1L_YCBCR33_NODES; ++i) {
        uint32_t y  = lut33[i] & 0xFFu;
        uint32_t cb = (lut33[i] >> 8) & 0xFFu;
        uint32_t cr = (lut33[i] >> 16) & 0xFFu;
        uint32_t yo = (y * 9u) / 10u + 12u;
        uint32_t cbo = (cb * 7u + 128u) / 8u;
        uint32_t cro = (cr * 9u + 128u) / 10u;
        lut33[i] = (yo > 255u ? 255u : yo) | ((cbo & 0xFFu) << 8) | ((cro & 0xFFu) << 16);
    }
    for (uint8_t dm = S1_LUT_DITHER_STD; dm <= S1_LUT_DITHER_STRONG; ++dm) {
        memcpy(y_buf, y_ref, sizeof(y_buf));
        memcpy(c_buf, c_ref, sizeof(c_buf));
        s1_lut_bake_host_slice(y_buf, c_buf, W, H, W, W, 0u, 1u, 1u, 33u, 0u, dm, 0, lut33);

        memcpy(y_2p, y_ref, sizeof(y_2p));
        memcpy(c_2p, c_ref, sizeof(c_2p));
        /* Pass 1: phase 0, step 3 (rows 0,3,6,...,33) */
        s1_lut_bake_host_slice(y_2p, c_2p, W, H / 3u, W * 3u, W * 3u, 0u, 3u, 1u, 33u, 0u, dm, 0, lut33);
        /* Pass 2: phase 1 & phase 2, step 3 */
        s1_lut_bake_host_slice(y_2p + W, c_2p + W, W, H / 3u, W * 3u, W * 3u, 1u, 3u, 1u, 33u, 0u, dm, 0, lut33);
        s1_lut_bake_host_slice(y_2p + 2u * W, c_2p + 2u * W, W, H / 3u, W * 3u, W * 3u, 2u, 3u, 1u, 33u, 0u, dm, 0, lut33);

        assert(memcmp(y_buf, y_2p, sizeof(y_buf)) == 0);
        assert(memcmp(c_buf, c_2p, sizeof(c_buf)) == 0);
    }

    /* 3. Zero-DC-bias check on flat gray (Y=128) with STD & STRONG Bayer */
    memset(y_buf, 128, sizeof(y_buf));
    memset(c_buf, 0, sizeof(c_buf));
    s1_lut_bake_host_slice(y_buf, c_buf, W, H, W, W, 0u, 1u, 1u, 17u, 0u, S1_LUT_DITHER_STD, y17, lut17);
    int64_t sum_err = 0;
    for (uint32_t i = 0u; i < W * H; ++i) sum_err += (int64_t)y_buf[i] - 128;
    assert(sum_err == 0); /* Exact 0.000 DC bias over 4x4 tiled image! */

    /* 4. Monochrome fast path: 0-LSB bit-exact Y to Color path + pure neutral C=0
     *    (and 0-LSB bit-exact on BOTH Y and C under DITHER_OFF) */
    for (uint32_t i = 0u; i < S1L_YCBCR17_NODES; ++i) {
        uint32_t y = lut17[i] & 0xFFu;
        lut17[i] = y | (128u << 8) | (128u << 16);
        y17[i] = (uint8_t)y;
    }
    memcpy(y_buf, y_ref, sizeof(y_buf)); memcpy(c_buf, c_ref, sizeof(c_buf));
    memcpy(y_2p,  y_ref, sizeof(y_2p));  memcpy(c_2p,  c_ref, sizeof(c_2p));
    s1_lut_bake_host_slice(y_buf, c_buf, W, H, W, W, 0u, 1u, 1u, 17u, 1u, S1_LUT_DITHER_STD, y17, lut17);
    s1_lut_bake_host_slice(y_2p,  c_2p,  W, H, W, W, 0u, 1u, 1u, 17u, 0u, S1_LUT_DITHER_STD, y17, lut17);
    assert(memcmp(y_buf, y_2p, sizeof(y_buf)) == 0);
    for (uint32_t i = 0u; i < W * H; ++i) assert(c_buf[i] == 0);

    memcpy(y_buf, y_ref, sizeof(y_buf)); memcpy(c_buf, c_ref, sizeof(c_buf));
    memcpy(y_2p,  y_ref, sizeof(y_2p));  memcpy(c_2p,  c_ref, sizeof(c_2p));
    s1_lut_bake_host_slice(y_buf, c_buf, W, H, W, W, 0u, 1u, 1u, 17u, 1u, S1_LUT_DITHER_OFF, y17, lut17);
    s1_lut_bake_host_slice(y_2p,  c_2p,  W, H, W, W, 0u, 1u, 1u, 17u, 0u, S1_LUT_DITHER_OFF, y17, lut17);
    assert(memcmp(y_buf, y_2p, sizeof(y_buf)) == 0);
    assert(memcmp(c_buf, c_2p, sizeof(c_buf)) == 0);

    /* 5. Uncached 1024-px L1 burst-bounce tiling + unified multi-slice dispatch:
     *    Must be 0-LSB BIT-EXACT against direct cached baking on non-1024-multiple width (w=1620)! */
    const uint32_t BW = 1620u, BH = 24u;
    static uint8_t by_unc[1620u * 24u], by_dir[1620u * 24u];
    static int8_t  bc_unc[1620u * 24u], bc_dir[1620u * 24u];
    static S1BakeBounce host_bounce[3];
    for (uint32_t r = 0u; r < BH; ++r) {
        for (uint32_t x = 0u; x < BW; ++x) {
            by_dir[r * BW + x] = (uint8_t)((r * 13u + x * 5u) & 0xFFu);
            bc_dir[r * BW + x] = (int8_t)((((r * 7u + x * 3u) & 0x7Fu) - 64));
        }
    }
    /* Test both NV16 color (33^3, 2-slice k=2 remainder) and NV12 mono (17^3) */
    memcpy(by_unc, by_dir, sizeof(by_unc));
    memcpy(bc_unc, bc_dir, sizeof(bc_unc));
    S1PhotoPass pass_dir, pass_unc;
    memset(&pass_dir, 0, sizeof(pass_dir));
    pass_dir.w = BW; pass_dir.h = BH; pass_dir.bake_h = BH; pass_dir.phys_h = BH;
    pass_dir.row_span = (BW + 31u) & ~31u;
    pass_dir.is_nv16 = 1u; pass_dir.y_cached = 1; pass_dir.c_cached = 1;
    pass_dir.slice_count = 2u;
    pass_dir.slices[0].y_va = (uint32_t)(uintptr_t)by_dir;
    pass_dir.slices[0].c_va = (uint32_t)(uintptr_t)bc_dir;
    pass_dir.slices[0].h = BH / 2u; pass_dir.slices[0].ys = BW * 2u; pass_dir.slices[0].cs = BW * 2u;
    pass_dir.slices[0].phys_row0 = 0u; pass_dir.slices[0].phys_step = 2u;
    pass_dir.slices[1].y_va = (uint32_t)(uintptr_t)(by_dir + BW);
    pass_dir.slices[1].c_va = (uint32_t)(uintptr_t)(bc_dir + BW);
    pass_dir.slices[1].h = BH / 2u; pass_dir.slices[1].ys = BW * 2u; pass_dir.slices[1].cs = BW * 2u;
    pass_dir.slices[1].phys_row0 = 1u; pass_dir.slices[1].phys_step = 2u;

    pass_unc = pass_dir;
    pass_unc.y_cached = 0; pass_unc.c_cached = 0;
    pass_unc.slices[0].y_va = (uint32_t)(uintptr_t)by_unc;
    pass_unc.slices[0].c_va = (uint32_t)(uintptr_t)bc_unc;
    pass_unc.slices[1].y_va = (uint32_t)(uintptr_t)(by_unc + BW);
    pass_unc.slices[1].c_va = (uint32_t)(uintptr_t)(bc_unc + BW);

    s_s1_bake_host_hi = (uintptr_t)by_dir & ~(uintptr_t)0xFFFFFFFFu;
    assert(((uintptr_t)bc_dir & ~(uintptr_t)0xFFFFFFFFu) == s_s1_bake_host_hi);
    assert(((uintptr_t)by_unc & ~(uintptr_t)0xFFFFFFFFu) == s_s1_bake_host_hi);
    assert(((uintptr_t)bc_unc & ~(uintptr_t)0xFFFFFFFFu) == s_s1_bake_host_hi);
    s1_lut_bake_pass(0, 0, &pass_dir, 33u, 0u, S1_LUT_DITHER_STD, 0, lut33, host_bounce);
    s1_lut_bake_pass(0, 0, &pass_unc, 33u, 0u, S1_LUT_DITHER_STD, 0, lut33, host_bounce);
    assert(memcmp(by_dir, by_unc, sizeof(by_dir)) == 0);
    assert(memcmp(bc_dir, bc_unc, sizeof(bc_dir)) == 0);

    /* NV12 mono with uncached burst_zero */
    for (uint32_t r = 0u; r < BH; ++r) {
        for (uint32_t x = 0u; x < BW; ++x) {
            by_dir[r * BW + x] = (uint8_t)((r * 11u + x * 9u) & 0xFFu);
            bc_dir[r * BW + x] = (int8_t)((((r * 3u + x * 7u) & 0x7Fu) - 64));
        }
    }
    memcpy(by_unc, by_dir, sizeof(by_unc));
    memcpy(bc_unc, bc_dir, sizeof(bc_unc));
    pass_dir.is_nv16 = 0u; pass_dir.slice_count = 1u;
    pass_dir.slices[0].y_va = (uint32_t)(uintptr_t)by_dir;
    pass_dir.slices[0].c_va = (uint32_t)(uintptr_t)bc_dir;
    pass_dir.slices[0].h = BH; pass_dir.slices[0].ys = BW; pass_dir.slices[0].cs = BW;
    pass_dir.slices[0].phys_row0 = 0u; pass_dir.slices[0].phys_step = 1u;
    pass_unc = pass_dir;
    pass_unc.y_cached = 0; pass_unc.c_cached = 0;
    pass_unc.slices[0].y_va = (uint32_t)(uintptr_t)by_unc;
    pass_unc.slices[0].c_va = (uint32_t)(uintptr_t)bc_unc;
    s1_lut_bake_pass(0, 0, &pass_dir, 17u, 1u, S1_LUT_DITHER_STRONG, y17, lut17, host_bounce);
    s1_lut_bake_pass(0, 0, &pass_unc, 17u, 1u, S1_LUT_DITHER_STRONG, y17, lut17, host_bounce);
    assert(memcmp(by_dir, by_unc, sizeof(by_dir)) == 0);
    assert(memcmp(bc_dir, bc_unc, BW * (BH / 2u)) == 0);
    for (uint32_t i = 0u; i < BW * (BH / 2u); ++i) assert(bc_unc[i] == 0);

    printf("[PASS] test_jpeg_bake_17_33_nv16_nv12_bayer\n");
}

static void test_exfat_manifest_list_txt(const char *tmp_root) {
    /* Verify LIST.TXT manifest loading: UTF-8 BOM, comments, long .cube with spaces,
     * custom UTF-8 title via "file|Title", missing file skip, and dedup with dir_list! */
    char mpath[512], cpath[512];
    snprintf(cpath, sizeof(cpath), "%s/LUT/Kodak 2383 Warm Film.cube", tmp_root);
    FILE *fc = fopen(cpath, "wb");
    assert(fc != 0);
    fprintf(fc, "#LUMIXPHOTOSTYLE VLOG\nTITLE \"Kodak 2383\"\nLUT_3D_SIZE 2\n");
    for (int b = 0; b < 2; ++b)
        for (int g = 0; g < 2; ++g)
            for (int r = 0; r < 2; ++r)
                fprintf(fc, "%.6f %.6f %.6f\n", (double)r, (double)g, (double)b);
    fclose(fc);

    snprintf(mpath, sizeof(mpath), "%s/LUT/LIST.TXT", tmp_root);
    FILE *fm = fopen(mpath, "wb");
    assert(fm != 0);
    /* UTF-8 BOM + comment + custom title + stale missing file + duplicate */
    const unsigned char bom[3] = { 0xEF, 0xBB, 0xBF };
    fwrite(bom, 1, 3, fm);
    fprintf(fm, "# User LUT Manifest\r\n");
    fprintf(fm, "Kodak 2383 Warm Film.cube|Kodak Custom\r\n");
    fprintf(fm, "MISSING_FILE.cube\r\n");
    fprintf(fm, "Kodak 2383 Warm Film.cube\r\n");
    fclose(fm);

    S1SdkApi api = build_host_api();
    s_api = &api;
    lut_scan_catalog();
    /* Manifest entry must appear FIRST with custom title & VLOG style, deduplicated! */
    assert(s_cat_cnt >= 1u);
    assert(strcmp(s_mem->catalog[0].fname, "Kodak 2383 Warm Film.cube") == 0);
    assert(strcmp(s_mem->catalog[0].title, "Kodak Custom") == 0);
    assert(s_mem->catalog[0].style == S1_STYLE_VLOG);
    /* Missing file must NOT be in catalog; duplicate must NOT appear twice */
    int hits = 0;
    for (uint32_t i = 0u; i < s_cat_cnt; ++i) {
        assert(strcmp(s_mem->catalog[i].fname, "MISSING_FILE.cube") != 0);
        if (strcmp(s_mem->catalog[i].fname, "Kodak 2383 Warm Film.cube") == 0) hits++;
    }
    assert(hits == 1);

    remove(mpath);
    remove(cpath);
    printf("[PASS] test_exfat_manifest_list_txt\n");
}

static uint32_t s_mock_apply_calls = 0u;
static uint32_t s_mock_last_slot = 99u, s_mock_last_lcd = 99u, s_mock_last_hdmi = 99u;

static void mock_lv_apply_cb(uint32_t slot, uint32_t lcd_en, uint32_t hdmi_en) {
    s_mock_apply_calls++;
    s_mock_last_slot = slot;
    s_mock_last_lcd  = lcd_en;
    s_mock_last_hdmi = hdmi_en;
}

static void test_smp_pri_and_avio_pingpong(void) {
    /* 1. DC-S1 V2.40 WFI Idle tasks (TID 2/3/4 @ 0x00210182..D8) run at pri 217/218/219!
     *    Worker priority MUST be strictly higher priority (< 217) and below real stock tasks (> 209). */
    assert(S1_SMP_BG_WORKER_PRI >= 210u && S1_SMP_BG_WORKER_PRI <= 213u);
    assert(S1_SMP_BG_WORKER_PRI < 217u);
    assert(S1_SMP_COOP_YIELD_MS >= 8u && S1_SMP_COOP_YIELD_MS <= 16u);
    assert(S1_SMP_JOIN_TIMEOUT_MS >= 1000u && S1_SMP_JOIN_TIMEOUT_MS <= 10000u);

    /* 2. AVIO ping-pong buffer swap MUST preserve stock Slot 1 pointer and handle Playback HOLD cleanly */
    static uint16_t buf_a[S1L_BEEF9_WORDS];
    static uint16_t buf_b[S1L_BEEF9_WORDS];
    buf_a[0] = 0xBEEFu; buf_a[1] = 1u;
    buf_b[0] = 0xBEEFu; buf_b[1] = 1u;

    S1LvMockHw hw;
    memset(&hw, 0, sizeof(hw));
    hw.slot_ptrs[1]    = 0x00166000u; /* Stock Slot 1 */
    hw.disp_mode       = 0u;          /* Live View */
    hw.direct_apply_fn = mock_lv_apply_cb;

    S1LvAvioState st;
    s1_lv_avio_init(&st, 0, buf_a);
    st.mock_hw = &hw;

    s_mock_apply_calls = 0u;
    s1_lv_avio_sync(&st, 1);
    assert(st.saved_slot1 == 0x00166000u);
    assert(hw.slot_ptrs[1] == (uint32_t)(uintptr_t)buf_a);
    assert(st.applied == 1u);

    /* Swap to buf_b (ping-pong!) -> saved_slot1 MUST remain stock 0x00166000! */
    s1_lv_avio_set_buf(&st, buf_b);
    s1_lv_avio_sync(&st, 1);
    assert(st.saved_slot1 == 0x00166000u);
    assert(hw.slot_ptrs[1] == (uint32_t)(uintptr_t)buf_b);

    /* Playback HOLD (disp_mode == 2): restores stock Slot 1, sets pending_dirty=1, applied=0,
     * and suppresses V-Log View Assist when lcd_en/hdmi_en != 0 */
    hw.disp_mode = 2u;
    s1_lv_avio_on_apply(&st, 1u, 1u, 1u, 1, mock_lv_apply_cb);
    assert(hw.slot_ptrs[1] == 0x00166000u);
    assert(st.applied == 0u);
    assert(st.pending_dirty == 1u);
    assert(s_mock_last_slot == 0u && s_mock_last_lcd == 0u && s_mock_last_hdmi == 0u);

    /* Return to Live View (disp_mode == 0): re-binds buf_b and force-pushes dirty! */
    hw.disp_mode = 0u;
    hw.lcd_force = 0u; hw.hdmi_force = 0u;
    s1_lv_avio_on_apply(&st, 0u, 0u, 0u, 1, mock_lv_apply_cb);
    assert(hw.slot_ptrs[1] == (uint32_t)(uintptr_t)buf_b);
    assert(hw.lcd_force == 1u && hw.hdmi_force == 1u);
    assert(st.applied == 1u && st.pending_dirty == 0u);
    assert(s_mock_last_slot == 1u && s_mock_last_lcd == 1u && s_mock_last_hdmi == 1u);

    printf("[PASS] test_smp_pri_and_avio_pingpong\n");
}

static void test_real_sd_lut_batch_all(const char *tmp_root) {
    struct stat st;
    if (stat("/home/qh7574/projects/SD-LUT/LIST.TXT", &st) != 0)
        return;

    /* Map A: to a clean temp copy pointing at all 13 real user SD-LUT files */
    char work_root[256], cmd[2048];
    snprintf(work_root, sizeof(work_root), "%s/_real_sd_batch", tmp_root);
    snprintf(cmd, sizeof(cmd),
             "rm -rf \"%s\" && mkdir -p \"%s/LUT\" && cp -a /home/qh7574/projects/SD-LUT/*.cube /home/qh7574/projects/SD-LUT/*.S1L /home/qh7574/projects/SD-LUT/LIST.TXT \"%s/LUT/\"",
             work_root, work_root, work_root);
    int sys_rc = system(cmd);
    assert(sys_rc == 0);

    strncpy(g_root_a, work_root, sizeof(g_root_a) - 1u);
    g_root_a[sizeof(g_root_a) - 1u] = '\0';
    s1_fs_host_set_roots(g_root_a, 0);
    s1_heap_init();
    s_mem = 0;
    s1_style_host_reset(0x00u);

    S1SdkApi api = build_host_api();
    s_api = &api;
    lut_scan_catalog();
    assert(s_cat_cnt == 13u);
    assert(strcmp(s_mem->catalog[3].fname, "GR-Negative.cube") == 0);

    /* Select 4th LUT (GR-Negative.cube, STD) + enable master LUT, then run async-path worker */
    s_work_mode = LUT_WORK_FREE;
    s_style_link = 1;
    s_enabled = 1;
    on_free_l1_chg(2); /* Filmlike-V2.cube -> CNEV (0x08), initially uncached so still STD */
    assert(s_comp_ready == 0u && s1_style_get_fw_raw() == 0x00u);

    s_reconfig_busy = 1u;
    s_batch_busy = 1u;
    assert(lut_batch_worker_body(1) == 0);
    assert(s_batch_busy == 0u && s_reconfig_busy == 0u);
    assert(s_comp_ready == 1u && s_beef_ready == 1u && s_deferred_uitsk_sync == 1u);
    /* Deferred style sync runs on next uiTSK key hook, NOT inside background worker! */
    assert(s1_style_get_fw_raw() == 0x00u);
    assert(on_batch_key_hook(0, 0) == S1_KEY_PASS);
    assert(s_deferred_uitsk_sync == 0u && s1_style_get_fw_raw() == 0x08u);

    /* Verify EVERY ONE of the 13 user LUTs now loads cache-only in O(1) with 0 errors! */
    for (uint32_t i = 0u; i < s_cat_cnt; ++i) {
        uint8_t rb = 1u;
        uint32_t og = 0u;
        uint32_t cap = 0u;
        uint8_t *io = get_dfs_io_buf(&cap);
        assert(lut_load_entry_ex(&api, &s_mem->catalog[i], io, cap,
                                 s_mem->beef_buf[s_beef_idx ^ 1u], s_mem->lut2_raw,
                                 &og, &rb, 0 /* cache-only */, 0, 0, 0) == 0);
        assert(rb == 0u && (og == 17u || og == 33u));
    }

    /* Verify Scheme 1 + Scheme 3 precision toggling on real 33^3 SD LUT (Filmlike-V2.cube):
     *   - Default s_bake_prec == 0 -> s_comp_grid == 17 (instant RAM cap, zero cache rebuild!)
     *   - Toggle s_bake_prec == 1  -> s_comp_grid == 33 + simultaneous comp_ycbcr17 ready! */
    assert(s_bake_prec == 0 && s_comp_grid == 17u);
    on_prec_chg(1);
    assert(s_comp_ready == 1u && s_comp_grid == 33u);
    /* Verify 33^3 preview parity: lut_on_photo_pass MUST bake 1920x1280 / 1620x1080 covers
     * with the exact same 33^3 grid as 24MP Main JPEG so V-Log covers never look washed out! */
    {
        static uint8_t py[1920u * 4u], py_ref[1920u * 4u];
        static int8_t  pc[1920u * 4u], pc_ref[1920u * 4u];
        for (uint32_t i = 0u; i < sizeof(py); ++i) {
            py[i] = py_ref[i] = (uint8_t)((i * 7u) & 0xFFu);
            pc[i] = pc_ref[i] = (int8_t)(((i * 5u) & 0x7Fu) - 64);
        }
        S1PhotoPass pp;
        memset(&pp, 0, sizeof(pp));
        pp.w = 1920u; pp.h = 4u; pp.bake_h = 4u; pp.phys_h = 4u;
        pp.row_span = 1920u; pp.is_nv16 = 1u; pp.slice_count = 1u;
        pp.slices[0].y_va = (uint32_t)(uintptr_t)py;
        pp.slices[0].c_va = (uint32_t)(uintptr_t)pc;
        pp.slices[0].h = 4u; pp.slices[0].ys = 1920u; pp.slices[0].cs = 1920u;
        pp.slices[0].phys_row0 = 0u; pp.slices[0].phys_step = 1u;
        s_s1_bake_host_hi = (uintptr_t)py & ~(uintptr_t)0xFFFFFFFFu;
        assert(((uintptr_t)pc & ~(uintptr_t)0xFFFFFFFFu) == s_s1_bake_host_hi);
        lut_on_photo_pass(0, &pp);

        /* Must match direct 33^3 bake with s_mem->comp_ycbcr bit-for-bit! */
        s1_lut_bake_host_slice(py_ref, pc_ref, 1920u, 4u, 1920u, 1920u, 0u, 1u, 1u, 33u,
                               s_comp_is_mono, S1_LUT_DITHER_STD, s_mem->y17_hot, s_mem->comp_ycbcr);
        assert(memcmp(py, py_ref, sizeof(py)) == 0);
        assert(memcmp(pc, pc_ref, sizeof(pc)) == 0);
    }
    on_prec_chg(0);
    assert(s_comp_ready == 1u && s_comp_grid == 17u);

    /* Regression test for Slot-2-only SD card (A: empty, B: populated) + repeated act_rescan_luts():
     * Must NEVER lose cached .CUBE LUTs or trigger LUT_ERR_NO_CACHE after rescanning! */
    g_root_a[0] = '\0';
    strncpy(g_root_b, work_root, sizeof(g_root_b) - 1u);
    g_root_b[sizeof(g_root_b) - 1u] = '\0';
    s1_fs_host_set_roots(0, g_root_b);
    for (uint32_t round = 0u; round < 5u; ++round) {
        assert(act_rescan_luts(0) == 0);
        assert(s_cat_cnt == 13u && s_cat_cnt_a == 0u && s_cat_cnt_b == 13u && s_cat_cnt_c == 0u);
        assert(s_last_apply_rc == 0 && s_lut_parse_scratch.last_cache_rc == 0);
        assert(s_comp_ready == 1u && s_beef_ready == 1u);
        uint8_t tk = 0u;
        const char *tm = s1_ui_get_toast(&tk);
        assert(tm != 0 && tk == S1_UI_TOAST_OK && strstr(tm, "已刷新") != 0);
    }
    /* Switch across all 13 LUTs on Slot B: after rescan -> 100% cache hits! */
    for (uint32_t i = 0u; i < s_cat_cnt; ++i) {
        on_free_l1_chg((int32_t)(i + 1u));
        assert(s_last_apply_rc == 0 && s_comp_ready == 1u && s_beef_ready == 1u);
    }
    /* Verify fmt_lut_status reports compact ms telemetry on REAL DC-S1 full-frame Pass-1
     * (is_est=1, decimated=0) AND on strided 2-pass (decimated=1 + remainder skip_step=4)! */
    {
        static uint8_t my[2560u * 4u];
        static int8_t  mc[2560u * 4u];
        memset(my, 0x80, sizeof(my));
        memset(mc, 0, sizeof(mc));
        S1PhotoPass mp;
        memset(&mp, 0, sizeof(mp));
        mp.w = 2560u; mp.h = 4u; mp.bake_h = 4u; mp.phys_h = 4u;
        mp.row_span = 2560u; mp.is_nv16 = 1u; mp.slice_count = 1u;
        mp.slices[0].y_va = (uint32_t)(uintptr_t)my;
        mp.slices[0].c_va = (uint32_t)(uintptr_t)mc;
        mp.slices[0].h = 4u; mp.slices[0].ys = 2560u; mp.slices[0].cs = 2560u;
        mp.slices[0].phys_row0 = 0u; mp.slices[0].phys_step = 1u;
        s_s1_bake_host_hi = (uintptr_t)my & ~(uintptr_t)0xFFFFFFFFu;
        assert(((uintptr_t)mc & ~(uintptr_t)0xFFFFFFFFu) == s_s1_bake_host_hi);

        /* Case A: Real DC-S1 V2.40 full-frame Pass-1 (is_est=1, decimated=0) -> MUST set s_last_bake_ms! */
        s_last_bake_ms = 0u; s_est_bake_ms = 0u;
        s_host_bake_tick_step = 185u;
        mp.is_est = 1u; mp.decimated = 0u; mp.skip_step = 1u;
        uint32_t sh_before = s_baked_shots;
        lut_on_photo_pass(0, &mp);
        assert(s_last_bake_ms == 185u && s_baked_shots == sh_before + 1u);
        char stbuf[128];
        fmt_lut_status(stbuf, sizeof(stbuf));
        assert(strstr(stbuf, "185ms") != 0 && strlen(stbuf) < 44u);

        /* Case B: Strided decimated Pass-1 (decimated=1) + Pass-2 remainder (skip_step=4) -> sums both! */
        s_last_bake_ms = 0u; s_est_bake_ms = 0u;
        s_host_bake_tick_step = 60u;
        mp.is_est = 1u; mp.decimated = 1u; mp.skip_step = 1u;
        lut_on_photo_pass(0, &mp);
        assert(s_last_bake_ms == 0u && s_est_bake_ms == 60u);
        s_host_bake_tick_step = 140u;
        mp.is_est = 0u; mp.decimated = 0u; mp.skip_step = 4u;
        lut_on_photo_pass(0, &mp);
        assert(s_last_bake_ms == 200u && s_est_bake_ms == 0u);
        s_last_bake_ms = 0u;
    }
    /* Delete cache for active .cube LUT -> act_rescan_luts() MUST preserve NOCACHE toast & report NOCACHE(-1)! */
    on_free_l1_chg(2); /* Filmlike-V2.cube */
    assert(s_comp_ready == 1u);
    {
        char cn[16], cp[96], stbuf[128];
        lut_make_cache_name("Filmlike-V2.cube", S1_LUT_FMT_CUBE, cn);
        lut_build_path(cp, sizeof(cp), 1u, "CACHE", cn);
        assert(s1_fs_unlink(cp) == 0);
        assert(act_rescan_luts(0) == 0);
        assert(s_last_apply_rc == LUT_ERR_NO_CACHE && s_lut_parse_scratch.last_cache_rc == -1);
        assert(s_comp_ready == 0u);
        uint8_t tk = 0u;
        const char *tm = s1_ui_get_toast(&tk);
        assert(tm != 0 && tk == S1_UI_TOAST_WARN && strstr(tm, "当前LUT还没有高速缓存") != 0);
        fmt_lut_status(stbuf, sizeof(stbuf));
        assert(strstr(stbuf, "NOCACHE(-1)") != 0);
    }
    g_root_b[0] = '\0';

    snprintf(cmd, sizeof(cmd), "rm -rf \"%s\"", work_root);
    sys_rc = system(cmd);
    assert(sys_rc == 0);
    printf("[PASS] test_real_sd_lut_batch_all (13/13 real SD LUTs cached, Slot-B rescan & precision verified)\n");
}

static void test_zero_blocking_live_switch(const char *sample_sd_root) {
    strncpy(g_root_a, sample_sd_root, sizeof(g_root_a) - 1u);
    g_root_a[sizeof(g_root_a) - 1u] = '\0';
    g_root_b[0] = '\0';
    g_kv_a_len = 0u; g_kv_b_len = 0u;

    s1_hook_init(0);
    s1_deinit_init();
    assert(s1_sched_init() == 0);
    s1_heap_init();
    s1_photo_test_reset();
    s1_kv_host_set_io(kv_rd, kv_wr);
    s1_fs_host_set_roots(g_root_a, 0);
    s1_style_host_reset(0x00u);
    s1_kv_init(0u);
    assert(s1_key_init() == 0);
    assert(s1_ui_init() == 0);

    S1SdkApi api = build_host_api();
    s1_kv_set_loading_owner("LUT.S1P");
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(plugin_init(&api) == 0);
    assert(s_cat_cnt >= 3u);

    /* Ensure all sample LUTs have caches built first */
    assert(act_build_lut_cache(0) == 0);

    /* 1. Optimization #1: live cache-only load of a cached .CUB MUST NOT open the source .CUB,
     *    and coalesced 16 KiB S1L read finishes a 22,636 B 17^3 .S1L in exactly 2 vfs_read64 calls! */
    int idx_vlog = find_catalog_by_fname("VLOG709.CUB");
    int idx_warm = find_catalog_by_fname("KODAK23.S1L");
    assert(idx_vlog > 0 && idx_warm > 0);
    int idx_third = 0;
    for (uint32_t i = 0u; i < s_cat_cnt; ++i) {
        int id = (int)(i + 1u);
        if (id != idx_vlog && id != idx_warm) { idx_third = id; break; }
    }
    assert(idx_third > 0);

    host_vfs_reset_counters();
    uint32_t io_cap = 0u;
    uint8_t *io_ptr = get_dfs_io_buf(&io_cap);
    assert(io_cap == S1_LUT_BATCH_IO);
    uint32_t og = 0u;
    uint8_t rb = 1u;
    assert(lut_load_entry_ex(&api, &s_mem->catalog[idx_vlog - 1], io_ptr, io_cap,
                             s_mem->beef_buf[s_beef_idx ^ 1u], s_mem->lut2_raw, &og, &rb,
                             0 /* allow_bake=0 */, 0, 0, 0) == 0);
    assert(rb == 0u && og == 17u);
    assert(g_vfs_open_src_cube == 0u); /* ZERO source .cube opens during live switch! */
    assert(g_vfs_open_s1l == 1u);      /* Single CACHE\*.S1L open */
    assert(g_vfs_read_calls == 2u);    /* 16384 B + 6252 B = 2 coalesced reads! */

    /* 2. Optimization #2: debounced async heartbeat switch in Live View Float coalesces rapid spins! */
    s_defer_mode_en = 1u;
    s_enabled = 1;
    s_work_mode = LUT_WORK_FREE;
    s_free_l1_idx = 0; s_free_l1_name[0] = '\0';
    s_loaded_l1[0] = '\0'; s_lut1_grid = 0u;
    s_comp_ready = 0u; s_beef_ready = 0u;
    uint32_t dummy_pkt[22];
    memset(dummy_pkt, 0, sizeof(dummy_pkt));
    s1_key_process_packet(dummy_pkt, 100u, S1_KEY_SCOPE_LIVEVIEW);
    assert(s1_key_get_screen_state() == S1_KEY_SCOPE_LIVEVIEW);

    s_host_bake_tick_step = 0u;
    s_host_bake_tick_ms   = 5000u;
    host_vfs_reset_counters();

    /* Rapidly spin through 3 LUTs at 20 ms intervals with intermediate heartbeats -> ZERO SD I/O! */
    on_free_l1_chg(idx_warm);
    assert(s_defer_apply == 1u && g_vfs_open_s1l == 0u && g_vfs_open_src_cube == 0u);
    s_host_bake_tick_ms = 5015u; lut_heartbeat_tick();
    assert(s_defer_apply == 1u && g_vfs_open_s1l == 0u);

    on_free_l1_chg(idx_third);
    s_host_bake_tick_ms = 5035u; lut_heartbeat_tick();
    assert(s_defer_apply == 1u && g_vfs_open_s1l == 0u);

    on_free_l1_chg(idx_vlog);
    s_host_bake_tick_ms = 5090u; lut_heartbeat_tick(); /* 55 ms < 70 ms */
    assert(s_defer_apply == 1u && g_vfs_open_s1l == 0u);

    /* Finger pauses >= 70 ms -> Core s1_sched tick applies ONLY the final LUT (VLOG709.CUB)! */
    assert(s_sched_hb_id != S1_SCHED_INVALID_ID);
    s_host_bake_tick_ms = 5105u; s1_sched_host_tick(5105u); /* 70 ms >= 70 ms via Core v2.3 scheduler! */
    assert(s_defer_apply == 0u);
    assert(g_vfs_open_src_cube == 0u && g_vfs_open_s1l == 1u);
    assert(s_comp_ready == 1u && s_beef_ready == 1u);
    assert(lut_str_ieq(s_loaded_l1, "VLOG709.CUB"));
    assert(s1_style_get_fw_raw() == 0x0Au); /* Style linkage also applied! */

    /* 3. Pressing SHUTTER_HALF during debounce window flushes IMMEDIATELY (0 ms wait before capture!) */
    host_vfs_reset_counters();
    s_host_bake_tick_ms = 5200u;
    on_free_l1_chg(idx_warm);
    assert(s_defer_apply == 1u && g_vfs_open_s1l == 0u);
    s_host_bake_tick_ms = 5205u;
    S1KeyEventInfo sh_ev = { S1_KEY_ID_SHUTTER_HALF, S1_KEY_EV_PRESS, S1_KEY_SCOPE_LIVEVIEW, 120u, 0u, 0u, 0u, 0u };
    assert(on_batch_key_hook(&sh_ev, 0) == S1_KEY_PASS);
    assert(s_defer_apply == 0u && g_vfs_open_s1l == 1u && lut_str_ieq(s_loaded_l1, "KODAK23.S1L"));

    /* 4. Pressing SET (confirm) during debounce window flushes IMMEDIATELY too! */
    host_vfs_reset_counters();
    s_host_bake_tick_ms = 5300u;
    on_free_l1_chg(idx_vlog);
    assert(s_defer_apply == 1u && g_vfs_open_s1l == 0u);
    s_host_bake_tick_ms = 5310u;
    S1KeyEventInfo set_ev = { S1_KEY_ID_CENTER, S1_KEY_EV_PRESS, S1_KEY_SCOPE_LIVEVIEW, 125u, 0u, 0u, 0u, 0u };
    assert(on_batch_key_hook(&set_ev, 0) == S1_KEY_PASS);
    assert(s_defer_apply == 0u && g_vfs_open_s1l == 1u && lut_str_ieq(s_loaded_l1, "VLOG709.CUB"));

    /* 5. Turning LUT OFF applies immediately (0 SD I/O, no debounce lag!) */
    on_enabled_chg(0);
    assert(s_defer_apply == 0u && s_comp_ready == 0u && s_beef_ready == 0u);

    s_defer_mode_en = 0u;
    s_host_bake_tick_step = 42u;
    printf("[PASS] test_zero_blocking_live_switch\n");
}

static void test_tiny_thumb_lane_and_video_cover_filter(void) {
    PlannerTrack pt;
    memset(&pt, 0, sizeof(pt));
    pt.fp_val = 0x42424242u;

    s1_photo_test_reset();
    s1_photo_test_set_fp_cb(host_fp_cb, &pt);
    S1PhotoEffectSpec spec;
    spec.plugin_fourcc = 0x4C555450u;
    spec.flags         = S1_PHOTO_FLAG_DECIMATED_NV16 | S1_PHOTO_FLAG_NV12 | S1_PHOTO_FLAG_HIGHRES_JPEG;
    spec.min_w         = 64u;
    spec.min_h         = 48u;
    spec.ctx           = &pt;
    spec.process       = planner_record_cb;
    S1PhotoHandle h = s1_photo_register(&spec);
    assert(h >= 0 && s1_photo_set_active(h, 1) == 0);

    uint8_t p[0xD0];

    /* 1. Video cover thumbnails from 07_postboot3.bin VclCduJpegControlEnc (LR = 0x014FE510)
     *    MUST be rejected unconditionally (both large 1920x1080 cover AND small 160x120 thumb,
     *    NV16 & NV12, even when REC flags are already 0 during REC stop / split / overwrite!). */
    fill_cdu_param(p, 0x97000000u, 0x97400000u, 1920u, 1080u, 1920u, 1920u, 0u, 1000000u);
    s1_photo_test_dispatch_cdu_lr(p, 0x014FE510u);
    fill_cdu_param(p, 0x97000000u, 0x97400000u, 1920u, 1080u, 1920u, 1920u, 1u, 1000000u);
    s1_photo_test_dispatch_cdu_lr(p, 0x014FE510u);
    fill_cdu_param(p, 0x9E000000u, 0x9E010000u, 160u, 120u, 256u, 256u, 0u, 32768u);
    s1_photo_test_dispatch_cdu_lr(p, 0x014FE510u);
    assert(pt.call_cnt == 0u);

    /* 2. Belt-and-suspenders: while movie REC flags are active, even 03_program.bin callers
     *    (Path A 0x0059D803 / Path B 0x0065E059) MUST be skipped cleanly! */
    s1_photo_test_set_rec_active(1);
    fill_cdu_param(p, 0x97000000u, 0x97400000u, 1920u, 1080u, 1920u, 1920u, 1u, 1000000u);
    s1_photo_test_dispatch_cdu_lr(p, 0x0059D803u);
    fill_cdu_param(p, 0x9E000000u, 0x9E010000u, 160u, 120u, 256u, 256u, 1u, 32768u);
    s1_photo_test_dispatch_cdu_lr(p, 0x0065E059u);
    assert(pt.call_cnt == 0u);
    s1_photo_test_set_rec_active(0);

    /* 3. Small Still EXIF / Playback-Grid thumbnails (160x120, 320x212, 320x118, 798x532, 800x600)
     *    route to independent s_lane_tiny: MUST bake EVEN WHILE CH0 holds s_lane_main.lock! */
    s1_photo_test_lock_main_lane(1);

    /* 3a. 160x120 EXIF thumbnail (2-pass estimate + final retry -> exact-once via tiny LRU!) */
    memset(&pt, 0, sizeof(pt));
    pt.fp_val = 0x16012000u;
    fill_cdu_param(p, 0x9E000000u, 0x9E010000u, 160u, 120u, 256u, 256u, 1u, 0xFFFFFFFFu);
    s1_photo_test_dispatch_cdu_lr(p, 0x0065E059u);
    assert(pt.call_cnt == 1u);
    for (uint32_t r = 0u; r < 120u; ++r) assert(pt.visit[r] == 1u);
    /* Final encode pass on same 160x120 buffer -> SKIP_DUP (zero double-bake!) */
    fill_cdu_param(p, 0x9E000000u, 0x9E010000u, 160u, 120u, 256u, 256u, 1u, 32768u);
    s1_photo_test_dispatch_cdu_lr(p, 0x0065E07Fu);
    assert(pt.call_cnt == 1u);

    /* 3b. 320x212 NV12 & 798x532 NV16 grid/medium thumbnails while Main Lane is STILL locked! */
    memset(&pt, 0, sizeof(pt));
    pt.fp_val = 0x32021200u;
    fill_cdu_param(p, 0x9E100000u, 0x9E120000u, 320u, 212u, 384u, 384u, 0u, 65536u);
    s1_photo_test_dispatch_cdu_lr(p, 0x0059D803u);
    assert(pt.call_cnt == 1u);
    for (uint32_t r = 0u; r < 212u; ++r) assert(pt.visit[r] == 1u);

    memset(&pt, 0, sizeof(pt));
    pt.fp_val = 0x79853200u;
    fill_cdu_param(p, 0x9E200000u, 0x9E300000u, 798u, 532u, 896u, 896u, 1u, 262144u);
    s1_photo_test_dispatch_cdu_lr(p, 0x0059D803u);
    assert(pt.call_cnt == 1u);
    for (uint32_t r = 0u; r < 532u; ++r) assert(pt.visit[r] == 1u);

    s1_photo_test_lock_main_lane(0);

    /* 4. Normal Still Main JPEG (6000x4000) still runs cleanly on s_lane_main! */
    memset(&pt, 0, sizeof(pt));
    pt.fp_val = 0x60004000u;
    const uint32_t YS = 6016u;
    fill_cdu_param(p, 0x97000000u, 0x97000000u + 4000u * YS, 6000u, 4000u, YS, YS, 1u, 8000000u);
    s1_photo_test_dispatch_cdu_lr(p, 0x0059D803u);
    assert(pt.call_cnt == 1u);
    for (uint32_t r = 0u; r < 4000u; ++r) assert(pt.visit[r] == 1u);

    /* 5. Bit-exact pixel check for s1_lut_bake_pass_single on 160x120 (NV16 & NV12) and 798x532 */
    static uint32_t lut17[S1L_YCBCR17_NODES];
    static uint8_t  y17[S1L_YCBCR17_NODES];
    for (uint32_t i = 0u; i < S1L_YCBCR17_NODES; ++i) {
        uint32_t y  = ((i % 17u) * 15u + 12u); if (y > 255u) y = 255u;
        uint32_t cb = ((((i / 17u) % 17u) * 14u) + 16u) & 0xFFu;
        uint32_t cr = ((((i / 289u) % 17u) * 14u) + 16u) & 0xFFu;
        lut17[i] = y | (cb << 8) | (cr << 16);
        y17[i]   = (uint8_t)y;
    }
    static uint8_t y_sing[256u * 120u], y_ref[256u * 120u];
    static int8_t  c_sing[256u * 120u], c_ref[256u * 120u];
    static S1BakeBounce tiny_bb;
    for (uint32_t nv16 = 0u; nv16 <= 1u; ++nv16) {
        for (uint32_t r = 0u; r < 120u; ++r) {
            for (uint32_t x = 0u; x < 160u; ++x) {
                y_ref[r * 256u + x] = (uint8_t)((r * 9u + x * 3u) & 0xFFu);
                c_ref[r * 256u + x] = (int8_t)((((r * 5u + x * 7u) & 0x7Fu) - 64));
            }
        }
        memcpy(y_sing, y_ref, sizeof(y_sing));
        memcpy(c_sing, c_ref, sizeof(c_sing));
        s1_lut_bake_host_slice(y_ref, c_ref, 160u, 120u, 256u, 256u, 0u, 1u,
                               (uint8_t)nv16, 17u, 0u, S1_LUT_DITHER_STD, y17, lut17);
        S1PhotoPass tpass;
        memset(&tpass, 0, sizeof(tpass));
        tpass.w           = 160u;
        tpass.h           = 120u;
        tpass.bake_h      = 120u;
        tpass.phys_h      = 120u;
        tpass.row_span    = 160u;
        tpass.y_stride    = 256u;
        tpass.c_stride    = 256u;
        tpass.is_nv16     = (uint8_t)nv16;
        tpass.slice_count = 1u;
        /* Host helper s1_bake_va() casts uint32_t -> void* only on 32-bit; test host path directly via
         * s1_lut_bake_pass_single when pointers fit 32-bit, or verify strip-worker parity via s1_lut_bake_host_slice. */
        if ((uintptr_t)y_sing <= 0xFFFFFFFFu && (uintptr_t)c_sing <= 0xFFFFFFFFu) {
            tpass.slices[0].y_va      = (uint32_t)(uintptr_t)y_sing;
            tpass.slices[0].c_va      = (uint32_t)(uintptr_t)c_sing;
            tpass.slices[0].h         = 120u;
            tpass.slices[0].ys        = 256u;
            tpass.slices[0].cs        = 256u;
            tpass.slices[0].phys_row0 = 0u;
            tpass.slices[0].phys_step = 1u;
            s1_lut_bake_pass_single(&tpass, 17u, 0u, S1_LUT_DITHER_STD, y17, lut17, &tiny_bb);
            assert(tpass.modified == 1u && tpass.touched_partial == 0u);
            assert(memcmp(y_sing, y_ref, sizeof(y_sing)) == 0);
            assert(memcmp(c_sing, c_ref, sizeof(c_sing)) == 0);
        }
    }

    S1PhotoStats pst;
    s1_photo_get_stats(&pst);
    assert(pst.bakes_run == 4u && pst.skip_dup == 1u);
    assert(pst.err_addr == 0u && pst.err_geom == 0u);

    /* 5. Immediate-Playback Cover Consistency (disp_mode transitions 1 -> 2 right after shutter!):
     *    - CH0 24MP Main starts in Live View (t=1000ms, disp_mode=1) -> from_lv_capture == 1
     *    - User immediately presses Playback (disp_mode=2) before CH1 1620x1080 MPF / 1920x1280 RW2
     *      covers arrive at t=3600ms -> BOTH MUST still get from_lv_capture == 1!
     *    - MovieSoft video cover (LR=0x014FE510) MUST STILL be rejected even while capture is armed!
     *    - After quiet idle in Playback (>4.5s, t=12000ms), a Playback-originated CDU encode
     *      (e.g. in-camera RAW Processing / Resize) MUST get from_lv_capture == 0! */
    s1_photo_test_reset();
    s1_photo_test_set_fp_cb(host_fp_cb, &pt);
    h = s1_photo_register(&spec);
    assert(h >= 0 && s1_photo_set_active(h, 1) == 0);

    /* 5a. CH0 6000x4000 Main JPEG in Live View at t=1000ms */
    memset(&pt, 0, sizeof(pt));
    pt.fp_val = 0x24000001u;
    s1_photo_test_set_disp_mode(1u);
    s1_photo_test_set_now_ms(1000u);
    fill_cdu_param(p, 0x98000000u, 0x99800000u, 6000u, 4000u, 6016u, 6016u, 1u, 12000000u);
    s1_photo_test_dispatch_cdu_lr(p, 0x0059D803u);
    assert(pt.call_cnt == 1u && pt.last_from_lv == 1u);

    /* 5b. User hits Playback immediately (disp_mode=2); 2.6s later CH1 1620x1080 MPF cover arrives */
    s1_photo_test_set_disp_mode(2u);
    s1_photo_test_set_now_ms(3600u);
    pt.fp_val = 0x16201080u;
    fill_cdu_param(p, 0x9B000000u, 0x9B400000u, 1620u, 1080u, 1664u, 1664u, 0u, 1500000u);
    s1_photo_test_dispatch_cdu_lr(p, 0x0065E059u);
    assert(pt.call_cnt == 2u && pt.last_from_lv == 1u);

    /* 5c. 400ms later RW2 1920x1280 cover arrives while still in Playback -> from_lv_capture == 1! */
    s1_photo_test_set_now_ms(4000u);
    pt.fp_val = 0x19201280u;
    fill_cdu_param(p, 0x9B800000u, 0x9BC00000u, 1920u, 1280u, 1920u, 1920u, 0u, 2000000u);
    s1_photo_test_dispatch_cdu_lr(p, 0x0065E059u);
    assert(pt.call_cnt == 3u && pt.last_from_lv == 1u);

    /* 5d. MovieSoft video cover during the armed window is STILL 100% blocked! */
    fill_cdu_param(p, 0x9C000000u, 0x9C400000u, 1920u, 1080u, 1920u, 1920u, 0u, 1000000u);
    s1_photo_test_dispatch_cdu_lr(p, 0x014FE510u);
    assert(pt.call_cnt == 3u);

    /* 5e. Quiet idle in Playback (>4.5s -> t=12000ms): in-camera Playback RAW/Resize gets from_lv==0 */
    s1_photo_test_set_now_ms(12000u);
    pt.fp_val = 0x99990001u;
    fill_cdu_param(p, 0x9C800000u, 0x9CC00000u, 1920u, 1280u, 1920u, 1920u, 0u, 2000000u);
    s1_photo_test_dispatch_cdu_lr(p, 0x0065E059u);
    assert(pt.call_cnt == 4u && pt.last_from_lv == 0u);

    printf("[PASS] test_tiny_thumb_lane_and_video_cover_filter\n");
}

static uint32_t s_mock_hw_push_calls = 0u;
static uint32_t s_mock_hw_last_out   = 0xFFu;
static uint32_t s_mock_hw_last_layer = 0xFFu;
static uint32_t s_mock_hw_last_type  = 0xFFu;

static uint32_t mock_hw_push_cb(uint32_t output, uint32_t layer, const void *cfg68) {
    s_mock_hw_push_calls++;
    s_mock_hw_last_out   = output;
    s_mock_hw_last_layer = layer;
    s_mock_hw_last_type  = cfg68 ? *(const uint32_t *)cfg68 : 0xEEu;
    return 0u;
}

static void test_avio_playback_hw_gate_and_tick(void) {
    static uint16_t beef[S1L_BEEF9_WORDS];
    beef[0] = 0xBEEFu;
    beef[1] = 1u;

    S1LvMockHw hw;
    memset(&hw, 0, sizeof(hw));
    hw.slot_ptrs[1]    = 0u; /* Stock slot 1 may be 0u when user has no native LUT registered! */
    hw.direct_apply_fn = mock_lv_apply_cb;

    S1LvAvioState st;
    s1_lv_avio_init(&st, 0, beef);
    st.mock_hw = &hw;

    /* 1. Live View enable: binds ptrs[1], saves 0u with saved_valid=1, pushes (1,1,1) */
    s_mock_apply_calls = 0u;
    s1_lv_avio_sync(&st, 1);
    assert(st.saved_valid == 1u && st.saved_slot1 == 0u);
    assert(hw.slot_ptrs[1] == (uint32_t)(uintptr_t)beef);
    assert(st.applied == 1u && s_mock_apply_calls == 1u);
    assert(s_mock_last_slot == 1u && s_mock_last_lcd == 1u && s_mock_last_hdmi == 1u);

    /* Simulate AVIO HW push succeeding in Live View (sets hw_lut_on = 1) */
    uint32_t cfg_vlog[17];
    memset(cfg_vlog, 0, sizeof(cfg_vlog));
    cfg_vlog[0] = 1u; /* V-Log / custom 3D-LUT */
    s_mock_hw_push_calls = 0u;
    assert(s1_lv_avio_on_hw_push(&st, 0u, 1u, cfg_vlog, 1, mock_hw_push_cb) == 0u);
    assert(s_mock_hw_push_calls == 1u && s_mock_hw_last_type == 1u);
    assert(st.hw_lut_on == 1u);

    /* 2. Enter Playback WITHOUT lv_lut_update_all() (mirrors 0x004BC3AA -> set_disp_mode(2)):
     *    s1_lv_avio_tick MUST restore ptrs[1]=0u, set force_repush[0..1]=1, and force (0,0,0)! */
    hw.disp_mode       = 2u;
    hw.lcd_force       = 0u; hw.hdmi_force = 0u;
    hw.force_repush[0] = 0u; hw.force_repush[1] = 0u;
    s_mock_apply_calls = 0u;
    s1_lv_avio_tick(&st, 1);
    assert(hw.slot_ptrs[1] == 0u);
    assert(st.applied == 0u && st.hw_lut_on == 0u && st.pending_dirty == 1u);
    assert(hw.lcd_force == 1u && hw.hdmi_force == 1u);
    assert(hw.force_repush[0] == 1u && hw.force_repush[1] == 1u);
    assert(s_mock_apply_calls == 1u);
    assert(s_mock_last_slot == 0u && s_mock_last_lcd == 0u && s_mock_last_hdmi == 0u);

    /* Subsequent Playback ticks with clean cache are pure no-ops (0 FW calls) */
    s1_lv_avio_tick(&st, 1);
    assert(s_mock_apply_calls == 1u);

    /* 3. Plane-switch repush (0x004D4136 -> 0x0056C558) during 1-up Video Playback:
     *    s1_lv_avio_on_hw_push MUST block cfg[0]==1 and force cfg[0]==0 OFF! */
    s_mock_hw_push_calls = 0u;
    assert(s1_lv_avio_on_hw_push(&st, 0u, 1u, cfg_vlog, 1, mock_hw_push_cb) == 0u);
    assert(s_mock_hw_push_calls == 1u && s_mock_hw_last_type == 0u);
    assert(st.hw_lut_on == 0u && hw.slot_ptrs[1] == 0u);

    /* s1_lv_avio_sync(&st, 1) during Playback (disp_mode == 2) MUST NEVER bind ptrs[1] to our_beef! */
    hw.disp_mode = 2u;
    s1_lv_avio_sync(&st, 1);
    assert(hw.slot_ptrs[1] == 0u && st.applied == 0u && st.pending_dirty == 1u);

    /* HLG (cfg[0]==2) and want_enable==0 pass through 0x0056C558 completely untouched! */
    uint32_t cfg_hlg[17];
    memset(cfg_hlg, 0, sizeof(cfg_hlg));
    cfg_hlg[0] = 2u;
    assert(s1_lv_avio_on_hw_push(&st, 0u, 1u, cfg_hlg, 1, mock_hw_push_cb) == 0u);
    assert(s_mock_hw_last_type == 2u);
    assert(s1_lv_avio_on_hw_push(&st, 0u, 1u, cfg_vlog, 0, mock_hw_push_cb) == 0u);
    assert(s_mock_hw_last_type == 1u);

    /* 4. Return to Live View (disp_mode == 1, even if UI route == 2 in Stock Menu!):
     *    tick seamlessly re-binds ptrs[1] and re-applies (1,1,1)! */
    hw.disp_mode = 1u;
    hw.is_playback_screen = 1u; /* Route=2 in Stock Menu must NOT disable Live View LUT */
    s_mock_apply_calls = 0u;
    s1_lv_avio_tick(&st, 1);
    assert(hw.slot_ptrs[1] == (uint32_t)(uintptr_t)beef);
    assert(st.applied == 1u && st.pending_dirty == 0u);
    assert(s_mock_apply_calls == 1u);
    assert(s_mock_last_slot == 1u && s_mock_last_lcd == 1u && s_mock_last_hdmi == 1u);

    /* 5. Synchronous Playback-entry hook (0x004BC3A4) tears down AVIO LUT BEFORE set_disp_mode(2)
     *    even while disp_mode is still 1 and suppress == 1! */
    hw.disp_mode       = 1u;
    hw.suppress        = 1u;
    hw.lcd_force       = 0u; hw.hdmi_force = 0u;
    hw.force_repush[0] = 0u; hw.force_repush[1] = 0u;
    s_mock_apply_calls = 0u;
    s1_lv_avio_on_pb_enter(&st, 1);
    assert(hw.slot_ptrs[1] == 0u);
    assert(st.applied == 0u && st.hw_lut_on == 0u && st.pending_dirty == 1u);
    assert(hw.lcd_force == 1u && hw.hdmi_force == 1u);
    assert(hw.force_repush[0] == 1u && hw.force_repush[1] == 1u);
    assert(s_mock_apply_calls == 1u);
    assert(s_mock_last_slot == 0u && s_mock_last_lcd == 0u && s_mock_last_hdmi == 0u);

    printf("[PASS] test_avio_playback_hw_gate_and_tick\n");
}

/* The SDK can decline a request, defer it, or return before the effective
 * source changes. In these cases the test backend deliberately stays STD. */
static int film_style_result;
static unsigned film_style_attempts;
static int film_style_without_change(uint8_t style) {
    assert(style == S1_STYLE_VLOG);
    ++film_style_attempts;
    return film_style_result;
}

static void test_optics_and_film_packs(const char *tmp_root) {
    /* 1. Glow (Black Mist & Halation) + spektrafilm Analog Film Grain physics verification */
    S1SdkApi api = build_host_api();
    s_api = &api;
    s_lv.mock_hw = 0;
    assert(ensure_heap_mem());
    const uint32_t W = 640u, H = 480u;
    static uint8_t y_buf[640u * 480u];
    static int8_t  c_buf[640u * 480u];
    memset(y_buf, 60, sizeof(y_buf));
    memset(c_buf, 0, sizeof(c_buf));
    /* Bright circular spotlight at center (320, 240), radius 24 */
    for (uint32_t y = 216u; y < 264u; ++y) {
        for (uint32_t x = 296u; x < 344u; ++x) {
            int32_t dx = (int32_t)x - 320, dy = (int32_t)y - 240;
            if (dx * dx + dy * dy <= 24 * 24) y_buf[y * W + x] = 252u;
        }
    }

    S1PhotoPass pass;
    memset(&pass, 0, sizeof(pass));
    s_s1_bake_host_hi = (uintptr_t)y_buf & ~(uintptr_t)0xFFFFFFFFu;
    assert(((uintptr_t)c_buf & ~(uintptr_t)0xFFFFFFFFu) == s_s1_bake_host_hi);
    pass.w = W; pass.h = H; pass.bake_h = H;
    pass.y_va = (uint32_t)(uintptr_t)y_buf;
    pass.c_va = (uint32_t)(uintptr_t)c_buf;
    pass.y_stride = W; pass.c_stride = W; pass.row_span = W;
    pass.is_nv16 = 1u;
    pass.slice_count = 1u;
    pass.slices[0].y_va = pass.y_va; pass.slices[0].c_va = pass.c_va;
    pass.slices[0].ys = W; pass.slices[0].cs = W; pass.slices[0].h = H;
    pass.slices[0].phys_row0 = 0u; pass.slices[0].phys_step = 1u;

    /* Black Mist: blooms surrounding Y smoothly, keeps Cb/Cr strictly neutral (0).
     * Verify BOTH cached (y_cached=1) AND uncached L1 burst-bounce (y_cached=0) are 0-LSB identical! */
    S1OpticsParams op;
    s1_optics_set_defaults(&op);
    op.glow_mode = OPT_GLOW_MIST; op.glow_str = 80u; op.glow_rad = OPT_RAD_MED; op.glow_thr = 60u;
    pass.y_cached = 0; pass.c_cached = 0;
    s1_optics_apply_glow(0, 0, &pass, &s_mem->optics, &s_mem->bounce_tiny, &op, 1);
    assert(pass.modified == 1u);
    assert(y_buf[240u * W + 346u] > 90u);   /* Tight core halo right outside spotlight! */
    assert(y_buf[240u * W + 356u] > 62u);   /* Smooth wide bounce tail 12px away! */
    assert(y_buf[10u * W + 10u] == 60u);    /* Far dark corner completely untouched! */
    assert(c_buf[240u * W + 346u] == 0 && c_buf[240u * W + 347u] == 0); /* Neutral Mist chroma! */

    /* Halation: warm amber-red Cr+ / Cb- glow around bright spotlight (uncached burst-bounce!) */
    memset(y_buf, 60, sizeof(y_buf));
    memset(c_buf, 0, sizeof(c_buf));
    for (uint32_t y = 216u; y < 264u; ++y)
        for (uint32_t x = 296u; x < 344u; ++x)
            y_buf[y * W + x] = 252u;
    op.glow_mode = OPT_GLOW_HALATION;
    s1_optics_apply_glow(0, 0, &pass, &s_mem->optics, &s_mem->bounce_tiny, &op, 1);
    assert(c_buf[240u * W + 346u] <= -2);   /* Cb shifted negative (subtle warm amber) */
    assert(c_buf[240u * W + 347u] >= 4 && c_buf[240u * W + 347u] <= 24); /* Natural non-over-red halation! */
    assert(c_buf[10u * W + 11u] == 0);      /* Far dark corner untouched */

    /* Multi-tile (W=1280 > 1024) bit-exact check: Uncached L1 burst-bounce MUST equal Cached direct (0 LSB)! */
    {
        const uint32_t MW = 1280u, MH = 96u;
        static uint8_t my_a[1280u * 96u], my_b[1280u * 96u];
        static int8_t  mc_a[1280u * 96u], mc_b[1280u * 96u];
        for (uint32_t y = 0u; y < MH; ++y) {
            for (uint32_t x = 0u; x < MW; ++x) {
                uint8_t v = (x >= 1010u && x < 1060u && y >= 32u && y < 64u) ? 250u
                          : (uint8_t)(48u + ((x * 5u + y * 3u) & 63u));
                my_a[y * MW + x] = v;
                mc_a[y * MW + x] = (int8_t)(((x + y) & 15) - 8);
            }
        }
        memcpy(my_b, my_a, sizeof(my_a));
        memcpy(mc_b, mc_a, sizeof(mc_a));
        S1PhotoPass pa, pb;
        memset(&pa, 0, sizeof(pa));
        s_s1_bake_host_hi = (uintptr_t)my_a & ~(uintptr_t)0xFFFFFFFFu;
        assert(((uintptr_t)my_b & ~(uintptr_t)0xFFFFFFFFu) == s_s1_bake_host_hi);
        assert(((uintptr_t)mc_a & ~(uintptr_t)0xFFFFFFFFu) == s_s1_bake_host_hi);
        assert(((uintptr_t)mc_b & ~(uintptr_t)0xFFFFFFFFu) == s_s1_bake_host_hi);
        pa.w = MW; pa.h = MH; pa.bake_h = MH; pa.row_span = MW;
        pa.y_stride = MW; pa.c_stride = MW; pa.is_nv16 = 1u; pa.slice_count = 1u;
        pa.y_va = (uint32_t)(uintptr_t)my_a; pa.c_va = (uint32_t)(uintptr_t)mc_a;
        pa.slices[0].y_va = pa.y_va; pa.slices[0].c_va = pa.c_va;
        pa.slices[0].ys = MW; pa.slices[0].cs = MW; pa.slices[0].h = MH;
        pa.slices[0].phys_row0 = 0u; pa.slices[0].phys_step = 1u;
        pa.y_cached = 1; pa.c_cached = 1;
        pb = pa;
        pb.y_va = (uint32_t)(uintptr_t)my_b; pb.c_va = (uint32_t)(uintptr_t)mc_b;
        pb.slices[0].y_va = pb.y_va; pb.slices[0].c_va = pb.c_va;
        pb.y_cached = 0; pb.c_cached = 0;

        op.glow_mode = OPT_GLOW_BOTH; op.glow_str = 70u; op.glow_rad = OPT_RAD_LARGE; op.glow_thr = 55u;
        s1_optics_apply_glow(0, 0, &pa, &s_mem->optics, &s_mem->bounce_tiny, &op, 1);
        s1_optics_apply_glow(0, 0, &pb, &s_mem->optics, &s_mem->bounce_tiny, &op, 1);
        assert(memcmp(my_a, my_b, sizeof(my_a)) == 0);
        assert(memcmp(mc_a, mc_b, sizeof(mc_a)) == 0);

        op.grain_mode = OPT_GRAIN_COARSE; op.grain_str = 65u;
        op.grain_profile = OPT_GPROF_NEG; op.grain_chroma = 1u;
        s1_optics_prepare_grain(&s_mem->optics, &op);
        s1_optics_apply_grain(0, 0, &pa, &s_mem->optics, &s_mem->bounce_tiny, &op, 0xCAFEBABEu, 1);
        s1_optics_apply_grain(0, 0, &pb, &s_mem->optics, &s_mem->bounce_tiny, &op, 0xCAFEBABEu, 1);
        assert(memcmp(my_a, my_b, sizeof(my_a)) == 0);
        assert(memcmp(mc_a, mc_b, sizeof(mc_a)) == 0);
        s_s1_bake_host_hi = (uintptr_t)y_buf & ~(uintptr_t)0xFFFFFFFFu;
    }

    /* 2. spektrafilm-based Grain Luminance Distribution (NEG vs SLIDE + zero DC shift + chroma Cb > Cr) */
    static const uint8_t test_y[3] = { 64u, 96u, 224u };
    double rms_neg[3] = { 0, 0, 0 }, rms_slide[3] = { 0, 0, 0 };
    for (int prof = 0; prof < 2; ++prof) {
        s1_optics_set_defaults(&op);
        op.grain_mode = OPT_GRAIN_MED; op.grain_str = 80u;
        op.grain_profile = (prof == 0) ? OPT_GPROF_NEG : OPT_GPROF_SLIDE;
        op.grain_chroma = 1u;
        s1_optics_prepare_grain(&s_mem->optics, &op);
        for (int b = 0; b < 3; ++b) {
            memset(y_buf, test_y[b], sizeof(y_buf));
            memset(c_buf, 0, sizeof(c_buf));
            s1_optics_apply_grain(0, 0, &pass, &s_mem->optics, &s_mem->bounce_tiny, &op, 0x12345678u + (uint32_t)b, 1);
            int64_t sum = 0; uint64_t sq = 0u;
            uint64_t cb_sq = 0u, cr_sq = 0u;
            for (uint32_t i = 0u; i < W * H; ++i) {
                int32_t d = (int32_t)y_buf[i] - (int32_t)test_y[b];
                sum += d; sq += (uint64_t)(d * d);
                if ((i & 1u) == 0u) cb_sq += (uint64_t)((int32_t)c_buf[i] * (int32_t)c_buf[i]);
                else                cr_sq += (uint64_t)((int32_t)c_buf[i] * (int32_t)c_buf[i]);
            }
            double mean = (double)sum / (double)(W * H);
            double var  = (double)sq  / (double)(W * H);
            assert(mean > -1.0 && mean < 1.0); /* Zero DC brightness shift! */
            if (b == 1) assert(cb_sq > cr_sq); /* Dye-cloud Blue/Yellow > Red/Cyan variance! */
            if (prof == 0) rms_neg[b] = var;
            else           rms_slide[b] = var;
        }
    }
    /* Negative peaks in lower-midtones (Y=96 > Y=224); Slide peaks in shadows (Y=64 > Y=96 > Y=224)! */
    assert(rms_neg[1] > rms_neg[2] * 4.0);
    assert(rms_slide[0] > rms_slide[1] && rms_slide[0] > rms_slide[2] * 16.0);

    /* 2b. Verify double-period + 90-deg transposed grain tile invariants & 0-LSB Fused-vs-Standalone parity
     * across NV16/NV12, bounce/cached, color/mono, chroma=0/1, and non-multiple-of-128 width (1152x64)! */
    for (uint32_t ty = 0u; ty < OPT_GRAIN_TILE_SZ; ++ty) {
        for (uint32_t tx = 0u; tx < OPT_GRAIN_TILE_SZ; ++tx) {
            int8_t v = s_mem->optics.grain_h[ty][tx];
            assert(s_mem->optics.grain_h[ty][tx + OPT_GRAIN_TILE_SZ] == v);
            assert(s_mem->optics.grain_t[tx][ty] == v);
            assert(s_mem->optics.grain_t[tx][ty + OPT_GRAIN_TILE_SZ] == v);
        }
    }
    {
        const uint32_t FW = 1152u, FH = 64u; /* > 1024 bounce tile -> exercises tile boundary + non-128 tail! */
        static uint8_t fy_a[1152 * 64], fy_b[1152 * 64];
        static int8_t  fc_a[1152 * 64], fc_b[1152 * 64];
        static uint32_t id_lut17[S1L_YCBCR17_NODES];
        uint16_t dummy_beef[S1L_BEEF9_WORDS];
        uint8_t dummy_mono = 0u;
        s1_lut_compose_dual_ex(0, 0u, 0, 0, 0u, 0, 17u, id_lut17, s_mem->comp_ycbcr17,
                               s_mem->y17_hot, dummy_beef, &dummy_mono);
        s_s1_bake_host_hi = (uintptr_t)fy_a & ~(uintptr_t)0xFFFFFFFFu;
        for (int is_nv16 = 0; is_nv16 <= 1; ++is_nv16) {
            for (int cached = 0; cached <= 1; ++cached) {
                for (int is_mono = 0; is_mono <= 1; ++is_mono) {
                    for (int gchroma = 0; gchroma <= 1; ++gchroma) {
                        for (uint32_t i = 0u; i < FW * FH; ++i) {
                            fy_a[i] = fy_b[i] = (uint8_t)((i * 37u + (i / FW) * 19u) & 255u);
                            fc_a[i] = fc_b[i] = (int8_t)(((int32_t)((i * 53u) & 127u)) - 64);
                        }
                        S1PhotoPass pa, pb;
                        memset(&pa, 0, sizeof(pa)); memset(&pb, 0, sizeof(pb));
                        pa.w = pb.w = FW; pa.bake_h = pb.bake_h = FH; pa.row_span = pb.row_span = FW;
                        pa.is_nv16 = pb.is_nv16 = (uint8_t)is_nv16;
                        pa.y_cached = pb.y_cached = cached;
                        pa.c_cached = pb.c_cached = cached;
                        pa.slice_count = pb.slice_count = 1u;
                        pa.slices[0].y_va = (uint32_t)(uintptr_t)fy_a; pa.slices[0].c_va = (uint32_t)(uintptr_t)fc_a;
                        pb.slices[0].y_va = (uint32_t)(uintptr_t)fy_b; pb.slices[0].c_va = (uint32_t)(uintptr_t)fc_b;
                        pa.slices[0].h = pb.slices[0].h = FH;
                        pa.slices[0].ys = pb.slices[0].ys = FW;
                        pa.slices[0].cs = pb.slices[0].cs = FW;
                        pa.slices[0].phys_step = pb.slices[0].phys_step = 1u;

                        s1_optics_set_defaults(&op);
                        op.grain_mode = OPT_GRAIN_MED; op.grain_str = 75u;
                        op.grain_profile = OPT_GPROF_NEG; op.grain_chroma = (uint8_t)gchroma;
                        S1OpticsGrainCtx gctx;
                        assert(s1_optics_build_grain_ctx(&gctx, &s_mem->optics, &op, FW) == 1);

                        /* Path A: Fused LUT + In-Tile Grain */
                        s1_lut_bake_pass_fused(0, 0, &pa, 17u, (uint8_t)is_mono, S1_LUT_DITHER_STD,
                                               s_mem->y17_hot, id_lut17, &s_mem->bn, 0, s_mem->bounce,
                                               opt_grain_apply_tile, &gctx, 0xA55A1234u, op.grain_chroma);
                        /* Path B: Separate LUT followed by standalone Grain */
                        s1_lut_bake_pass_ex(0, 0, &pb, 17u, (uint8_t)is_mono, S1_LUT_DITHER_STD,
                                            s_mem->y17_hot, id_lut17, &s_mem->bn, 0, s_mem->bounce);
                        s1_optics_apply_grain(0, 0, &pb, &s_mem->optics, s_mem->bounce, &op, 0xA55A1234u, 1);

                        assert(memcmp(fy_a, fy_b, sizeof(fy_a)) == 0);
                        uint32_t c_bytes = is_nv16 ? (FW * FH) : (FW * (FH >> 1));
                        assert(memcmp(fc_a, fc_b, c_bytes) == 0);
                    }
                }
            }
        }

        /* 2c. Full Single-Pass Fusion Parity: Glow (Mist+Halation + Blue Noise) -> LUT -> Grain
         *     MUST match separate Glow -> LUT -> Grain to 0-LSB on NV16 & NV12, cached & bounce! */
        for (int is_nv16 = 0; is_nv16 <= 1; ++is_nv16) {
            for (int cached = 0; cached <= 1; ++cached) {
                for (uint32_t y = 0u; y < FH; ++y) {
                    for (uint32_t x = 0u; x < FW; ++x) {
                        /* Bright specular core on left [100..180] + clean dark region on right [900..1152) */
                        uint8_t yv = (x >= 100u && x < 180u && y >= 16u && y < 48u) ? 252u : 48u;
                        fy_a[y * FW + x] = fy_b[y * FW + x] = yv;
                        fc_a[y * FW + x] = fc_b[y * FW + x] = 0;
                    }
                }
                S1PhotoPass pa, pb;
                memset(&pa, 0, sizeof(pa)); memset(&pb, 0, sizeof(pb));
                pa.w = pb.w = FW; pa.h = pb.h = FH; pa.bake_h = pb.bake_h = FH; pa.row_span = pb.row_span = FW;
                pa.is_nv16 = pb.is_nv16 = (uint8_t)is_nv16;
                pa.y_cached = pb.y_cached = cached;
                pa.c_cached = pb.c_cached = cached;
                pa.y_va = (uint32_t)(uintptr_t)fy_a; pa.c_va = (uint32_t)(uintptr_t)fc_a;
                pb.y_va = (uint32_t)(uintptr_t)fy_b; pb.c_va = (uint32_t)(uintptr_t)fc_b;
                pa.y_stride = pb.y_stride = FW; pa.c_stride = pb.c_stride = FW;
                pa.slice_count = pb.slice_count = 1u;
                pa.slices[0].y_va = pa.y_va; pa.slices[0].c_va = pa.c_va;
                pb.slices[0].y_va = pb.y_va; pb.slices[0].c_va = pb.c_va;
                pa.slices[0].h = pb.slices[0].h = FH;
                pa.slices[0].ys = pb.slices[0].ys = FW;
                pa.slices[0].cs = pb.slices[0].cs = FW;
                pa.slices[0].phys_step = pb.slices[0].phys_step = 1u;

                s1_optics_set_defaults(&op);
                op.glow_mode = OPT_GLOW_BOTH; op.glow_str = 75u; op.glow_rad = OPT_RAD_MED; op.glow_thr = 55u;
                op.grain_mode = OPT_GRAIN_MED; op.grain_str = 60u; op.grain_chroma = 1u;
                S1OpticsGlowCtx  glw_ctx;
                S1OpticsGrainCtx grn_ctx;
                assert(s1_optics_prepare_glow_ctx(&glw_ctx, 0, 0, &pa, &s_mem->optics,
                                                  s_mem->bounce, s_mem->bn.u8, &op, 1) == 1);
                assert(s1_optics_build_grain_ctx(&grn_ctx, &s_mem->optics, &op, FW) == 1);

                /* Path A: Full Single-Pass Fused Glow + LUT + Grain */
                s1_lut_bake_pass_full_fused(0, 0, &pa, 17u, 0u, S1_LUT_DITHER_STD,
                                            s_mem->y17_hot, id_lut17, &s_mem->bn, 0, s_mem->bounce,
                                            opt_glow_apply_tile_u8, opt_glow_apply_tile_q2, &glw_ctx,
                                            opt_grain_apply_tile, &grn_ctx, 0x778899AAu, op.grain_chroma);

                /* Path B: Separate Glow -> LUT -> Grain */
                s1_optics_apply_glow_ex(0, 0, &pb, &s_mem->optics, s_mem->bounce, s_mem->bn.u8, &op, 1);
                s1_lut_bake_pass_ex(0, 0, &pb, 17u, 0u, S1_LUT_DITHER_STD,
                                    s_mem->y17_hot, id_lut17, &s_mem->bn, 0, s_mem->bounce);
                s1_optics_apply_grain(0, 0, &pb, &s_mem->optics, s_mem->bounce, &op, 0x778899AAu, 1);

                assert(memcmp(fy_a, fy_b, sizeof(fy_a)) == 0);
                uint32_t c_bytes = is_nv16 ? (FW * FH) : (FW * (FH >> 1));
                assert(memcmp(fc_a, fc_b, c_bytes) == 0);
                /* Verify actual bloom + halation occurred adjacent to specular (x=185, y=32) */
                assert(fy_a[32u * FW + 185u] > 58u);
                uint32_t cr_off = (is_nv16 ? 32u : 16u) * FW + 184u;
                assert(fc_a[cr_off + 1u] > 2); /* Warm +Cr halation halo */
            }
        }

        /* 2d. 10-bit Q2 Fused Glow inside V-Log Deband path: verifies bloom & halation in Q2 space */
        {
            for (uint32_t y = 0u; y < FH; ++y) {
                for (uint32_t x = 0u; x < FW; ++x) {
                    fy_a[y * FW + x] = (x >= 100u && x < 180u && y >= 16u && y < 48u) ? 252u : 48u;
                    fc_a[y * FW + x] = 0;
                }
            }
            S1PhotoPass pq;
            memset(&pq, 0, sizeof(pq));
            pq.w = FW; pq.h = FH; pq.bake_h = FH; pq.row_span = FW; pq.is_nv16 = 1u;
            pq.y_va = (uint32_t)(uintptr_t)fy_a; pq.c_va = (uint32_t)(uintptr_t)fc_a;
            pq.y_stride = FW; pq.c_stride = FW; pq.slice_count = 1u;
            pq.slices[0].y_va = pq.y_va; pq.slices[0].c_va = pq.c_va;
            pq.slices[0].h = FH; pq.slices[0].ys = FW; pq.slices[0].cs = FW; pq.slices[0].phys_step = 1u;
            s1_optics_set_defaults(&op);
            op.glow_mode = OPT_GLOW_BOTH; op.glow_str = 80u; op.glow_rad = OPT_RAD_MED; op.glow_thr = 55u;
            S1OpticsGlowCtx glw_ctx;
            assert(s1_optics_prepare_glow_ctx(&glw_ctx, 0, 0, &pq, &s_mem->optics,
                                              s_mem->bounce, s_mem->bn.u8, &op, 1) == 1);
            s1_lut_bake_pass_full_fused(0, 0, &pq, 17u, 0u, S1_LUT_DITHER_DEBAND,
                                        s_mem->y17_hot, id_lut17, &s_mem->bn, &s_mem->deband, s_mem->bounce,
                                        opt_glow_apply_tile_u8, opt_glow_apply_tile_q2, &glw_ctx,
                                        0, 0, 0u, 0u);
            assert(fy_a[32u * FW + 185u] > 58u);   /* Halo bloom applied in 10-bit Q2 */
            assert(fc_a[32u * FW + 185u] > 2);     /* Warm +Cr halation applied in 10-bit Q2 */
            assert(fy_a[32u * FW + 1100u] >= 46u && fy_a[32u * FW + 1100u] <= 50u); /* Clean far dark tile */
        }

        /* 2e. Audit regression: stateless grain curve (BUG #2) + tile_valid=0 Glow+Grain ordering
         *     (BUG #1a) + tiny CH1 lane never touches glow_a[] scratch (BUG #1c)! */
        {
            s1_optics_set_defaults(&op);
            op.grain_mode = OPT_GRAIN_MED; op.grain_str = 50u; op.grain_profile = OPT_GPROF_NEG;
            s1_optics_prepare_grain(&s_mem->optics, &op);
            S1OpticsGrainCtx gc_neg, gc_slide;
            assert(s1_optics_build_grain_ctx(&gc_neg, &s_mem->optics, &op, FW) == 1);
            /* Change ONLY grain_profile (same grain_mode, NO prepare_grain!) -> w32 MUST update! */
            op.grain_profile = OPT_GPROF_SLIDE;
            assert(s1_optics_build_grain_ctx(&gc_slide, &s_mem->optics, &op, FW) == 1);
            assert(memcmp(gc_neg.w32, gc_slide.w32, 32u) != 0);
            assert(gc_slide.w32[2] > gc_neg.w32[2]);   /* SLIDE denser in shadows */
            assert(gc_slide.w32[28] < gc_neg.w32[28]); /* SLIDE cleaner in highlights */

            /* Tiny CH1 lane (allow_rebuild=0) MUST NEVER clobber glow_a[] when tile_valid==0! */
            s_mem->optics.tile_valid = 0u;
            for (uint32_t k = 0u; k < 64u; ++k) s_mem->optics.glow_a[k] = (uint16_t)(0xA500u + k);
            S1OpticsGrainCtx gc_tiny;
            assert(s1_optics_build_grain_ctx_ex(&gc_tiny, &s_mem->optics, &op, 320u, 0) == 0);
            for (uint32_t k = 0u; k < 64u; ++k)
                assert(s_mem->optics.glow_a[k] == (uint16_t)(0xA500u + k));

            /* 2f. Halation Tint toggle (glow_no_tint=1 -> ZERO chroma shift, luma bloom preserved)
             *     + wider Black Mist radius (Large > Small halo reach) + V-Log highlight response! */
            for (uint32_t y = 0u; y < FH; ++y) {
                for (uint32_t x = 0u; x < FW; ++x) {
                    fy_a[y * FW + x] = (x >= 100u && x < 180u && y >= 16u && y < 48u) ? 252u : 48u;
                    fc_a[y * FW + x] = 0;
                }
            }
            S1PhotoPass pt;
            memset(&pt, 0, sizeof(pt));
            pt.w = FW; pt.h = FH; pt.bake_h = FH; pt.row_span = FW; pt.is_nv16 = 1u;
            pt.y_va = (uint32_t)(uintptr_t)fy_a; pt.c_va = (uint32_t)(uintptr_t)fc_a;
            pt.y_stride = FW; pt.c_stride = FW; pt.slice_count = 1u;
            pt.slices[0].y_va = pt.y_va; pt.slices[0].c_va = pt.c_va;
            pt.slices[0].h = FH; pt.slices[0].ys = FW; pt.slices[0].cs = FW; pt.slices[0].phys_step = 1u;

            s1_optics_set_defaults(&op);
            op.glow_mode = OPT_GLOW_HALATION; op.glow_str = 80u; op.glow_rad = OPT_RAD_MED;
            op.glow_no_tint = 1u;
            s1_optics_apply_glow_ex(0, 0, &pt, &s_mem->optics, s_mem->bounce, s_mem->bn.u8, &op, 1);
            assert(fy_a[32u * FW + 185u] > 55u); /* Neutral luma bloom active */
            for (uint32_t k = 0u; k < FW * FH; ++k) assert(fc_a[k] == 0); /* ZERO red tint! */

            /* V-Log Black Mist (Y=196 highlight, Large radius) must bloom clearly & reach further than Small */
            for (uint32_t y = 0u; y < FH; ++y)
                for (uint32_t x = 0u; x < FW; ++x)
                    fy_a[y * FW + x] = (x >= 100u && x < 180u && y >= 16u && y < 48u) ? 196u : 52u;
            memcpy(fy_b, fy_a, sizeof(fy_a));
            pt.photo_style_raw = 0x0Au; /* V-Log */
            op.glow_mode = OPT_GLOW_MIST; op.glow_str = 60u; op.glow_thr = 60u; op.glow_no_tint = 0u;
            op.glow_rad = OPT_RAD_SMALL;
            s1_optics_apply_glow_ex(0, 0, &pt, &s_mem->optics, s_mem->bounce, s_mem->bn.u8, &op, 1);
            uint8_t far_small = fy_a[32u * FW + 225u];
            pt.y_va = pt.slices[0].y_va = (uint32_t)(uintptr_t)fy_b;
            op.glow_rad = OPT_RAD_LARGE;
            s1_optics_apply_glow_ex(0, 0, &pt, &s_mem->optics, s_mem->bounce, s_mem->bn.u8, &op, 1);
            uint8_t far_large = fy_b[32u * FW + 225u];
            assert(far_large > 55u && far_large > far_small);
        }
        s_s1_bake_host_hi = (uintptr_t)y_buf & ~(uintptr_t)0xFFFFFFFFu;
    }

    /* 3. Build real .S1F (2-stock pack + corrupt-CRC pack) AND .INI + .S1L under A:\LUTISTA\FILM\ */
    char dir_l[512], dir_f[540], p_s1f[600], p_bad[600], p_ini[600], p_s1l[600];
    snprintf(dir_l, sizeof(dir_l), "%s/LUTISTA", tmp_root);
    snprintf(dir_f, sizeof(dir_f), "%s/LUTISTA/FILM", tmp_root);
    (void)mkdir(dir_l, 0755);
    (void)mkdir(dir_f, 0755);

    /* Create identity 17^3 Direct-YCbCr + 9^3 0xBEEF payload */
    static uint32_t ycb17[S1L_YCBCR17_NODES];
    uint16_t beef9[S1L_BEEF9_WORDS];
    uint8_t mono_flag = 0u;
    s1_lut_compose_dual_ex(0, 0u, 0, 0, 0u, 0, 17u, ycb17, s_mem->comp_ycbcr17, s_mem->y17_hot, beef9, &mono_flag);
    /* Tint stock 1 slightly warm (+8 Cr) so we can verify actual LUT application! */
    for (uint32_t i = 0u; i < S1L_YCBCR17_NODES; ++i) {
        uint32_t y = i % 17u, cb = (i / 17u) % 17u, cr = i / 289u;
        uint32_t oy = (y * 255u + 8u) / 16u;
        uint32_t ocb = (cb * 255u + 8u) / 16u;
        uint32_t ocr = (cr * 255u + 8u) / 16u;
        if (ocr + 8u <= 255u) ocr += 8u;
        ycb17[i] = oy | (ocb << 8) | (ocr << 16);
    }
    uint32_t data_crc = film_crc32_upd(0xFFFFFFFFu, (const uint8_t *)beef9, S1L_BEEF9_BYTES);
    data_crc = film_crc32_upd(data_crc, (const uint8_t *)ycb17, sizeof(ycb17)) ^ 0xFFFFFFFFu;

    S1FilmPackHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = S1F_MAGIC; hdr.version = S1F_VERSION; hdr.film_count = 2u;
    strcpy(hdr.pack_title, "SpektraTest");

    S1FilmRecord recs[2];
    memset(recs, 0, sizeof(recs));
    strcpy(recs[0].title, "Portra 400");
    recs[0].style_id = S1_STYLE_VLOG; recs[0].strength = 85u; recs[0].ycbcr_grid = 17u; recs[0].flags = 3u;
    s1_optics_set_defaults(&recs[0].optics);
    recs[0].optics.glow_mode = OPT_GLOW_HALATION; recs[0].optics.glow_str = 40u;
    recs[0].optics.grain_mode = OPT_GRAIN_MED; recs[0].optics.grain_str = 35u;
    recs[0].optics.grain_profile = OPT_GPROF_CUSTOM;
    static const uint8_t k_p400[9] = { 20, 120, 225, 255, 220, 160, 95, 42, 8 };
    memcpy(recs[0].optics.grain_luma, k_p400, 9u);
    recs[0].beef9_off = sizeof(hdr) + sizeof(recs);
    recs[0].ycbcr_off = recs[0].beef9_off + S1L_BEEF9_BYTES;
    recs[0].ycbcr_bytes = (uint32_t)sizeof(ycb17);
    recs[0].data_crc32 = data_crc;

    strcpy(recs[1].title, "Portra 400"); /* Same title, different input style. */
    recs[1].style_id = S1_STYLE_STD; recs[1].strength = 100u; recs[1].ycbcr_grid = 17u; recs[1].flags = 3u;
    s1_optics_set_defaults(&recs[1].optics);
    recs[1].optics.grain_mode = OPT_GRAIN_FINE; recs[1].optics.grain_str = 20u;
    recs[1].optics.grain_profile = OPT_GPROF_SLIDE;
    recs[1].beef9_off = recs[0].beef9_off;
    recs[1].ycbcr_off = recs[0].ycbcr_off;
    recs[1].ycbcr_bytes = recs[0].ycbcr_bytes;
    recs[1].data_crc32 = data_crc;

    hdr.rec_crc32 = film_crc32_upd(0xFFFFFFFFu, (const uint8_t *)recs, sizeof(recs)) ^ 0xFFFFFFFFu;

    snprintf(p_s1f, sizeof(p_s1f), "%s/SPEKTRA.S1F", dir_f);
    FILE *fp = fopen(p_s1f, "wb"); assert(fp);
    assert(fwrite(&hdr, 1, sizeof(hdr), fp) == sizeof(hdr));
    assert(fwrite(recs, 1, sizeof(recs), fp) == sizeof(recs));
    assert(fwrite(beef9, 1, S1L_BEEF9_BYTES, fp) == S1L_BEEF9_BYTES);
    assert(fwrite(ycb17, 1, sizeof(ycb17), fp) == sizeof(ycb17));
    fclose(fp);

    /* Corrupt-CRC pack must be cleanly rejected without adding partial entries! */
    hdr.rec_crc32 ^= 0xDEADBEEFu;
    snprintf(p_bad, sizeof(p_bad), "%s/BADPACK.S1F", dir_f);
    fp = fopen(p_bad, "wb"); assert(fp);
    assert(fwrite(&hdr, 1, sizeof(hdr), fp) == sizeof(hdr));
    assert(fwrite(recs, 1, sizeof(recs), fp) == sizeof(recs));
    fclose(fp);

    /* Open human-editable .INI + sibling .S1L recipe */
    S1LHeader s1lh;
    memset(&s1lh, 0, sizeof(s1lh));
    s1lh.magic = S1L_MAGIC; s1lh.version = S1L_VERSION;
    s1lh.flags = S1L_FLAG_YCBCR17; s1lh.crc32 = data_crc;
    snprintf(p_s1l, sizeof(p_s1l), "%s/GOLD200.S1L", dir_f);
    fp = fopen(p_s1l, "wb"); assert(fp);
    assert(fwrite(&s1lh, 1, sizeof(s1lh), fp) == sizeof(s1lh));
    assert(fwrite(beef9, 1, S1L_BEEF9_BYTES, fp) == S1L_BEEF9_BYTES);
    assert(fwrite(ycb17, 1, sizeof(ycb17), fp) == sizeof(ycb17));
    fclose(fp);

    snprintf(p_ini, sizeof(p_ini), "%s/CUSTOM.INI", dir_f);
    fp = fopen(p_ini, "wb"); assert(fp);
    fprintf(fp, "[Gold 200 INI]\nlut=GOLD200.S1L\nstyle=VLOG\nstrength=90\nglow=mist\nglow_str=30\ngrain=med\ngrain_str=45\ngrain_luma=18,110,210,255,230,170,100,45,10\n");
    fclose(fp);

    /* 4. Rescan & verify BOTH .S1F (2 stocks) AND .INI (1 stock) loaded, while BADPACK.S1F was rejected! */
    lut_scan_catalog();
    assert(s_film_cnt == 3u);
    int idx_p400 = find_film_by_title("Portra 400", S1_STYLE_VLOG);
    int idx_std = find_film_by_title("Portra 400", S1_STYLE_STD);
    int idx_g200 = find_film_by_title("Gold 200 INI", -1);
    assert(idx_std > 0 && idx_p400 != idx_std);
    assert(!find_film_by_title("Portra 400", -1)); /* ambiguous legacy binding */
    assert(!find_film_by_title("Gold 200 INI", S1_STYLE_STD));
    assert(idx_p400 > 0 && idx_g200 > 0);

    /* Switch to Film Sim mode & activate Portra 400 -> loads LUT + optics + V-Log linkage! */
    s_defer_mode_en = 0u;
    s_enabled = 1;
    on_work_mode_chg(LUT_WORK_FILM);
    on_film_sel_chg(idx_p400);
    assert(s_comp_ready == 1u && s_beef_ready == 1u);
    assert(s_film_str == 85 && s_film_optics.glow_mode == OPT_GLOW_HALATION && s_film_optics.grain_mode == OPT_GRAIN_MED);
    assert(s_film_optics.grain_profile == OPT_GPROF_CUSTOM && s_film_optics.grain_luma[2] == 225u);

    /* Verify s1_photo_flag_full_frame is ACTIVE while Glow is ON (2 active photo handles)! */
    S1PhotoStats pstats;
    s1_photo_get_stats(&pstats);
    assert(pstats.active_count == 2u);

    /* Exercise the KV path and a fresh catalog scan for both same-name records. */
    for (int style = 0; style < 2; ++style) {
        int idx = style ? idx_p400 : idx_std;
        on_film_sel_chg(idx);
        s_film_style = -1;
        s_film_title[0] = 0;
        lut_load_kv();
        lut_scan_catalog();
        assert(s_film_idx == idx && s_film_style == (style ? S1_STYLE_VLOG : S1_STYLE_STD));
    }

    /* Start on a real active STD recipe. A failed change must retire the old
     * layer, both photo handles, and EXIF, without retrying on each tick. */
    on_style_link_chg(1);
    on_film_sel_chg(idx_std);
    assert(lv_want_enable() && s1_style_get_fw_raw() == 0u);
    api.style_apply_safe = film_style_without_change;
    const int results[] = {-2, -1, 1, 0};
    for (unsigned j = 0; j < sizeof(results) / sizeof(results[0]); ++j) {
        film_style_result = results[j];
        film_style_attempts = 0;
        if (!j) on_film_sel_chg(idx_p400);
        else on_enabled_chg(1);
        lut_heartbeat_tick();
        lut_heartbeat_tick();
        s1_photo_get_stats(&pstats);
        assert(film_style_attempts == 1 && !s_enabled && !lv_want_enable());
        assert(!s_comp_ready && !s_beef_ready && !s_exif_ready && !pstats.active_count);
        assert(s_film_idx == idx_p400 && s1_style_get_fw_raw() == 0u);
    }

    /* Linkage off cannot convert STD. A manual V-Log selection, either raw
     * spelling, must survive browsing, activation and a disabled master. */
    on_style_link_chg(0);
    on_enabled_chg(1);
    assert(!s_enabled && film_style_attempts == 1);
    for (int alias = 0; alias <= 1; ++alias) {
        uint8_t raw = alias ? 0x24u : 0x0au;
        s1_style_host_reset(raw);
        on_style_link_chg(alias);
        on_film_sel_chg(idx_p400);
        on_enabled_chg(1);
        assert(s_enabled && lv_want_enable() && s_vlog_active && film_style_attempts == 1);
        s1_photo_get_stats(&pstats);
        assert(pstats.active_count == 2u);
        memset(y_buf, 100, sizeof(y_buf));
        memset(c_buf, 0, sizeof(c_buf));
        pass.modified = 0u;
        pass.photo_style_raw = 0;
        lut_on_photo_pass(0, &pass);
        assert(!pass.modified && c_buf[1] == 0);
        pass.photo_style_raw = raw;
        lut_on_photo_pass(0, &pass);
        assert(pass.modified && c_buf[1] != 0);
        on_enabled_chg(0);
        assert(s1_style_get_fw_raw() == raw && film_style_attempts == 1);
    }

    /* Restore uses the already-effective style only. A fresh explicit
     * request can activate an allowed camera, and later drift turns it off. */
    api.style_apply_safe = s1_style_apply_safe;
    s1_style_host_reset(0u);
    s_enabled = 1;
    lut_apply_all(0);
    assert(!s_enabled && !s1_style_host_set_calls());
    on_enabled_chg(1);
    assert(s_enabled && lv_want_enable() && s1_style_host_set_calls() == 1u);
    s1_style_host_reset(0u);
    assert(!lv_want_enable());
    lut_heartbeat_tick();
    s1_photo_get_stats(&pstats);
    assert(!s_enabled && !s_exif_ready && !pstats.active_count && !s1_style_host_set_calls());
    on_enabled_chg(1);
    assert(lv_want_enable());

    /* Switch to Gold 200 INI -> loads sibling .S1L + custom 9-point grain_luma! */
    on_film_sel_chg(idx_g200);
    assert(s_comp_ready == 1u && s_film_str == 90 && s_film_optics.glow_mode == OPT_GLOW_MIST);
    assert(s_film_optics.grain_profile == OPT_GPROF_CUSTOM && s_film_optics.grain_luma[0] == 18u);

    /* Audit regression (BUG #1a): lut_on_photo_pass with tile_valid=0 + BOTH Glow & Grain active
     * MUST NOT clobber glow_a[] — result must match pre-built tile_valid=1 bit-for-bit! */
    {
        enum { RW = 1152, RH = 64 };
        static uint8_t ry_cold[RW * RH], ry_warm[RW * RH];
        static int8_t  rc_cold[RW * RH], rc_warm[RW * RH];
        for (uint32_t y = 0u; y < RH; ++y) {
            for (uint32_t x = 0u; x < RW; ++x) {
                ry_cold[y * RW + x] = (x >= 100u && x < 180u && y >= 16u && y < 48u) ? 252u : 52u;
                rc_cold[y * RW + x] = 0;
            }
        }
        memcpy(ry_warm, ry_cold, sizeof(ry_cold));
        memcpy(rc_warm, rc_cold, sizeof(rc_cold));
        s_s1_bake_host_hi = (uintptr_t)ry_cold & ~(uintptr_t)0xFFFFFFFFu;
        S1PhotoPass pc, pw;
        memset(&pc, 0, sizeof(pc));
        pc.w = RW; pc.h = RH; pc.bake_h = RH; pc.row_span = RW; pc.is_nv16 = 1u; pc.slice_count = 1u;
        pc.photo_style_raw = 0x0Au; /* idx_g200 is a V-Log film stock */
        pc.y_stride = RW; pc.c_stride = RW;
        pc.slices[0].h = RH; pc.slices[0].ys = RW; pc.slices[0].cs = RW; pc.slices[0].phys_step = 1u;
        pw = pc;
        pc.y_va = pc.slices[0].y_va = (uint32_t)(uintptr_t)ry_cold;
        pc.c_va = pc.slices[0].c_va = (uint32_t)(uintptr_t)rc_cold;
        pw.y_va = pw.slices[0].y_va = (uint32_t)(uintptr_t)ry_warm;
        pw.c_va = pw.slices[0].c_va = (uint32_t)(uintptr_t)rc_warm;

        uint32_t saved_seq = s_grain_shot_seq;
        s_mem->optics.tile_valid = 0u;
        lut_on_photo_pass(0, &pc);
        assert(s_mem->optics.tile_valid == 1u);
        s_grain_shot_seq = saved_seq;
        lut_on_photo_pass(0, &pw);
        assert(memcmp(ry_cold, ry_warm, sizeof(ry_cold)) == 0);
        assert(memcmp(rc_cold, rc_warm, sizeof(rc_cold)) == 0);
        assert(ry_cold[32u * RW + 185u] > 58u); /* Glow survived lazy grain tile rebuild! */
    }

    /* Audit regression (BUG #3): Selecting Film = OFF MUST clear previous stock's Glow/Grain & EXIF! */
    on_film_sel_chg(0);
    assert(s_film_idx == 0 && s_film_title[0] == '\0');
    assert(s_film_optics.glow_mode == OPT_GLOW_OFF && s_film_optics.grain_mode == OPT_GRAIN_OFF);
    assert(s_comp_ready == 0u && s_exif_ready == 0u);
    on_film_sel_chg(idx_g200);

    /* Verify Quick Float Optics toggle: default ON (shows FI_GLOW + FI_GRAIN), OFF hides them! */
    assert(s_opt_glow_tint == 1 && s_film_optics.glow_no_tint == 0u);
    on_opt_glow_tint_chg(0);
    assert(s_opt_glow_tint == 0 && s_film_optics.glow_no_tint == 1u);
    lut_save_kv(1);
    s_film_optics.glow_no_tint = 0u;
    lut_load_kv();
    sync_edit_and_float_mirrors();
    assert(s_opt_glow_tint == 0 && s_film_optics.glow_no_tint == 1u);
    on_opt_glow_tint_chg(1);
    assert(s_opt_glow_tint == 1 && s_film_optics.glow_no_tint == 0u);

    assert(s_opt_float_en == 1);
    assert((s_float_items[FI_GLOW].flags & S1_UI_FLAG_HIDDEN) == 0u);
    assert((s_float_items[FI_GRAIN].flags & S1_UI_FLAG_HIDDEN) == 0u);
    on_opt_float_en_chg(0);
    assert((s_float_items[FI_GLOW].flags & S1_UI_FLAG_HIDDEN) != 0u);
    assert((s_float_items[FI_GRAIN].flags & S1_UI_FLAG_HIDDEN) != 0u);
    on_opt_float_en_chg(1);

    /* Clean up test files & restore Free mode */
    (void)remove(p_s1f); (void)remove(p_bad); (void)remove(p_ini); (void)remove(p_s1l);
    on_work_mode_chg(LUT_WORK_FREE);
    on_opt_glow_mode_chg(OPT_GLOW_OFF);
    on_opt_grain_mode_chg(OPT_GRAIN_OFF);
    s1_photo_get_stats(&pstats);
    assert(pstats.active_count <= 1u);

    printf("[PASS] test_optics_and_film_packs\n");
}

static void test_exif_metadata_injection(void) {
    /* 1. Verify strict ascending TIFF 6.0 IFD0 tag order for BOTH JPEG (21) and RW2 (18) */
    S1Pb3IfdTagEntry mock_jpg[S1_PB3_JPG_IFD0_COUNT];
    S1Pb3IfdTagEntry mock_rw2[S1_PB3_RW2_IFD0_COUNT];
    static const uint16_t k_jpg_tags[19] = {
        0x010F,0x0110,0x0112,0x011A,0x011B,0x0128,0x0131,0x0132,
        0x013B,0x013E,0x013F,0x0211,0x0213,0x8298,0x8769,0x8825,
        0xC4A5,0xC6D2,0xC6D3
    };
    static const uint16_t k_rw2_tags[16] = {
        0x0103,0x010F,0x0110,0x0111,0x0112,0x0128,0x0131,0x0132,
        0x013B,0x02BC,0x8298,0x8769,0x8825,0x9001,0x9002,0x9005
    };
    memset(mock_jpg, 0, sizeof(mock_jpg));
    memset(mock_rw2, 0, sizeof(mock_rw2));
    for (uint32_t i = 0u; i < 19u; ++i) mock_jpg[i].tag = k_jpg_tags[i];
    for (uint32_t i = 0u; i < 16u; ++i) mock_rw2[i].tag = k_rw2_tags[i];
    s1_exif_build_tables(mock_jpg, mock_rw2);
    for (uint32_t i = 1u; i < S1_EXIF_JPG_EXT_CNT; ++i)
        assert(s_exif_mem->jpg_tbl[i - 1u].tag < s_exif_mem->jpg_tbl[i].tag);
    for (uint32_t i = 1u; i < S1_EXIF_RW2_EXT_CNT; ++i)
        assert(s_exif_mem->rw2_tbl[i - 1u].tag < s_exif_mem->rw2_tbl[i].tag);
    assert(s_exif_mem->jpg_tbl[0].tag == 0x010Eu && s_exif_mem->jpg_tbl[17].tag == 0x9C9Bu);
    assert(s_exif_mem->rw2_tbl[1].tag == 0x010Eu && s_exif_mem->rw2_tbl[17].tag == 0x9C9Bu);

    /* 2. Pure ASCII (Film Sim + Glow + Grain) -> emits 0x010E, skips 0x9C9B! */
    static uint8_t tiff_buf[1024];
    memset(tiff_buf, 0, sizeof(tiff_buf));
    s_s1_bake_host_hi = (uintptr_t)tiff_buf & ~(uintptr_t)0xFFFFFFFFu;
    S1Pb3ExifOut out = { 0u, (uint32_t)(uintptr_t)tiff_buf, 2u /* PB3 II little-endian = 2! */ };
    S1Pb3IfdDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.data_cursor = 256u;

    s1_exif_set_text("Film: Portra 400 (100%) | Mist 25, Grain M30");
    assert(s_exif_ready == 1u && s_exif_utf16_bytes == 0u);
    assert(s1_exif_cb_image_desc(&out, 16u, &desc, &s_exif_mem->jpg_tbl[0], 0u) == 0);
    assert(s1_exif_cb_xptitle(&out, 28u, &desc, &s_exif_mem->jpg_tbl[17], 0u) == 1); /* Skipped! */
    assert(tiff_buf[16] == 0x0Eu && tiff_buf[17] == 0x01u && tiff_buf[18] == 2u);
    assert(strcmp((const char *)(tiff_buf + 256u), "Film: Portra 400 (100%) | Mist 25, Grain M30") == 0);
    assert((desc.data_cursor & 1u) == 0u);

    /* 3. UTF-8 Chinese (Dual-slot Free LUT with Chinese custom name) -> emits BOTH 0x010E AND 0x9C9B (UTF-16LE)! */
    memset(tiff_buf, 0, sizeof(tiff_buf));
    desc.data_cursor = 256u;
    const char *zh_str = "LUT: \xE6\x9F\xAF\xE8\xBE\xBE" "2383 (80%) + VLOG709 (30%)"; /* "LUT: 柯达2383 (80%) + VLOG709 (30%)" */
    s1_exif_set_text(zh_str);
    assert(s_exif_ready == 1u && s_exif_utf16_bytes > 0u);
    assert(s1_exif_cb_image_desc(&out, 16u, &desc, &s_exif_mem->rw2_tbl[1], 0u) == 0);
    uint32_t xpt_off = desc.data_cursor;
    assert(s1_exif_cb_xptitle(&out, 28u, &desc, &s_exif_mem->rw2_tbl[17], 0u) == 0);
    assert(strcmp((const char *)(tiff_buf + 256u), zh_str) == 0);
    /* Verify UTF-16LE: 'L' = 0x004C, '柯' = 0x67EF (at char index 5 -> byte 10), '达' = 0x8FBE (byte 12) */
    assert(tiff_buf[xpt_off + 0u] == 'L' && tiff_buf[xpt_off + 1u] == 0u);
    assert(tiff_buf[xpt_off + 10u] == 0xEFu && tiff_buf[xpt_off + 11u] == 0x67u);
    assert(tiff_buf[xpt_off + 12u] == 0xBEu && tiff_buf[xpt_off + 13u] == 0x8Fu);
    assert(tiff_buf[xpt_off + s_exif_utf16_bytes - 2u] == 0u &&
           tiff_buf[xpt_off + s_exif_utf16_bytes - 1u] == 0u);

    /* 4. Format integration via lut_refresh_exif_text(): Free 2-slot + Optics-only + OFF */
    s_enabled = 1;
    s_exif_en = 1;
    s_work_mode = LUT_WORK_FREE;
    if (s_cat_cnt >= 2u && s_mem) {
        s_free_l1_idx = 1; s_free_str1 = 80;
        s_free_l2_idx = 2; s_free_str2 = 35;
        lut_refresh_exif_text();
        assert(s_exif_ready == 1u && strstr((const char *)s_exif_mem->utf8, "LUT: ") != 0 &&
               strstr((const char *)s_exif_mem->utf8, "(80%) + ") != 0 &&
               strstr((const char *)s_exif_mem->utf8, "(35%)") != 0);
    }
    on_exif_en_chg(0);
    assert(s_exif_ready == 0u && s_exif_utf8_len == 0u);
    assert(s1_exif_cb_image_desc(&out, 16u, &desc, &s_exif_mem->jpg_tbl[0], 0u) == 1);
    on_exif_en_chg(1);
    s_enabled = 0;
    lut_refresh_exif_text();
    assert(s_exif_ready == 0u);

    printf("[PASS] test_exif_metadata_injection\n");
}

static void test_blue_noise_and_prelut_deband(void) {
    assert(s_mem != 0 && s_mem->bn.ready == 1u);

    /* 1. Verify 32x32 Void-and-Cluster Blue Noise exact uniform histogram & zero DC bias */
    uint32_t hist[256];
    memset(hist, 0, sizeof(hist));
    int32_t s_q3s = 0, s_q3h = 0, s_q4s = 0, s_q4h = 0, s_q5 = 0, s_q6 = 0;
    for (uint32_t y = 0u; y < 32u; ++y) {
        for (uint32_t x = 0u; x < 32u; ++x) {
            hist[s_mem->bn.u8[y][x]]++;
            s_q3s += s_mem->bn.q3_std[y][x];
            s_q3h += s_mem->bn.q3_strong[y][x];
            s_q4s += s_mem->bn.q4_std[y][x];
            s_q4h += s_mem->bn.q4_strong[y][x];
            s_q5  += s_mem->bn.q5_deband[y][x];
            s_q6  += s_mem->bn.q6_deband[y][x];
        }
    }
    for (uint32_t v = 0u; v < 256u; ++v) assert(hist[v] == 4u);
    assert(s_q3s == 3584 && s_q3h == 3584);
    assert(s_q4s == 7680 && s_q4h == 7680);
    assert(s_q5  == 15872 && s_q6 == 32256);

    /* 2. Build a steep 4x V-Log-like 33^3 LUT (Y & Cb/Cr gain = 4x around mid-range) */
    static uint32_t vlog_lut[S1L_YCBCR33_NODES];
    for (uint32_t cr = 0u; cr < 33u; ++cr) {
        for (uint32_t cb = 0u; cb < 33u; ++cb) {
            for (uint32_t y = 0u; y < 33u; ++y) {
                int32_t yi  = (int32_t)(y * 8u);
                int32_t cbi = (int32_t)(cb * 8u);
                int32_t cri = (int32_t)(cr * 8u);
                int32_t yo  = 128 + (yi  - 128) * 4;
                int32_t cbo = 128 + (cbi - 128) * 4;
                int32_t cro = 128 + (cri - 128) * 4;
                if (yo  < 0) yo  = 0; else if (yo  > 255) yo  = 255;
                if (cbo < 0) cbo = 0; else if (cbo > 255) cbo = 255;
                if (cro < 0) cro = 0; else if (cro > 255) cro = 255;
                vlog_lut[cr * 1089u + cb * 33u + y] =
                    (uint32_t)yo | ((uint32_t)cbo << 8) | ((uint32_t)cro << 16);
            }
        }
    }

    /* 3. Multi-tile (W=1152 > 1024) + Multi-chunk (H=300 >= 256 -> 3 chunks, seams at y=100,200)
     *    V-Log smooth gradient + sharp 1-px vertical & horizontal edge preservation! */
    enum { DW = 1152, DH = 300 };
    static uint8_t y_3c[DW * DH], y_1c[DW * DH], y_old[DW * DH];
    static int8_t  c_3c[DW * DH], c_1c[DW * DH], c_old[DW * DH];
    for (uint32_t y = 0u; y < DH; ++y) {
        for (uint32_t x = 0u; x < DW; ++x) {
            /* Gentle V-Log sky gradient: 1 LSB every 32 px across 1152 px */
            uint8_t yv = (uint8_t)(110u + (x / 32u));
            int8_t  cb = (int8_t)(-6 + (int32_t)(x / 64u));
            int8_t  cr = (int8_t)(4 - (int32_t)(x / 96u));
            /* Inject a sharp 1-pixel bright line at x==500 and sharp horizontal line at y==150 */
            if (x == 500u || y == 150u) {
                yv = 210u; cb = 20; cr = -20;
            }
            y_3c[y * DW + x] = yv;
            if ((x & 1u) == 0u) {
                c_3c[y * DW + x]      = cb;
                c_3c[y * DW + x + 1u] = cr;
            }
        }
    }
    memcpy(y_1c, y_3c, sizeof(y_3c));
    memcpy(c_1c, c_3c, sizeof(c_3c));
    memcpy(y_old, y_3c, sizeof(y_3c));
    memcpy(c_old, c_3c, sizeof(c_3c));

    S1PhotoPass p3c, p1c, pold;
    memset(&p3c, 0, sizeof(p3c));
    p3c.w = DW; p3c.bake_h = DH; p3c.row_span = DW; p3c.is_nv16 = 1u;
    p3c.y_cached = 0; p3c.c_cached = 0; p3c.slice_count = 1u;
    p3c.slices[0].h = DH; p3c.slices[0].ys = DW; p3c.slices[0].cs = DW;
    p3c.slices[0].phys_step = 1u;

    s_s1_bake_host_hi = ((uintptr_t)y_3c) & ~(uintptr_t)0xFFFFFFFFu;
    p3c.slices[0].y_va = (uint32_t)(uintptr_t)y_3c;
    p3c.slices[0].c_va = (uint32_t)(uintptr_t)c_3c;
    p1c = p3c;
    p1c.slices[0].y_va = (uint32_t)(uintptr_t)y_1c;
    p1c.slices[0].c_va = (uint32_t)(uintptr_t)c_1c;
    pold = p3c;
    pold.slices[0].y_va = (uint32_t)(uintptr_t)y_old;
    pold.slices[0].c_va = (uint32_t)(uintptr_t)c_old;

    /* Run 3-chunk SMP path (&s_smp) vs 1-chunk reference (0) and old 8-bit STRONG */
    s1_lut_bake_pass_ex(&s_smp, 0, &p3c, 33u, 0u, S1_LUT_DITHER_DEBAND,
                        0, vlog_lut, &s_mem->bn, &s_mem->deband, s_mem->bounce);
    s1_lut_bake_pass_ex(0, 0, &p1c, 33u, 0u, S1_LUT_DITHER_DEBAND,
                        0, vlog_lut, &s_mem->bn, &s_mem->deband, s_mem->bounce);
    s1_lut_bake_pass_ex(0, 0, &pold, 33u, 0u, S1_LUT_DITHER_STRONG,
                        0, vlog_lut, &s_mem->bn, 0, s_mem->bounce);

    /* 3a. 0-LSB BIT-EXACT parity between 3-chunk (seams y=100,200) and 1-chunk across ALL pixels! */
    assert(memcmp(y_3c, y_1c, sizeof(y_3c)) == 0);
    assert(memcmp(c_3c, c_1c, sizeof(c_3c)) == 0);

    /* 3b. Sharp 1-pixel line at x==500 and y==150 MUST stay crisp (254..255 with <=1 LSB BN dither)
     *     AND adjacent pixels (x=499/501, y=149/151) MUST have ZERO halo bleeding! */
    for (uint32_t y = 20u; y < DH - 20u; ++y) {
        assert(y_3c[y * DW + 500u] >= 254u);
        if (y != 150u) {
            assert(y_3c[y * DW + 499u] < 140u && y_3c[y * DW + 501u] < 140u);
        }
    }
    for (uint32_t x = 20u; x < DW - 20u; ++x)
        assert(y_3c[150u * DW + x] >= 254u);

    /* 3c. Quantify banding cliff reduction across smooth ramp region x=[64..420] (away from x=500) */
    double max_step_old = 0.0, max_step_new = 0.0;
    double prev_old = 0.0, prev_new = 0.0;
    for (uint32_t x = 64u; x <= 420u; ++x) {
        double sum_o = 0.0, sum_n = 0.0;
        for (uint32_t y = 20u; y < 120u; ++y) {
            sum_o += (double)y_old[y * DW + x];
            sum_n += (double)y_3c[y * DW + x];
        }
        double avg_o = sum_o / 100.0;
        double avg_n = sum_n / 100.0;
        if (x > 64u) {
            double do_ = avg_o - prev_old; if (do_ < 0) do_ = -do_;
            double dn_ = avg_n - prev_new; if (dn_ < 0) dn_ = -dn_;
            if (do_ > max_step_old) max_step_old = do_;
            if (dn_ > max_step_new) max_step_new = dn_;
        }
        prev_old = avg_o;
        prev_new = avg_n;
    }
    /* Old 8-bit cliff is ~4.0 LSB; Pre-LUT Q2 Deband must cut it by >3x (< 1.2 LSB)! */
    assert(max_step_old > 3.0);
    assert(max_step_new < 1.2);

    /* 4. NV12 3-chunk vs 1-chunk bit-exact parity under S1_LUT_DITHER_DEBAND */
    static uint8_t ny_3c[DW * DH], ny_1c[DW * DH];
    static int8_t  nc_3c[DW * (DH / 2)], nc_1c[DW * (DH / 2)];
    for (uint32_t y = 0u; y < DH; ++y)
        for (uint32_t x = 0u; x < DW; ++x)
            ny_3c[y * DW + x] = (uint8_t)(112u + (x / 32u));
    for (uint32_t p = 0u; p < DH / 2; ++p)
        for (uint32_t x = 0u; x < DW; x += 2u) {
            nc_3c[p * DW + x]      = (int8_t)(-4 + (int32_t)(x / 96u));
            nc_3c[p * DW + x + 1u] = (int8_t)(3 - (int32_t)(x / 96u));
        }
    memcpy(ny_1c, ny_3c, sizeof(ny_3c));
    memcpy(nc_1c, nc_3c, sizeof(nc_3c));
    S1PhotoPass np3, np1;
    memset(&np3, 0, sizeof(np3));
    np3.w = DW; np3.bake_h = DH; np3.row_span = DW; np3.is_nv16 = 0u;
    np3.slice_count = 1u; np3.slices[0].h = DH; np3.slices[0].ys = DW; np3.slices[0].cs = DW;
    np3.slices[0].phys_step = 1u;
    s_s1_bake_host_hi = ((uintptr_t)ny_3c) & ~(uintptr_t)0xFFFFFFFFu;
    np3.slices[0].y_va = (uint32_t)(uintptr_t)ny_3c;
    np3.slices[0].c_va = (uint32_t)(uintptr_t)nc_3c;
    np1 = np3;
    np1.slices[0].y_va = (uint32_t)(uintptr_t)ny_1c;
    np1.slices[0].c_va = (uint32_t)(uintptr_t)nc_1c;
    s1_lut_bake_pass_ex(&s_smp, 0, &np3, 33u, 0u, S1_LUT_DITHER_DEBAND,
                        0, vlog_lut, &s_mem->bn, &s_mem->deband, s_mem->bounce);
    s1_lut_bake_pass_ex(0, 0, &np1, 33u, 0u, S1_LUT_DITHER_DEBAND,
                        0, vlog_lut, &s_mem->bn, &s_mem->deband, s_mem->bounce);
    assert(memcmp(ny_3c, ny_1c, sizeof(ny_3c)) == 0);
    assert(memcmp(nc_3c, nc_1c, sizeof(nc_3c)) == 0);

    /* 5. Verify 3-state s_dither (0=OFF / 1=Auto / 2=Strong) KV persistence */
    on_dither_chg(2);
    assert(s_dither == 2);
    lut_save_kv(1);
    s_dither = 0;
    lut_load_kv();
    assert(s_dither == 2);
    on_dither_chg(1); /* Restore default Auto */
    lut_save_kv(1);

    printf("[PASS] test_blue_noise_and_prelut_deband (cliff %.2f -> %.2f LSB, 0-LSB 3C seam parity)\n",
           max_step_old, max_step_new);
}

int main(int argc, char **argv) {
    assert(argc >= 2);
    test_lut_math_and_dual_compose();
    test_lut_plugin_e2e_and_linkage(argv[1]);
    test_still_dag_and_mmu();
    test_cdu_lru_exact_once_planner();
    test_tiny_thumb_lane_and_video_cover_filter();
    test_avio_playback_hw_gate_and_tick();
    test_jpeg_bake_17_33_nv16_nv12_bayer();
    test_exfat_manifest_list_txt(argv[1]);
    test_smp_pri_and_avio_pingpong();
    test_real_sd_lut_batch_all(argv[1]);
    test_zero_blocking_live_switch(argv[1]);
    test_optics_and_film_packs(argv[1]);
    test_exif_metadata_injection();
    test_blue_noise_and_prelut_deband();
    printf("[ALL LUT.S1P STAGE-1 & STAGE-2 HOST TESTS PASSED]\n");
    return 0;
}
