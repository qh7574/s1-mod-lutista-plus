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
extern int s1_ui_on_touch(uint16_t, uint16_t, uint16_t, uint16_t);
extern int s1_ui_is_tab_focused(void);
extern const char *s1_ui_get_toast(uint8_t *);
extern void s1_kv_host_set_io(int (*rd)(const char *, uint8_t *, uint32_t, uint32_t *),
                              int (*wr)(const char *, const uint8_t *, uint32_t));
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

/* Exercise the same button packets and touch window as the camera. */
enum { K_RIGHT = 0x02, K_UP = 0x04, K_DOWN = 0x08, K_SET = 0x10, K_BACK = 0x80, K_HALF = 0x100 };
static uint32_t nav_tick;
static unsigned writes, actions, texts, choices;
static int32_t chosen;
static S1UiItem root_rows[4], middle_rows[12], leaf_rows[12];
static S1UiPage leaf = {"Leaf", leaf_rows, 12}, middle = {"Middle", middle_rows, 12};
static S1UiPage replacement = {"Replacement", 0, 0};

static int kv_write(const char *name, const uint8_t *buf, uint32_t n) {
    (void)name; (void)buf; (void)n;
    ++writes;
    return 0;
}

static uint16_t choice_count(void *ctx) { (void)ctx; return choices; }
static int confirm_action(void *ctx) { (void)ctx; ++actions; return 0; }
static void text_done(int yes, const char *value, void *ctx) {
    (void)yes; (void)value; (void)ctx;
    ++texts;
}

static void menu_key_packet(unsigned mask, unsigned remaining) {
    uint32_t pkt[22] = {mask, mask};
    uint8_t scope = ui_skin_host()->state->mode == S1_UI_MODE_MENU ? S1_KEY_SCOPE_MENU : S1_KEY_SCOPE_LIVEVIEW;
    s1_key_process_packet_ex(pkt, ++nav_tick, scope, 1);
    assert(pkt[1] == remaining);
    memset(pkt, 0, sizeof(pkt));
    pkt[3] = mask;
    s1_key_process_packet_ex(pkt, ++nav_tick, scope, 1);
}

static void menu_row(uint8_t tab, uint8_t depth, const S1UiItem *selected) {
    const S1UiRuntimeState *state = ui_skin_host()->state;
    assert(state->mode == S1_UI_MODE_MENU && state->active_tab == tab && state->nav_depth == depth);
    const S1UiItem *rows[UI_CAP];
    unsigned n = ui_skin_host()->items(rows, UI_CAP), cursor = ui_skin_host()->cursor();
    assert(cursor < n && rows[cursor] == selected);
}

static void init_stock_skin_selected(const S1UiSkinSdk *api) {
    S1KvHandle core_kv = s1_kv_open_internal(S1_KV_SYS_MOD_NAME, 1u);
    assert(core_kv >= 0 && s1_kv_set_i32(core_kv, "_ui_look", 0) == S1_KV_OK);
    s1_ui_set_loading_owner(6, "UI_STOCK.S1P");
    assert(!plugin_init(&api->base));
    assert(ui_layout_skin());
}

