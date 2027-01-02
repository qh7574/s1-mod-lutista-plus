/* Comprehensive x86 Host Unit Tests for Lutista+ Core Foundation:
 *   1. s1_hook: Redline firewall, %4==0 alignment, 05_postboot1 gate, chained remove
 *   2. s1_kv  : A/B ping-pong persistence, CRC corruption fallback, namespace isolation, quota
 *   3. s1_key : Priority dispatch, defer-on-press long-press Fn, short-press reinjection, consume-all
 *   4. s1_ui  : Menu tabs + auto-injected float controls + hotkey conflict Toast + subpage +
 *               confirm ACTION + 2-row Live View float + DISP peek + HALF shutter passthrough + KV restore
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "s1_hook.h"
#include "s1_kv_abi.h"
#include "s1_key_abi.h"
#include "s1_ui_abi.h"
#include "s1_ui_skin.h"
#include "s1_heap_abi.h"
#include "s1_style_abi.h"
#include "s1_fw_syms.h"

extern void     s1_style_host_reset(uint8_t initial_fw_style);
extern uint32_t s1_style_host_set_calls(void);
extern uint32_t s1_style_host_commit_calls(void);
extern void     s1_style_host_tick(void);

typedef int (*s1_kv_host_read_fn)(const char *path, uint8_t *buf, uint32_t max_len, uint32_t *out_len);
typedef int (*s1_kv_host_write_fn)(const char *path, const uint8_t *buf, uint32_t len);
extern void s1_kv_host_set_io(s1_kv_host_read_fn rd, s1_kv_host_write_fn wr);
extern void s1_kv_host_set_lutista_dir(int exists);
extern int  s1_ui_init(void);
extern void s1_ui_set_loading_owner(int32_t slot, const char *file_name);
extern const S1UiRuntimeState *s1_ui_get_state(void);
extern uint16_t s1_ui_get_active_items(const S1UiItem **out_ptrs, uint16_t max_ptrs);
extern const char *s1_ui_get_toast(uint8_t *out_kind);

/* --- Mock in-memory A/B card storage --- */
static uint8_t  g_file_a[S1_KV_WIRE_BUF_BYTES];
static uint32_t g_len_a = 0u;
static uint8_t  g_file_b[S1_KV_WIRE_BUF_BYTES];
static uint32_t g_len_b = 0u;

static void mock_fs_reset(void) { g_len_a = 0u; g_len_b = 0u; }

static int mock_fs_read(const char *path, uint8_t *buf, uint32_t max_len, uint32_t *out_len) {
    if (strstr(path, "S1_UD_A.BIN") && g_len_a > 0u) {
        uint32_t n = g_len_a < max_len ? g_len_a : max_len;
        memcpy(buf, g_file_a, n);
        *out_len = n;
        return 0;
    }
    if (strstr(path, "S1_UD_B.BIN") && g_len_b > 0u) {
        uint32_t n = g_len_b < max_len ? g_len_b : max_len;
        memcpy(buf, g_file_b, n);
        *out_len = n;
        return 0;
    }
    return -1;
}

static int mock_fs_write(const char *path, const uint8_t *buf, uint32_t len) {
    if (len > S1_KV_WIRE_BUF_BYTES) return -1;
    if (strstr(path, "S1_UD_A.BIN")) { memcpy(g_file_a, buf, len); g_len_a = len; return 0; }
    if (strstr(path, "S1_UD_B.BIN")) { memcpy(g_file_b, buf, len); g_len_b = len; return 0; }
    return -1;
}

static void test_hook_engine(void) {
    s1_hook_init(0);
    S1HookId id = -1;
    void *next = (void *)(uintptr_t)0x12345679u;

    /* Unaligned (%4==2) rejected */
    assert(s1_hook_bl(0x004044F6u, (void *)0x00E00201u, &id, &next) == S1_HOOK_ERR_UNALIGNED);
    /* Redline EEPROM & Safe-Gate rejected */
    assert(s1_hook_bl(0x00150000u, (void *)0x00E00201u, &id, &next) == S1_HOOK_ERR_PROTECTED);
    assert(s1_hook_bl(0x005918E4u, (void *)0x00E00201u, &id, &next) == S1_HOOK_ERR_PROTECTED);
    /* Valid 03_program & 05_postboot1 (%4==0) sites accepted */
    assert(s1_hook_bl(S1_SITE_KEY_FILTER_B, (void *)0x00E00201u, &id, &next) == S1_HOOK_OK);
    S1HookId id_pb1 = -1;
    void *next_pb1 = (void *)(uintptr_t)0x0038F5E3u;
    assert(s1_hook_bl(S1_SITE_PB1_EGL_SWAP_MAIN, (void *)0x00E00301u, &id_pb1, &next_pb1) == S1_HOOK_OK);
    S1HookId id_ds = -1;
    void *next_ds = (void *)(uintptr_t)0x0038730Du;
    assert(s1_hook_bl(S1_SITE_DRAM_SLEEP_PRE, (void *)0x00E00401u, &id_ds, &next_ds) == S1_HOOK_OK);
    assert(s1_hook_active_count() == 3u && s1_hook_site_count() == 3u);
    s1_hook_remove_all();
    assert(s1_hook_active_count() == 0u && s1_hook_site_count() == 0u);
    printf("[PASS] test_hook_engine\n");
}

static uint8_t  g_sub_a[S1_KV_WIRE_BUF_BYTES];
static uint32_t g_sub_len_a = 0u;
static uint8_t  g_sub_b[S1_KV_WIRE_BUF_BYTES];
static uint32_t g_sub_len_b = 0u;

static void mock_dual_reset(void) {
    g_len_a = g_len_b = g_sub_len_a = g_sub_len_b = 0u;
}

static int mock_dual_read(const char *path, uint8_t *buf, uint32_t max_len, uint32_t *out_len) {
    int is_sub = (strstr(path, "\\LUTISTA\\") != 0);
    int is_b   = (strstr(path, "S1_UD_B.BIN") != 0);
    const uint8_t *src = is_sub ? (is_b ? g_sub_b : g_sub_a) : (is_b ? g_file_b : g_file_a);
    uint32_t slen      = is_sub ? (is_b ? g_sub_len_b : g_sub_len_a) : (is_b ? g_len_b : g_len_a);
    if (slen == 0u) return -1;
    uint32_t n = slen < max_len ? slen : max_len;
    memcpy(buf, src, n);
    *out_len = n;
    return 0;
}

static int mock_dual_write(const char *path, const uint8_t *buf, uint32_t len) {
    int is_sub = (strstr(path, "\\LUTISTA\\") != 0);
    int is_b   = (strstr(path, "S1_UD_B.BIN") != 0);
    if (is_sub) {
        if (is_b) { memcpy(g_sub_b, buf, len); g_sub_len_b = len; }
        else      { memcpy(g_sub_a, buf, len); g_sub_len_a = len; }
    } else {
        if (is_b) { memcpy(g_file_b, buf, len); g_len_b = len; }
        else      { memcpy(g_file_a, buf, len); g_len_a = len; }
    }
    return 0;
}

static void test_kv_ab_pingpong(void) {
    mock_fs_reset();
    s1_kv_host_set_lutista_dir(0);
    s1_kv_host_set_io(mock_fs_read, mock_fs_write);
    s1_kv_init(0u);

    s1_kv_set_loading_owner("LUT.S1P");
    S1KvHandle h_lut = s1_kv_open_self();
    assert(h_lut >= 0 && strcmp(s1_kv_mod_name(h_lut), "lut") == 0);

    s1_kv_set_loading_owner("ASSIST.S1P");
    S1KvHandle h_ast = s1_kv_open_self();
    assert(h_ast >= 0 && h_ast != h_lut);

    assert(s1_kv_set_i32(h_lut, "strength", 85) == S1_KV_OK);
    assert(s1_kv_set_str(h_lut, "preset", "KODAK 2383") == S1_KV_OK);
    assert(s1_kv_set_i32(h_ast, "strength", 3) == S1_KV_OK); /* Isolated namespace! */

    /* Flush 1 -> writes Slot A (gen=1) */
    assert(s1_kv_flush() == S1_KV_OK);
    assert(s1_kv_get_state()->active_slot == 1u && s1_kv_get_state()->generation == 1u);
    assert(g_len_a > 24u && g_len_b == 0u);

    /* Update & Flush 2 -> writes Slot B (gen=2) */
    assert(s1_kv_set_i32(h_lut, "strength", 95) == S1_KV_OK);
    assert(s1_kv_flush() == S1_KV_OK);
    assert(s1_kv_get_state()->active_slot == 2u && s1_kv_get_state()->generation == 2u);
    assert(g_len_b > 24u);

    /* Reboot cleanly -> loads Slot B (gen=2, strength=95) */
    s1_kv_init(0u);
    assert(s1_kv_get_state()->active_slot == 2u && s1_kv_get_state()->generation == 2u);
    h_lut = s1_kv_open_internal("lut", 0u);
    h_ast = s1_kv_open_internal("assist", 0u);
    int32_t v = 0;
    char sbuf[32];
    assert(s1_kv_get_i32(h_lut, "strength", &v) == S1_KV_OK && v == 95);
    assert(s1_kv_get_i32(h_ast, "strength", &v) == S1_KV_OK && v == 3);
    assert(s1_kv_get_str(h_lut, "preset", sbuf, sizeof(sbuf), 0) == S1_KV_OK && strcmp(sbuf, "KODAK 2383") == 0);

    /* Corrupt 1 bit in Slot B -> reboot MUST automatically recover Slot A (gen=1, strength=85)! */
    g_file_b[24] ^= 0x01u;
    s1_kv_init(0u);
    assert(s1_kv_get_state()->active_slot == 1u && s1_kv_get_state()->generation == 1u);
    h_lut = s1_kv_open_internal("lut", 0u);
    assert(s1_kv_get_i32(h_lut, "strength", &v) == S1_KV_OK && v == 85);

    /* Per-mod quota enforcement (> 4096 B rejected) */
    uint8_t big[1024];
    memset(big, 0xA5, sizeof(big));
    assert(s1_kv_set_blob(h_lut, "b1", big, 1024u) == S1_KV_OK);
    assert(s1_kv_set_blob(h_lut, "b2", big, 1024u) == S1_KV_OK);
    assert(s1_kv_set_blob(h_lut, "b3", big, 1024u) == S1_KV_OK);
    assert(s1_kv_set_blob(h_lut, "b4", big, 1024u) == S1_KV_ERR_FULL);

    /* LUTISTA\ directory priority & seamless migration from legacy root */
    mock_dual_reset();
    s1_kv_host_set_io(mock_dual_read, mock_dual_write);
    /* 1. Pure legacy card (no LUTISTA\ dir): writes to root */
    s1_kv_host_set_lutista_dir(0);
    s1_kv_init(0u);
    h_lut = s1_kv_open_internal("lut", 0u);
    assert(s1_kv_set_i32(h_lut, "ver", 100) == S1_KV_OK);
    assert(s1_kv_flush() == S1_KV_OK);
    assert(g_len_a > 24u && g_sub_len_a == 0u);

    /* 2. Upgrade card adds LUTISTA\ dir (no LUTISTA\ KV yet): inherits legacy root value (100),
     *    and next flush migrates into LUTISTA\S1_UD_A.BIN! */
    s1_kv_host_set_lutista_dir(1);
    s1_kv_init(0u);
    h_lut = s1_kv_open_internal("lut", 0u);
    assert(s1_kv_get_i32(h_lut, "ver", &v) == S1_KV_OK && v == 100);
    assert(s1_kv_set_i32(h_lut, "ver", 200) == S1_KV_OK);
    assert(s1_kv_flush() == S1_KV_OK);
    assert(g_sub_len_a > 24u);

    /* 3. Both legacy root (ver=100) AND LUTISTA\ (ver=200) exist -> LUTISTA\ MUST strictly win! */
    s1_kv_init(0u);
    h_lut = s1_kv_open_internal("lut", 0u);
    assert(s1_kv_get_i32(h_lut, "ver", &v) == S1_KV_OK && v == 200);

    s1_kv_host_set_lutista_dir(0);
    s1_kv_host_set_io(mock_fs_read, mock_fs_write);
    printf("[PASS] test_kv_ab_pingpong\n");
}

