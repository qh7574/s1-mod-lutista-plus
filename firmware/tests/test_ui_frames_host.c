/* Build as separate translation units to keep each module's own descriptor
 * tables and callbacks. No device initialization is used for the previews. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "s1_ui_layout.h"

#if defined(FRAME_TOOLS)
#define main tools_host_main
#define plugin_init tools_host_init
#include "test_tools_plugin_host.c"
const S1UiPluginDesc *frame_tools(void) {
    reset_hw();
    s_shto_fp_ok = shto_verify_fingerprints();
    s_tf_custom_cnt = 1;
    s_tf_sens = TF_PRESET_COUNT;
    tools_sync_tf_ui_visibility();
    return &s_tools_ui_desc;
}
#elif defined(FRAME_UNLOCK)
#define main unlock_host_main
#define plugin_init unlock_host_init
#include "test_unlock_plugin_host.c"
const S1UiPluginDesc *frame_unlock(void) { return &s_unlock_ui_desc; }
#elif defined(FRAME_BACKUP)
#define plugin_init backup_host_init
#include "backup_plugin.c"
#undef plugin_init
#define plugin_init remote_host_init
#define g_api remote_api
#include "remote_plugin.c"
const S1UiPluginDesc *frame_remote(void) { return &G_REMOTE_DESC; }
int export_count;
static int count_action(void *ctx) {
    (void)ctx;
    ++export_count;
    return 0;
}
static void display_state(char *buf, uint32_t n) { snprintf(buf, n, "STOCK"); }
const S1UiPluginDesc *frame_backup(void) {
    static S1UiPluginDesc d;
    static S1UiItem rows[3];
    d = G_BAK_DESC;
    memcpy(rows, G_BAK_ITEMS, sizeof(rows));
    rows[0].u.action.on_trigger = count_action;
    rows[2].u.info.fmt_value = display_state;
    d.main_items = rows;
    return &d;
}
#else
#define main lut_host_main
#include "test_lut_plugin_host.c"
#undef main
#define S1_UI_FRAMES
#include "s1_ui_mgr.c"
#include "s1_ui_render.c"
#define plugin_init stock_init
#include "ui_stock_plugin.c"
#undef plugin_init

extern const S1UiPluginDesc *frame_tools(void), *frame_unlock(void), *frame_backup(void);
extern int export_count;
extern const S1UiPluginDesc *frame_remote(void);
static S1UiSkinSdk sdk;
static S1LutHeapMem memory;
static unsigned opens, tick = 100, writes;
static int32_t no_file(void *h, const char *name, uint32_t disp, uint32_t mode) {
    (void)h;
    (void)name;
    (void)disp;
    (void)mode;
    ++opens;
    return -1;
}
static int write_kv(const char *name, const uint8_t *buf, uint32_t n) {
    ++writes;
    return kv_wr(name, buf, n);
}

static void setup(int builtin) {
    static const char *const titles[] = {"Neutral 01",  "Warm Print", "Coastal Blue", "Portra Soft",
                                         "Silver Mist", "Amber Dusk", "Deep Forest",  "Cine Contrast",
                                         "Mono HC",     "Daylight"};
    s1_hook_init(0);
    s1_deinit_init();
    assert(s1_sched_init() == 0);
    s1_heap_init();
    s1_photo_test_reset();
    s1_kv_host_set_io(kv_rd, write_kv);
    s1_kv_init(0);
    assert(!s1_key_init() && !s1_ui_init());
    sdk.base = build_host_api();
    sdk.base.vfs_open64 = no_file;
    sdk.base.fs_dir_list = NULL;
    sdk.base.fs_file_exists = NULL;
    sdk.base.hook_bl = NULL;
    sdk.base.photo_register = NULL;
    s1_kv_set_loading_owner("LUT.S1P");
    s1_ui_set_loading_owner(0, "LUT.S1P");
    assert(plugin_init(&sdk.base) == 0);
    s_mem = &memory;
    s_cat_cnt = sizeof(titles) / sizeof(*titles);
    for (unsigned i = 0; i < LUT_MAX_CATALOG; ++i) {
        S1LutCatalogEntry *e = &memory.catalog[i];
        snprintf(e->fname, sizeof(e->fname), "TEST%03u.S1L", i + 1);
        if (i < s_cat_cnt) strcpy(e->title, titles[i]);
    }
    s_film_cnt = 1;
    strcpy(memory.films[0].title, "Portra 400");
    s_film_idx = 1;
    s_film_str = 85;
    s_enabled = s_defer_mode_en = 1;
    s_host_bake_tick_step = 0;
    s_host_bake_tick_ms = 5000;
    s_free_l1_idx = 3;
    strcpy(s_free_l1_name, memory.catalog[2].fname);
    s_free_str1 = 75;
    s_free_style = S1_STYLE_NAT;
    s_preset_cnt = s_preset_idx = 1;
    strcpy(s_presets[0].name, "DUSK");
    s_presets[0].str1 = 95;
    sync_edit_and_float_mirrors();
    sync_ui_visibility();
    s1_ui_set_loading_owner(1, "UNLOCK.S1P");
    assert(s1_ui_register_plugin(frame_unlock()) == 1);
    s1_ui_set_loading_owner(2, "TOOLS.S1P");
    assert(s1_ui_register_plugin(frame_tools()) == 2);
    if (builtin) {
        s1_ui_set_loading_owner(3, "REMOTE.S1P");
        assert(s1_ui_register_plugin(frame_remote()) == 3);
    }
    s1_ui_set_loading_owner(4, "BACKUP.S1P");
    assert(s1_ui_register_plugin(frame_backup()) == 3 + builtin);
    sdk.base.abi_minor = 5;
    sdk.base.struct_size = sizeof(sdk);
    sdk.ui_skin_host = ui_skin_host;
    sdk.ui_register_skin = ui_register_skin;
    if (!builtin) {
        s1_ui_set_loading_owner(6, "UI_STOCK.S1P");
        assert(stock_init(&sdk.base) == 0);
        assert(ui_active_skin() && !strcmp(ui_active_skin()->skin_name, "UI_STOCK"));
    }
    s1_ui_set_loading_owner(-1, 0);
    s_next_swap_main = s_next_swap_alt = host_swap;
    memset(&vg, 0x37, sizeof(vg));
    FW_VG_SETI(VG_MATRIX_MODE, VG_MATRIX_IMAGE_U2S);
}

static void frame(const char *name) {
    unsigned before = host_swaps, io = opens, menu = s_ui.open_menu_cnt;
    unsigned char saved[sizeof(vg)];
    memcpy(saved, &vg, sizeof(vg));
    host_calls = 0;
    printf("@ %s %d %d %d %d %d %u %u %u %u %u %u\n", name, host_mode, host_bank, s_ui.mode, s_ui.active_tab,
           s_focus, s_group[s_ui.active_tab], s1_ui_get_active_cursor(), s_ui.nav_depth, tick, opens, writes);
    assert((before % 2 ? hook_swap_alt : hook_swap_main)(3, 7) == 42);
    assert(before + 1 == host_swaps && !memcmp(saved, &vg, sizeof(vg)));
    assert(!host_string && opens == io && menu == s_ui.open_menu_cnt);
    printf("= %u\n", host_calls);
}

static unsigned packet(unsigned bank, unsigned event, unsigned mask, int hw) {
    uint32_t pkt[22] = {0};
    pkt[bank * 4 + event] = mask;
    if (event == 1 || event == 2) pkt[bank * 4] = mask;
    s1_key_process_packet_ex(pkt, ++tick,
                             s_ui.mode == S1_UI_MODE_MENU ? S1_KEY_SCOPE_MENU : S1_KEY_SCOPE_LIVEVIEW, hw);
    return pkt[bank * 4 + event];
}
static void key(unsigned mask) { assert(!packet(0, 1, mask, 1)); }
static void dial(unsigned mask) { assert(!packet(1, 1, mask, 1)); }
static void touch(int x, int y, int phase, int consume) {
    assert(s1_ui_on_touch((x * 640 + 512) / 1024, (y * 480 + 341) / 682, phase, 0) == consume);
}
static void tap(int x, int y) {
    touch(x, y, 1, 1);
    touch(x, y, 2, 1);
}
static void open_bar(unsigned mask) {
    assert(s_ui.mode == S1_UI_MODE_CLOSED);
    assert(!packet(0, 1, mask, 1));
    tick += 38;
    packet(0, 0, mask, 1);
    assert(s_ui.mode == S1_UI_MODE_CLOSED);
    packet(0, 0, mask, 1);
    assert(s_ui.mode == S1_UI_MODE_FLOAT);
    packet(0, 3, mask, 1);
}
static void close_set(unsigned bank, int hw) {
    unsigned menu = s_ui.open_menu_cnt, old_writes = writes;
    int enabled = s_enabled, strength = s_flt_str1, idx = s_free_l1_idx;
    assert(s_ui.mode == S1_UI_MODE_FLOAT);
    ui_on_online_manual_open(0, 0);
    assert(s_ui.mode == S1_UI_MODE_FLOAT && s_ui.open_menu_cnt == menu);
    assert(!packet(bank, 1, 0x10, hw));
    assert(s_ui.mode == S1_UI_MODE_CLOSED && s_ui.open_menu_cnt == menu);
    assert(s_enabled == enabled && s_flt_str1 == strength && s_free_l1_idx == idx);
    assert(!s_defer_apply && writes <= old_writes + 1);
    unsigned confirmed = writes;
    if (hw) assert(!packet(bank, 3, 0x10, 0));
    assert(!packet(bank, 2, 0x10, hw));
    assert(!packet(bank, 3, 0x10, hw));
    assert(packet(bank, 1, 0x10, hw) == 0x10);
    assert(s_ui.mode == S1_UI_MODE_CLOSED && s_ui.open_menu_cnt == menu && writes == confirmed);
}

static void preview(void) {
    ui_on_online_manual_open(0, 0);
    ui_on_online_manual_open(0, 0);  /* Ignore duplicate entry while already open. */
    assert(s_ui.open_menu_cnt == 1 && s_focus == UI_MODULE);
    host_w = 0;
    frame("invalid");
    assert(!host_calls);
    host_w = 1600;
    frame("tab1");
    unsigned paints = host_paints;
    frame("again");
    assert(host_paints == paints);
    ++host_ctx;
    host_w = UI_W;
    host_h = UI_H;
    frame("native");
    assert(host_paints == paints + 2);
    host_w = 1600;
    host_h = 1200;
    host_mode = 1;
    frame("evf");
    host_mode = 12;
    frame("half");
    host_mode = 0;
    key(8);
    frame("tab2");
    key(8);
    frame("tab3");
    key(8);
    frame("tab4");
    key(8);
    frame("tab5");
    key(8);
    key(0x10);
    assert(s_focus == UI_GROUP);
    frame("tier2");
    key(2);
    assert(s_focus == UI_ITEM && *anchor() == &s_main_items[MI_ENABLE]);
    frame("tier3");
    key(0x80);
    assert(s_focus == UI_GROUP);
    key(8);
    frame("group");
    key(2);
    key(8);
    assert(s_focus == UI_ITEM && *anchor() == &s_main_items[MI_FREE_S1]);
    frame("expanded");
    tap(840, 179);
    assert(s_free_str1 == 70);
    touch(750, 179, 1, 1);
    touch(950, 179, 3, 1);
    touch(950, 179, 2, 1);
    assert(s_free_str1 == 100);
    tap(848, 179);
    assert(s_free_str1 == 75);
    tap(520, 97);
    assert(s_picker_item == &s_main_items[MI_FREE_L1]);
    tick += 77;
    key(8);
    frame("picker");
    assert(s_picker_cursor == 4 && s_free_l1_idx == 3);
    key(1);
    assert(!s_picker_item && s_free_l1_idx == 3);
    dial(0x4000);
    assert(s_focus == UI_GROUP);
    key(0x2000);
    assert(s_focus == UI_MODULE);
    key(0x80);
    assert(s_ui.mode == S1_UI_MODE_CLOSED);
    tick += 100;
    open_bar(0x80000);
    dial(2);
    dial(2);
    frame("normal");
    touch(620, 200, 1, 0);
    touch(160, 330, 2, 0);
    touch(210, 475, 1, 0);
    touch(210, 475, 2, 0);
    unsigned io = opens;
    key(8);
    key(2);
    dial(8);
    key(0x08000000);
    assert(s_free_l1_idx == 6 && s_defer_apply && opens == io);
    tap(378, 96);
    frame("favorite");
    key(0x40);
    frame("peek");
    assert(!host_calls);
    key(0x40);
    frame("restored");
    dial(2);
    assert(*s_float_items[FI_STR1].u.num.val == 75);
    touch(64, 332, 1, 1);
    assert(s_flt_str1 == 0);
    touch(430, 332, 3, 1);
    assert(s_flt_str1 == 100);
    touch(299, 332, 2, 1);
    assert(s_flt_str1 == 65 && opens == io);
    frame("intensity");
    close_set(0, 1);
    assert(!s_stars[0]);
    tick += 100;
    packet(0, 1, 0x400, 1);
    frame("closed");
    assert(!host_calls);
}

