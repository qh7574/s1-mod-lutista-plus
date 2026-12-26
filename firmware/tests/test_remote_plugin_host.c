/* Exercise the upstream REMOTE descriptor through the UI API only. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "s1_hook.h"
#include "s1_ui_skin.h"
#include "remote_plugin.c"

extern int s1_ui_init(void);
extern void s1_ui_set_loading_owner(int32_t, const char *);

static void log_line(const char *line) { (void)line; }
static int delegate(const S1UiSkinDraw *draw) { (void)draw; return 0; }

int main(void) {
    S1SdkApi api = {
        .abi_major = 2, .abi_minor = 5, .struct_size = sizeof(api),
        .log_str = log_line, .ui_register_plugin = s1_ui_register_plugin
    };
    s1_hook_init(0);
    s1_deinit_init();
    s1_kv_init(0);
    assert(!s1_key_init() && !s1_ui_init());
    s1_ui_set_loading_owner(3, "REMOTE.S1P");
    assert(!plugin_init(&api));
    const S1UiSkinHost *host = ui_skin_host();
    assert(host->module(0, 0) == &G_REMOTE_DESC);
    assert(!strcmp(host->tab_title(0), "REMOTE") && !strcmp(host->tab_file(0), "REMOTE.S1P"));
    assert(host->module(0, 0)->main_count == 5 && host->module(0, 0)->float_count == 2);
    puts("[PASS] test_remote_ui_registration");

    static const S1UiSkinOps skin = {
        .abi_version = S1_UI_SKIN_ABI, .skin_name = "TEST",
        .render_menu = delegate, .render_quick_bar = delegate
    };
    char before[4096], after[4096];
    uint32_t n = s1_ui_export_tree_json(before, sizeof(before));
    assert(n && n < sizeof(before) - 1 && strstr(before, "REMOTE.S1P"));
    s1_ui_set_loading_owner(6, "UI_TEST.S1P");
    assert(!ui_register_skin(6, &skin));
    assert(host->state->plugin_count == 1);
    assert(s1_ui_export_tree_json(after, sizeof(after)) == n && !strcmp(before, after));
    ui_unregister_skin(6);
    assert(s1_ui_export_tree_json(after, sizeof(after)) == n && !strcmp(before, after));
    puts("[PASS] test_remote_ui_tree_unchanged");
    return 0;
}