static int g_lp_hits = 0;
static int cb_test_lp(const S1KeyEventInfo *ev, void *ctx) {
    (void)ev; (void)ctx;
    g_lp_hits++;
    return S1_KEY_CONSUME;
}

static void test_key_long_press_and_short_reinject(void) {
    assert(s1_key_init() == 0);
    g_lp_hits = 0;
    S1KeyHookSpec sp = {
        .key_id = S1_KEY_ID_FN1,
        .events = S1_KEY_EV_LONG_PRESS,
        .scope = S1_KEY_SCOPE_LIVEVIEW,
        .long_press_ms = 450u,
        .priority = 200u,
        .cb = cb_test_lp,
        .ctx = 0,
    };
    S1KeyHandle h = s1_key_register(&sp);
    assert(h >= 0);

    uint32_t pkt[22];
    /* 1. Short press (10 ticks = 130ms < 450ms @ 77.16Hz): rising edge swallowed at t=100, then RE-INJECTED at release t=110! */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00080000u; pkt[1] = 0x00080000u; /* FN1 held+trig */
    s1_key_process_packet(pkt, 100u, S1_KEY_SCOPE_LIVEVIEW);
    assert(pkt[1] == 0u && pkt[0] == 0u); /* Deferred! Stock doesn't misfire! */
    assert(g_lp_hits == 0);

    /* Interleaved synthetic KEY_FILTER_B packet (is_hw_stream=0, all-zero held) MUST NOT abort FN1 tracking! */
    memset(pkt, 0, sizeof(pkt));
    s1_key_process_packet_ex(pkt, 105u, S1_KEY_SCOPE_LIVEVIEW, 0);
    assert(g_lp_hits == 0 && s1_key_get_state()->short_reinjected == 0u);

    memset(pkt, 0, sizeof(pkt));
    pkt[3] = 0x00080000u; /* FN1 released at 110 (10*13=130ms < 450ms) */
    s1_key_process_packet(pkt, 110u, S1_KEY_SCOPE_LIVEVIEW);
    assert((pkt[1] & 0x00080000u) != 0u); /* Re-injected short press to stock! */
    assert(g_lp_hits == 0 && s1_key_get_state()->short_reinjected == 1u);

    /* 2. Long press (>= 450ms = 35 ticks @ 77.16Hz): fires EV_LONG_PRESS, suppresses release! */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00080000u; pkt[1] = 0x00080000u;
    s1_key_process_packet(pkt, 1000u, S1_KEY_SCOPE_LIVEVIEW);
    assert(pkt[1] == 0u);

    /* Still held at 1020 (20*13=260ms < 450ms) -> must NOT fire yet! */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00080000u;
    s1_key_process_packet(pkt, 1020u, S1_KEY_SCOPE_LIVEVIEW);
    assert(g_lp_hits == 0 && pkt[0] == 0u);

    /* Interleaved synthetic KEY_FILTER_B packet mid-hold must NOT abort tracking! */
    memset(pkt, 0, sizeof(pkt));
    s1_key_process_packet_ex(pkt, 1030u, S1_KEY_SCOPE_LIVEVIEW, 0);
    assert(g_lp_hits == 0);

    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00080000u; /* Still held at tick 1036 (36*13=468ms >= 450ms) */
    s1_key_process_packet(pkt, 1036u, S1_KEY_SCOPE_LIVEVIEW);
    assert(g_lp_hits == 1 && pkt[0] == 0u && pkt[1] == 0u);

    memset(pkt, 0, sizeof(pkt));
    pkt[3] = 0x00080000u; /* Release after long-press -> suppressed */
    s1_key_process_packet(pkt, 1040u, S1_KEY_SCOPE_LIVEVIEW);
    assert(pkt[1] == 0u && pkt[3] == 0u);

    /* 3. Event-driven 2-packet long press (NO intermediate held poll: press at 2000, release at 2045 = 585ms!) */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00080000u; pkt[1] = 0x00080000u;
    s1_key_process_packet(pkt, 2000u, S1_KEY_SCOPE_LIVEVIEW);
    assert(pkt[1] == 0u && g_lp_hits == 1);

    memset(pkt, 0, sizeof(pkt));
    pkt[3] = 0x00080000u; /* Release at 2045 (45*13=585ms >= 450ms) -> fires EV_LONG_PRESS, NOT short reinject! */
    s1_key_process_packet(pkt, 2045u, S1_KEY_SCOPE_LIVEVIEW);
    assert(g_lp_hits == 2 && pkt[1] == 0u && pkt[3] == 0u);
    assert(s1_key_get_state()->short_reinjected == 1u);

    assert(s1_key_unregister(h) == 0);
    printf("[PASS] test_key_long_press_and_short_reinject\n");
}

static int32_t g_lut_en = 1;
static int32_t g_lut_preset = 0;
static int32_t g_lut_str = 80;
static int32_t g_ast_peak = 1;
static int     g_confirm_ran = 0;
static const char *const G_LUT_OPTS[3] = { "V-LOG", "KODAK", "ETERNA" };

static int do_confirm_act(void *ctx) { (void)ctx; g_confirm_ran++; return 0; }

static const S1UiItem G_SUB_ITEMS[1] = {
    { .type = S1_UI_INT, .label = "微调", .u.num = { &g_lut_str, 0, 100, 5, 4, 0, "%", 0 } }
};
static const S1UiPage G_SUB_PAGE = { "LUT 进阶", G_SUB_ITEMS, 1u };

extern const S1UiItem *s1_ui_get_active_picker(uint16_t *out_cursor);
extern uint16_t s1_ui_get_active_cursor(void);
extern int s1_ui_is_tab_focused(void);
extern int s1_ui_is_float_row2_focused(void);
extern int s1_ui_wrap_two_lines(const char *s, uint8_t sz, int32_t max_px,
                                char *line1, uint32_t cap1, char *line2, uint32_t cap2);
extern int s1_ui_on_touch(uint16_t raw_x, uint16_t raw_y, uint16_t state1, uint16_t state2);
static const S1UiItem G_LUT_MAIN[5] = {
    { .type = S1_UI_TOGGLE,  .flags = S1_UI_FLAG_PERSIST, .persist_id = 1u, .label = "启用 3D LUT", .u.toggle = { &g_lut_en, 0 } },
    { .type = S1_UI_PICKER,  .flags = S1_UI_FLAG_PERSIST, .persist_id = 2u, .label = "色彩预设", .u.picker = { &g_lut_preset, G_LUT_OPTS, 3u, 0, 0, 0, 0 } },
    { .type = S1_UI_INT,     .flags = S1_UI_FLAG_PERSIST, .persist_id = 3u, .label = "混合强度", .u.num = { &g_lut_str, 0, 100, 5, 4, 0, "%", 0 } },
    { .type = S1_UI_SUBPAGE, .label = "LUT 进阶", .u.subpage = { &G_SUB_PAGE, 0 } },
    { .type = S1_UI_ACTION,  .flags = S1_UI_FLAG_CONFIRM, .label = "危险动作", .u.action = { "执行", do_confirm_act, 0 } },
};
static const S1UiItem G_LUT_FLOAT[3] = {
    { .type = S1_UI_TOGGLE, .label = "3D LUT", .u.toggle = { &g_lut_en, 0 } },
    { .type = S1_UI_PICKER, .label = "色彩预设", .u.picker = { &g_lut_preset, G_LUT_OPTS, 3u, 0, 0, 0, 0 } },
    { .type = S1_UI_INT,    .label = "混合强度", .u.num = { &g_lut_str, 0, 100, 5, 4, 0, "%", 0 } },
};
static const S1UiPluginDesc G_LUT_DESC = {
    .tab_title = "LUT",
    .main_items = G_LUT_MAIN, .main_count = 5u,
    .float_items = G_LUT_FLOAT, .float_count = 3u,
    .default_hotkey = S1_KEY_FN1, .default_float_en = 1u,
};
static const S1UiItem G_AST_MAIN[1] = {
    { .type = S1_UI_TOGGLE, .label = "峰值对焦", .u.toggle = { &g_ast_peak, 0 } },
};
static const S1UiItem G_AST_FLOAT[1] = {
    { .type = S1_UI_TOGGLE, .label = "峰值对焦", .u.toggle = { &g_ast_peak, 0 } },
};
static const S1UiPluginDesc G_AST_DESC = {
    .tab_title = "ASSIST",
    .main_items = G_AST_MAIN, .main_count = 1u,
    .float_items = G_AST_FLOAT, .float_count = 1u,
    .default_hotkey = S1_KEY_FN2, .default_float_en = 1u,
};

static void send_press(uint32_t b0, uint32_t b1, uint32_t tick, uint8_t screen) {
    uint32_t pkt[22];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = b0; pkt[1] = b0;
    pkt[4] = b1; pkt[5] = b1;
    s1_key_process_packet(pkt, tick, screen);
}