static void test_menu_position(const S1UiSkinSdk *api, int stock) {
    static S1UiItem unlock_rows[8];
    static const S1UiPluginDesc unlock = {
        .tab_title = "UNLOCK", .main_items = unlock_rows, .main_count = 8,
    };
    static const S1UiPluginDesc tools = {
        .tab_title = "TOOLS", .main_items = root_rows, .main_count = 4,
    };
    root_rows[2] = (S1UiItem){.type = S1_UI_SUBPAGE, .label = "Middle", .u.subpage = {&middle, 0}};
    middle_rows[9] = (S1UiItem){.type = S1_UI_SUBPAGE, .label = "Leaf", .u.subpage = {&leaf, 0}};
    leaf_rows[9] = (S1UiItem){.type = S1_UI_PICKER, .label = "List",
        .u.picker = {.val = &chosen, .get_count = choice_count}};
    leaf_rows[10] = (S1UiItem){.type = S1_UI_ACTION, .label = "Confirm",
        .flags = S1_UI_FLAG_CONFIRM, .u.action = {0, confirm_action, 0}};
    choices = 16;
    chosen = 15;
    leaf.count = 12;
    s1_kv_host_set_io(0, kv_write);
    s1_kv_init(0);
    assert(!s1_key_init() && !s1_ui_init());
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(s1_ui_register_plugin(&desc) == 0);
    s1_ui_set_loading_owner(1, "UNLOCK.S1P");
    assert(s1_ui_register_plugin(&unlock) == 1);
    s1_ui_set_loading_owner(2, "TOOLS.S1P");
    assert(s1_ui_register_plugin(&tools) == 2);
    s1_ui_set_loading_owner(3, "REMOTE.S1P");
    assert(s1_ui_register_plugin(&tools) == 3);
    s1_ui_set_loading_owner(4, "BACKUP.S1P");
    assert(s1_ui_register_plugin(&tools) == 4);
    if (stock) {
        init_stock_skin_selected(api);
    }
    s1_ui_open_menu();
    assert(ui_skin_host()->state->plugin_count + 1 == 6 && s1_ui_is_tab_focused());
    menu_key_packet(K_RIGHT, 0);
    if (stock) {
        menu_key_packet(K_SET, 0);
        menu_key_packet(K_SET, 0);
        menu_key_packet(K_DOWN, 0);
        menu_row(1, 0, &unlock_rows[1]);
        s1_ui_close();
        unlock_rows[1].flags = S1_UI_FLAG_DISABLED;
        s1_ui_open_menu();
        menu_row(1, 0, &unlock_rows[0]); /* keep Video even though Cards has a closer flat row */
        assert(s_group[1] == VIDEO);
        menu_key_packet(K_BACK, 0);
        menu_key_packet(K_BACK, 0);
        unlock_rows[1].flags = 0;
    }
    menu_key_packet(K_RIGHT, 0);
    if (stock) {
        menu_key_packet(K_SET, 0);
        menu_key_packet(K_DOWN, 0);
        menu_key_packet(K_HALF, K_HALF);
        s1_ui_open_menu();
        assert(s_focus == UI_GROUP && s_group[2] == FOCUS);
        menu_key_packet(K_SET, 0);
    } else {
        for (int i = 0; i < 3; ++i) menu_key_packet(K_DOWN, 0);
    }
    menu_row(2, 0, &root_rows[2]);
    menu_key_packet(K_SET, 0);
    for (int i = 0; i < 3; ++i) menu_key_packet(K_UP, 0);
    menu_key_packet(K_SET, 0);
    for (int i = 0; i < 3; ++i) menu_key_packet(K_UP, 0);
    menu_row(2, 2, &leaf_rows[9]);
    menu_key_packet(K_SET, 0);
    uint16_t cursor = 0;
    assert(ui_skin_host()->picker(&cursor) == &leaf_rows[9] && cursor == 15);
    menu_key_packet(K_UP, 0);
    unsigned old_writes = writes;
    menu_key_packet(K_HALF, K_HALF);
    assert(ui_skin_host()->state->mode == S1_UI_MODE_CLOSED && writes == old_writes);
    nav_tick += 100;
    open_bar(nav_tick);
    nav_tick += 100;
    menu_key_packet(K_DOWN, 0);
    unsigned first_save = s1_kv_get_state()->active_slot == 0u;
    menu_key_packet(K_BACK, 0);
    /* First save can now occur at explicit BACK, never on the prior HALF. */
    assert(writes == old_writes + first_save);
    old_writes = writes;
    choices = 12;
    middle_rows[0].flags = leaf_rows[0].flags = S1_UI_FLAG_HIDDEN;
    s1_ui_open_menu();
    menu_row(2, 2, &leaf_rows[9]);
    assert(ui_skin_host()->cursor() == 8); /* same row, not the old flat index */
    assert(ui_skin_host()->picker(&cursor) == &leaf_rows[9] && cursor == 11 && chosen == 15);
    /* Tap the first visible choice of the recentered (7 or 8 row) window. */
    assert(s1_ui_on_touch(325, 81, 1, 0) && s1_ui_on_touch(325, 81, 2, 0));
    assert(!ui_skin_host()->picker(0) && chosen == (stock ? 4 : 5));
    assert(writes == old_writes);

    menu_key_packet(K_SET, 0);
    s1_ui_close();
    choices = 0;
    s1_ui_open_menu();
    menu_row(2, 2, &leaf_rows[9]);
    assert(!ui_skin_host()->picker(0));
    choices = 12;
    menu_key_packet(K_SET, 0);
    s1_ui_close();
    leaf_rows[9].flags = S1_UI_FLAG_DISABLED;
    s1_ui_open_menu();
    menu_row(2, 2, &leaf_rows[10]);
    assert(!ui_skin_host()->picker(0));

    menu_key_packet(K_SET, 0);
    assert(ui_skin_host()->confirming(&leaf_rows[10]) && !actions);
    menu_key_packet(K_HALF, K_HALF);
    s1_ui_open_menu();
    menu_row(2, 2, &leaf_rows[10]);
    assert(!ui_skin_host()->confirming(&leaf_rows[10]) && !s1_ui_get_toast(0));
    menu_key_packet(K_SET, 0);
    assert(!actions);
    assert(!s1_ui_open_text_input("Name", "INPUT", 15, text_done, 0));
    menu_key_packet(K_HALF, K_HALF);
    leaf.count = 10; /* old row is gone, and its nearest predecessor is disabled */
    s1_ui_open_menu();
    menu_row(2, 2, &leaf_rows[8]);
    assert(!texts && !ui_skin_host()->text_input(0, 0, 0, 0, 0) && !ui_skin_host()->picker(0));

    if (stock) {
        s1_ui_close();
        s1_deinit_run_owner(6, S1_DEINIT_ROLLBACK);
        assert(!ui_active_skin());
        s1_ui_open_menu();
        menu_row(2, 2, &leaf_rows[8]);
        /* Re-register on the live built-in page, not a fresh tab. */
        assert(!plugin_init(&api->base));
        UiMenu projection;
        ui_project(&projection);
        assert(projection.parent == &middle_rows[9] && *anchor() == &leaf_rows[8]);
    }
    menu_key_packet(K_BACK, 0);
    menu_row(2, 1, &middle_rows[9]);
    menu_key_packet(K_SET, 0);
    s1_ui_close();
    middle_rows[9].u.subpage.page = &replacement;
    s1_ui_open_menu();
    menu_row(2, 1, &middle_rows[9]); /* never resume the replacement page */
    middle_rows[9].u.subpage.page = &leaf;
    menu_key_packet(K_SET, 0);
    s1_ui_close();
    middle_rows[9].flags = S1_UI_FLAG_DISABLED;
    s1_ui_open_menu();
    menu_row(2, 1, &middle_rows[10]);
    s1_ui_close();
    root_rows[2].flags = S1_UI_FLAG_HIDDEN;
    s1_ui_open_menu();
    menu_row(2, 0, &root_rows[3]);
    s1_ui_close();

    assert(!s1_key_init() && !s1_ui_init() && !ui_active_skin());
    s1_ui_open_menu();
    assert(s1_ui_is_tab_focused() && !ui_skin_host()->state->active_tab && !ui_skin_host()->state->nav_depth &&
           !ui_skin_host()->cursor() && !ui_skin_host()->picker(0));
    s1_ui_close();
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(s1_ui_register_plugin(&desc) == 0);
    s1_ui_open_menu();
    assert(ui_skin_host()->state->active_tab == 1 && !strcmp(ui_skin_host()->tab_title(1), "CORE"));
    s1_ui_close();
    middle_rows[0].flags = leaf_rows[0].flags = root_rows[2].flags = 0;
    puts(stock ? "[PASS] test_menu_position_stock" : "[PASS] test_menu_position_builtin");
}