static void deferred(void) {
    for (int pass = 0; pass < 2; ++pass) {
        open_bar(0x80000);
        if (!pass) {
            /* Resumes FI_STR1 (index 3) from previous Quick Bar visit, then steps to LUT 1 (index 2). */
            assert(s1_ui_get_active_cursor() == 3);
            dial(1);
        }
        assert(s1_ui_get_active_cursor() == 2);
        unsigned io = opens;
        for (int i = 0; i < 6; ++i) dial(i % 2 ? 4 : 8);
        assert(s_defer_apply && opens == io);
        s_host_bake_tick_ms += 69;
        for (int i = 0; i < (pass ? 5 : 1); ++i) lut_heartbeat_tick();
        assert(s_defer_apply && opens == io);
        if (!pass) ++s_host_bake_tick_ms;
        lut_heartbeat_tick();
        assert(!s_defer_apply);
        tap(430, 96);
        assert(s_ui.mode == S1_UI_MODE_CLOSED);
    }
    for (int i = 0; i < 4; ++i) {
        open_bar(0x80000);
        if (i & 1) key(8);
        if (i & 2) key(0x40);
        close_set(i & 2, i < 2);
    }
    for (int i = 0; i < 5; ++i) {
        open_bar(0x80000);
        if (!i)
            key(0x80);
        else if (i == 1)
            dial(0x4000);
        else if (i == 2)
            key(0x2000);
        else {
            unsigned mask = i == 3 ? 0x100 : 0x200;
            assert(packet(0, 1, mask, 1) == mask);
        }
        assert(s_ui.mode == S1_UI_MODE_CLOSED);
    }
}