static void test_lutista_ui_e2e(void) {
    mock_fs_reset();
    s1_kv_host_set_io(mock_fs_read, mock_fs_write);
    s1_hook_init(0);
    s1_kv_init(0u);
    assert(s1_key_init() == 0);
    assert(s1_ui_init() == 0);

    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(s1_ui_register_plugin(&G_LUT_DESC) == 0);
    s1_ui_set_loading_owner(1, "ASSIST.S1P");
    assert(s1_ui_register_plugin(&G_AST_DESC) == 1);

    /* 1. Long-press Fn1 in Live View (42 ticks * 13ms = 546ms >= 520ms @ 77.16Hz) -> opens LUT 2-row float */
    uint32_t pkt[22];
    memset(pkt, 0, sizeof(pkt)); pkt[0] = pkt[1] = 0x00080000u;
    s1_key_process_packet(pkt, 1000u, S1_KEY_SCOPE_LIVEVIEW);
    memset(pkt, 0, sizeof(pkt)); pkt[0] = 0x00080000u;
    s1_key_process_packet(pkt, 1042u, S1_KEY_SCOPE_LIVEVIEW); /* 42 ticks >= 40 ticks (~0.52s) */
    assert(s1_ui_get_state()->mode == S1_UI_MODE_FLOAT && s1_ui_get_state()->active_float_idx == 0u);

    /* Unified Float Directional Logic:
     *   Starts on Row 1 (Tab Bar): RIGHT switches tab to ENUM (色彩预设);
     *   DOWN enters Row 2 -> RIGHT switches to KODAK (1); UP returns to Row 1! */
    assert(s1_ui_is_float_row2_focused() == 0);
    send_press(0x00000002u, 0u, 40u, S1_KEY_SCOPE_LIVEVIEW); /* RIGHT -> tab 1 (色彩预设) */
    assert(s1_ui_get_active_cursor() == 1u && g_lut_preset == 0);
    send_press(0x00000008u, 0u, 41u, S1_KEY_SCOPE_LIVEVIEW); /* DOWN -> focus Row 2 */
    assert(s1_ui_is_float_row2_focused() == 1);
    send_press(0x00000002u, 0u, 42u, S1_KEY_SCOPE_LIVEVIEW); /* RIGHT -> KODAK (1) */
    assert(g_lut_preset == 1);
    send_press(0x00000004u, 0u, 43u, S1_KEY_SCOPE_LIVEVIEW); /* UP -> back to Row 1 */
    assert(s1_ui_is_float_row2_focused() == 0);

    /* Front/Rear Dials ALWAYS retain direct dual-axis control even while Row 1 is focused! */
    send_press(0u, 0x00000002u, 44u, S1_KEY_SCOPE_LIVEVIEW); /* FRONT_DIAL_R -> INT (混合强度) */
    send_press(0u, 0x00000008u, 46u, S1_KEY_SCOPE_LIVEVIEW); /* REAR_DIAL_R -> 85 */
    assert(s1_ui_get_active_cursor() == 2u && g_lut_str == 85 && s1_ui_is_float_row2_focused() == 0);

    /* DISP peek hides & restores float */
    send_press(0x00000040u, 0u, 48u, S1_KEY_SCOPE_LIVEVIEW);
    assert(s1_ui_get_state()->disp_peek == 1u);
    send_press(0x00000040u, 0u, 50u, S1_KEY_SCOPE_LIVEVIEW);
    assert(s1_ui_get_state()->disp_peek == 0u);

    /* HALF shutter closes float AND passes through to stock (pkt[1] preserved!) */
    memset(pkt, 0, sizeof(pkt)); pkt[0] = pkt[1] = 0x00000100u;
    s1_key_process_packet(pkt, 52u, S1_KEY_SCOPE_LIVEVIEW);
    assert(s1_ui_get_state()->mode == S1_UI_MODE_CLOSED);
    assert((pkt[1] & 0x00000100u) != 0u); /* Zero-latency passthrough! */

    /* 2. Menu Main Panel: auto-injected float controls (5 main + 2 injected = 7 items) */
    s1_ui_open_menu();
    const S1UiItem *items[16];
    assert(s1_ui_get_active_items(items, 16u) == 7u);

    /* Top Tab Bar default focus on entry: opens on Tab Bar -> RIGHT switches to ASSIST(1) -> LEFT back to LUT(0) -> DOWN enters row 0 -> UP returns to Tab Bar -> DOWN back to row 0! */
    assert(s1_ui_is_tab_focused() == 1 && s1_ui_get_state()->active_tab == 0u);
    send_press(0x00000002u, 0u, 58u, S1_KEY_SCOPE_MENU); /* RIGHT -> ASSIST tab (1) */
    assert(s1_ui_is_tab_focused() == 1 && s1_ui_get_state()->active_tab == 1u);
    send_press(0x00000001u, 0u, 59u, S1_KEY_SCOPE_MENU); /* LEFT -> back to LUT tab (0) */
    assert(s1_ui_is_tab_focused() == 1 && s1_ui_get_state()->active_tab == 0u);
    send_press(0x00000008u, 0u, 59u, S1_KEY_SCOPE_MENU); /* DOWN -> enter row 0 */
    assert(s1_ui_is_tab_focused() == 0 && s1_ui_get_active_cursor() == 0u);
    send_press(0x00000004u, 0u, 59u, S1_KEY_SCOPE_MENU); /* UP from row 0 -> back to Tab Bar */
    assert(s1_ui_is_tab_focused() == 1);
    send_press(0x00000008u, 0u, 59u, S1_KEY_SCOPE_MENU); /* DOWN -> row 0 */
    assert(s1_ui_is_tab_focused() == 0 && s1_ui_get_active_cursor() == 0u);

    /* Navigate to PICKER (index 1): SET expands full list, DOWN+BACK cancels, SET+DOWN+SET applies ETERNA(2)! */
    send_press(0x00000008u, 0u, 60u, S1_KEY_SCOPE_MENU); /* idx 1 PICKER */
    send_press(0x00000010u, 0u, 60u, S1_KEY_SCOPE_MENU); /* SET expands picker */
    uint16_t pcur = 0u;
    assert(s1_ui_get_active_picker(&pcur) == &G_LUT_MAIN[1] && pcur == 1u);
    send_press(0x00000008u, 0u, 60u, S1_KEY_SCOPE_MENU); /* DOWN -> cursor 2 */
    assert(s1_ui_get_active_picker(&pcur) != 0 && pcur == 2u && g_lut_preset == 1);
    send_press(0x00000080u, 0u, 60u, S1_KEY_SCOPE_MENU); /* BACK cancels without applying */
    assert(s1_ui_get_active_picker(0) == 0 && g_lut_preset == 1);
    send_press(0x00000002u, 0u, 60u, S1_KEY_SCOPE_MENU); /* RIGHT also expands picker */
    assert(s1_ui_get_active_picker(&pcur) == &G_LUT_MAIN[1] && pcur == 1u);
    send_press(0x00000008u, 0u, 60u, S1_KEY_SCOPE_MENU); /* DOWN -> cursor 2 (ETERNA) */
    send_press(0x00000010u, 0u, 60u, S1_KEY_SCOPE_MENU); /* SET confirms! */
    assert(s1_ui_get_active_picker(0) == 0 && g_lut_preset == 2);

    /* Navigate to SUBPAGE (index 3), enter via RIGHT, coarse step via FRONT_DIAL_R (+20 -> 100), BACK */
    send_press(0x00000008u, 0u, 61u, S1_KEY_SCOPE_MENU); /* idx 2 */
    send_press(0x00000008u, 0u, 62u, S1_KEY_SCOPE_MENU); /* idx 3 SUBPAGE */
    send_press(0x00000002u, 0u, 63u, S1_KEY_SCOPE_MENU); /* RIGHT enters subpage */
    assert(s1_ui_get_state()->nav_depth == 1u);
    send_press(0u, 0x00000002u, 64u, S1_KEY_SCOPE_MENU); /* FRONT_DIAL_R coarse +20 -> clamped 100 */
    assert(g_lut_str == 100);
    send_press(0x00000080u, 0u, 65u, S1_KEY_SCOPE_MENU); /* BACK pops subpage */
    assert(s1_ui_get_state()->nav_depth == 0u);

    /* Confirm ACTION (index 4): first SET asks confirm, second SET executes */
    send_press(0x00000008u, 0u, 66u, S1_KEY_SCOPE_MENU); /* idx 4 */
    send_press(0x00000010u, 0u, 67u, S1_KEY_SCOPE_MENU); /* SET #1 */
    assert(g_confirm_ran == 0 && s1_ui_get_toast(0) != 0);
    send_press(0x00000010u, 0u, 68u, S1_KEY_SCOPE_MENU); /* SET #2 */
    assert(g_confirm_ran == 1);

    /* Hotkey full-page S1_UI_PICKER & conflict detection:
     * Open picker via RIGHT (or SET), DOWN->Fn2, BACK cancels without conflict;
     * reopen via SET, DOWN->Fn2, SET applies Fn2(1) -> warns conflict with ASSIST! */
    send_press(0x00000008u, 0u, 69u, S1_KEY_SCOPE_MENU); /* idx 5 inj_float_en */
    send_press(0x00000008u, 0u, 70u, S1_KEY_SCOPE_MENU); /* idx 6 inj_float_key (S1_UI_PICKER) */
    assert(items[6]->type == S1_UI_PICKER);
    send_press(0x00000002u, 0u, 70u, S1_KEY_SCOPE_MENU); /* RIGHT expands full-list hotkey picker */
    assert(s1_ui_get_active_picker(&pcur) == items[6] && pcur == 0u);
    send_press(0x00000008u, 0u, 70u, S1_KEY_SCOPE_MENU); /* DOWN -> cursor 1 (Fn2) */
    assert(s1_ui_get_active_picker(&pcur) == items[6] && pcur == 1u);
    send_press(0x00000080u, 0u, 70u, S1_KEY_SCOPE_MENU); /* BACK cancels without applying */
    assert(s1_ui_get_active_picker(0) == 0 && *items[6]->u.picker.val == 0);
    send_press(0x00000010u, 0u, 70u, S1_KEY_SCOPE_MENU); /* SET expands hotkey picker */
    assert(s1_ui_get_active_picker(&pcur) == items[6] && pcur == 0u);
    send_press(0x00000008u, 0u, 70u, S1_KEY_SCOPE_MENU); /* DOWN -> Fn2 (1) */
    send_press(0x00000010u, 0u, 71u, S1_KEY_SCOPE_MENU); /* SET confirms Fn2 -> merges with ASSIST! */
    assert(s1_ui_get_active_picker(0) == 0 && *items[6]->u.picker.val == 1);
    uint8_t tkind = 0u;
    const char *tmsg = s1_ui_get_toast(&tkind);
    assert(tmsg != 0 && tkind == S1_UI_TOAST_INFO && strstr(tmsg, "合并") != 0);

    /* Verify Toast lasts 1.0 second (77 ticks @ 77.16 Hz): active at +76 ticks, auto-expired at +77 ticks! */
    send_press(0u, 0u, 147u, S1_KEY_SCOPE_MENU);
    /* Dummy non-key packet doesn't fire ui_on_key; send harmless AF_ON press in Menu at tick 147 (+76) & 148 (+77) */
    send_press(0x00000400u, 0u, 147u, S1_KEY_SCOPE_MENU);
    assert(s1_ui_get_toast(&tkind) != 0);
    send_press(0x00000400u, 0u, 148u, S1_KEY_SCOPE_MENU);
    assert(s1_ui_get_toast(&tkind) == 0);

    /* Close menu -> flushes KV; reset globals & reboot -> verify full KV auto-restore! */
    send_press(0x00000080u, 0u, 150u, S1_KEY_SCOPE_MENU);
    assert(s1_ui_get_state()->mode == S1_UI_MODE_CLOSED);

    g_lut_en = 0; g_lut_preset = 0; g_lut_str = 10;
    s1_kv_init(0u);
    assert(s1_key_init() == 0);
    assert(s1_ui_init() == 0);
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(s1_ui_register_plugin(&G_LUT_DESC) == 0);
    assert(g_lut_en == 1 && g_lut_preset == 2 && g_lut_str == 100);
    printf("[PASS] test_lutista_ui_e2e\n");
}