static void test_layout_switch(const S1UiSkinSdk *api) {
    const S1UiSkinHost *ui = ui_skin_host();
    s1_kv_host_set_io(0, 0);
    s1_kv_init(0);
    assert(!s1_key_init() && !s1_ui_init());
    assert(ui->module(0, 0)->main_count == 5);
    s1_ui_set_loading_owner(6, "UI_STOCK.S1P");
    assert(!plugin_init(&api->base));
    /* Default layout is Cine Rail (cyan UI) even when UI_STOCK.S1P is loaded! */
    assert(ui->module(0, 0)->main_count == 6 && ui_active_skin() && !ui_layout_skin());
    const S1UiItem *layout = &ui->module(0, 0)->main_items[5];
    assert(layout->type == S1_UI_ENUM && *layout->u.enm.val == 1);
    s1_ui_open_menu();
    {
        /* In Cine Rail (default layout), Menu layout sits right below Flush KV Config Now (row 2). */
        extern uint16_t s1_ui_get_active_items(const S1UiItem **out_ptrs, uint16_t max_ptrs);
        const S1UiItem *items[8];
        assert(s1_ui_get_active_items(items, 8) == 6 && items[2] == layout);
    }
    assert(plugin_init(&api->base) < 0); /* Bypassed skin is still registered. */
    ui->commit(layout, 0);
    assert(*layout->u.enm.val == 0 && !ui_layout_skin());
    s1_ui_close();
    s1_ui_open_menu();
    assert(ui_active_skin() && ui_layout_skin() && ui->module(0, 0)->main_count == 6);
    ui->commit(layout, 1);
    assert(*layout->u.enm.val == 1 && ui_layout_skin());
    s1_ui_close();
    s1_ui_open_menu();
    assert(ui_active_skin() && !ui_layout_skin());
    s1_ui_close();
    ui_unregister_skin(6);
    assert(!ui_layout_skin() && ui->module(0, 0)->main_count == 5);
    puts("[PASS] test_layout_switch");
}

