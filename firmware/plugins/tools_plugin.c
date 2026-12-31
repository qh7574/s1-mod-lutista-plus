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
 *   3. Live View Composition Guides (tools_guides.h)
 *      - Master toggle (KV-persisted) + dedicated Settings subpage
 *      - 7 Frame Ratios, 7 Composition Grids, 2 Independent Safe Areas (Zero-FPU OSD overlay)
 *      - Optional "Show in Quick Float" toggle dynamically adds/removes Guides in TOOLS float
 *   4. Live View Exposure Monitor (tools_monitor.h)
 *      - EI Exposure Reference (Base 640 / 4000, -2.0..+2.0 EV in 1/3 stops) + 6-band False Color
 *      - Registers S1_AVIO_PRI_MONITOR (100) on Core AVIO 9^3 arbiter (composes over LUT.S1P
 *        if active, works completely standalone if LUT.S1P is disabled)
 *      - Optional Bottom Legend Bar (default ON) + optional "Show in Quick Float" toggle
 *   5. Quick Float Exposure:
 *      - Exposes Shutter Off, Trap Focus, Focus Thresh, Focus Meter (+ optional Guides / Monitor)
 *      - Shares unified Core hotkey-merge logic (binding same long-press hotkey as LUT.S1P
 *        appends TOOLS float items cleanly to the end of the LUT float!)
 *
 * 100% Zero-FPU, Zero-ARM-BLX, zero-libc, stack <= 256 B.
 */
#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_ui_skin_abi.h"
#include "s1_fw_syms.h"

static const S1SdkApi *s_tools_api = 0;

#include "tools_shutoff.h"
#include "tools_trapfocus.h"
#include "tools_guides.h"
#include "tools_monitor.h"
#include "tools_portrait.h"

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

static const S1UiItem s_gd_subpage_items[] = {
    {
        .label      = "启用构图辅助|Enable Guides",
        .type       = S1_UI_TOGGLE,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 6u,
        .u.toggle   = { &s_gd_enabled, on_gd_enabled_chg },
    },
    {
        .label      = "画幅线|Frame Lines",
        .type       = S1_UI_ENUM,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 7u,
        .u.enm      = { &s_gd_frame, k_gd_frame_opts, GD_FRAME_COUNT, on_gd_param_chg },
    },
    {
        .label      = "构图网格|Guides",
        .type       = S1_UI_ENUM,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 8u,
        .u.enm      = { &s_gd_grid, k_gd_grid_opts, GD_GRID_COUNT, on_gd_param_chg },
    },
    {
        .label      = "安全区|Safe Areas",
        .type       = S1_UI_ENUM,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 9u,
        .u.enm      = { &s_gd_safe, k_gd_safe_opts, GD_SAFE_COUNT, on_gd_param_chg },
    },
    {
        .label      = "加入快捷浮窗|Show in Quick Float",
        .type       = S1_UI_TOGGLE,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 10u,
        .u.toggle   = { &s_gd_float_en, on_gd_float_en_chg },
    },
};

static const S1UiPage s_gd_settings_page = {
    .title = "构图辅助设置|Guide Settings",
    .items = s_gd_subpage_items,
    .count = (uint16_t)(sizeof(s_gd_subpage_items) / sizeof(s_gd_subpage_items[0])),
};

static const S1UiItem s_mon_subpage_items[] = {
    {
        .label      = "启用 EI 监看|Enable EI",
        .type       = S1_UI_TOGGLE,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 11u,
        .u.toggle   = { &s_mon_enabled, on_mon_enabled_chg },
    },
    {
        .label      = "EI 曝光档位|EI Stops",
        .type       = S1_UI_INT,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 13u,
        .u.num      = { &s_mon_ei_ev, MON_EI_MIN, MON_EI_MAX, 1, 1, 0, " EV", on_mon_param_chg },
    },
    {
        .label      = "EI 基准|EI Base",
        .type       = S1_UI_ENUM,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 12u,
        .u.enm      = { &s_mon_ei_base, k_mon_ei_base_opts, MON_EI_BASE_COUNT, on_mon_param_chg },
    },
    {
        .label      = "自动锁定原生 ISO|Lock Native ISO",
        .type       = S1_UI_TOGGLE,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 17u,
        .u.toggle   = { &s_mon_lock_iso, on_mon_param_chg },
    },
    {
        .label      = "底部状态条|Bottom Legend Bar",
        .type       = S1_UI_TOGGLE,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 15u,
        .u.toggle   = { &s_mon_bar_en, on_mon_param_chg },
    },
    {
        .label      = "EI 加入快捷浮窗|EI in Quick Float",
        .type       = S1_UI_TOGGLE,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 16u,
        .u.toggle   = { &s_mon_float_en, on_mon_float_en_chg },
    },
    {
        .label      = "伪色加入快捷浮窗|FC in Quick Float",
        .type       = S1_UI_TOGGLE,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 18u,
        .u.toggle   = { &s_mon_fc_float_en, on_mon_fc_float_en_chg },
    },
    {
        .label      = "实时参考|Live Ref",
        .type       = S1_UI_INFO,
        .flags      = 0u,
        .persist_id = 0u,
        .u.info     = { .refresh_ms = 500u, .fmt_value = mon_fmt_live_ref },
    },
};