static int g_txt_done = 0;
static int g_txt_ok = 0;
static char g_txt_res[32];
static void on_test_txt_done(int confirmed, const char *text, void *ctx) {
    (void)ctx;
    g_txt_done = 1;
    g_txt_ok = confirmed;
    g_txt_res[0] = '\0';
    if (text) {
        size_t n = strlen(text);
        if (n >= sizeof(g_txt_res)) n = sizeof(g_txt_res) - 1u;
        memcpy(g_txt_res, text, n);
        g_txt_res[n] = '\0';
    }
}

static void test_v22_heap_style_and_text_input(void) {
    /* 1. Heap alloc/free/coalesce */
    s1_heap_init();
    S1HeapStats st;
    s1_heap_get_stats(&st);
    assert(st.pool_size >= 1024u * 1024u && st.used_bytes == 0u);
    void *p1 = s1_heap_alloc(143748u, 64u);
    void *p2 = s1_heap_alloc(143748u, 64u);
    void *p3 = s1_heap_alloc(143748u, 64u);
    assert(p1 && p2 && p3);
    assert((((uintptr_t)p1) & 63u) == 0u && (((uintptr_t)p2) & 63u) == 0u);
    s1_heap_free(p2);
    s1_heap_free(p1);
    s1_heap_free(p3);
    s1_heap_get_stats(&st);
    assert(st.used_bytes == 0u && st.alloc_count == 0u && st.largest_free == st.pool_size);

    /* 2. Photo Style tag parsing + safe switching */
    s1_style_host_reset(0x00u);
    assert(s1_style_parse_tag("VLOG") == S1_STYLE_VLOG);
    assert(s1_style_parse_tag("  v-log\r\n") == S1_STYLE_VLOG);
    assert(s1_style_parse_tag("CNED2") == S1_STYLE_CNED);
    assert(s1_style_parse_tag("2100HLG") == S1_STYLE_HLG);
    assert(s1_style_parse_tag("L.CLAS N") == S1_STYLE_CLASN);
    assert(s1_style_parse_tag("LCLASN") == S1_STYLE_CLASN);
    assert(s1_style_parse_tag("L.ClassicNeo") == S1_STYLE_CLASN);
    assert(s1_style_parse_tag("UNKNOWN") == S1_STYLE_UNSET);
    assert(s1_style_to_fw_raw(S1_STYLE_CLASN) == 0x17);
    assert(s1_style_from_fw_raw(0x17u) == S1_STYLE_CLASN);
    assert(strcmp(s1_style_label(S1_STYLE_709L), "Like709|Like709") == 0);
    assert(strcmp(s1_style_label(S1_STYLE_HLG), "Like2100 HLG|Like2100 HLG") == 0);
    assert(strcmp(s1_style_label(S1_STYLE_CLASN), "L.新经典|L.ClassicNeo") == 0);
    assert(s1_style_apply_safe(S1_STYLE_CLASN) == 0 && s1_style_get_fw_raw() == 0x17u);
    assert(s1_style_apply_safe(S1_STYLE_VLOG) == 0);
    assert(s1_style_get_fw_raw() == 0x0Au && s1_style_host_set_calls() == 2u);
    /* Redundant apply is a no-op */
    assert(s1_style_apply_safe(S1_STYLE_VLOG) == 0 && s1_style_host_set_calls() == 2u);
    /* Revert to STD */
    assert(s1_style_apply_safe(S1_STYLE_STD) == 0 && s1_style_get_fw_raw() == 0x00u);
    assert(s1_style_host_commit_calls() == 3u);
    s1_style_host_tick();
    assert(s1_style_host_commit_calls() == 3u); /* No spurious recommit when already in Live View */

    /* Main Menu style change -> latches one-shot Live View ISP recommit on Menu exit! */
    {
        uint32_t pkt_menu[22] = {0};
        s1_key_process_packet(pkt_menu, 10u, S1_KEY_SCOPE_MENU);
        assert(s1_style_apply_safe(S1_STYLE_VLOG) == 0 && s1_style_get_fw_raw() == 0x0Au);
        assert(s1_style_host_commit_calls() == 4u);
        s1_style_host_tick();
        assert(s1_style_host_commit_calls() == 4u); /* Still in Menu: wait for Live View */

        s1_key_process_packet(pkt_menu, 11u, S1_KEY_SCOPE_LIVEVIEW);
        s1_style_host_tick();
        assert(s1_style_host_commit_calls() == 5u); /* One-shot Live View ISP recommit fired! */
        s1_style_host_tick();
        assert(s1_style_host_commit_calls() == 5u); /* Strictly one-shot */

        /* Playback defer -> auto-applies cleanly once back in Live View */
        s1_key_process_packet(pkt_menu, 12u, S1_KEY_SCOPE_PLAYBACK);
        assert(s1_style_apply_safe(S1_STYLE_STD) == 1 && s1_style_get_fw_raw() == 0x0Au);
        s1_key_process_packet(pkt_menu, 13u, S1_KEY_SCOPE_LIVEVIEW);
        s1_style_host_tick();
        assert(s1_style_get_fw_raw() == 0x00u && s1_style_host_commit_calls() == 6u);
    }

    /* 3. Pure-ASCII 4x10 English Text Input Modal */
    s1_ui_open_menu();
    g_txt_done = 0; g_txt_ok = 0; g_txt_res[0] = '\0';
    assert(s1_ui_open_text_input("New Preset", "K", 15u, on_test_txt_done, 0) == 0);
    /* Starts at (row=1, col=0) = 'A'; press SET -> "KA" */
    send_press(0x00000010u, 0u, 80u, S1_KEY_SCOPE_MENU);
    /* Move UP -> row=0, col=0 = '0'; press SET -> "KA0" */
    send_press(0x00000004u, 0u, 81u, S1_KEY_SCOPE_MENU);
    send_press(0x00000010u, 0u, 82u, S1_KEY_SCOPE_MENU);
    /* Move UP -> row=3, LEFT -> col=9 = OK; press SET -> confirms "KA0"! */
    send_press(0x00000004u, 0u, 83u, S1_KEY_SCOPE_MENU);
    send_press(0x00000001u, 0u, 84u, S1_KEY_SCOPE_MENU);
    send_press(0x00000010u, 0u, 85u, S1_KEY_SCOPE_MENU);
    assert(g_txt_done == 1 && g_txt_ok == 1 && strcmp(g_txt_res, "KA0") == 0);
    /* 4. Blocking Progress Bar Modal: locks out user keys (SHUTTER_HALF & BACK) while
     *    PRESERVING unmapped hardware ON/OFF power-lever & mode-dial switch bits! */
    s1_ui_open_menu();
    s1_ui_set_progress(1, 3u, 10u, 35u, "Building Cache", "TEST.CUBE");
    S1UiProgressState pr;
    assert(s1_ui_get_progress(&pr) == 1 && pr.cur == 3u && pr.total == 10u && pr.pct == 35u);
    assert(strcmp(pr.detail, "TEST.CUBE") == 0);
    uint32_t lpkt[22];
    memset(lpkt, 0, sizeof(lpkt));
    lpkt[0] = lpkt[1] = 0x8C010180u; /* HW power/switch bits (0x80010000) + CTRL_DIAL (0x0C000000) + BACK + SHUTTER_HALF (0x0180) */
    lpkt[4] = lpkt[5] = 0x00020001u; /* HW dial/switch bit (0x00020000) + FRONT_DIAL_L (0x0001) */
    lpkt[8] = lpkt[9] = 0x00000101u; /* HW switch bit (0x00000100) + JOY_LEFT (0x0001) */
    s1_key_process_packet(lpkt, 200u, S1_KEY_SCOPE_MENU);
    assert(lpkt[0] == 0x80010000u && lpkt[1] == 0x80010000u); /* Power switch preserved, user keys wiped! */
    assert(lpkt[4] == 0x00020000u && lpkt[5] == 0x00020000u);
    assert(lpkt[8] == 0x00000100u && lpkt[9] == 0x00000100u);
    assert(s1_ui_get_state()->mode == S1_UI_MODE_MENU);
    s1_ui_set_progress(0, 0u, 0u, 0u, 0, 0);
    assert(s1_ui_get_progress(&pr) == 0);
    s1_ui_close();
    printf("[PASS] test_v22_heap_style_and_text_input\n");
}

static void touch_tap(uint16_t raw_x, uint16_t raw_y, int expect_consume) {
    assert(s1_ui_on_touch(raw_x, raw_y, 1u, 0u) == expect_consume);
    assert(s1_ui_on_touch(raw_x, raw_y, 2u, 0u) == expect_consume);
}