static const S1UiItem *seen[100];
static int rows, pages, persist, confirmations, types[7];

static void visit(const S1UiItem *it, int id) {
    assert(rows < 100 && !(it->flags & S1_UI_FLAG_HIDDEN));
    for (int i = 0; i < rows; ++i) assert(seen[i] != it);
    seen[rows++] = it;
    char name[24];
    snprintf(name, sizeof(name), "item-%02d", rows);
    frame(name);
    assert(it->persist_id == id && !!(it->flags & S1_UI_FLAG_PERSIST) == !!id);
    if (id) {
        ++persist;
        int32_t stored;
        if (s_ui.active_tab == 4) {
            assert(!s1_kv_get_i32(s_core_kv, "_g_flt", &stored));
            assert(stored == s_global_float_en);
            assert(s1_kv_get_i32(s_core_kv, "_u1", &stored) == S1_KV_ERR_NOT_FOUND);
        } else {
            char k[10];
            snprintf(k, sizeof(k), "_u%d", id);
            assert(!s1_kv_get_i32(s_plugins[s_ui.active_tab].kv, k, &stored));
            assert(stored == ui_index(it));
        }
    }
    confirmations += !!(it->flags & S1_UI_FLAG_CONFIRM);
    ++types[it->type];
}

/* Source indices in descriptor order; A..G denote indices 10..16.
 * The two appended descriptors are checked by identity as well. */