static void test_float_settings_entry(const S1UiSkinSdk *api, int stock) {
    const S1UiSkinHost *ui = ui_skin_host();
    s1_kv_host_set_io(0, 0);
    s1_kv_init(0);
    assert(!s1_key_init() && !s1_ui_init());
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(!s1_ui_register_plugin(&desc));
    if (stock) {
        init_stock_skin_selected(api);
    }
    const S1UiItem *global = ui->module(1, 0)->main_items;
    assert(ui->state->global_float_en && *global->u.toggle.val);
    s1_ui_open_menu();
    menu_key_packet(K_RIGHT, 0);
    if (stock) {
        menu_key_packet(K_SET, 0); /* Configuration group */
        menu_key_packet(K_SET, 0); /* Global switch row */
    } else {
        menu_key_packet(K_DOWN, 0);
    }
    menu_row(1, 0, global);
    menu_key_packet(K_SET, 0);
    assert(!ui->state->global_float_en);
    if (stock) {
        menu_key_packet(K_BACK, 0);
        menu_key_packet(K_BACK, 0);
    } else {
        menu_key_packet(K_UP, 0);
    }
    menu_key_packet(K_RIGHT, 0); /* Wrap CORE -> LUT */
    const S1UiItem *rows[UI_CAP];
    unsigned n = ui->items(rows, UI_CAP);
    /* Plugin tabs stay decoupled: only local float enable + hotkey (no CORE master injected) */
    assert(n == 3 && rows[n - 2] != global);
    if (stock) {
        menu_key_packet(K_SET, 0);
        menu_key_packet(K_DOWN, 0);
        UiMenu quick;
        ui_project(&quick);
        assert(quick.groups[quick.group] == QUICK && quick.count == 2);
        for (unsigned i = 0; i < 2; ++i) assert(quick.items[i] == rows[n - 2 + i]);
        menu_key_packet(K_SET, 0);
    } else {
        menu_key_packet(K_DOWN, 0);
        menu_key_packet(K_DOWN, 0);
    }
    menu_row(0, 0, rows[n - 2]);
    menu_key_packet(K_SET, 0); /* Local OFF */
    menu_key_packet(K_SET, 0); /* Local ON, but blocked globally -> guides user to CORE tab */
    uint8_t kind = 0;
    const char *toast = s1_ui_get_toast(&kind);
    assert(toast && strstr(toast, "CORE") && kind == S1_UI_TOAST_WARN);
    /* Re-init with fresh KV after turning global OFF must default back to ON */
    s1_ui_close();
    s1_kv_init(0);
    assert(!s1_key_init() && !s1_ui_init());
    assert(ui->state->global_float_en && *global->u.toggle.val);
    puts(stock ? "[PASS] test_float_settings_entry_stock" :
                 "[PASS] test_float_settings_entry_builtin");
}

