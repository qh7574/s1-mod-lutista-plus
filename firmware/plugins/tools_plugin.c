/* Lutista+ (DC-S1 V2.40 / MC892) Utility & Hardware Tweaks Collection Plugin: TOOLS.S1P
 *
 * Tab Title: "TOOLS" (unified uppercase English).
 * Submodules:
 *   1. Power-Off Mechanical Shutter Curtain Protection (tools_shutoff.h)
 *      - Mode: Off (default) / Next Power Off (one-shot) / Every Power Off (KV-persisted)
 *      - Read-only Armed Status & HW Safety Check
 *      - Quick Float exposure: shares unified Core hotkey-merge logic (binding same long-press
 *        hotkey as LUT.S1P appends TOOLS float items cleanly to the end of the LUT float!)
 *
 * 100% Zero-FPU, Zero-ARM-BLX, zero-libc, stack <= 256 B.
 */
#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"

static const S1SdkApi *s_tools_api = 0;

#include "tools_shutoff.h"

/* ========================= Menu & Quick Float Descriptors ========================= */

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
    shto_on_deinit(reason);
}

__attribute__((section(".text.plugin_init"), used))
int plugin_init(const S1SdkApi *api) {
    if (!api || api->abi_major != 2u || api->struct_size < sizeof(S1SdkApi))
        return -1;
    s_tools_api = api;

    shto_reset_defaults();
    if (!api->ui_register_plugin || api->ui_register_plugin(&s_tools_ui_desc) < 0)
        return -2;

    if (api->deinit_register)
        (void)api->deinit_register(tools_on_deinit, 0);

    shto_init();
    shto_boot_sync_from_kv();

    if (api->log_str) api->log_str("TOOLS_PLUGIN_OK");
    return 0;
}