static void group(int tab, int rank, int id, const char *indices, const char *ids) {
    tap(72, 135 + tab * 82);
    assert(s_ui.active_tab == tab && s_focus == UI_MODULE);
    tap(180, 90 + rank * 78);
    UiMenu m;
    ui_project(&m);
    assert(m.focus == UI_GROUP && m.group == rank && m.groups[rank] == id);
    assert(m.count == strlen(indices) && m.count == strlen(ids));
    char name[32];
    snprintf(name, sizeof(name), "block-%d-%d", tab, id);
    frame(name);
    key(0x10);
    snprintf(name, sizeof(name), "group-%d-%d", tab, id);
    frame(name);
    for (int i = 0; i < m.count; ++i) {
        S1UiPluginRec *r = &s_plugins[tab];
        int idx = indices[i] <= '9' ? indices[i] - '0' : indices[i] - 'A' + 10;
        const S1UiItem *expected = id == QUICK ? (i ? &r->inj_float_key : &r->inj_float_en)
                                   : tab == 4  ? S_CORE_ITEMS + idx
                                               : r->desc->main_items + idx;
        assert(s_focus == UI_ITEM && *anchor() == expected && m.items[i] == expected);
        int row_pid = ids[i] <= '9' ? ids[i] - '0' : ids[i] - 'A' + 10;
        visit(expected, row_pid);
        if (expected->type == S1_UI_SUBPAGE) {
            const S1UiPage *pg = expected->u.subpage.page;
            const char *sub = tab == 0 ? (id == OUTPUT ? "000000000" : "000000") : tab == 1 ? "6780"
                            : id == MONITOR ? "CDHFG0" : id == GUIDES ? "789A" : "3400050";
            key(2);
            UiMenu child;
            ui_project(&child);
            assert(child.count == pg->count && pg->count == strlen(sub));
            assert(child.parent == expected && s_ui.nav_depth == 1);
            snprintf(name, sizeof(name), "page-%d", ++pages);
            frame(name);
            for (int j = 0; j < child.count; ++j) {
                int pid = sub[j] <= '9' ? sub[j] - '0' : sub[j] - 'A' + 10;
                assert(*anchor() == pg->items + j && child.items[j] == *anchor());
                visit(*anchor(), pid);
                key(8);
            }
            key(0x80);
            assert(!s_ui.nav_depth && *anchor() == expected);
        }
        key(8);
    }
}