static void test_toast_wrap_and_touch_ui(void) {
    /* 1. UTF-8-safe 1-line & balanced 2-line Toast wrapping */
    char l1[128], l2[128];
    assert(s1_ui_wrap_two_lines("已刷新 LUT 列表 (13)", 33u, 755, l1, sizeof(l1), l2, sizeof(l2)) == 1);
    assert(strcmp(l1, "已刷新 LUT 列表 (13)") == 0 && l2[0] == '\0');

    const char *long_zh = "当前LUT还没有高速缓存，请到Lutista+设置中生成";
    assert(s1_ui_wrap_two_lines(long_zh, 33u, 755, l1, sizeof(l1), l2, sizeof(l2)) == 2);
    assert(strcmp(l1, "当前LUT还没有高速缓存") == 0);
    assert(strcmp(l2, "请到Lutista+设置中生成") == 0);

    const char *long_en = "Current LUT has no fast cache yet, please build cache in Lutista+ menu";
    assert(s1_ui_wrap_two_lines(long_en, 33u, 755, l1, sizeof(l1), l2, sizeof(l2)) == 2);
    assert(strcmp(l1, "Current LUT has no fast cache yet") == 0);
    assert(strlen(l2) > 10u);

    /* Explicit 2-line notice + lowest-priority toast suppression */
    assert(s1_ui_wrap_two_lines("仅支持照片直出\n视频为仅预览", 33u, 755, l1, sizeof(l1), l2, sizeof(l2)) == 2);
    assert(strcmp(l1, "仅支持照片直出") == 0 && strcmp(l2, "视频为仅预览") == 0);
    {
        uint8_t tk = 0xFFu;
        s1_ui_show_toast("HIGH", S1_UI_TOAST_WARN);
        s1_ui_show_toast("LOW", (uint8_t)(S1_UI_TOAST_INFO | S1_UI_TOAST_FLAG_LOW_PRI));
        assert(strcmp(s1_ui_get_toast(&tk), "HIGH") == 0 && tk == S1_UI_TOAST_WARN);
    }
    /* Stock OSD "Online Manual" (0x084F/0x0850) label override (SC / TC / EN) */
    {
        extern void s1_ui_host_sync_stock_labels(uint8_t lang, uintptr_t *t, uintptr_t *d);
        uintptr_t et = 0x0F7F4480u, ed = 0x0F7F448Eu;
        s1_ui_host_sync_stock_labels(S1_OSD_LANG_ZH_SC, &et, &ed);
        const uint16_t *t_sc = (const uint16_t *)et;
        assert(t_sc[0] == 'L' && t_sc[8] == ' ' && t_sc[9] == 0x8BBEu && t_sc[10] == 0x7F6Eu && t_sc[11] == 0u);
        et = 0x0F530D14u; ed = 0x0F530D30u;
        s1_ui_host_sync_stock_labels(1u, &et, &ed);
        const uint16_t *t_en = (const uint16_t *)et;
        assert(t_en[0] == 'L' && t_en[9] == 'S' && t_en[16] == 's' && t_en[17] == 0u);
    }

    /* 2. Main Menu Touch Support + 100% Zero-Passthrough */
    mock_fs_reset();
    s1_kv_host_set_io(mock_fs_read, mock_fs_write);
    s1_hook_init(0);
    s1_kv_init(0u);
    assert(s1_key_init() == 0);
    assert(s1_ui_init() == 0);
    g_lut_en = 1; g_lut_preset = 0; g_lut_str = 50;
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(s1_ui_register_plugin(&G_LUT_DESC) == 0);
    s1_ui_set_loading_owner(1, "ASSIST.S1P");
    assert(s1_ui_register_plugin(&G_AST_DESC) == 1);

    /* Closed state: touch passes 100% through to stock! */
    assert(s1_ui_on_touch(320u, 240u, 1u, 0u) == 0);
    assert(s1_ui_on_touch(320u, 240u, 2u, 0u) == 0);

    s1_ui_open_menu();
    assert(s1_key_get_state()->ui_intercept_active == 1u);

    /* Idle key packet scrubs pkt[19..20] softkey touch bits while Main Menu is open */
    uint32_t tpkt[22];
    memset(tpkt, 0, sizeof(tpkt));
    tpkt[19] = 0x12345678u; tpkt[20] = 0x00000001u;
    s1_key_process_packet(tpkt, 300u, S1_KEY_SCOPE_MENU);
    assert(tpkt[19] == 0u && tpkt[20] == 0u);

    /* Trailing UP right after menu opens (e.g. lifting finger from Online Manual) -> consumed, no action! */
    assert(s1_ui_on_touch(20u, 20u, 2u, 0u) == 1);
    assert(s1_ui_get_state()->mode == S1_UI_MODE_MENU);

    /* Tap Top Tab 1 (ASSIST): brand_w=218, tab_w=182 -> vx=460 -> raw_x = 460*640/1024 = 288, vy=40 -> raw_y=28 */
    touch_tap(288u, 28u, 1);
    assert(s1_ui_get_state()->active_tab == 1u);
    /* Tap back to Tab 0 (LUT): vx=300 -> raw_x=188 */
    touch_tap(188u, 28u, 1);
    assert(s1_ui_get_state()->active_tab == 0u);

    /* Tap Row 0 (TOGGLE: g_lut_en 1 -> 0): list_y=88, row_h=77 -> row 0 center vy=126 -> raw_y = 126*480/682 = 89 */
    touch_tap(200u, 89u, 1);
    assert(g_lut_en == 0);

    /* Tap Row 1 (PICKER) -> opens Picker overlay -> tap row 2 (ETERNA) -> applies g_lut_preset=2 & closes picker! */
    touch_tap(200u, 143u, 1); /* row 1 vy=203 -> raw_y=143 */
    assert(s1_ui_get_active_picker(0) == &G_LUT_MAIN[1]);
    touch_tap(200u, 197u, 1); /* row 2 vy=280 -> raw_y=197 */
    assert(s1_ui_get_active_picker(0) == 0 && g_lut_preset == 2);

    /* Tap Row 2 INT slider at right edge (bar_x=682, bar_w=150 -> vx=832 -> raw_x=520, vy=280 -> raw_y=197) -> 100! */
    touch_tap(520u, 197u, 1);
    assert(g_lut_str == 100);

    /* Tap Row 6 (inj_float_key S1_UI_PICKER) -> opens full-page hotkey picker -> tap row 1 (Fn2) -> applies & warns conflict!
     * Then reopen & tap row 0 (Fn1) so the subsequent Fn1 long-press Float touch test binds cleanly. */
    const S1UiItem *t_items[16];
    assert(s1_ui_get_active_items(t_items, 16u) == 7u && t_items[6]->type == S1_UI_PICKER);
    touch_tap(200u, 414u, 1); /* row 6 vy=588 -> raw_y=414 */
    assert(s1_ui_get_active_picker(0) == t_items[6]);
    touch_tap(200u, 143u, 1); /* picker row 1 (Fn2) vy=203 -> raw_y=143 */
    assert(s1_ui_get_active_picker(0) == 0 && *t_items[6]->u.picker.val == 1);
    uint8_t hk_kind = 0u;
    const char *hk_toast = s1_ui_get_toast(&hk_kind);
    assert(hk_toast != 0 && hk_kind == S1_UI_TOAST_INFO && strstr(hk_toast, "合并") != 0);
    touch_tap(200u, 414u, 1); /* reopen hotkey picker */
    assert(s1_ui_get_active_picker(0) == t_items[6]);
    touch_tap(200u, 89u, 1);  /* picker row 0 (Fn1) vy=126 -> raw_y=89 */
    assert(s1_ui_get_active_picker(0) == 0 && *t_items[6]->u.picker.val == 0);

    /* Tap Brand cell (vx=80 -> raw_x=50, vy=40 -> raw_y=28) -> closes Main Menu & still consumes touch (1)! */
    touch_tap(50u, 28u, 1);
    assert(s1_ui_get_state()->mode == S1_UI_MODE_CLOSED);
    assert(s1_key_get_state()->ui_intercept_active == 0u);

    /* 3. 2-Row Float Smart Touch: OUTSIDE passes through (0), INSIDE interacts & consumes (1)! */
    uint32_t fpkt[22];
    memset(fpkt, 0, sizeof(fpkt)); fpkt[0] = fpkt[1] = 0x00080000u;
    s1_key_process_packet(fpkt, 500u, S1_KEY_SCOPE_LIVEVIEW);
    memset(fpkt, 0, sizeof(fpkt)); fpkt[0] = 0x00080000u;
    s1_key_process_packet(fpkt, 545u, S1_KEY_SCOPE_LIVEVIEW);
    assert(s1_ui_get_state()->mode == S1_UI_MODE_FLOAT);

    /* Tap upper Live View outside Float (vy=100 -> raw_y=70) -> 0 (passthrough to stock Touch AF!) */
    touch_tap(320u, 70u, 0);
    assert(s1_ui_get_state()->mode == S1_UI_MODE_FLOAT);

    /* Float LCD geometry (1024x682): fh=178, bot_gap=70 -> fy=434, r1_y=472, r2_y=544, mx=20, inner_x=44, col_w=187.
     * Tap Row 1 col 2 (INT 混合强度): vx = 44 + 2*187 + 90 = 508 -> raw_x=318, vy=508 -> raw_y=358 */
    touch_tap(318u, 358u, 1);
    assert(s1_ui_get_active_cursor() == 2u && s1_ui_is_float_row2_focused() == 0);

    /* Tap Float Row 2 INT slider at left edge (bar_x=52, bar_w=789 -> vx=52 -> raw_x=33, vy=578 -> raw_y=407) -> 0! */
    touch_tap(33u, 407u, 1);
    assert(g_lut_str == 0 && s1_ui_is_float_row2_focused() == 1);

    /* Tap Float micro-header [X] close button (vx=980 -> raw_x=613, vy=452 -> raw_y=318) -> closes Float & consumes! */
    touch_tap(613u, 318u, 1);
    assert(s1_ui_get_state()->mode == S1_UI_MODE_CLOSED);
    printf("[PASS] test_toast_wrap_and_touch_ui\n");
}