static const S1UiPage s_mon_settings_page = {
    .title = "曝光监看设置|Exposure Monitor Set",
    .items = s_mon_subpage_items,
    .count = (uint16_t)(sizeof(s_mon_subpage_items) / sizeof(s_mon_subpage_items[0])),
};

/* Subpage entries have no KV key. The first child owns the original
 * persisted switch; both layouts and Remote see the same static page. */
static S1UiItem s_tools_menu_items[] = {
    {
        .label = "EI 曝光监看|EI Monitor", .type = S1_UI_SUBPAGE,
        .u.subpage = { .page = &s_mon_settings_page, .fmt_summary = mon_fmt_settings_summary },
    },
    {
        .label      = "伪色监看|False Color",
        .type       = S1_UI_ENUM,
        .flags      = S1_UI_FLAG_PERSIST,
        .persist_id = 14u,
        .u.enm      = { &s_mon_fc_mode, k_mon_fc_opts, MON_FC_MODE_COUNT, on_mon_param_chg },
    },
    {
        .label = "构图辅助|Composition Guides", .type = S1_UI_SUBPAGE,
        .u.subpage = { .page = &s_gd_settings_page, .fmt_summary = gd_fmt_settings_summary },
    },
    {
        .label = "姿态引导|Pose Guide", .type = S1_UI_SUBPAGE,
        .flags = S1_UI_FLAG_HIDDEN | S1_UI_FLAG_DISABLED,
        .u.subpage = { .page = &s_pose_page, .fmt_summary = pose_summary },
    },
    {
        .label      = "姿态浮窗快捷键|Pose Float Hotkey",
        .type       = S1_UI_PICKER,
        .flags      = S1_UI_FLAG_HIDDEN | S1_UI_FLAG_DISABLED,
        .persist_id = POSE_KV_SHORTCUT,
        .u.picker   = { &s_pose_shortcut, k_pose_key_opts, POSE_LEN(k_pose_key_opts),
                        0, 0, 0, pose_bar_configure },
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

enum {
    TOOLS_FI_SHTO = 0,
    TOOLS_FI_TF_EN,
    TOOLS_FI_TF_SENS,
    TOOLS_FI_TF_HUD,
    TOOLS_FI_GD_EN,
    TOOLS_FI_GD_FRAME,
    TOOLS_FI_GD_GRID,
    TOOLS_FI_GD_SAFE,
    TOOLS_FI_MON_EN,
    TOOLS_FI_MON_EI,
    TOOLS_FI_MON_FC,
    TOOLS_FI_POSE_TEMPLATE,
    TOOLS_FI_POSE_MIRROR,
    TOOLS_FI_POSE_X,
    TOOLS_FI_POSE_Y,
    TOOLS_FI_POSE_SIZE,
    TOOLS_FI_COUNT
};

/* Exposed in Live View Quick Float (merges automatically when bound to same hotkey as LUT.S1P!) */
static S1UiItem s_tools_float_items[TOOLS_FI_COUNT] = {
    [TOOLS_FI_SHTO] = {
        .label      = "关机快门帘|Shutter Off",
        .type       = S1_UI_PICKER,
        .flags      = 0u,
        .persist_id = 0u,
        .u.picker   = { &s_shto_mode, k_shto_mode_opts, SHTO_MODE_COUNT, 0, 0, 0, on_shto_mode_chg },
    },
    [TOOLS_FI_TF_EN] = {
        .label      = "陷阱对焦|Trap Focus",
        .type       = S1_UI_TOGGLE,
        .flags      = 0u,
        .persist_id = 0u,
        .u.toggle   = { &s_tf_enabled, on_tf_enabled_chg },
    },
    [TOOLS_FI_TF_SENS] = {
        .label      = "对焦阈值|Focus Thresh",
        .type       = S1_UI_PICKER,
        .flags      = 0u,
        .persist_id = 0u,
        .u.picker   = { &s_tf_sens, 0, TF_PRESET_COUNT, tf_get_sens_count, tf_get_sens_label, 0, on_tf_sens_chg },
    },
    [TOOLS_FI_TF_HUD] = {
        .label      = "焦点指示器|Focus Meter",
        .type       = S1_UI_TOGGLE,
        .flags      = 0u,
        .persist_id = 0u,
        .u.toggle   = { &s_tf_hud_en, on_tf_hud_chg },
    },
    [TOOLS_FI_GD_EN] = {
        .label      = "构图辅助|Guides",
        .type       = S1_UI_TOGGLE,
        .flags      = S1_UI_FLAG_HIDDEN,
        .persist_id = 0u,
        .u.toggle   = { &s_gd_enabled, on_gd_enabled_chg },
    },
    [TOOLS_FI_GD_FRAME] = {
        .label      = "画幅线|Frame",
        .type       = S1_UI_ENUM,
        .flags      = S1_UI_FLAG_HIDDEN,
        .persist_id = 0u,
        .u.enm      = { &s_gd_frame, k_gd_frame_opts, GD_FRAME_COUNT, on_gd_param_chg },
    },
    [TOOLS_FI_GD_GRID] = {
        .label      = "构图网格|Grid",
        .type       = S1_UI_ENUM,
        .flags      = S1_UI_FLAG_HIDDEN,
        .persist_id = 0u,
        .u.enm      = { &s_gd_grid, k_gd_grid_opts, GD_GRID_COUNT, on_gd_param_chg },
    },
    [TOOLS_FI_GD_SAFE] = {
        .label      = "安全区|Safe",
        .type       = S1_UI_ENUM,
        .flags      = S1_UI_FLAG_HIDDEN,
        .persist_id = 0u,
        .u.enm      = { &s_gd_safe, k_gd_safe_opts, GD_SAFE_COUNT, on_gd_param_chg },
    },
    [TOOLS_FI_MON_EN] = {
        .label      = "EI曝光监看|EI Monitor",
        .type       = S1_UI_ENUM,
        .flags      = S1_UI_FLAG_HIDDEN,
        .persist_id = 0u,
        .u.enm      = { &s_mon_flt_mode, k_mon_flt_mode_opts, MON_FLT_MODE_COUNT, on_mon_flt_mode_chg },
    },
    [TOOLS_FI_MON_EI] = {
        .label      = "EI 档位|EI EV",
        .type       = S1_UI_INT,
        .flags      = S1_UI_FLAG_HIDDEN,
        .persist_id = 0u,
        .u.num      = { &s_mon_ei_ev, MON_EI_MIN, MON_EI_MAX, 1, 1, 0, " EV", on_mon_param_chg },
    },
    [TOOLS_FI_MON_FC] = {
        .label      = "伪色|False Col",
        .type       = S1_UI_ENUM,
        .flags      = S1_UI_FLAG_HIDDEN,
        .persist_id = 0u,
        .u.enm      = { &s_mon_fc_mode, k_mon_fc_short_opts, MON_FC_MODE_COUNT, on_mon_param_chg },
    },
    [TOOLS_FI_POSE_TEMPLATE] = POSE_FLOAT_TEMPLATE(S1_UI_FLAG_HIDDEN),
    [TOOLS_FI_POSE_MIRROR] = POSE_MIRROR(S1_UI_FLAG_HIDDEN, 0),
    [TOOLS_FI_POSE_X] = POSE_X(S1_UI_FLAG_HIDDEN, 0),
    [TOOLS_FI_POSE_Y] = POSE_Y(S1_UI_FLAG_HIDDEN, 0),
    [TOOLS_FI_POSE_SIZE] = POSE_SIZE(S1_UI_FLAG_HIDDEN, 0),
};

static void tools_sync_pose_float_visibility(void) {
    for (unsigned i = TOOLS_FI_POSE_TEMPLATE; i <= TOOLS_FI_POSE_SIZE; ++i) {
        s_tools_float_items[i].flags = (s_pose_ready && s_pose_float &&
            (i == TOOLS_FI_POSE_TEMPLATE || s_pose_template || s_pose_custom)) ? 0u : S1_UI_FLAG_HIDDEN;
    }
}

static void tools_sync_guides_float_visibility(void) {
    if (s_gd_float_en) {
        s_tools_float_items[TOOLS_FI_GD_EN].flags &= (uint8_t)~S1_UI_FLAG_HIDDEN;
    } else {
        s_tools_float_items[TOOLS_FI_GD_EN].flags |= S1_UI_FLAG_HIDDEN;
    }
    int show_params = (s_gd_float_en && s_gd_enabled) ? 1 : 0;
    for (uint32_t i = TOOLS_FI_GD_FRAME; i <= TOOLS_FI_GD_SAFE; ++i) {
        if (show_params)
            s_tools_float_items[i].flags &= (uint8_t)~S1_UI_FLAG_HIDDEN;
        else
            s_tools_float_items[i].flags |= S1_UI_FLAG_HIDDEN;
    }
}

static void tools_sync_mon_float_visibility(void) {
    /* EI Monitor and False Color each have their own opt-in Quick Float switch (both default OFF). */
    if (s_mon_float_en)
        s_tools_float_items[TOOLS_FI_MON_EN].flags &= (uint8_t)~S1_UI_FLAG_HIDDEN;
    else
        s_tools_float_items[TOOLS_FI_MON_EN].flags |= S1_UI_FLAG_HIDDEN;

    if (s_mon_float_en && s_mon_enabled)
        s_tools_float_items[TOOLS_FI_MON_EI].flags &= (uint8_t)~S1_UI_FLAG_HIDDEN;
    else
        s_tools_float_items[TOOLS_FI_MON_EI].flags |= S1_UI_FLAG_HIDDEN;

    if (s_mon_fc_float_en)
        s_tools_float_items[TOOLS_FI_MON_FC].flags &= (uint8_t)~S1_UI_FLAG_HIDDEN;
    else
        s_tools_float_items[TOOLS_FI_MON_FC].flags |= S1_UI_FLAG_HIDDEN;
}

static const S1UiPluginDesc s_tools_ui_desc = {
    .tab_title        = "TOOLS",
    .main_items       = s_tools_menu_items,
    .main_count       = (uint16_t)(sizeof(s_tools_menu_items) / sizeof(s_tools_menu_items[0])),
    .float_items      = s_tools_float_items,
    .float_count      = (uint16_t)(sizeof(s_tools_float_items) / sizeof(s_tools_float_items[0])),
    .default_hotkey   = S1_UI_HOTKEY_EXPOSE, /* Same default as LUT.S1P -> merges cleanly when enabled! */
    .default_float_en = 0u,                  /* Default OFF; user enables in TOOLS tab to merge into float */
};

static void tools_set_pose_menu(int enabled) {
    /* A hidden subpage is still visited by the core KV walker. Do not expose
     * its children for persistence or Remote when the render ABI is missing. */
    s_pose_page.count = enabled ? POSE_LEN(s_pose_items) - (s_pose_bar_host ? 0u : 2u) : 0u;
    for (unsigned i = 0; i < s_tools_ui_desc.main_count; ++i) {
        S1UiItem *it = &s_tools_menu_items[i];
        if (it->type == S1_UI_SUBPAGE && it->u.subpage.page == &s_pose_page) {
            it->flags = enabled ? 0u : S1_UI_FLAG_HIDDEN | S1_UI_FLAG_DISABLED;
        } else if (it->type == S1_UI_PICKER && it->persist_id == POSE_KV_SHORTCUT) {
            it->flags = enabled && s_pose_bar_host ? S1_UI_FLAG_PERSIST :
                        S1_UI_FLAG_HIDDEN | S1_UI_FLAG_DISABLED;
        }
    }
}

static void tools_on_deinit(void *ctx, uint32_t reason) {
    (void)ctx;
    pose_deinit();
    mon_on_deinit(reason);
    gd_on_deinit(reason);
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
    gd_reset_defaults();
    mon_reset_defaults();
    pose_reset_session();
    int has_pose = api->deinit_register && S1_SKIN_SDK_HAS(api, ui_set_lv_pose) &&
                   ((const S1UiSkinSdk *)api)->ui_set_lv_pose;
    pose_bar_prepare(has_pose);
    tools_set_pose_menu(has_pose); /* Registration restores canonical pose parameters. */
    tools_sync_pose_float_visibility(); /* Reset stale rows before registering. */
    tf_load_presets_kv();
    if (!api->ui_register_plugin || api->ui_register_plugin(&s_tools_ui_desc) < 0)
        return -2;
    tools_sync_tf_ui_visibility();
    tools_sync_guides_float_visibility();
    tools_sync_mon_float_visibility();

    int deinit_ok = api->deinit_register && api->deinit_register(tools_on_deinit, 0) >= 0;
    s_pose_ready = deinit_ok && has_pose;
    if (s_pose_ready) pose_bar_configure(0);
    tools_set_pose_menu(s_pose_ready);
    tools_sync_pose_float_visibility();

    shto_init();
    shto_boot_sync_from_kv();
    tf_init();
    gd_init();
    mon_init();

    if (api->log_str) api->log_str("TOOLS_PLUGIN_OK");
    return 0;
}