static void inventory(void) {
    tick += 100;
    ui_on_online_manual_open(0, 0);
    key(0x400);
    group(0, 0, BASIC, "01", "00");
    group(0, 1, FREE, "23456", "00000");
    group(0, 2, OUTPUT, "DEFGH", "00000");
    group(0, 3, CATALOG, "IJK", "000");
    group(0, 4, QUICK, "01", "00");
    assert(s1_ui_picker_count(&s_plugins[0].inj_float_key) == 9);
    tap(520, 179);
    key(4);
    assert(s_picker_cursor == 8);
    frame("hotkeys");
    key(0x80);
    tap(180, 90);
    /* MI_MODE has 3 options (Free / Presets / Film Sim) -> picker opens on tap, Down+SET selects Presets! */
    tap(520, 179);
    key(8);
    key(0x10);
    assert(s_work_mode == LUT_WORK_PRESET && *anchor() == &s_main_items[MI_MODE]);
    tick += 100;
    key(0x400);
    group(0, 1, PRESETS, "789A", "0000");
    tap(180, 90);
    tap(520, 179);
    key(8);
    key(0x10);
    assert(s_work_mode == LUT_WORK_FILM && *anchor() == &s_main_items[MI_MODE]);
    tick += 100;
    key(0x400);
    group(0, 1, FILM, "BC", "00");
    /* Switch back to PRESETS for downstream preset-selection assertions */
    tap(180, 90);
    tap(520, 179);
    key(4);
    key(0x10);
    assert(s_work_mode == LUT_WORK_PRESET);
    group(1, 0, VIDEO, "017", "400");
    group(1, 1, CARDS, "23456", "23000");
    group(2, 0, CURTAIN, "01", "10");
    group(2, 1, FOCUS, "23", "20");
    group(2, 2, GUIDES, "45", "60");
    group(2, 3, MONITOR, "67", "B0");
    group(2, 4, FALSE_COLOR, "89", "EI");
    group(2, 5, QUICK, "01", "00");
    group(3, 0, EXPORT, "012", "000");
    key(0x10);
    assert(!packet(0, 2, 0x10, 1) && !export_count);
    key(8);
    key(4);
    key(0x10);
    assert(!export_count);
    key(0x10);
    assert(export_count == 1);
    tick += 100;
    key(0x400);
    group(4, 0, CONFIG, "015", "100");
    group(4, 1, SYSTEM, "234", "000");
    /* Include the optional layout selector in the CORE configuration group. */
    static const int totals[] = {22, 14, 9, 11, 6, 13, 13};
    assert(rows == 88 && pages == 6 && confirmations == 3 && persist == 25);
    assert(!memcmp(totals, types, sizeof(types)));
    key(0x40);
    frame("help");
    key(0x40);
    tap(72, 135);
    tap(180, 90);
    s_main_items[MI_ENABLE].flags |= S1_UI_FLAG_DISABLED;
    frame("disabled-idle");
    int old = s_enabled;
    tap(500, 97);
    key(0x10);
    key(1);
    dial(8);
    assert(s_enabled == old);
    frame("disabled");
    s_main_items[MI_ENABLE].flags &= ~S1_UI_FLAG_DISABLED;

    tap(180, 168); /* preset selection */
    s_preset_idx = 0;
    sync_ui_visibility();
    UiMenu m;
    ui_project(&m);
    assert(m.count == 2);
    s_preset_cnt = 0;
    tap(530, 97);
    frame("empty-preset");
    key(0x80);
    s_preset_cnt = 16;
    strcpy(s_presets[15].name, "PRESET_16");
    tap(530, 97);
    key(4);
    frame("full-preset");
    key(0x80);
    s_preset_cnt = s_preset_idx = 1;
    sync_ui_visibility();
    tap(180, 90);
    tap(520, 179);
    key(4);
    key(0x10);
    assert(s_work_mode == LUT_WORK_FREE);
    tick += 100;
    key(0x400);
    tap(180, 168);
    s_cat_cnt = 128;
    strcpy(memory.catalog[127].title, "暖色调电影长名称测试");
    tap(500, 97);
    key(4);
    touch(620, 251, 1, 1);
    touch(620, 163, 3, 1);
    touch(620, 163, 2, 1);
    assert(s_picker_item && s_picker_cursor == s_free_l1_idx);
    key(0x80);
    s_free_l1_idx = 128;
    tap(500, 97);
    frame("catalog-end");
    key(0x80);
    s_free_l1_idx = 0;
    s_cat_cnt = 1;
    strcpy(memory.catalog[0].title, "WWWWWWWWWWWWWWWWWWWWWWWWWWWW");
    tap(500, 97);
    frame("single");
    key(0x80);
    s_cat_cnt = 0;
    tap(500, 97);
    frame("empty");
    key(0x80);
    s_free_l1_idx = 6;
    s_cat_cnt = 10;
    s1_ui_close();
}

