/* DEMO.S1P (Slot 0 @ 0x00E50000): Lutista+ UI / KV / Key Reference Plugin.
 *
 * Showcases all 6 declarative S1UiItem widgets, Menu Tab + 2-Row Live View
 * Quick Float (Fn1 long-press), and automatic A/B KV persistence.
 */
#include <stdint.h>
#include "s1_sdk_abi.h"

static const S1SdkApi *g_api = 0;
static int32_t g_lut_en = 1;
static int32_t g_lut_preset = 1;
static int32_t g_lut_strength = 85;
static int32_t g_lut_ev = 0;
static int32_t g_lut_rolloff = 1;

static const char *const G_PRESETS[8] = {
    "V-LOG->709",
    "KODAK 2383",
    "FUJI ETERNA",
    "MONO HC",
    "ARRI LOGC->709",
    "CINE TEAL",
    "BLEACH BYPASS",
    "CLASSIC CHROME"
};

static void copy_str(char *dst, uint32_t cap, const char *s) {
    uint32_t i = 0u;
    while (s[i] && i + 1u < cap) { dst[i] = s[i]; i++; }
    if (cap) dst[i] = '\0';
}

static void fmt_sub_summary(char *buf, uint32_t cap) {
    copy_str(buf, cap, g_lut_rolloff ? "Rolloff 开|Rolloff ON" : "标准|Standard");
}

static void fmt_pipe_info(char *buf, uint32_t cap) {
    copy_str(buf, cap, g_lut_en ? G_PRESETS[g_lut_preset & 7] : "BYPASS 直出|BYPASS");
}

static int do_save_cfg(void *ctx) {
    (void)ctx;
    if (g_api && g_api->kv_flush) {
        int rc = g_api->kv_flush();
        if (g_api->ui_show_toast)
            g_api->ui_show_toast(rc == S1_KV_OK ? "配置已写入 S1_UD_A/B.BIN|Saved S1_UD_A/B.BIN" : "写卡失败|KV Save Failed",
                                 rc == S1_KV_OK ? S1_UI_TOAST_OK : S1_UI_TOAST_WARN);
    }
    return 0;
}

static const S1UiItem G_ADV_ITEMS[2] = {
    { .type = S1_UI_TOGGLE, .flags = S1_UI_FLAG_PERSIST, .persist_id = 10u,
      .label = "高光 Rolloff 保护|Highlight Rolloff", .u.toggle = { &g_lut_rolloff, 0 } },
    { .type = S1_UI_ACTION, .flags = 0u, .persist_id = 0u,
      .label = "立即写入配置到卡|Save KV Config", .u.action = { "存盘|SAVE", do_save_cfg, 0 } },
};
static const S1UiPage G_ADV_PAGE = { "LUT 进阶管线|LUT Pipeline", G_ADV_ITEMS, 2u };

static const S1UiItem G_MAIN_ITEMS[6] = {
    { .type = S1_UI_TOGGLE,  .flags = S1_UI_FLAG_PERSIST, .persist_id = 1u,
      .label = "启用实时 3D LUT|Enable 3D LUT", .u.toggle = { &g_lut_en, 0 } },
    { .type = S1_UI_PICKER,  .flags = S1_UI_FLAG_PERSIST, .persist_id = 2u,
      .label = "3D LUT 预设|3D LUT Preset", .u.picker = { &g_lut_preset, G_PRESETS, 8u, 0, 0, 0, 0 } },
    { .type = S1_UI_INT,     .flags = S1_UI_FLAG_PERSIST, .persist_id = 3u,
      .label = "混合强度|Blend Strength", .u.num = { &g_lut_strength, 0, 100, 5, 4, 0, "%", 0 } },
    { .type = S1_UI_INT,     .flags = S1_UI_FLAG_PERSIST, .persist_id = 4u,
      .label = "监看曝光微调|Monitor EV Trim", .u.num = { &g_lut_ev, -30, 30, 2, 5, 1, "EV", 0 } },
    { .type = S1_UI_SUBPAGE, .flags = 0u, .persist_id = 0u,
      .label = "LUT 进阶管线|LUT Advanced", .u.subpage = { &G_ADV_PAGE, fmt_sub_summary } },
    { .type = S1_UI_INFO,    .flags = 0u, .persist_id = 0u,
      .label = "色域管线状态|Pipeline Status", .u.info = { 500u, fmt_pipe_info } },
};

static const S1UiItem G_FLOAT_ITEMS[5] = {
    { .type = S1_UI_TOGGLE, .label = "3D LUT",            .u.toggle = { &g_lut_en, 0 } },
    { .type = S1_UI_PICKER, .label = "3D LUT 预设|PRESET", .u.picker = { &g_lut_preset, G_PRESETS, 8u, 0, 0, 0, 0 } },
    { .type = S1_UI_INT,    .label = "混合强度|STRENGTH", .u.num = { &g_lut_strength, 0, 100, 5, 4, 0, "%", 0 } },
    { .type = S1_UI_INT,    .label = "监看 EV|EV TRIM",   .u.num = { &g_lut_ev, -30, 30, 2, 5, 1, "EV", 0 } },
    { .type = S1_UI_ACTION, .label = "存盘配置|SAVE KV",  .u.action = { "写入 KV|SAVE KV", do_save_cfg, 0 } },
};

static const S1UiPluginDesc G_DESC = {
    .tab_title        = "LUT",
    .main_items       = G_MAIN_ITEMS,
    .main_count       = 6u,
    .float_items      = G_FLOAT_ITEMS,
    .float_count      = 5u,
    .default_hotkey   = S1_KEY_FN1,
    .default_float_en = 1u,
};

__attribute__((section(".text.plugin_init")))
int plugin_init(const S1SdkApi *api) {
    if (!api || api->abi_major != S1_SDK_ABI_MAJOR) return -1;
    g_api = api;
    if (api->abi_minor >= 1u && api->ui_register_plugin) {
        if (api->ui_register_plugin(&G_DESC) < 0) return -2;
    }
    api->log_str("DEMO_OK");
    return 0;
}