static void test_control_wheel_scrolling(void) {
    mock_fs_reset();
    s1_kv_host_set_io(mock_fs_read, mock_fs_write);
    s1_hook_init(0);
    s1_kv_init(0u);
    assert(s1_key_init() == 0);
    assert(s1_ui_init() == 0);
    g_lut_en = 1; g_lut_preset = 0; g_lut_str = 50;
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(s1_ui_register_plugin(&G_LUT_DESC) == 0);
    s1_ui_set_loading_owner(1, "ASSIST.S1P");
    assert(s1_ui_register_plugin(&G_AST_DESC) == 1);

    /* 1. Main Menu: Control Wheel ALWAYS equals UP (CCW 0x04000000) / DOWN (CW 0x08000000),
     *    zero conflict with Tab switching, and clears b0 0x0C000000 (zero leak to stock!). */
    s1_ui_open_menu();
    assert(s1_ui_is_tab_focused() == 1 && s1_ui_get_state()->active_tab == 0u);
    uint32_t wpkt[22];
    memset(wpkt, 0, sizeof(wpkt));
    wpkt[0] = wpkt[1] = 0x08000000u; /* CONTROL_DIAL_RIGHT (CW == DOWN) -> enters list at row 0! */
    s1_key_process_packet(wpkt, 600u, S1_KEY_SCOPE_MENU);
    assert(s1_ui_get_state()->active_tab == 0u && s1_ui_is_tab_focused() == 0 &&
           s1_ui_get_active_cursor() == 0u && wpkt[0] == 0u && wpkt[1] == 0u);

    /* 2. Main Menu Option List: CW/CCW matches DOWN/UP identically including Tab bar boundary! */
    send_press(0x08000000u, 0u, 602u, S1_KEY_SCOPE_MENU); /* CW (DOWN) -> row 1 */
    assert(s1_ui_is_tab_focused() == 0 && s1_ui_get_active_cursor() == 1u);
    send_press(0x04000000u, 0u, 604u, S1_KEY_SCOPE_MENU); /* CCW (UP) -> row 0 */
    assert(s1_ui_is_tab_focused() == 0 && s1_ui_get_active_cursor() == 0u);
    send_press(0x04000000u, 0u, 606u, S1_KEY_SCOPE_MENU); /* CCW (UP) at row 0 -> back to Tab bar! */
    assert(s1_ui_is_tab_focused() == 1 && s1_ui_get_state()->active_tab == 0u);
    send_press(0x04000000u, 0u, 608u, S1_KEY_SCOPE_MENU); /* CCW (UP) on Tab bar -> bottom row (6)! */
    assert(s1_ui_is_tab_focused() == 0 && s1_ui_get_active_cursor() == 6u);
    send_press(0x08000000u, 0u, 610u, S1_KEY_SCOPE_MENU); /* CW (DOWN) at last row -> back to Tab bar! */
    assert(s1_ui_is_tab_focused() == 1);
    send_press(0x08000000u, 0u, 612u, S1_KEY_SCOPE_MENU); /* CW (DOWN) -> row 0 */
    assert(s1_ui_is_tab_focused() == 0 && s1_ui_get_active_cursor() == 0u);

    /* 3. Expanded Picker: Control Wheel equals UP/DOWN and scrolls picker options! */
    send_press(0x08000000u, 0u, 614u, S1_KEY_SCOPE_MENU); /* CW (DOWN) -> row 1 (PICKER) */
    send_press(0x00000010u, 0u, 616u, S1_KEY_SCOPE_MENU); /* SET -> expand picker (cursor=0) */
    uint16_t pcur = 0u;
    assert(s1_ui_get_active_picker(&pcur) == &G_LUT_MAIN[1] && pcur == 0u);
    send_press(0x08000000u, 0u, 618u, S1_KEY_SCOPE_MENU); /* CW (DOWN) -> cursor 1 */
    assert(s1_ui_get_active_picker(&pcur) != 0 && pcur == 1u);
    send_press(0x04000000u, 0u, 620u, S1_KEY_SCOPE_MENU); /* CCW (UP) -> cursor 0 */
    assert(s1_ui_get_active_picker(&pcur) != 0 && pcur == 0u);
    send_press(0x00000080u, 0u, 622u, S1_KEY_SCOPE_MENU); /* BACK closes picker */

    /* 4. 4x10 ASCII Keyboard Modal: Control Wheel equals UP/DOWN (row -1 / row +1)! */
    g_txt_done = 0; g_txt_ok = 0; g_txt_res[0] = '\0';
    assert(s1_ui_open_text_input("Test", "", 15u, on_test_txt_done, 0) == 0);
    /* Starts at (row=1, col=0) = 'A'; CCW (UP) -> (row=0, col=0) = '0'! */
    send_press(0x04000000u, 0u, 624u, S1_KEY_SCOPE_MENU);
    send_press(0x00000010u, 0u, 626u, S1_KEY_SCOPE_MENU); /* SET -> '0' */
    send_press(0x08000000u, 0u, 628u, S1_KEY_SCOPE_MENU); /* CW (DOWN) -> (row=1, col=0) = 'A' */
    send_press(0x08000000u, 0u, 629u, S1_KEY_SCOPE_MENU); /* CW (DOWN) -> (row=2, col=0) = 'K' */
    send_press(0x00000010u, 0u, 630u, S1_KEY_SCOPE_MENU); /* SET -> '0K' */
    send_press(0x00000080u, 0u, 632u, S1_KEY_SCOPE_MENU); /* BACK cancels */
    assert(g_txt_done == 1 && g_txt_ok == 0 && strcmp(g_txt_res, "0K") == 0);
    s1_ui_close();

    /* 5. Live View 2-Row Float: Control Wheel ALWAYS equals LEFT (CCW) / RIGHT (CW)! */
    uint32_t fpkt[22];
    memset(fpkt, 0, sizeof(fpkt)); fpkt[0] = fpkt[1] = 0x00080000u;
    s1_key_process_packet(fpkt, 700u, S1_KEY_SCOPE_LIVEVIEW);
    memset(fpkt, 0, sizeof(fpkt)); fpkt[0] = 0x00080000u; /* held without new trig */
    s1_key_process_packet(fpkt, 745u, S1_KEY_SCOPE_LIVEVIEW);
    assert(s1_ui_get_state()->mode == S1_UI_MODE_FLOAT && s1_ui_is_float_row2_focused() == 0);
    memset(wpkt, 0, sizeof(wpkt));
    wpkt[0] = wpkt[1] = 0x08000000u; /* CW (RIGHT) on Row 1 -> tab 1 (PICKER) & zero leak! */
    s1_key_process_packet(wpkt, 748u, S1_KEY_SCOPE_LIVEVIEW);
    assert(s1_ui_get_active_cursor() == 1u && g_lut_preset == 0 && wpkt[0] == 0u && wpkt[1] == 0u);
    send_press(0x04000000u, 0u, 749u, S1_KEY_SCOPE_LIVEVIEW); /* CCW (LEFT) on Row 1 -> tab 0 (TOGGLE) */
    assert(s1_ui_get_active_cursor() == 0u);
    /* Float Row 2 SET on TOGGLE: flips ON/OFF intuitively and stays on Row 2 */
    send_press(0x00000010u, 0u, 750u, S1_KEY_SCOPE_LIVEVIEW); /* SET -> enter Row 2 */
    assert(s1_ui_is_float_row2_focused() == 1 && g_lut_en == 1);
    send_press(0x00000010u, 0u, 751u, S1_KEY_SCOPE_LIVEVIEW); /* SET on TOGGLE -> flips 1 -> 0 */
    assert(s1_ui_is_float_row2_focused() == 1 && g_lut_en == 0);
    send_press(0x00000010u, 0u, 752u, S1_KEY_SCOPE_LIVEVIEW); /* SET on TOGGLE -> flips 0 -> 1 */
    assert(s1_ui_is_float_row2_focused() == 1 && g_lut_en == 1);
    send_press(0x00000004u, 0u, 753u, S1_KEY_SCOPE_LIVEVIEW); /* UP -> back to Row 1 */
    assert(s1_ui_is_float_row2_focused() == 0);
    /* Float Row 2 SET on PICKER: confirms selected LUT (does NOT advance!) and returns to Row 1 */
    send_press(0x08000000u, 0u, 754u, S1_KEY_SCOPE_LIVEVIEW); /* CW (RIGHT) on Row 1 -> tab 1 (PICKER) */
    send_press(0x00000010u, 0u, 755u, S1_KEY_SCOPE_LIVEVIEW); /* SET -> enter Row 2 */
    assert(s1_ui_is_float_row2_focused() == 1);
    send_press(0x08000000u, 0u, 756u, S1_KEY_SCOPE_LIVEVIEW); /* CW (RIGHT) on Row 2 -> KODAK (1) */
    assert(g_lut_preset == 1);
    send_press(0x00000010u, 0u, 757u, S1_KEY_SCOPE_LIVEVIEW); /* SET on PICKER -> confirms KODAK (1) & returns Row 1! */
    assert(g_lut_preset == 1 && s1_ui_is_float_row2_focused() == 0);
    /* Float Row 2 SET on INT slider: confirms value and returns to Row 1 */
    send_press(0x08000000u, 0u, 758u, S1_KEY_SCOPE_LIVEVIEW); /* CW (RIGHT) on Row 1 -> tab 2 (INT) */
    send_press(0x00000010u, 0u, 759u, S1_KEY_SCOPE_LIVEVIEW); /* SET -> enter Row 2 */
    assert(s1_ui_get_active_cursor() == 2u && s1_ui_is_float_row2_focused() == 1 && g_lut_str == 50);
    send_press(0x08000000u, 0u, 760u, S1_KEY_SCOPE_LIVEVIEW); /* CW (RIGHT) -> 55 */
    assert(g_lut_str == 55);
    send_press(0x00000010u, 0u, 761u, S1_KEY_SCOPE_LIVEVIEW); /* SET on INT -> confirms 55 & returns Row 1! */
    assert(g_lut_str == 55 && s1_ui_is_float_row2_focused() == 0);
    s1_ui_close();
    printf("[PASS] test_control_wheel_scrolling\n");
}

static uint32_t g_v23_tick_cnt = 0u;
static uint32_t g_v23_per_cnt  = 0u;
static uint32_t g_v23_job_cnt  = 0u;
static uint32_t g_v23_repost_cnt = 0u;
static int      g_v23_deinit_log[8];
static uint32_t g_v23_deinit_n = 0u;

static void v23_every_tick_cb(void *ctx) { (void)ctx; g_v23_tick_cnt++; }
static void v23_periodic_cb(void *ctx)   { (void)ctx; g_v23_per_cnt++; }
static void v23_oneshot_cb(void *ctx)    { (void)ctx; g_v23_job_cnt++; }
static void v23_repost_cb(void *ctx) {
    (void)ctx;
    g_v23_repost_cnt++;
    if (g_v23_repost_cnt == 1u)
        assert(s1_sched_post_deferred(50u, v23_repost_cb, 0) == 0);
}
static void v23_deinit_cb(void *ctx, uint32_t reason) {
    int tag = (int)(intptr_t)ctx;
    g_v23_deinit_log[g_v23_deinit_n++] = tag * 10 + (int)reason;
}
static int v23_dummy_pb3_hook(void) { return 0; }