static void floats(void) {
    s_plugins[2].float_en = 1;
    s_plugins[2].float_hotkey = 0;
    ui_sync_long_press_bindings();
    unsigned seen_q = 0;
    for (int mode = 0; mode < 4; ++mode) {
        s_work_mode = (mode == 0) ? LUT_WORK_FREE : (mode == 3) ? LUT_WORK_FILM : LUT_WORK_PRESET;
        s_preset_idx = (mode == 2);
        sync_edit_and_float_mirrors();
        sync_ui_visibility();
        tick += 100;
        open_bar(0x80000);
        const S1UiItem *list[UI_CAP];
        int n = s1_ui_get_active_items(list, UI_CAP);
        /* +2 default-ON optics items (FI_GLOW + FI_GRAIN): Free=14, Preset(off)=10, Preset(on)=12, Film(on)=11 */
        assert(n == (mode == 0 ? 14 : mode == 1 ? 10 : mode == 2 ? 12 : 11));
        /* Float position memory resumes the last TOOLS item across mode changes! */
        if (mode > 0) assert(s1_ui_get_active_cursor() == n - 1);
        while (s1_ui_get_active_cursor() != 0) dial(2);
        for (int i = 0; i < n; ++i) {
            assert(s1_ui_get_active_cursor() == i);
            int owner = s_ui.active_float_idx;
            const S1UiPluginDesc *d = s_plugins[owner].desc;
            int j = 0;
            while (j < d->float_count && &d->float_items[j] != list[i]) ++j;
            assert(j < d->float_count && !list[i]->persist_id);
            int q = (owner == 0 ? 0 : FI_COUNT) + j;
            seen_q |= 1u << q;
            char name[30];
            snprintf(name, sizeof(name), "mode-%d-q%d", mode, q + 1);
            frame(name);
            if (i + 1 < n) dial(2);
        }
        assert(s_ui.active_float_idx == 2);
        if (mode) key(8);
        close_set(0, 1);
    }
    /* All LUT float items except FI_GLOW_STR(11) & FI_GRAIN_STR(13) (hidden while OFF) + all 4 TOOLS float items */
    assert(seen_q == ((1u << (FI_COUNT + 4)) - 1u - (1u << FI_GLOW_STR) - (1u << FI_GRAIN_STR)));
    s_plugins[2].float_hotkey = 6;
    ui_sync_long_press_bindings();
    open_bar(0x2000000);
    key(0x10);
    assert(s_float_row2_focus && s_ui.mode == S1_UI_MODE_FLOAT);
    frame("tools-bar");
    key(0x10);
    assert(!s_float_row2_focus && s_ui.mode == S1_UI_MODE_FLOAT);
    key(0x80);
    s_work_mode = LUT_WORK_FREE;
    sync_ui_visibility();
    open_bar(0x80000);
    while (s1_ui_get_active_cursor() != 2) dial(2);
    tap(156, 235);
    int picked = s_free_l1_idx;
    touch(170, 360, 1, 1);
    touch(170, 300, 3, 1);
    touch(170, 300, 2, 1);
    assert(s_free_l1_idx == picked + 1);
    tap(378, 96);
    tap(378, 96);
    close_set(2, 1);
    s_cat_cnt = 0;
    s_free_l1_idx = 0;
    s_free_l1_name[0] = 0;
    tick += 100;
    open_bar(0x80000);
    assert(s1_ui_get_active_cursor() == 2);
    tap(378, 96);
    for (int i = 0; i < 6; ++i) dial(8);
    assert(!s_free_l1_idx && !s_stars[0]);
    frame("empty-bar");
    close_set(0, 1);
}

