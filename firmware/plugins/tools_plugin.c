/* Lutista+ (DC-S1 V2.40 / MC892) Utility & Hardware Tweaks Collection Plugin: TOOLS.S1P
 *
 * Tab Title: "TOOLS" (unified uppercase English).
 * Submodules:
 *   1. Power-Off Mechanical Shutter Curtain Protection (tools_shutoff.h)
 *      - Mode: Off (default) / Next Power Off (one-shot) / Every Power Off (KV-persisted)
 *      - Read-only HW Safety Check
 *   2. MF Trap Focus (tools_trapfocus.h)
 *      - Master toggle (KV-persisted) + dedicated Settings subpage
 *      - Trigger Mode (Peak / Intrusion), 5-level Sensitivity (full-screen picker),
 *        and Live View Indicator (stock focus box + right-side sharpness meter)
 *      - Active only in Live View photo + effective MF + Drive Dial 1..3 (Single / Burst I / II)
 *   3. Quick Float Exposure:
 *      - Exposes Shutter Off, Trap Focus master switch, and Focus Meter toggle
 *      - Shares unified Core hotkey-merge logic (binding same long-press hotkey as LUT.S1P
 *        appends TOOLS float items cleanly to the end of the LUT float!)
 *
 * 100% Zero-FPU, Zero-ARM-BLX, zero-libc, stack <= 256 B.
 */
#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"

static const S1SdkApi *s_tools_api = 0;

#include "tools_shutoff.h"
#include "tools_trapfocus.h"

/* ========================= Menu, Subpage & Quick Float Descriptors ========================= */

enum {
    TF_SI_MODE = 0,
    TF_SI_SENS,
    TF_SI_ADD_CUSTOM,
    TF_SI_EDIT_CUSTOM,
    TF_SI_DEL_CUSTOM,
    TF_SI_HUD,
    TF_SI_STATUS,
    TF_SI_COUNT
};

static S1UiItem s_tf_subpage_items[TF_SI_COUNT] = {
    [TF_SI_MODE] = {
        .label      = "触发模式|Trigger Mode",
        .type       = S1_UI_ENUM,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 3u,
        .u.enm      = { &s_tf_mode, k_tf_mode_opts, TF_MODE_COUNT, on_tf_mode_chg },
    },
    [TF_SI_SENS] = {
        .label      = "灵敏度|Sensitivity",
        .type       = S1_UI_PICKER,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 4u,
        .u.picker   = { &s_tf_sens, 0, TF_PRESET_COUNT, tf_get_sens_count, tf_get_sens_label, 0, on_tf_sens_chg },
    },
    [TF_SI_ADD_CUSTOM] = {
        .label      = "添加自定义灵敏度|Add Custom Sens",
        .type       = S1_UI_ACTION,
        .flags      = 0u,
        .persist_id = 0u,
        .u.action   = { "添加|Add", act_tf_add_custom, 0 },
    },
    [TF_SI_EDIT_CUSTOM] = {
        .label      = "编辑当前自定义|Edit Custom",
        .type       = S1_UI_ACTION,
        .flags      = S1_UI_FLAG_HIDDEN,
        .persist_id = 0u,
        .u.action   = { "编辑|Edit", act_tf_edit_custom, 0 },
    },
    [TF_SI_DEL_CUSTOM] = {
        .label      = "删除当前自定义|Delete Custom",
        .type       = S1_UI_ACTION,
        .flags      = S1_UI_FLAG_HIDDEN | S1_UI_FLAG_CONFIRM,
        .persist_id = 0u,
        .u.action   = { "删除|Delete", act_tf_del_custom, 0 },
    },
    [TF_SI_HUD] = {
        .label      = "实时指示器|Live Indicator",
        .type       = S1_UI_TOGGLE,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 5u,
        .u.toggle   = { &s_tf_hud_en, on_tf_hud_chg },
    },
    [TF_SI_STATUS] = {
        .label      = "实时状态|Live Status",
        .type       = S1_UI_INFO,
        .flags      = 0u,
        .persist_id = 0u,
        .u.info     = { .refresh_ms = 250u, .fmt_value = tf_fmt_live_diag },
    },
};

static void tools_sync_tf_ui_visibility(void) {
    int is_custom = (s_tf_sens >= (int32_t)TF_PRESET_COUNT &&
                     (uint32_t)(s_tf_sens - (int32_t)TF_PRESET_COUNT) < s_tf_custom_cnt) ? 1 : 0;
    if (is_custom) {
        s_tf_subpage_items[TF_SI_EDIT_CUSTOM].flags &= (uint8_t)~S1_UI_FLAG_HIDDEN;
        s_tf_subpage_items[TF_SI_DEL_CUSTOM].flags  &= (uint8_t)~S1_UI_FLAG_HIDDEN;
    } else {
        s_tf_subpage_items[TF_SI_EDIT_CUSTOM].flags |= S1_UI_FLAG_HIDDEN;
        s_tf_subpage_items[TF_SI_DEL_CUSTOM].flags  |= S1_UI_FLAG_HIDDEN;
    }
}