static void test_float_position(const S1UiSkinSdk *api, int stock) {
    static int32_t f_en = 1, f_mode = 0, f_str = 50, f_grain = 20;
    static const char *const k_modes[2] = { "Free", "Film" };
    static S1UiItem f_items[4];
    f_items[0] = (S1UiItem){ .type = S1_UI_TOGGLE, .label = "LUT", .u.toggle = { &f_en, 0 } };
    f_items[1] = (S1UiItem){ .type = S1_UI_ENUM,   .label = "Mode", .u.enm = { &f_mode, k_modes, 2u, 0 } };
    f_items[2] = (S1UiItem){ .type = S1_UI_INT,    .label = "Str",  .u.num = { &f_str, 0, 100, 5, 4, 0, "%", 0 } };
    f_items[3] = (S1UiItem){ .type = S1_UI_INT,    .label = "Grain",.u.num = { &f_grain, 0, 100, 5, 4, 0, "%", 0 } };
    static const S1UiPluginDesc f_desc = {
        .tab_title = "LUT", .main_items = f_items, .main_count = 4,
        .float_items = f_items, .float_count = 4,
        .default_float_en = 1, .default_hotkey = S1_UI_HOTKEY_FN1
    };

    const S1UiSkinHost *ui = ui_skin_host();
    s1_kv_host_set_io(0, 0);
    s1_kv_init(0);
    assert(!s1_key_init() && !s1_ui_init());
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(!s1_ui_register_plugin(&f_desc));
    if (stock) {
        init_stock_skin_selected(api);
    }

    const S1UiItem *rows[UI_CAP];
    /* 1. Open Float -> move to Str (index 2) -> enter Row 2 -> close via BACK -> reopen */
    nav_tick = 500u;
    open_bar(nav_tick); nav_tick += 60u;
    assert(ui->cursor() == 0u && !ui->row2());
    menu_key_packet(K_RIGHT, 0);
    menu_key_packet(K_RIGHT, 0);
    menu_key_packet(K_DOWN, 0);
    assert(ui->cursor() == 2u && ui->row2());
    menu_key_packet(K_BACK, 0);
    assert(ui->state->mode == S1_UI_MODE_CLOSED);

    open_bar(nav_tick); nav_tick += 60u;
    assert(ui->items(rows, UI_CAP) == 4u && ui->cursor() == 2u && rows[2] == &f_items[2] && ui->row2());

    /* 2. Close via half-shutter, visit Main Menu, then reopen Float -> still on Str in Row 2! */
    menu_key_packet(K_HALF, K_HALF);
    assert(ui->state->mode == S1_UI_MODE_CLOSED);
    s1_ui_open_menu();
    s1_ui_close();
    open_bar(nav_tick); nav_tick += 60u;
    assert(ui->cursor() == 2u && ui->row2());
    menu_key_packet(K_BACK, 0);

    /* 3. Hide an earlier item (Mode) -> Str shifts from index 2 to 1, pointer memory tracks Str + Row 2! */
    f_items[1].flags |= S1_UI_FLAG_HIDDEN;
    open_bar(nav_tick); nav_tick += 60u;
    assert(ui->items(rows, UI_CAP) == 3u && ui->cursor() == 1u && rows[1] == &f_items[2] && ui->row2());
    menu_key_packet(K_BACK, 0);

    /* 4. Hide the remembered item itself (Str) -> fallback to nearest enabled item & reset Row 2 to 0! */
    f_items[2].flags |= S1_UI_FLAG_HIDDEN;
    open_bar(nav_tick); nav_tick += 60u;
    assert(ui->items(rows, UI_CAP) == 2u && ui->cursor() == 1u && rows[1] == &f_items[3] && !ui->row2());
    menu_key_packet(K_BACK, 0);

    puts(stock ? "[PASS] test_float_position_stock" :
                 "[PASS] test_float_position_builtin");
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
    init_stock_skin_selected(&api);
    open_bar(200);
    press_set(250);
    assert(host->state->mode == S1_UI_MODE_CLOSED && !host->state->open_menu_cnt);
    puts("[PASS] test_skin_builtin_vs_stock_menu_set");

    s1_deinit_run_all(S1_DEINIT_POWER_OFF);
    assert(!ui_active_skin());
    assert(!s1_ui_init() && !ui_active_skin());
    puts("[PASS] test_skin_dram_sleep_and_wake");

    /* New skin may still be loaded by an ABI-1 host without the tail. */
    incomplete = *ui_skin_host();
    incomplete.struct_size = offsetof(S1UiSkinHost, menu_path);
    incomplete.menu_path = 0;
    api.ui_skin_host = partial;
    assert(!plugin_init(&api.base));
    ui_unregister_skin(6);
    api.ui_skin_host = ui_skin_host;
    test_menu_position(&api, 0);
    test_menu_position(&api, 1);
    test_layout_switch(&api);
    test_float_settings_entry(&api, 0);
    test_float_settings_entry(&api, 1);
    test_float_position(&api, 0);
    test_float_position(&api, 1);
    return 0;
}