static int typed;
static void text_result(int yes, const char *value, void *ctx) {
    (void)ctx;
    typed = yes ? (int)strlen(value) : -1;
}

static void hud(S1UiLvHudBox *out, void *ctx) {
    int state = *(int *)ctx;
    out->visible = 1;
    out->state = state;
    out->show_meter = 1;
    out->has_baseline = state & 1;
    out->x1_permille = state == 3 ? 860 : 440;
    out->x2_permille = out->x1_permille + 120;
    out->y1_permille = 440;
    out->y2_permille = 560;
    out->score_permille = 250 + state * 125;
    out->thresh_permille = 500;
    out->base_permille = 320;
}

static void modals(void) {
    tick += 100;
    packet(0, 1, 0x400, 1);
    int phase;
    s1_ui_register_lv_hud(hud, &phase);
    for (phase = 0; phase < 4; ++phase) {
        char name[32];
        snprintf(name, sizeof(name), "hud-%d", phase);
        frame(name);
    }
    ui_on_online_manual_open(0, 0);
    assert(!s1_ui_open_text_input("输入|Name", "", 15, text_result, 0));
    frame("keyboard");
    tap(77, 322);
    tap(173, 322);
    tap(845, 547);
    tap(942, 547);
    assert(typed == 1);
    assert(!s1_ui_open_text_input("输入|Name", "ABCDEFGHIJKLMNO", 15, text_result, 0));
    frame("prefilled");
    key(0x80000);
    key(0x80);
    assert(typed == -1);
    for (int p = 0; p <= 100; p += 50) {
        s1_ui_set_progress(1, p == 0 ? 1 : 2, 2, p, "处理中|Working", "TEST.S1L");
        key(0x100);
        key(0x10);
        tap(520, 97);
        assert(s_ui.mode == S1_UI_MODE_MENU);
        char name[24];
        snprintf(name, sizeof(name), "progress-%d", p);
        frame(name);
    }
    s1_ui_set_progress(0, 0, 0, 0, 0, 0);
    s1_ui_close();
    s1_ui_register_lv_hud(NULL, NULL);
    for (int i = 0; i < 3; ++i) {
        const char *msg = i ? "选择已保存|Selection saved"
                            : "当前项目无可用预览，请返回菜单检查目录与状态并重试。|No preview is available. "
                              "Check the catalog and try again.";
        s1_ui_show_toast(msg, i);
        char name[32];
        snprintf(name, sizeof(name), "toast-%d", i);
        frame(name);
        tick += 75;
        packet(0, 1, 0x400, 1);
        assert(s1_ui_get_toast(NULL));
        packet(0, 1, 0x400, 1);
        assert(!s1_ui_get_toast(NULL));
    }
}