static const S1UiPage s_tf_settings_page = {
    .title = "陷阱对焦设置|Trap Focus Settings",
    .items = s_tf_subpage_items,
    .count = (uint16_t)(sizeof(s_tf_subpage_items) / sizeof(s_tf_subpage_items[0])),
};

static const S1UiItem s_tools_menu_items[] = {
    {
        .label      = "关机关闭快门帘|Close Curtain on Off",
        .type       = S1_UI_PICKER,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 1u,
        .u.picker   = { &s_shto_mode, k_shto_mode_opts, SHTO_MODE_COUNT, 0, 0, 0, on_shto_mode_chg },
    },
    {
        .label      = "硬件安全检测|HW Safety Check",
        .type       = S1_UI_INFO,
        .flags      = 0u,
        .persist_id = 0u,
        .u.info     = { .refresh_ms = 500u, .fmt_value = fmt_shto_health },
    },
    {
        .label      = "陷阱对焦|Trap Focus",
        .type       = S1_UI_TOGGLE,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 2u,
        .u.toggle   = { &s_tf_enabled, on_tf_enabled_chg },
    },
    {
        .label      = "陷阱对焦设置|Trap Focus Settings",
        .type       = S1_UI_SUBPAGE,
        .flags      = 0u,
        .persist_id = 0u,
        .u.subpage  = { .page = &s_tf_settings_page, .fmt_summary = tf_fmt_settings_summary },
    },
};

/* Exposed in Live View Quick Float (merges automatically when bound to same hotkey as LUT.S1P!) */
static const S1UiItem s_tools_float_items[] = {
    {
        .label      = "关机快门帘|Shutter Off",
        .type       = S1_UI_PICKER,
        .flags      = 0u,
        .persist_id = 0u,
        .u.picker   = { &s_shto_mode, k_shto_mode_opts, SHTO_MODE_COUNT, 0, 0, 0, on_shto_mode_chg },
    },
    {
        .label      = "陷阱对焦|Trap Focus",
        .type       = S1_UI_TOGGLE,
        .flags      = 0u,
        .persist_id = 0u,
        .u.toggle   = { &s_tf_enabled, on_tf_enabled_chg },
    },
    {
        .label      = "对焦阈值|Focus Thresh",
        .type       = S1_UI_PICKER,
        .flags      = 0u,
        .persist_id = 0u,
        .u.picker   = { &s_tf_sens, 0, TF_PRESET_COUNT, tf_get_sens_count, tf_get_sens_label, 0, on_tf_sens_chg },
    },
    {
        .label      = "焦点指示器|Focus Meter",
        .type       = S1_UI_TOGGLE,
        .flags      = 0u,
        .persist_id = 0u,
        .u.toggle   = { &s_tf_hud_en, on_tf_hud_chg },
    },
};

static const S1UiPluginDesc s_tools_ui_desc = {
    .tab_title        = "TOOLS",
    .main_items       = s_tools_menu_items,
    .main_count       = (uint16_t)(sizeof(s_tools_menu_items) / sizeof(s_tools_menu_items[0])),
    .float_items      = s_tools_float_items,
    .float_count      = (uint16_t)(sizeof(s_tools_float_items) / sizeof(s_tools_float_items[0])),
    .default_hotkey   = S1_UI_HOTKEY_EXPOSE, /* Same default as LUT.S1P -> merges cleanly when enabled! */
    .default_float_en = 0u,                  /* Default OFF; user enables in TOOLS tab to merge into float */
};

static void tools_on_deinit(void *ctx, uint32_t reason) {
    (void)ctx;
    tf_on_deinit(reason);
    shto_on_deinit(reason);
}

__attribute__((section(".text.plugin_init"), used))
int plugin_init(const S1SdkApi *api) {
    if (!api || api->abi_major != 2u || api->abi_minor < 4u || api->struct_size < sizeof(S1SdkApi))
        return -1;
    s_tools_api = api;

    shto_reset_defaults();
    tf_reset_defaults();
    tf_load_presets_kv();
    if (!api->ui_register_plugin || api->ui_register_plugin(&s_tools_ui_desc) < 0)
        return -2;
    tools_sync_tf_ui_visibility();

    if (api->deinit_register)
        (void)api->deinit_register(tools_on_deinit, 0);

    shto_init();
    shto_boot_sync_from_kv();
    tf_init();

    if (api->log_str) api->log_str("TOOLS_PLUGIN_OK");
    return 0;
}
