/* Host lifecycle and key tests use the actual SDK registration boundary. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>
#include "s1_ui_skin.h"
#include "s1_hook.h"
#include "ui_stock_plugin.c"

extern int s1_ui_init(void);
extern void s1_ui_set_loading_owner(int32_t, const char *);
static int32_t enabled = 1;
static const S1UiItem items[] = {
    {.type = S1_UI_TOGGLE, .label = "LUT", .u.toggle = {&enabled, 0}}
};
static const S1UiPluginDesc desc = {
    .tab_title = "LUT", .main_items = items, .main_count = 1,
    .float_items = items, .float_count = 1,
    .default_float_en = 1, .default_hotkey = S1_UI_HOTKEY_FN1
};

static S1UiSkinHost incomplete;
static const S1UiSkinHost *partial(void) { return &incomplete; }

static void open_bar(uint32_t tick) {
    uint32_t pkt[22] = {0x80000, 0x80000};
    s1_key_process_packet(pkt, tick, S1_KEY_SCOPE_LIVEVIEW);
    pkt[0] = 0x80000;
    pkt[1] = 0;
    s1_key_process_packet(pkt, tick + 42, S1_KEY_SCOPE_LIVEVIEW);
    assert(host->state->mode == S1_UI_MODE_FLOAT);
}

static void press_set(uint32_t tick) {
    uint32_t pkt[22] = {0x10, 0x10};
    s1_key_process_packet(pkt, tick, S1_KEY_SCOPE_LIVEVIEW);
    assert(!pkt[1] && enabled == 1);
}

int main(void) {
    s1_hook_init(0);
    s1_kv_init(0);
    s1_deinit_init();
    assert(!s1_key_init() && !s1_ui_init());
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(!s1_ui_register_plugin(&desc));
    S1UiSkinSdk api = {
        .base = {.abi_major = 2, .abi_minor = 5, .struct_size = sizeof(S1SdkApi)},
        .ui_register_skin = ui_register_skin, .ui_skin_host = ui_skin_host
    };
    assert(!ui_active_skin());
    s1_ui_set_loading_owner(6, "UI_STOCK.S1P");
    assert(plugin_init(0) < 0 && plugin_init(&api.base) < 0);
    api.base.struct_size = sizeof(api);
    api.base.abi_minor = 4;
    assert(plugin_init(&api.base) < 0);
    api.base.abi_minor = 5;
    api.ui_skin_host = partial;
    incomplete = *ui_skin_host();
    incomplete.abi_version++;
    assert(plugin_init(&api.base) < 0);
    incomplete = *ui_skin_host();
    incomplete.struct_size = offsetof(S1UiSkinHost, close);
    assert(plugin_init(&api.base) < 0);
    incomplete = *ui_skin_host();
    incomplete.adjust = 0;
    assert(plugin_init(&api.base) < 0);
    api.ui_skin_host = ui_skin_host;
    puts("[PASS] test_skin_short_sdk_and_null_helpers");

    S1UiSkinOps ops = stock_ops;
    assert(ui_register_skin(6, 0) < 0);
    assert(ui_register_skin(5, &ops) < 0);
    ops.abi_version++;
    assert(ui_register_skin(6, &ops) < 0);
    ops = stock_ops;
    ops.skin_name = "";
    assert(ui_register_skin(6, &ops) < 0);
    ops.skin_name = "01234567890123456789012345678901";
    assert(ui_register_skin(6, &ops) < 0);
    ops = stock_ops;
    ops.render_menu = 0;
    assert(ui_register_skin(6, &ops) < 0);
    ops = stock_ops;
    ops.render_quick_bar = 0;
    assert(ui_register_skin(6, &ops) < 0);
    assert(!ui_active_skin());
    puts("[PASS] test_skin_reject_invalid_ops");

    assert(!plugin_init(&api.base));
    assert(plugin_init(&api.base) < 0);
    S1UiSkinDraw empty = {0};
    assert(!ui_active_skin()->render_menu(0) && !ui_active_skin()->render_quick_bar(&empty));
    ui_unregister_skin(5);
    assert(ui_active_skin() && !strcmp(ui_active_skin()->skin_name, "UI_STOCK"));
    s1_deinit_run_owner(6, S1_DEINIT_ROLLBACK);
    assert(!ui_active_skin());
    puts("[PASS] test_skin_owner_and_init_rollback");

    open_bar(100);
    press_set(150);
    assert(host->state->mode == S1_UI_MODE_FLOAT && host->row2());
    s1_ui_close();
    assert(!plugin_init(&api.base));
    open_bar(200);
    press_set(250);
    assert(host->state->mode == S1_UI_MODE_CLOSED && !host->state->open_menu_cnt);
    puts("[PASS] test_skin_builtin_vs_stock_menu_set");

    s1_deinit_run_all(S1_DEINIT_POWER_OFF);
    assert(!ui_active_skin());
    assert(!s1_ui_init() && !ui_active_skin());
    puts("[PASS] test_skin_dram_sleep_and_wake");
    return 0;
}