static void test_v23_sched_deinit_and_pb3_hooks(void) {
    s1_hook_init(0);
    s1_deinit_init();
    assert(s1_sched_init() == 0);

    /* 1. 07_postboot3 hook domain allowed strictly in 0x013F0020..0x01890300,
     *    and REJECTED at header (0x013F0000), .text end (0x01890300), and s1_heap (0x018B0000)! */
    S1HookId hid = S1_HOOK_INVALID_ID;
    void *nxt = (void *)v23_dummy_pb3_hook;
    assert(s1_hook_inline(0x013F0000u, (void *)v23_dummy_pb3_hook, &hid, &nxt) == S1_HOOK_ERR_PROTECTED);
    assert(s1_hook_inline(0x01890300u, (void *)v23_dummy_pb3_hook, &hid, &nxt) == S1_HOOK_ERR_PROTECTED);
    assert(s1_hook_inline(0x018B0000u, (void *)v23_dummy_pb3_hook, &hid, &nxt) == S1_HOOK_ERR_PROTECTED);
    assert(s1_hook_inline(0x013F78B0u, (void *)v23_dummy_pb3_hook, &hid, &nxt) == S1_HOOK_OK);
    assert(s1_hook_remove(hid) == S1_HOOK_OK);

    /* 2. Unified s1_sched timers (period=0 every-tick + periodic) & one-shot re-posting deferred jobs */
    g_v23_tick_cnt = 0u; g_v23_per_cnt = 0u; g_v23_job_cnt = 0u; g_v23_repost_cnt = 0u;
    s1_sched_set_loading_owner(0);
    S1SchedId t0 = s1_sched_add_timer(0u, v23_every_tick_cb, 0);
    s1_sched_set_loading_owner(1);
    S1SchedId t1 = s1_sched_add_timer(100u, v23_periodic_cb, 0);
    assert(t0 >= 0 && t1 >= 0 && s1_sched_host_active_timers() == 2u);
    assert(s1_sched_post_deferred(50u, v23_oneshot_cb, 0) == 0);
    assert(s1_sched_post_deferred(30u, v23_repost_cb, 0) == 0);
    assert(s1_sched_host_pending_jobs() == 2u);

    s1_sched_host_tick(20u);
    assert(g_v23_tick_cnt == 1u && g_v23_per_cnt == 0u && g_v23_job_cnt == 0u && g_v23_repost_cnt == 0u);
    s1_sched_host_tick(30u); /* repost_cb fires & schedules itself for 30+50=80ms */
    assert(g_v23_tick_cnt == 2u && g_v23_repost_cnt == 1u && g_v23_job_cnt == 0u);
    s1_sched_host_tick(50u);
    assert(g_v23_tick_cnt == 3u && g_v23_job_cnt == 1u && g_v23_repost_cnt == 1u);
    s1_sched_host_tick(80u);
    assert(g_v23_tick_cnt == 4u && g_v23_repost_cnt == 2u && s1_sched_host_pending_jobs() == 0u);
    s1_sched_host_tick(100u);
    assert(g_v23_tick_cnt == 5u && g_v23_per_cnt == 1u);

    /* Owner rollback removes ONLY slot 1 timers/jobs, preserving slot 0! */
    assert(s1_sched_post_deferred(500u, v23_oneshot_cb, 0) == 0);
    s1_sched_remove_owner(1);
    assert(s1_sched_host_active_timers() == 1u && s1_sched_host_pending_jobs() == 0u);
    assert(s1_sched_del_timer(t0) == 0 && s1_sched_host_active_timers() == 0u);

    /* 3. Per-slot rollback & LIFO power-off deinit registry */
    g_v23_deinit_n = 0u;
    s1_deinit_set_loading_owner(0);
    assert(s1_deinit_register(v23_deinit_cb, (void *)(intptr_t)1) >= 0);
    s1_deinit_set_loading_owner(1);
    assert(s1_deinit_register(v23_deinit_cb, (void *)(intptr_t)2) >= 0);
    assert(s1_deinit_register(v23_deinit_cb, (void *)(intptr_t)3) >= 0);
    s1_deinit_set_loading_owner(0);
    assert(s1_deinit_register(v23_deinit_cb, (void *)(intptr_t)4) >= 0);
    assert(s1_deinit_host_count() == 4u);

    /* Rollback slot 1 runs (3, then 2) in LIFO order with S1_DEINIT_ROLLBACK (1) */
    s1_deinit_run_owner(1, S1_DEINIT_ROLLBACK);
    assert(g_v23_deinit_n == 2u && g_v23_deinit_log[0] == 31 && g_v23_deinit_log[1] == 21);
    assert(s1_deinit_host_count() == 2u);

    /* dram_sleep runs remaining (4, then 1) in LIFO order with S1_DEINIT_POWER_OFF (0) */
    s1_deinit_run_all(S1_DEINIT_POWER_OFF);
    assert(g_v23_deinit_n == 4u && g_v23_deinit_log[2] == 40 && g_v23_deinit_log[3] == 10);
    assert(s1_deinit_host_count() == 0u);

    s1_sched_shutdown();
    assert(s1_sched_post_deferred(10u, v23_oneshot_cb, 0) == -1);
    printf("[PASS] test_v23_sched_deinit_and_pb3_hooks\n");
}

static int32_t g_nested_l1_en   = 0;
static int32_t g_nested_l2_mode = 0;
static const char *const G_NESTED_OPTS[3] = { "A", "B", "C" };
static const S1UiItem G_NESTED_L2_ITEMS[1] = {
    { .type = S1_UI_ENUM, .flags = S1_UI_FLAG_PERSIST, .persist_id = 12u,
      .label = "L2 Mode", .u.enm = { &g_nested_l2_mode, G_NESTED_OPTS, 3u, 0 } }
};
static const S1UiPage G_NESTED_L2_PAGE = { "L2 Page", G_NESTED_L2_ITEMS, 1u };
static const S1UiItem G_NESTED_L1_ITEMS[2] = {
    { .type = S1_UI_TOGGLE,  .flags = S1_UI_FLAG_PERSIST, .persist_id = 11u,
      .label = "L1 Toggle", .u.toggle = { &g_nested_l1_en, 0 } },
    { .type = S1_UI_SUBPAGE, .label = "Open L2", .u.subpage = { &G_NESTED_L2_PAGE, 0 } }
};
static const S1UiPage G_NESTED_L1_PAGE = { "L1 Page", G_NESTED_L1_ITEMS, 2u };
static const S1UiItem G_NESTED_MAIN[1] = {
    { .type = S1_UI_SUBPAGE, .label = "Open L1", .u.subpage = { &G_NESTED_L1_PAGE, 0 } }
};
static const S1UiPluginDesc G_NESTED_DESC = {
    .tab_title = "NEST", .main_items = G_NESTED_MAIN, .main_count = 1u,
    .float_items = 0, .float_count = 0u, .default_hotkey = S1_KEY_NONE, .default_float_en = 0u,
};

static void test_nested_subpage_persist(void) {
    mock_fs_reset();
    s1_kv_host_set_io(mock_fs_read, mock_fs_write);
    s1_hook_init(0);
    s1_kv_init(0u);
    assert(s1_key_init() == 0);
    assert(s1_ui_init() == 0);

    g_nested_l1_en = 0; g_nested_l2_mode = 0;
    s1_ui_set_loading_owner(0, "NEST.S1P");
    assert(s1_ui_register_plugin(&G_NESTED_DESC) == 0);

    /* Enter Menu -> Row 0 -> L1 Subpage -> Toggle L1 -> Enter L2 Subpage -> Set L2 to C (2) */
    s1_ui_open_menu();
    send_press(0x00000008u, 0u, 900u, S1_KEY_SCOPE_MENU); /* DOWN -> Row 0 (Open L1) */
    send_press(0x00000010u, 0u, 901u, S1_KEY_SCOPE_MENU); /* SET -> L1 Subpage (depth 1) */
    assert(s1_ui_get_state()->nav_depth == 1u);
    send_press(0x00000010u, 0u, 902u, S1_KEY_SCOPE_MENU); /* SET -> toggle g_nested_l1_en = 1 */
    assert(g_nested_l1_en == 1);
    send_press(0x00000008u, 0u, 903u, S1_KEY_SCOPE_MENU); /* DOWN -> Row 1 (Open L2) */
    send_press(0x00000002u, 0u, 904u, S1_KEY_SCOPE_MENU); /* RIGHT -> L2 Subpage (depth 2) */
    assert(s1_ui_get_state()->nav_depth == 2u);
    send_press(0x00000002u, 0u, 905u, S1_KEY_SCOPE_MENU); /* RIGHT -> opens full-screen option page (>2 opts) */
    assert(s1_ui_get_active_picker(0) != 0);
    send_press(0x00000008u, 0u, 906u, S1_KEY_SCOPE_MENU); /* DOWN -> B (1) */
    send_press(0x00000008u, 0u, 907u, S1_KEY_SCOPE_MENU); /* DOWN -> C (2) */
    send_press(0x00000010u, 0u, 908u, S1_KEY_SCOPE_MENU); /* SET -> commit C (2) & close option page */
    assert(s1_ui_get_active_picker(0) == 0);
    assert(g_nested_l2_mode == 2);
    s1_ui_close(); /* Flushes KV recursively across nested subpages! */

    /* Cold reboot: reset RAM variables & verify Core auto-restores both _u11 and _u12 */
    g_nested_l1_en = 0; g_nested_l2_mode = 0;
    s1_kv_init(0u);
    assert(s1_key_init() == 0);
    assert(s1_ui_init() == 0);
    s1_ui_set_loading_owner(0, "NEST.S1P");
    assert(s1_ui_register_plugin(&G_NESTED_DESC) == 0);
    assert(g_nested_l1_en == 1 && g_nested_l2_mode == 2);
    printf("[PASS] test_nested_subpage_persist\n");
}

static void mock_lv_hud_cb(S1UiLvHudBox *out, void *ctx) {
    int *vis = (int *)ctx;
    out->visible = (uint8_t)(*vis ? 1u : 0u);
    out->state = S1_LV_HUD_ST_ARMED;
    out->show_meter = 1u;
    out->x1_permille = 400; out->y1_permille = 400;
    out->x2_permille = 600; out->y2_permille = 600;
    out->score_permille = 520u; out->thresh_permille = 430u;
}

static void test_v24_virtual_shutter_and_lv_hud(void) {
    assert(s1_key_init() == 0);
    assert(s1_ui_init() == 0);

    /* 1. Virtual SHUTTER_FULL rising/held/falling synthesis on HW stream */
    uint32_t pkt[22];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00000100u; /* Physical SHUTTER_HALF held */
    s1_key_process_packet(pkt, 10u, S1_KEY_SCOPE_LIVEVIEW);
    assert(s1_key_is_phys_held(S1_KEY_ID_SHUTTER_HALF) == 1);
    assert(s1_key_is_phys_held(S1_KEY_ID_SHUTTER_FULL) == 0);
    assert((pkt[0] & 0x200u) == 0u && (pkt[1] & 0x200u) == 0u);

    assert(s1_key_set_virtual(S1_KEY_ID_SHUTTER_FULL, 1) == 0);
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00000100u;
    s1_key_process_packet(pkt, 20u, S1_KEY_SCOPE_LIVEVIEW);
    /* Rising edge synthesized: held | trig set, raw physical full still 0 */
    assert((pkt[0] & 0x200u) != 0u && (pkt[1] & 0x200u) != 0u && (pkt[3] & 0x200u) == 0u);
    assert(s1_key_is_phys_held(S1_KEY_ID_SHUTTER_FULL) == 0);

    /* Sustained hold packet: held stays 1, trig clears */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00000100u;
    s1_key_process_packet(pkt, 30u, S1_KEY_SCOPE_LIVEVIEW);
    assert((pkt[0] & 0x200u) != 0u && (pkt[1] & 0x200u) == 0u);

    /* Release virtual SHUTTER_FULL -> rel edge synthesized */
    assert(s1_key_set_virtual(S1_KEY_ID_SHUTTER_FULL, 0) == 0);
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00000100u;
    s1_key_process_packet(pkt, 40u, S1_KEY_SCOPE_LIVEVIEW);
    assert((pkt[0] & 0x200u) == 0u && (pkt[3] & 0x200u) != 0u);

    /* Physical SHUTTER_FULL always takes priority: releasing virtual while physical held MUST NOT clear physical! */
    assert(s1_key_set_virtual(S1_KEY_ID_SHUTTER_FULL, 1) == 0);
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00000300u; /* Physical HALF + FULL */
    s1_key_process_packet(pkt, 50u, S1_KEY_SCOPE_LIVEVIEW);
    assert(s1_key_is_phys_held(S1_KEY_ID_SHUTTER_FULL) == 1);
    assert(s1_key_set_virtual(S1_KEY_ID_SHUTTER_FULL, 0) == 0);
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x00000300u;
    s1_key_process_packet(pkt, 60u, S1_KEY_SCOPE_LIVEVIEW);
    assert((pkt[0] & 0x200u) != 0u && (pkt[3] & 0x200u) == 0u);

    /* 2. Live View HUD registration & query */
    int vis = 1;
    S1UiLvHudBox hud;
    assert(s1_ui_query_lv_hud(&hud) == 0);
    assert(s1_ui_register_lv_hud(mock_lv_hud_cb, &vis) == 0);
    assert(s1_ui_query_lv_hud(&hud) == 1);
    assert(hud.state == S1_LV_HUD_ST_ARMED && hud.score_permille == 520u);
    vis = 0;
    assert(s1_ui_query_lv_hud(&hud) == 0);
    assert(s1_ui_register_lv_hud(0, 0) == 0);
    printf("[PASS] test_v24_virtual_shutter_and_lv_hud\n");
}