static int decline(const S1UiSkinDraw *draw) {
    assert(draw && draw->rect && draw->text && draw->path);
    return 0;
}

static void fallback(void) {
    assert(!ui_active_skin());
    ui_on_online_manual_open(0, 0);
    frame("builtin");
    assert(host_calls > 25);
    s1_ui_close();
    open_bar(0x80000);
    frame("builtin-bar");
    assert(host_calls > 10);
    key(0x10);
    assert(s_ui.mode == S1_UI_MODE_FLOAT && s_float_row2_focus);
    s1_ui_close();

    /* Test optional callbacks and both runtime fallback paths. */
    static const S1UiSkinOps alt = {
        .abi_version = S1_UI_SKIN_ABI, .skin_name = "TEST", .render_menu = decline,
        .render_quick_bar = decline
    };
    s1_ui_set_loading_owner(7, "UI_TEST.S1P");
    assert(!ui_register_skin(7, &alt));
    ui_on_online_manual_open(0, 0);
    frame("declined");
    s1_ui_close();
    open_bar(0x80000);
    frame("declined-bar");
    s1_ui_close();
    s1_deinit_run_owner(7, S1_DEINIT_ROLLBACK);
    assert(!ui_active_skin());
    s1_ui_set_loading_owner(6, "UI_STOCK.S1P");
    assert(!stock_init(&sdk.base));
    ui_on_online_manual_open(0, 0);
    frame("stock-full");
    for (int i = 0; i < 3; ++i) key(8);
    frame("stock-remote");
    assert(s_ui.active_tab == 3);
    key(8);
    key(8);
    key(8);
    assert(s_ui.active_tab == 0);
    ui_unregister_skin(6);
    frame("unplugged");
    s1_ui_close();
}

int main(int argc, char **argv) {
    host_bank = argc > 1 && !strcmp(argv[1], "zh") ? 2 : 0;
    int builtin = argc > 2;
    setup(builtin);
    if (builtin) {
        fallback();
        return 0;
    }
    preview();
    deferred();
    inventory();
    floats();
    modals();
    return 0;
}
#endif