static char g_rtxt_step1[32], g_rtxt_step2[32];
static void mock_rtxt_step2_cb(int ok, const char *txt, void *ctx) {
    (void)ctx;
    if (ok && txt) strncpy(g_rtxt_step2, txt, sizeof(g_rtxt_step2) - 1u);
}
static void mock_rtxt_step1_cb(int ok, const char *txt, void *ctx) {
    (void)ctx;
    if (ok && txt) {
        strncpy(g_rtxt_step1, txt, sizeof(g_rtxt_step1) - 1u);
        (void)s1_ui_open_text_input("步2阈值|Step2", "500", 8u, mock_rtxt_step2_cb, 0);
    }
}
static int mock_rtxt_action(void *ctx) {
    (void)ctx;
    return s1_ui_open_text_input("重命名预设|Rename", "CINE1", 15u, mock_rtxt_step1_cb, 0);
}

static void test_v25_remote_ui_reflection(void) {
    s1_kv_init(0u);
    assert(s1_key_init() == 0);
    assert(s1_ui_init() == 0);
    g_lut_en = 1; g_lut_preset = 0; g_lut_str = 50;
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(s1_ui_register_plugin(&G_LUT_DESC) == 0);

    static const S1UiItem rtxt_items[] = {
        { .label = "重命名|Rename", .type = S1_UI_ACTION, .u.action = { .btn_text = "改名", .on_trigger = mock_rtxt_action } }
    };
    static const S1UiPluginDesc rtxt_desc = {
        .tab_title = "RTXT", .main_items = rtxt_items, .main_count = 1u
    };
    s1_ui_set_loading_owner(1, "RTXT.S1P");
    assert(s1_ui_register_plugin(&rtxt_desc) == 1);

    char jbuf[4096];
    uint32_t jlen = s1_ui_export_tree_json(jbuf, sizeof(jbuf));
    assert(jlen > 20u && jbuf[0] == '[' && jbuf[jlen - 1u] == ']');
    assert(strstr(jbuf, "\"title\":\"LUT\"") != 0);
    assert(strstr(jbuf, "\"p\":\"0\"") != 0);

    assert(s1_ui_remote_invoke(0u, "0", 0) == 0 && g_lut_en == 0);
    assert(s1_ui_remote_invoke(0u, "1", 2) == 0 && g_lut_preset == 2);
    assert(s1_ui_remote_invoke(0u, "2", 95) == 0 && g_lut_str == 95);
    assert(s1_ui_remote_invoke(0u, "2", 999) == 0 && g_lut_str == 100);
    assert(s1_ui_remote_invoke(99u, "0", 1) < 0);

    /* Remote 2-step chained text input works even while camera menu is CLOSED! */
    g_rtxt_step1[0] = '\0'; g_rtxt_step2[0] = '\0';
    assert(s1_ui_remote_invoke(1u, "0", 0) == 1);
    assert(s1_ui_remote_text_query(jbuf, sizeof(jbuf)) > 10u);
    assert(strstr(jbuf, "\"initial\":\"CINE1\"") != 0);
    assert(s1_ui_remote_text_submit(1, "FILM_01") == 1);
    assert(strcmp(g_rtxt_step1, "FILM_01") == 0);
    assert(s1_ui_remote_text_query(jbuf, sizeof(jbuf)) > 10u);
    assert(strstr(jbuf, "\"initial\":\"500\"") != 0);
    assert(s1_ui_remote_text_submit(1, "620") == 0);
    assert(strcmp(g_rtxt_step2, "620") == 0);
    printf("[PASS] test_v25_remote_ui_reflection\n");
}

static void shutter_packet(uint32_t held, uint32_t press, uint32_t rel, uint32_t want,
                           uint8_t scope) {
    uint32_t pkt[22] = {held, press, 0, rel};
    s1_key_process_packet(pkt, 1u, scope);
    assert((pkt[0] & 0x300u) == (held & 0x300u) && pkt[1] == want && pkt[3] == rel);
}

static void test_shutter_kv_defer(void) {
    mock_fs_reset();
    s1_kv_host_set_io(mock_fs_read, mock_fs_write);
    s1_kv_init(0);
    s1_photo_init();
    s1_sched_init();
    s1_key_init();
    s1_ui_init();
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(s1_ui_register_plugin(&G_LUT_DESC) == 0);
    g_lut_str = 65;
    const uint8_t lv = S1_KEY_SCOPE_LIVEVIEW;
    /* A pure stock shot with no overlay or pending save is not a save veto. */
    assert(s1_ui_get_state()->mode == S1_UI_MODE_CLOSED);
    shutter_packet(0x200, 0x200, 0, 0x200, lv);
    shutter_packet(0, 0, 0x200, 0, lv);
    assert(!s1_sched_host_pending_jobs() && !g_len_a);
    s1_ui_open_menu();
    /* A co-packet BACK must not save first or clear the shutter. */
    shutter_packet(0x180, 0x180, 0, 0x100, lv);
    assert(s1_ui_get_state()->mode == S1_UI_MODE_CLOSED && !g_len_a);
    s1_sched_host_tick(1000);
    assert(!s1_sched_host_pending_jobs() && !g_len_a);
    shutter_packet(0, 0, 0x100, 0, lv);
    assert(s1_sched_host_pending_jobs() == 1);
    s1_photo_test_lock_main_lane(1);
    s1_sched_host_tick(1750);
    s1_photo_test_lock_main_lane(0);
    assert(!s1_sched_host_pending_jobs() && !g_len_a);
    s1_sched_host_tick(2000);
    assert(!g_len_a); /* no idle polling or retry */

    shutter_packet(0x100, 0x100, 0, 0x100, lv);
    shutter_packet(0, 0, 0x100, 0, lv);
    s1_sched_host_tick(2300);
    shutter_packet(0x100, 0x100, 0, 0x100, lv);
    shutter_packet(0, 0, 0x100, 0, lv);
    assert(s1_sched_host_pending_jobs() == 1);
    s1_sched_host_tick(2750);
    assert(s1_sched_host_pending_jobs() == 1 && !g_len_a);
    s1_sched_host_tick(3500);
    assert(!s1_sched_host_pending_jobs() && g_len_a && !g_len_b);
    assert(s1_kv_get_state()->flush_count == 1);

    s1_ui_open_menu();
    g_lut_str = 70;
    shutter_packet(0x100, 0x100, 0, 0x100, lv);
    shutter_packet(0, 0, 0x100, 0, lv);
    assert(s1_ui_get_state()->mode == S1_UI_MODE_CLOSED && s1_sched_host_pending_jobs() == 1);
    /* A full press observed while UI is already closed vetoes the queued save. */
    s1_sched_host_tick(3700);
    shutter_packet(0x200, 0x200, 0, 0x200, lv);
    shutter_packet(0, 0, 0x200, 0, lv);
    s1_sched_host_tick(5000);
    assert(!s1_sched_host_pending_jobs() && !g_len_b); /* FULL is not a safe-window grant */
    shutter_packet(0x100, 0x100, 0, 0x100, lv);
    shutter_packet(0, 0, 0x100, 0, lv);
    assert(!s1_sched_host_pending_jobs() && !g_len_b);
    s1_ui_open_menu();
    s1_ui_close();
    assert(g_len_b && s1_kv_get_state()->flush_count == 2);

    /* Direct FULL starts a new pending save and still requires an explicit save. */
    s1_ui_open_menu();
    g_lut_str = 75;
    shutter_packet(0x200, 0x200, 0, 0x200, lv);
    shutter_packet(0, 0, 0x200, 0, lv);
    assert(s1_ui_get_state()->mode == S1_UI_MODE_CLOSED && !s1_sched_host_pending_jobs());
    s1_sched_host_tick(6500);
    assert(s1_kv_get_state()->flush_count == 2);
    s1_sched_shutdown();
    s1_kv_init(0);
    int32_t read_back = 0;
    S1KvHandle h = s1_kv_open_internal("LUT.S1P", 0);
    assert(s1_kv_get_i32(h, "_u3", &read_back) == S1_KV_OK && read_back == 70);
    printf("[PASS] test_shutter_kv_defer\n");
}

static void test_menu_scrollable_tabs(void) {
    S1UiMenuTabLayout tl;
    /* 1. LCD (1024x682): 4 tabs fit directly with fixed width (< brand_w), no arrows */
    s1_ui_calc_menu_tabs(1024, 682, 4u, 0u, &tl);
    assert(tl.tab_w == 150 && tl.tab_w < tl.brand_w && tl.pad == 0);
    assert(tl.start_x == tl.brand_w && tl.win_start == 0u && tl.vis_cnt == 4u);
    assert(!tl.has_left && !tl.has_right);

    /* 2. LCD (1024x682): 7 tabs scroll in a 5-slot window with adaptive < / > arrows */
    s1_ui_calc_menu_tabs(1024, 682, 7u, 0u, &tl);
    assert(tl.tab_w == 150 && tl.pad == 24 && tl.vis_cnt == 5u && tl.win_start == 0u);
    assert(!tl.has_left && tl.has_right);
    s1_ui_calc_menu_tabs(1024, 682, 7u, 3u, &tl);
    assert(tl.win_start == 1u && tl.has_left && tl.has_right);
    s1_ui_calc_menu_tabs(1024, 682, 7u, 6u, &tl);
    assert(tl.win_start == 2u && tl.has_left && !tl.has_right);

    /* 3. EVF (1600x1200): 7 tabs scroll in a 5-slot window, tab_w < brand_w */
    s1_ui_calc_menu_tabs(1600, 1200, 7u, 3u, &tl);
    assert(tl.tab_w == 246 && tl.tab_w < tl.brand_w && tl.pad == 32);
    assert(tl.vis_cnt == 5u && tl.win_start == 1u && tl.has_left && tl.has_right);
    printf("[PASS] test_menu_scrollable_tabs\n");
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--shutter-kv") == 0) {
        test_shutter_kv_defer();
        return 0;
    }
    if (argc != 1) return 2;
    test_hook_engine();
    test_kv_ab_pingpong();
    test_key_long_press_and_short_reinject();
    test_lutista_ui_e2e();
    test_v22_heap_style_and_text_input();
    test_toast_wrap_and_touch_ui();
    test_control_wheel_scrolling();
    test_v23_sched_deinit_and_pb3_hooks();
    test_nested_subpage_persist();
    test_v24_virtual_shutter_and_lv_hud();
    test_v25_remote_ui_reflection();
    test_shutter_kv_defer();
    test_menu_scrollable_tabs();
    printf("[ALL LUTISTA+ CORE FOUNDATION HOST TESTS PASSED]\n");
    return 0;
}
