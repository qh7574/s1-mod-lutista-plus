/* UI_STOCK.S1P: MC892 V2.40 three-tier menu and Live View quick bar.
 * Only skin-local navigation, touch capture and palette reside in this slot. */
#include <stddef.h>
#include "s1_ui_skin_abi.h"
#include "s1_ui_layout.h"

#define STOCK_SLOT 6
static const S1UiSkinHost *host;
static const S1UiSkinDraw *paint;
static uint8_t s_focus, s_group[S1_UI_MAX_PLUGINS + 1], s_help;
static const S1UiItem *s_anchor[S1_UI_MAX_PLUGINS + 1];
static const S1UiItem *parents[S1_UI_NAV_DEPTH], *children[S1_UI_NAV_DEPTH];
static uint16_t s_picker_count;
static int stock_area, stock_active, stock_dragged, stock_last_y;
static const S1UiItem *s_slider;

static int has_menu_path(void) {
    return host->struct_size >= offsetof(S1UiSkinHost, menu_path) + sizeof(host->menu_path) &&
           host->menu_path;
}

static void reset_touch(void) {
    stock_active = stock_dragged = stock_last_y = 0;
    s_slider = 0;
}

static int typing_now(void) { return host->text_input(0, 0, 0, 0, 0); }

static uint16_t picker_position(void) {
    uint16_t pos = 0;
    host->picker(&pos);
    return pos;
}

static int full_list(const S1UiItem *it) {
    return it->type == S1_UI_PICKER || (it->type == S1_UI_ENUM && it->u.enm.count > 2);
}

static void activate(const S1UiItem *it) {
    unsigned depth = host->state->nav_depth;
    host->trigger(it);
    if (host->state->nav_depth > depth && depth < S1_UI_NAV_DEPTH) {
        parents[depth] = it;
        children[depth] = 0;
    }
    if (host->picker(0)) s_picker_count = host->count(host->picker(0));
}

static const char *ui_group_title(uint8_t id) {
    static const char *const names[] = {"通用|General", "基本|Basic",      "自由|Free LUT",
                                        "预设|Presets", "胶片|Film Sim",   "输出|Output",
                                        "目录与状态|Catalog & Status",
                                        "视频|Video",   "卡槽|Card Slots", "帘幕|Curtain",
                                        "对焦|Focus",   "构图|Guides",     "曝光|EI",
                                        "伪色|False Color", "导出|Export", "配置|Configuration",
                                        "系统|System",  "快捷|Quick Bar"};
    return names[id];
}

static uint8_t ui_module(uint8_t tab) {
    static const char *const files[] = {"", "LUT.S1P", "UNLOCK.S1P", "TOOLS.S1P", "BACKUP.S1P", "REMOTE.S1P"};
    if (tab >= host->state->plugin_count) return UI_CORE;
    for (unsigned i = UI_LUT; i <= UI_REMOTE; ++i) {
        const char *a = files[i], *b = host->tab_file(tab);
        while (*a && *a == *b) {
            ++a;
            ++b;
        }
        if (*a == *b) return i;
    }
    return UI_GENERIC;
}

/* Compact legacy descriptors started with the curtain picker. Keep their
 * original source layout; main_count includes hidden rows. */
static int legacy_tools(const S1UiPluginDesc *d) {
    unsigned n = d->main_count;
    return (n == 4 || n == 6 || n == 8 || n == 9 || n == 10) &&
           d->main_items[0].type == S1_UI_PICKER && d->main_items[0].persist_id == 1;
}

/* EI and Guides put their persisted switches (11 and 6) first inside
 * the page. Use raw descriptors, not labels or visible row numbers. */
static uint16_t tools_source_id(const S1UiItem *it) {
    if (it->flags & S1_UI_FLAG_PERSIST) return it->persist_id;
    if (it->type == S1_UI_SUBPAGE && it->u.subpage.page) {
        const S1UiPage *p = it->u.subpage.page;
        if (!p->items) return 0;
        for (unsigned j = 0; j < p->count; ++j)
            if ((p->items[j].flags & S1_UI_FLAG_PERSIST) && p->items[j].persist_id)
                return p->items[j].persist_id;
    }
    return 0;
}

/* The first saved control can be trim (30), the former shortcut
 * (27) or the original quick-float toggle (26). Keep all in Exposure. */
static int is_ambient_setting(unsigned id) { return id == 26 || id == 27 || id == 30; }

static uint8_t tools_group(const S1UiPluginDesc *d, unsigned i) {
    if (legacy_tools(d))
        return i < 2 ? CURTAIN : i < 4 ? FOCUS : i < 6 ? GUIDES :
               i < 8 || d->main_count != 10 ? MONITOR : FALSE_COLOR;

    const S1UiItem *it = &d->main_items[i];
    const S1UiItem *prev = i ? it - 1 : 0;
    unsigned id = tools_source_id(it);
    /* Only a page with no key of its own or in its children can be the
     * optional Flash row. Never absorb Guides if the slot is omitted. */
    if (!id && prev && it->type == S1_UI_SUBPAGE && prev->type == S1_UI_SUBPAGE &&
        is_ambient_setting(tools_source_id(prev))) return MONITOR;
    if (id == 28 && it->type == S1_UI_PICKER) return QUICK;
    if (id == 1 || (prev && it->type == S1_UI_INFO && prev->persist_id == 1)) return CURTAIN;
    if ((id >= 2 && id <= 5) || (id >= 40 && id <= 43) || (id >= 50 && id <= 57)) return FOCUS;
    if ((id >= 6 && id <= 10) || (id >= 20 && id <= 25)) return GUIDES;
    if ((id >= 11 && id <= 18) || is_ambient_setting(id)) return MONITOR;
    return GENERAL;
}

static uint8_t source_group(uint8_t mod, unsigned i, const S1UiPluginDesc *d) {
    static const uint8_t lut[] = {BASIC,   BASIC,   FREE,    FREE,   FREE,   FREE,   FREE,
                                  PRESETS, PRESETS, PRESETS, PRESETS, FILM,   FILM,   OUTPUT,
                                  OUTPUT,  OUTPUT,  OUTPUT,  OUTPUT,  CATALOG, CATALOG, CATALOG};
    unsigned count = d->main_count;
    if (mod == UI_LUT && count == sizeof(lut)) return lut[i];
    if (mod == UI_UNLOCK && count == 8) return i < 2 || i == 7 ? VIDEO : CARDS;
    if (mod == UI_TOOLS) return tools_group(d, i);
    if (mod == UI_BACKUP && count == 3) return EXPORT;
    if (mod == UI_CORE) return i < 2 ? CONFIG : SYSTEM;
    return GENERAL;
}

/* The public cursor still indexes the complete visible list. Track the
 * source pointer as well so a callback can hide preceding items. */
static const S1UiItem **anchor(void) {
    return host->state->nav_depth ? &children[host->state->nav_depth - 1] : &s_anchor[host->state->active_tab];
}

static void ui_project(UiMenu *m) {
    const uint8_t tab = host->state->active_tab, mod = ui_module(tab);
    const S1UiPluginDesc *d = host->module(tab, 0);
    unsigned n = d->main_count;
    unsigned available = d->float_items && d->float_count ? 1u << QUICK : 0;
    m->focus = s_focus;
    m->group_count = m->group = m->row = m->count = 0;
    m->parent = 0;
    for (unsigned i = 0; i < n; ++i)
        if (!(d->main_items[i].flags & S1_UI_FLAG_HIDDEN))
            available |= 1u << source_group(mod, i, d);
    static const uint8_t tools_order[] = {MONITOR, GUIDES, FOCUS, CURTAIN, GENERAL, QUICK};
    int ordered = mod == UI_TOOLS && !legacy_tools(d);
    unsigned group_limit = ordered ? sizeof(tools_order) : QUICK + 1;
    for (unsigned j = 0; j < group_limit && m->group_count < UI_GROUPS; ++j) {
        unsigned g = ordered ? tools_order[j] : j;
        if (!(available & (1u << g))) continue;
        if (s_group[tab] == g) m->group = m->group_count;
        m->groups[m->group_count++] = g;
    }
    if (!m->group_count) return;
    if (host->state->nav_depth) m->parent = parents[host->state->nav_depth - 1];
    const S1UiItem *selected = *anchor();
    unsigned cur = host->cursor(), src = 0;
    int found = 0;
    /* Compact in place. The core already filtered hidden items and appended
     * hotkey controls. Keep flat indices so the public cursor is unchanged. */
    unsigned visible = host->items(m->items, UI_CAP);
    for (unsigned flat = 0; flat < visible; ++flat) {
        const S1UiItem *it = m->items[flat];
        if (it == selected) found = 1;
        if (!host->state->nav_depth) {
            while (src < n && &d->main_items[src] != it) ++src;
            if ((src < n ? source_group(mod, src, d) : QUICK) != m->groups[m->group]) continue;
        }
        if (it == selected || (!selected && flat == cur)) m->row = m->count;
        m->flat[m->count] = flat;
        m->items[m->count++] = it;
    }
    /* A previously selected pointer need not belong to the current list. */
    if (selected && !found)
        while (m->row + 1 < m->count && m->flat[m->row] < cur) ++m->row;
}

static void select_row(const UiMenu *m, int row) {
    if (!m->count) return;
    *anchor() = m->items[row];
    host->set_cursor(m->flat[row]);
    if (!host->confirming(*anchor())) host->cancel_confirm();
}

static void sync_menu(void) {
    UiMenu m;
    ui_project(&m);
    if (m.group_count) s_group[host->state->active_tab] = m.groups[m.group];
    if (m.count)
        select_row(&m, m.row);
    else {
        *anchor() = 0;
        host->cancel_confirm();
    }
    if (host->picker(0) != *anchor()) host->set_picker(0, 0);
}

static void select_group(uint8_t group) {
    host->select_tab(host->state->active_tab, 0, 0);
    s_focus = UI_GROUP;
    s_group[host->state->active_tab] = group;
    *anchor() = 0;
    host->set_cursor(0);
    sync_menu();
}

static void select_module(int tab) {
    s_focus = UI_MODULE;
    host->select_tab(tab, 0, 1);
    sync_menu();
}

static void menu_back(void) {
    if (host->state->nav_depth)
        host->select_tab(host->state->active_tab, host->state->nav_depth - 1, 0);
    else if (s_focus != UI_MODULE)
        --s_focus;
    else {
        host->close();
        return;
    }
    sync_menu();
}

/* Session-only marks: one catalog shared by both slots, plus preset and film lists. */
enum { Q_PRESET = 2, Q_FILM = 3, Q_LUT1 = 4, Q_STR1 = 5, Q_LUT2 = 6, Q_STR2 = 7, Q_TOTAL = 14 };
static uint8_t s_stars[26];
static uint16_t s_catalog_count;

static const S1UiPluginDesc *quick_lut(void) {
    for (unsigned i = 0; i < host->state->plugin_count; ++i) {
        const S1UiPluginDesc *d = host->module(i, 1);
        if (d && d->float_items && d->float_count && ui_module(i) == UI_LUT) return d;
    }
    return 0;
}

static int star_index(const S1UiItem *name) {
    int idx = ui_index(name);
    const S1UiPluginDesc *d = quick_lut();
    if (!d || idx <= 0) return -1;
    if (name == &d->float_items[Q_PRESET]) return idx <= 16 ? 128 + idx - 1 : -1;
    if (name == &d->float_items[Q_FILM]) return idx <= 64 ? 144 + idx - 1 : -1;
    return idx <= 128 ? idx - 1 : -1;
}

static const S1UiItem *visible_type(const S1UiItem *it, int type) {
    return it->type == type && !(it->flags & S1_UI_FLAG_HIDDEN) ? it : 0;
}

static void ui_quick_info(UiQuick *q, const S1UiItem *focused) {
    const S1UiPluginDesc *d = quick_lut();
    q->lut = d != 0;
    q->name = q->strength = q->mode = q->dither = 0;
    q->favorite = 0;
    if (!d || d->float_count != Q_TOTAL || ui_module(host->state->active_float_idx) != UI_LUT) return;
    const S1UiItem *f = d->float_items;
    int second = focused == &f[Q_LUT2] || focused == &f[Q_STR2];
    q->mode = visible_type(f + 1, S1_UI_ENUM);
    q->name = visible_type(f + Q_PRESET, S1_UI_PICKER);
    if (!q->name) q->name = visible_type(f + Q_FILM, S1_UI_PICKER);
    if (!q->name) q->name = visible_type(f + (second ? Q_LUT2 : Q_LUT1), S1_UI_PICKER);
    q->strength = visible_type(f + (second ? Q_STR2 : Q_STR1), S1_UI_INT);
    if (d->main_count == 21) q->dither = visible_type(d->main_items + 15, S1_UI_TOGGLE);
    int bit = q->name ? star_index(q->name) : -1;
    if (bit >= 0) q->favorite = (s_stars[bit / 8] >> (bit % 8)) & 1;
}

static int catalog_item(const S1UiItem *it) {
    const S1UiPluginDesc *d = quick_lut();
    return d && d->float_count == Q_TOTAL && (it == d->float_items + Q_LUT1 || it == d->float_items + Q_LUT2);
}

/* The catalog count callback may rescan an empty directory. Sample on focus,
 * never on a render or rapid adjustment tick. Rescan is a menu-only action. */
static void float_focus(unsigned cur) {
    const S1UiItem *items[UI_CAP];
    unsigned n = host->items(items, UI_CAP);
    if (!n) return;
    if (cur >= n) cur = n - 1;
    host->set_cursor(cur);
    if (catalog_item(items[cur]) && !s_catalog_count) {
        s_catalog_count = host->count(items[cur]);
    }
}

static uint16_t ui_choices(const S1UiItem *it) {
    if (!it) return 0;
    if (it == host->picker(0)) return s_picker_count;
    if (it->type == S1_UI_TOGGLE) return 2;
    if (host->state->mode == S1_UI_MODE_FLOAT && catalog_item(it)) return s_catalog_count;
    return host->count(it);
}

static void float_relocate(const S1UiItem *old) {
    const S1UiItem *items[UI_CAP];
    unsigned n = host->items(items, UI_CAP);
    for (unsigned i = 0; i < n; ++i)
        if (items[i] == old) {
            host->set_cursor(i);
            return;
        }
    float_focus(host->cursor());
}

static void change_value(const S1UiItem *it, int dir, int coarse) {
    if (host->state->mode == S1_UI_MODE_FLOAT && catalog_item(it)) {
        if (s_catalog_count > 1 && it->u.picker.val)
            host->commit(it, (*it->u.picker.val + dir + s_catalog_count) % s_catalog_count);
    } else {
        host->adjust(it, dir, coarse);
    }
}

static int wrap_step(int cur, int n, int dir) { return n ? (cur + n + dir) % n : 0; }

static void menu_key(uint16_t k) {
    UiMenu m;
    ui_project(&m);
    int front = k == S1_KEY_ID_FRONT_DIAL_L || k == S1_KEY_ID_FRONT_DIAL_R;
    int rear = k == S1_KEY_ID_REAR_DIAL_L || k == S1_KEY_ID_REAR_DIAL_R;
    int left = k == S1_KEY_ID_LEFT || k == S1_KEY_ID_JOY_LEFT;
    int right = k == S1_KEY_ID_RIGHT || k == S1_KEY_ID_JOY_RIGHT;
    int up = k == S1_KEY_ID_UP || k == S1_KEY_ID_JOY_UP;
    int down = k == S1_KEY_ID_DOWN || k == S1_KEY_ID_JOY_DOWN;
    int set = k == S1_KEY_ID_CENTER || k == S1_KEY_ID_JOY_CENTER;
    int dir = up || left || k == S1_KEY_ID_FRONT_DIAL_L || k == S1_KEY_ID_REAR_DIAL_L ? -1 : 1;
    if (k == S1_KEY_ID_BACK || k == S1_KEY_ID_BACK_ALT || k == S1_KEY_ID_Q_MENU) {
        menu_back();
    } else if (k == S1_KEY_ID_DISP) {
        s_help ^= 1;
    } else if (s_focus == UI_MODULE) {
        if (set && m.group_count) {
            s_focus = UI_GROUP;
        } else if (up || down || left || right || front || rear)
            select_module(wrap_step(host->state->active_tab, host->state->plugin_count + 1, dir));
    } else if (s_focus == UI_GROUP) {
        if (left)
            menu_back();
        else if ((set || right) && m.count) {
            s_focus = UI_ITEM;
        } else if ((up || down || front || rear) && m.group_count)
            select_group(m.groups[wrap_step(m.group, m.group_count, dir)]);
    } else if (front && !host->state->nav_depth) {
        select_module(wrap_step(host->state->active_tab, host->state->plugin_count + 1, dir));
        if (*anchor()) s_focus = UI_ITEM;
    } else if (m.count) {
        const S1UiItem *it = m.items[m.row];
        if (up || down) {
            select_row(&m, wrap_step(m.row, m.count, dir));
        } else {
            if (set || (right && (it->type == S1_UI_SUBPAGE || full_list(it))))
                activate(it);
            else if (front || rear || right || (left && !full_list(it)))
                change_value(it, dir, front);
            sync_menu();
        }
    }
}

static void quick_key(uint16_t k) {
    const S1UiItem *items[UI_CAP];
    int n = host->items(items, UI_CAP);
    int cur = host->cursor();
    if (k == S1_KEY_ID_BACK || k == S1_KEY_ID_BACK_ALT || k == S1_KEY_ID_Q_MENU || !n) {
        host->close();
        return;
    }
    if (cur >= n) cur = n - 1;
    const S1UiItem *it = items[cur];
    if (k == S1_KEY_ID_CTRL_DIAL_L || k == S1_KEY_ID_JOY_LEFT) k = S1_KEY_ID_LEFT;
    if (k == S1_KEY_ID_CTRL_DIAL_R || k == S1_KEY_ID_JOY_RIGHT) k = S1_KEY_ID_RIGHT;
    int horizontal = k == S1_KEY_ID_LEFT || k == S1_KEY_ID_RIGHT;
    int dir = k == S1_KEY_ID_LEFT || k == S1_KEY_ID_FRONT_DIAL_L || k == S1_KEY_ID_REAR_DIAL_L ? -1 : 1;
    if (k == S1_KEY_ID_FRONT_DIAL_L || k == S1_KEY_ID_FRONT_DIAL_R || (horizontal && !host->row2()))
        float_focus(wrap_step(cur, n, dir));
    else if (k == S1_KEY_ID_REAR_DIAL_L || k == S1_KEY_ID_REAR_DIAL_R || horizontal) {
        change_value(it, dir, 0);
        float_relocate(it);
    } else if (k == S1_KEY_ID_UP || k == S1_KEY_ID_JOY_UP)
        host->set_row2(0);
    else if (k == S1_KEY_ID_DOWN || k == S1_KEY_ID_JOY_DOWN)
        host->set_row2(1);
    else if (k == S1_KEY_ID_DISP)
        host->peek();
    else if (k == S1_KEY_ID_CENTER || k == S1_KEY_ID_JOY_CENTER) {
        /* Non-LUT controls keep the two-focus SET behavior. */
        if (!host->row2())
            host->set_row2(1);
        else if (it->type == S1_UI_TOGGLE || it->type == S1_UI_ACTION ||
                 (it->type == S1_UI_ENUM && it->u.enm.count <= 2)) {
            activate(it);
            float_relocate(it);
        } else
            host->set_row2(0);
    }
    host->invalidate();
}

static void text_key(uint16_t k) {
    host->text_key(k, -1, -1);
    sync_menu();
}

static void picker_key(uint16_t k) {
    uint16_t pcnt = host->count(host->picker(0));
    s_picker_count = pcnt;
    if (pcnt == 0u) {
        host->set_picker(0, 0);
        host->invalidate();
        return;
    }
    if (picker_position() >= pcnt) host->set_picker(host->picker(0), (uint16_t)(pcnt - 1u));

    if (k == S1_KEY_ID_UP || k == S1_KEY_ID_JOY_UP || k == S1_KEY_ID_REAR_DIAL_L ||
        k == S1_KEY_ID_FRONT_DIAL_L) {
        host->set_picker(host->picker(0), (uint16_t)((picker_position() + pcnt - 1u) % pcnt));
    } else if (k == S1_KEY_ID_DOWN || k == S1_KEY_ID_JOY_DOWN || k == S1_KEY_ID_REAR_DIAL_R ||
               k == S1_KEY_ID_FRONT_DIAL_R) {
        host->set_picker(host->picker(0), (uint16_t)((picker_position() + 1u) % pcnt));
    } else if (k == S1_KEY_ID_CENTER || k == S1_KEY_ID_JOY_CENTER) {
        host->commit(host->picker(0), (int32_t)picker_position());
        host->set_picker(0, 0);
    } else if (k == S1_KEY_ID_BACK || k == S1_KEY_ID_BACK_ALT || k == S1_KEY_ID_LEFT ||
               k == S1_KEY_ID_JOY_LEFT || k == S1_KEY_ID_Q_MENU) {
        host->set_picker(0, 0);
    }
    sync_menu();
}

static int stock_key(uint16_t k) {
    int center = k == S1_KEY_ID_CENTER || k == S1_KEY_ID_JOY_CENTER;
    if (stock_active) reset_touch();
    if (host->state->mode == S1_UI_MODE_FLOAT) {
        /* Values are live. SET only commits and closes a merged LUT bar. */
        if (center && quick_lut()) return S1_SKIN_CLOSE_SET;
        quick_key(k);
        return S1_SKIN_HANDLED;
    }
    if (k == S1_KEY_ID_CTRL_DIAL_L) k = S1_KEY_ID_UP;
    if (k == S1_KEY_ID_CTRL_DIAL_R) k = S1_KEY_ID_DOWN;
    if (typing_now()) text_key(k);
    else if (host->picker(0) && k == S1_KEY_ID_DISP) s_help ^= 1;
    else if (host->picker(0)) picker_key(k);
    else menu_key(k);
    if (host->state->mode == S1_UI_MODE_MENU) {
        host->select_tab(host->state->active_tab, host->state->nav_depth, s_focus == UI_MODULE);
        host->invalidate();
    }
    return S1_SKIN_HANDLED;
}

/* A removed row can move the flat cursor into a neighboring group. If the
 * remembered group still offers usable rows, keep focus in that group. */
static void restore_group(uint8_t tab, unsigned cursor) {
    UiMenu m;
    ui_project(&m);
    if (!m.group_count || m.groups[m.group] != s_group[tab]) return;
    unsigned best = UI_CAP;
    for (unsigned i = 0; i < m.count; ++i) {
        unsigned flat = m.flat[i], distance = flat > cursor ? flat - cursor : cursor - flat;
        if (!(m.items[i]->flags & S1_UI_FLAG_DISABLED) && distance <= best) {
            best = distance;
            s_anchor[tab] = m.items[i];
        }
    }
}

static void stock_mode(uint8_t mode) {
    reset_touch();
    if (mode == S1_UI_MODE_MENU) {
        uint8_t tab = host->state->active_tab, depth = host->state->nav_depth;
        if (!has_menu_path()) {
            select_module(tab);
            return;
        }
        /* The core restored a live path and flat cursor before notification.
         * Rebuild the stock projection, not the old borrowed row pointers. */
        int tab_focus = host->menu_path(parents);
        const S1UiItem *rows[UI_CAP];
        unsigned n = host->items(rows, UI_CAP), cursor = host->cursor();
        const S1UiItem *selected = cursor < n ? rows[cursor] : 0;
        const S1UiItem *old = *anchor();
        *anchor() = selected;
        for (unsigned i = 0; i + 1 < depth; ++i) children[i] = parents[i + 1];
        if (depth) s_anchor[tab] = parents[0];
        else if (old && old != selected && !host->picker(0)) restore_group(tab, cursor);
        const S1UiItem *root = s_anchor[tab];
        if (root) {
            const S1UiPluginDesc *d = host->module(tab, 0);
            unsigned i = 0;
            while (i < d->main_count && root != &d->main_items[i]) ++i;
            s_group[tab] = i < d->main_count ? source_group(ui_module(tab), i, d) : QUICK;
        }
        s_focus = tab_focus ? UI_MODULE : (depth || s_focus == UI_MODULE ? UI_ITEM : s_focus);
        s_picker_count = host->count(host->picker(0));
        sync_menu();
    }
    if (mode == S1_UI_MODE_FLOAT) {
        float_focus(host->cursor());
    }
    if (mode == S1_UI_MODE_CLOSED) {
        if (!has_menu_path()) s_focus = UI_MODULE;
        s_help = 0;
        s_catalog_count = 0;
        for (unsigned i = 0; i < sizeof(s_stars); ++i) s_stars[i] = 0;
    }
}

enum { NONE, MODULES, GROUPS, PARAMS, BACK, KEYBOARD, STRIP, LIST, BADGES, CLOSE, STAR };

static int hit_area(int x, int y) {
    if (host->state->mode == S1_UI_MODE_FLOAT) {
        if (host->state->disp_peek) return NONE;
        if (y >= UI_HINT_Y && y < UI_STRIP - 4 && x >= UI_HINT_X && x < UI_W - UI_QX) return BADGES;
        if (y >= UI_STRIP && y < UI_STRIP_END && x >= UI_QX && x < UI_W - UI_QX) return STRIP;
        if (x < UI_QX || x >= UI_QX + UI_QW || y < UI_QY || y >= UI_QEND) return NONE;
        if (y < UI_QHEAD && x >= UI_QCLOSE) return CLOSE;
        if (y < UI_QHEAD && x >= UI_QSTAR) return STAR;
        return y < UI_CHOICES ? BADGES : LIST;
    }
    if (y >= (typing_now() ? UI_KEYS_END : UI_BOTTOM) || (x < UI_SEAM && y < UI_TOP)) return BACK;
    if (typing_now()) return KEYBOARD;
    if (y < UI_TOP || x < UI_X || x >= UI_END) return NONE;
    if (host->picker(0) && x < UI_PARAMS) return BACK;
    if (x < UI_SEAM) return MODULES;
    if (x < UI_PARAMS) return x >= UI_GROUP_X && x < UI_GROUP_X + UI_GROUP_W ? GROUPS : NONE;
    return x >= UI_LIST && y >= ui_rows[0] ? PARAMS : NONE;
}

static int move_index(int cur, int count, int dir) {
    return cur + dir >= 0 && cur + dir < count ? cur + dir : cur;
}

static int menu_hit_row(int area, int y) {
    if (area == PARAMS) {
        for (int i = 0; i < UI_ROWS; ++i)
            if (y >= ui_rows[i] && y < ui_rows[i + 1]) return i;
    } else if (area == MODULES || area == GROUPS) {
        const UiBand *bands = area == MODULES ? ui_tabs : ui_groups;
        int count = area == MODULES ? UI_TABS : UI_GROUPS;
        for (int i = 0; i < count; ++i)
            if (y >= bands[i].top && y < bands[i].end) return i;
    }
    return -1;
}

static void touch_menu(int area, int x, int y, int dir, int down) {
    int row = menu_hit_row(area, y);
    if (!dir && row < 0 && area != BACK && area != KEYBOARD) return;
    UiMenu m;
    ui_project(&m);
    if (area == BACK && !dir && !down) {
        if (typing_now())
            text_key(S1_KEY_ID_BACK);
        else if (host->picker(0))
            picker_key(S1_KEY_ID_BACK);
        else
            menu_back();
    } else if (area == KEYBOARD && !dir && !down) {
        x -= UI_KEYS_X;
        y -= UI_KEYS_Y;
        if (x < 0 || y < 0 || x >= UI_KEY_W * 10 || y >= UI_KEY_H * 4 || x % UI_KEY_W >= UI_KEY_W - 6 ||
            y % UI_KEY_H >= UI_KEY_H - 6)
            return;
        host->text_key(S1_KEY_ID_CENTER, y / UI_KEY_H, x / UI_KEY_W);
        sync_menu();
    } else if (area == MODULES && !down) {
        int n = host->state->plugin_count + 1;
        int i = dir ? move_index(host->state->active_tab, n, dir) : ui_first(host->state->active_tab, n, UI_TABS) + row;
        if (i < n) select_module(i);
    } else if (area == GROUPS && !down) {
        int i = dir ? move_index(m.group, m.group_count, dir) : row;
        if (i < m.group_count) select_group(m.groups[i]);
    } else if (area == PARAMS && host->picker(0) && !down) {
        int n = host->count(host->picker(0));
        int i = dir ? move_index(picker_position(), n, dir) : ui_first(picker_position(), n, UI_ROWS) + row;
        if (i >= n) return;
        host->set_picker(host->picker(0), i);
        if (!dir) picker_key(S1_KEY_ID_CENTER);
    } else if (area == PARAMS && !host->picker(0) && m.count) {
        int i = dir ? move_index(m.row, m.count, dir) : ui_first(m.row, m.count, UI_ROWS) + row;
        if (i >= m.count) return;
        const S1UiItem *it = m.items[i];
        if (down) {
            if (it->type != S1_UI_INT || x < UI_BAR - 16 || x > UI_BAR + UI_BAR_W + 16) return;
            s_slider = it;
        }
        s_focus = UI_ITEM;
        select_row(&m, i);
        if (!down && !dir) {
            activate(it);
            sync_menu();
        }
    }
}

static void touch_quick(int area, int x, int y, int dir, int down) {
    const S1UiItem *items[UI_CAP];
    int n = host->items(items, UI_CAP);
    int cur = host->cursor();
    if (cur >= n) return;
    const S1UiItem *it = items[cur];
    if (down) {
        if (area == LIST && it->type == S1_UI_INT && y >= UI_QBAR_Y - 30 && y <= UI_QBAR_Y + 30) {
            s_slider = it;
            host->set_row2(1);
        }
    } else if (area == STRIP && !dir) {
        int i = x < UI_CELL_X           ? wrap_step(cur, n, -1)
                : x >= UI_W - UI_CELL_X ? wrap_step(cur, n, 1)
                                        : ui_first(cur, n, UI_VISIBLE) + (x - UI_CELL_X) / UI_CELL_W;
        if (i < n) {
            float_focus(i);
            host->set_row2(0);
        }
    } else if (area == CLOSE && !dir) {
        host->close();
    } else if (area == STAR && !dir) {
        UiQuick q;
        ui_quick_info(&q, it);
        int bit = q.name ? star_index(q.name) : -1;
        if (bit >= 0) s_stars[bit / 8] ^= 1u << (bit % 8);
    } else if (area == LIST && !(it->flags & S1_UI_FLAG_DISABLED)) {
        host->set_row2(1);
        int count = ui_choices(it), val = ui_index(it);
        if (dir) {
            if (count == 0 || move_index(val, count, dir) != val) change_value(it, dir, 0);
        } else if (count) {
            int i = ui_first(val, count, UI_VISIBLE) + (y - UI_CHOICES) / UI_CHOICE_H;
            if (y < UI_CHOICES + UI_VISIBLE * UI_CHOICE_H && i < count && i != val) {
                if (it->type == S1_UI_TOGGLE)
                    change_value(it, 1, 0);
                else
                    host->commit(it, i);
            }
        } else if (it->type == S1_UI_ACTION)
            activate(it);
        else if (it->type == S1_UI_INT)
            change_value(it, x < UI_QX + UI_QW / 2 ? -1 : 1, 0);
        float_relocate(it);
    }
}

static int stock_touch(uint16_t raw_x, uint16_t raw_y, uint16_t state1, uint16_t state2) {
    (void)state2;
    int menu = host->state->mode == S1_UI_MODE_MENU;
    /* Draw scales from LCD space; invert the normalized touch directly. */
    int x = (raw_x > 639 ? 639 : raw_x) * UI_W / 640;
    int y = (raw_y > 479 ? 479 : raw_y) * UI_H / 480;
    int area = hit_area(x, y), down = state1 == 1, dir = 0;
    if (down) {
        reset_touch();
        if (!area) return menu;
        stock_active = 1;
        stock_area = area;
        stock_last_y = y;
    } else if (!stock_active)
        return menu;
    else if (state1 == 3 && !s_slider) {
        int step = (menu ? ui_rows[1] - ui_rows[0] : UI_CHOICE_H) * 2 / 3;
        if (y >= stock_last_y + step)
            dir = -1;
        else if (y <= stock_last_y - step)
            dir = 1;
        else
            return 1;
        stock_dragged = 1;
        stock_last_y = y;
        area = stock_area;
        host->cancel_confirm();
    } else if (state1 == 2 && (stock_dragged || area != stock_area) && !s_slider) {
        reset_touch();
        return 1;
    } else if (state1 != 2 && state1 != 3)
        return 1;
    if (!s_slider) {
        if (area != PARAMS && area != LIST) host->cancel_confirm();
        if (menu)
            touch_menu(area, x, y, dir, down);
        else
            touch_quick(area, x, y, dir, down);
    }
    if (s_slider) {
        host->slider(s_slider, x, menu ? UI_BAR : UI_QBAR, menu ? UI_BAR_W : UI_QBAR_W);
        if (menu)
            sync_menu();
        else
            float_relocate(s_slider);
    }
    if (state1 == 2) reset_touch();
    if (menu && host->state->mode == S1_UI_MODE_MENU)
        host->select_tab(host->state->active_tab, host->state->nav_depth, s_focus == UI_MODULE);
    if ((s_slider || !down) && host->state->mode != S1_UI_MODE_CLOSED) host->invalidate();
    return 1;
}

/* Main menu: opaque RGBA8. Keep the quick bar and keyboard palette separate. */
#define MENU_BG       0x010101FFu
#define MENU_ALT      0x111111FFu
#define MENU_TEXT     0xDCDCDCFFu
#define MENU_DIM      0x3C3C3CFFu
#define MENU_MUTED    0x646464FFu
#define MENU_FRAME    0xFFAF16FFu
#define MENU_FOCUS    0xFFB316FFu

#define GOLD 0xE5A91AFFu
#define DISABLED 0x6B7280FFu
#define MUTED 0xAEB7C5FFu
#define PAPER 0xF5F7FAFFu
#define INK 0x121316FFu
#define CHIP 0x303641FFu

static void arrow(int x, int y, int right, uint32_t color) {
    static const int8_t r[] = {-5, -9, 4, 0, -5, 9, -1, 9, 8, 0, -1, -9};
    static const int8_t l[] = {5, -9, -4, 0, 5, 9, 1, 9, -8, 0, 1, -9};
    paint->path(x, y, right ? r : l, 6, color, 1);
}

typedef struct { uint32_t icon, line; } MenuColor;

static const MenuColor module_color[] = {
    [UI_GENERIC] = {MENU_TEXT, MENU_DIM},
    [UI_LUT]     = {0xFF2800FFu, 0x780000FFu},
    [UI_UNLOCK]  = {0x006EFFFFu, 0x003296FFu},
    [UI_TOOLS]   = {0x00B400FFu, 0x006400FFu},
    [UI_BACKUP]  = {0xA000FFFFu, 0x7800A0FFu},
    [UI_REMOTE]  = {0x2DD4BFFFu, 0x00645DFFu},
    [UI_CORE]    = {0xC8D0DCFFu, 0x4A5260FFu}
};

static void layers(int x, int y, uint32_t c) {
    static const int8_t top[] = {0, -27, 30, -13, 0, 1, -30, -13};
    static const int8_t layer[] = {-30, -8, 0, 6, 30, -8, 30, 0, 0, 14, -30, 0};
    paint->path(x, y, top, 4, c, 1);
    paint->path(x, y, layer, 6, c, 1);
    paint->path(x, y + 13, layer, 6, c, 1);
}

static void card(int x, int y, uint32_t c, uint32_t bg) {
    static const int8_t outline[] = {-20, -26, 8, -26, 20, -14, 20, 26, -20, 26};
    paint->path(x, y, outline, 5, c, 1);
    for (int i = -14; i < 6; i += 6) paint->rect(x + i, y - 21, 3, 12, bg);
    paint->rect(x - 14, y, 28, 20, bg);
}

static void module_icon(int mod, int y, uint32_t c) {
    static const int8_t lens[] = {12, -9, 29, -19, 29, 19, 12, 9};
    static const int8_t jaw[] = {-3, -4, -3, -17, 9, -29, 24, -29, 11, -16,
                                 19, -8, 31, -20, 31, -6, 19, 6, 6, 6};
    static const int8_t handle[] = {-30, 20, 0, -10, 11, 1, -19, 31};
    const int x = 72;
    switch (mod) {
    case UI_LUT:
        layers(x, y + 2, c);
        break;
    case UI_UNLOCK:
        paint->rect(x - 30, y - 20, 38, 40, c);
        paint->rect(x - 24, y - 14, 15, 5, MENU_BG);
        paint->path(x, y, lens, 4, c, 1);
        break;
    case UI_TOOLS:
        paint->path(x, y, jaw, 10, c, 1);
        paint->path(x, y, handle, 4, c, 1);
        break;
    case UI_REMOTE: {
        static const int8_t wave[] = {-31,-10, -16,-20, 0,-23, 16,-20, 31,-10,
                                       26,-4, 13,-12, 0,-15, -13,-12, -26,-4};
        static const int8_t mid[] = {-21,2, -10,-5, 0,-7, 10,-5, 21,2,
                                      16,8, 8,3, 0,1, -8,3, -16,8};
        paint->path(x, y, wave, 10, c, 1);
        paint->path(x, y, mid, 10, c, 1);
        paint->rect(x - 6, y + 11, 12, 12, c);
        break;
    }
    case UI_BACKUP:
        card(x, y, c, MENU_BG);
        break;
    default:
        paint->rect(x - 21, y - 21, 42, 42, c);
        paint->rect(x - 15, y - 15, 30, 30, MENU_BG);
        paint->rect(x - 9, y - 9, 18, 18, c);
        for (int i = -15; i <= 9; i += 12) {
            paint->rect(x + i, y - 29, 6, 8, c);
            paint->rect(x + i, y + 21, 6, 8, c);
            paint->rect(x - 29, y + i, 8, 6, c);
            paint->rect(x + 21, y + i, 8, 6, c);
        }
    }
}

static void group_icon(int id, int y, uint32_t c, uint32_t bg) {
    static const int8_t bolt[] = {-3, -28, 10, -28, 0, -6, 18, -6, -8, 29, -1, 6, -17, 6};
    static const int8_t play[] = {-7, -13, 14, 0, -7, 13};
    static const int8_t out[] = {0, -19, 22, 0, 0, 19, 0, 5, -19, 5, -19, -5, 0, -5};
    static const int8_t down[] = {-5, -26, 5, -26, 5, -6, 18, -6, 0, 13, -18, -6, -5, -6};
    int x = UI_GROUP_X + UI_GROUP_W / 2;
    switch (id) {
    case FREE:
        layers(x, y, c);
        break;
    case PRESETS:
        for (int i = 0; i < 4; ++i)
            paint->rect(x - 25 + (i % 2) * 28, y - 25 + (i / 2) * 28, 22, 22, c);
        break;
    case FILM:
        paint->rect(x - 28, y - 22, 56, 44, c);
        paint->rect(x - 16, y - 14, 32, 28, bg);
        for (int i = -1; i <= 1; ++i) {
            paint->rect(x - 24, y + i * 13 - 3, 5, 6, bg);
            paint->rect(x + 19, y + i * 13 - 3, 5, 6, bg);
        }
        break;
    case OUTPUT:
        paint->rect(x - 29, y - 24, 34, 48, c);
        paint->rect(x - 23, y - 18, 28, 36, bg);
        paint->path(x + 8, y, out, 7, c, 1);
        break;
    case CATALOG:
        for (int i = -1; i <= 1; ++i) {
            paint->rect(x - 27, y + 18 * i - 5, 10, 10, c);
            paint->rect(x - 10, y + 18 * i - 4, 37, 8, c);
        }
        break;
    case VIDEO:
        paint->rect(x - 30, y - 22, 60, 44, c);
        paint->rect(x - 24, y - 16, 48, 32, bg);
        paint->path(x, y, play, 3, c, 1);
        break;
    case CARDS:
        paint->rect(x - 27, y - 21, 6, 42, c);
        card(x + 5, y, c, bg);
        break;
    case CURTAIN:
        paint->rect(x - 26, y - 25, 52, 50, c);
        for (int i = -1; i <= 1; ++i) paint->rect(x - 20, y + i * 12 - 2, 40, 4, bg);
        break;
    case FOCUS:
        paint->rect(x - 28, y - 23, 56, 46, c);
        paint->rect(x - 22, y - 17, 44, 34, bg);
        paint->rect(x - 9, y - 23, 18, 46, bg);
        paint->rect(x - 28, y - 6, 56, 12, bg);
        paint->rect(x - 8, y - 8, 16, 16, c);
        break;
    case GUIDES:
        paint->rect(x - 28, y - 22, 56, 44, c);
        paint->rect(x - 23, y - 17, 46, 34, bg);
        paint->rect(x - 8, y - 17, 4, 34, c);
        paint->rect(x + 4, y - 17, 4, 34, c);
        paint->rect(x - 23, y - 7, 46, 4, c);
        paint->rect(x - 23, y + 3, 46, 4, c);
        break;
    case MONITOR:
        paint->rect(x - 28, y - 22, 56, 44, c);
        paint->rect(x - 23, y - 17, 46, 34, bg);
        paint->rect(x - 17, y + 1, 8, 12, c);
        paint->rect(x - 4, y - 7, 8, 20, c);
        paint->rect(x + 9, y - 13, 8, 26, c);
        break;
    case FALSE_COLOR:
        paint->rect(x - 28, y - 22, 56, 44, c);
        paint->rect(x - 23, y - 17, 46, 34, bg);
        for (int i = 0; i < 6; ++i)
            paint->rect(x - 19 + (i % 3) * 14, y - 12 + (i / 3) * 14, 10, 10, c);
        break;
    case EXPORT:
        paint->path(x, y, down, 7, c, 1);
        paint->rect(x - 26, y + 9, 52, 16, c);
        paint->rect(x - 20, y + 9, 40, 10, bg);
        break;
    case CONFIG:
        for (int i = 0; i < 2; ++i) {
            paint->rect(x - 28, y - 23 + i * 27, 56, 19, c);
            paint->rect(x - 23 + i * 34, y - 19 + i * 27, 12, 11, bg);
        }
        break;
    case SYSTEM:
        paint->rect(x - 24, y - 24, 48, 48, c);
        paint->rect(x - 4, y - 16, 8, 8, bg);
        paint->rect(x - 4, y - 3, 8, 19, bg);
        break;
    case QUICK:
        paint->path(x, y, bolt, 7, c, 1);
        break;
    default: /* Basic / General */
        for (int i = -1; i <= 1; ++i) {
            paint->rect(x - 28, y + 20 * i - 3, 56, 6, c);
            paint->rect(x + (i == 0 ? 8 : -17), y + 20 * i - 8, 10, 16, c);
        }
    }
}

static char *digits(char *out, unsigned v) {
    char tmp[10];
    int n = 0;
    do {
        tmp[n++] = '0' + v % 10;
        v /= 10;
    } while (v);
    while (n) *out++ = tmp[--n];
    *out = 0;
    return out;
}

enum { SLIDER_BADGE, SLIDER_LARGE, SLIDER_MENU };

static void slider(const S1UiItem *it, int x, int y, int width, uint32_t color, int style) {
    int range = it->u.num.max - it->u.num.min;
    int v = it->u.num.val ? *it->u.num.val - it->u.num.min : 0;
    int filled = range > 0 && v > 0 ? (v >= range ? width : v * width / range) : 0;
    int h = style == SLIDER_LARGE ? 10 : 6;
    int menu = style == SLIDER_MENU;
    paint->rect(x, y - (menu ? 1 : h / 2), width, menu ? 2 : h, menu ? color : 0x49515EFFu);
    paint->rect(x, y - h / 2, filled, h, color);
    paint->rect(x + filled - 3, y - h - 5, 6, 2 * h + 10, menu ? color : PAPER);
}

static void choice(const S1UiItem *it, int idx, char *out, unsigned cap) {
    if (it->type == S1_UI_TOGGLE) {
        out[0] = 'O';
        out[1] = idx ? 'N' : 'F';
        out[2] = idx ? 0 : 'F';
        out[3] = 0;
    } else
        host->choice(it, idx, out, cap);
}

static void divider_scroll(int x, int y, int h, int first, int rows, int n) {
    if (n <= rows) return;
    paint->rect(x, y, 4, h, CHIP);
    int size = h * rows / n;
    paint->rect(x, y + (h - size) * first / (n - rows), 4, size, GOLD);
}

/* Estimate advances in hundredths of an em. Size both language banks to
 * their cells without ellipsizing descriptor text. */
static int menu_units(const char *src) {
    char buf[128];
    const char *s = paint->translate(src, buf, sizeof(buf));
    int units = 0;
    while (*s) {
        uint8_t c = *s++;
        if ((c & 0xC0) == 0x80) continue;
        if (c >= 0x80 || c == 'W' || c == 'M' || c == 'w' || c == 'm' || c == '%' || c == '@')
            units += 100;
        else if (c == ' ' || c == 'l' || c == 'i' || c == '.' || c == '/')
            units += 40;
        else
            units += c >= 'A' && c <= 'Z' ? 76 : 62;
    }
    return units;
}

static void menu_text(int x, int cy, int width, int size, uint32_t color, const char *s, int center) {
    int units = menu_units(s);
    if (!units) return;
    if (size * units > width * 100) size = width * 100 / units;
    paint->text(x, cy, width, size, color, s, center);
}

static char *title_add(char *p, const char *end, const char *src) {
    char buf[128];
    const char *s = paint->translate(src, buf, sizeof(buf));
    const char *start = s;
    while (*s && p < end) *p++ = *s++;
    while (s > start && ((uint8_t)*s & 0xC0) == 0x80) { --s; --p; }
    *p = 0;
    return p;
}

__attribute__((noinline))
static void menu_header(const UiMenu *m, int tab, const S1UiItem *picker, int pos, int count) {
    uint32_t color = m->focus == UI_GROUP ? MENU_FOCUS : MENU_TEXT;
    if (s_help) {
        menu_text(UI_PARAMS, 30, UI_END - UI_PARAMS, 24, color,
                  picker ? "上下选择   SET 确认   BACK 取消|Up/Down: Select   SET: Confirm   BACK: Cancel"
                  : m->focus == UI_ITEM ? "上下选项   左右调值   SET 确认|Up/Down: Move   Left/Right: Adjust   SET: OK"
                  : "上下选择   SET 进入   BACK 返回|Up/Down: Select   SET: Enter   BACK: Return", 1);
        return;
    }
    char title[128];
    const char *end = title + sizeof(title) - 16; /* reserve space for the counter */
    char *p = title_add(title, end, host->tab_title(tab));
    if (m->group_count) {
        p = title_add(p, end, " > ");
        p = title_add(p, end, ui_group_title(m->groups[m->group]));
    }
    if (picker || m->parent) {
        p = title_add(p, end, " > ");
        p = title_add(p, end, picker ? picker->label : host->page_title());
    }
    p = title_add(p, end, "   ");
    if (!picker && m->parent && m->parent->u.subpage.fmt_summary) {
        char summary[96];
        summary[0] = 0;
        m->parent->u.subpage.fmt_summary(summary, sizeof(summary));
        title_add(p, end, summary);
    } else {
        p = digits(p, pos);
        *p++ = '/';
        digits(p, count);
    }
    menu_text(UI_PARAMS, 35, UI_END - UI_PARAMS, 38, color, title, 1);
}

static void key_hint(int x, int w, const char *key, const char *hint, int span) {
    paint->rect(x, 641, w, 30, CHIP);
    paint->clip_text(x, 656, w, 16, PAPER, key, 1);
    paint->clip_text(x + w + 10, 656, span, 18, 0xD2DAE6FFu, hint, 0);
}

static void keyboard(int tab, const char *title, const char *text, int row, int col) {
    static const char grid[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ_-";
    paint->clip_text(32, 28, 740, 25, GOLD, title, 0);
    paint->clip_text(820, 28, 172, 19, MUTED, "ASCII", 1);
    paint->rect(UI_KEYS_X, 72, 954, 64, CHIP);
    paint->clip_text(54, 104, 904, 30, PAPER, text, 0);
    for (int i = 0; i < 40; ++i) {
        int x = UI_KEYS_X + i % 10 * UI_KEY_W, y = UI_KEYS_Y + i / 10 * UI_KEY_H;
        int sel = i == row * 10 + col;
        char ch[2] = {i < 38 ? grid[i] : 0, 0};
        if (host->lowercase() && ch[0] >= 'A' && ch[0] <= 'Z') ch[0] += 32;
        paint->rect(x, y, UI_KEY_W - 6, UI_KEY_H - 6, sel ? GOLD : 0x1B1F26FFu);
        paint->clip_text(x, y + 53, UI_KEY_W - 6, 28, sel ? INK : PAPER, i == 38 ? "DEL" : i == 39 ? "OK" : ch, 1);
    }
    paint->rect(0, UI_KEYS_END, UI_W, UI_H - UI_KEYS_END, 0x0A0C0FFFu);
    key_hint(20, 54, "SET", "确认|Confirm", 132);
    key_hint(242, 62, "Fn1", "退格|Delete", 140);
    key_hint(560, 70, "BACK", "取消|Cancel", 128);
    paint->clip_text(782, 656, 222, 17, MUTED, host->tab_file(tab), 1);
}

static void rails(const UiMenu *m, const S1UiRuntimeState *st) {
    int tab = st->active_tab, total = st->plugin_count + 1;
    int first = ui_first(tab, total, UI_TABS);
    MenuColor category = module_color[ui_module(tab)];
    uint32_t edge = m->focus == UI_MODULE ? MENU_FRAME : category.line;
    UiBand gap = ui_tabs[tab - first];
    /* The separator steps left around the current tab. No closing stroke. */
    paint->rect(UI_SEAM - 6, 0, 6, gap.top - 5, edge);
    paint->rect(UI_X, gap.top - 5, UI_SEAM - UI_X, 5, edge);
    paint->rect(UI_X, gap.top, 6, gap.end - gap.top, edge);
    paint->rect(UI_X, gap.end, UI_SEAM - UI_X, 5, edge);
    paint->rect(UI_SEAM - 6, gap.end + 5, 6, UI_H - gap.end - 5, edge);
    for (int i = 0; i < UI_TABS && first + i < total; ++i)
        module_icon(ui_module(first + i), (ui_tabs[i].top + ui_tabs[i].end) / 2,
                    first + i == tab ? category.icon : MENU_MUTED);

    for (int i = 0; i < m->group_count; ++i) {
        UiBand band = ui_groups[i];
        uint32_t c = MENU_MUTED, bg = MENU_BG;
        if (i == m->group) {
            if (m->focus == UI_GROUP) {
                bg = MENU_FOCUS;
                c = MENU_BG;
                paint->rect(UI_GROUP_X, band.top, UI_GROUP_W, band.end - band.top, bg);
            } else
                c = m->focus == UI_MODULE ? MENU_FOCUS : category.icon;
        }
        group_icon(m->groups[i], (band.top + band.end) / 2, c, bg);
    }

    uint32_t line = m->focus == UI_MODULE ? MENU_DIM : m->focus == UI_GROUP ? MENU_FOCUS : category.line;
    paint->rect(UI_PARAMS, UI_TOP, UI_END - UI_PARAMS, 7, line);
    paint->rect(UI_PARAMS, UI_TOP + 7, 6, 671 - UI_TOP - 7, line);
}

/* The preview cursor changes only the ink; item focus inverts the entire row. */
static uint32_t row_ink(int row, int current, int focused, int disabled) {
    int solid = current && focused;
    uint32_t bg = row % 2 ? MENU_ALT : MENU_BG;
    if (solid) bg = disabled ? 0x332304FFu : MENU_FOCUS;
    if (bg != MENU_BG)
        paint->rect(UI_LIST, ui_rows[row], UI_END - UI_LIST, ui_rows[row + 1] - ui_rows[row], bg);
    if (disabled) return solid ? 0x828282FFu : MENU_DIM;
    return solid ? MENU_BG : current ? MENU_FOCUS : MENU_TEXT;
}

__attribute__((noinline))
static void parameter(const S1UiItem *it, int cy, uint32_t fg) {
    char buf[128];
    buf[0] = 0;
    const char *value = buf;
    int more = 0;
    switch (it->type) {
    case S1_UI_INT:
        paint->format_int(it, buf, sizeof(buf));
        menu_text(270, cy, UI_BAR - 290, 44, fg, it->label, 0);
        slider(it, UI_BAR, cy, UI_BAR_W, fg, SLIDER_MENU);
        menu_text(902, cy, 94, 34, fg, buf, 1);
        return;
    case S1_UI_ACTION:
        value = host->confirming(it) ? "确认?|Confirm?" : it->u.action.btn_text;
        break;
    case S1_UI_INFO:
        if (it->u.info.fmt_value) it->u.info.fmt_value(buf, sizeof(buf));
        break;
    case S1_UI_SUBPAGE:
        if (it->u.subpage.fmt_summary) it->u.subpage.fmt_summary(buf, sizeof(buf));
        more = 1;
        break;
    default:
        choice(it, ui_index(it), buf, sizeof(buf));
        more = it->type != S1_UI_TOGGLE;
        break;
    }
    if (more) arrow(982, cy, 1, fg);
    int right = more ? 958 : 990;
    int units = menu_units(value);
    int width = units * 38 / 100;
    if (width < 120) width = 120;
    if (width > 310) width = 310;
    int space = right - width - 290;
    if (units * 24 > width * 100 || menu_units(it->label) * 26 > space * 100) {
        /* Long status strings have a full second line, still within one row. */
        menu_text(270, cy - 17, right - 270, 30, fg, it->label, 0);
        menu_text(270, cy + 16, right - 270, 26, fg, value, 0);
    } else {
        menu_text(270, cy, space, 44, fg, it->label, 0);
        menu_text(right - width, cy, width, 40, fg, value, 1);
    }
}

static void menu_option(const S1UiItem *it, int idx, int cy, uint32_t fg) {
    char val[112], num[12];
    choice(it, idx, val, sizeof(val));
    digits(num, idx + 1);
    menu_text(265, cy, 70, 26, fg, num, 1);
    menu_text(340, cy, 535, 38, fg, val, 0);
    if (idx == ui_index(it)) menu_text(889, cy, 110, 24, fg, "当前|ACTIVE", 1);
}

/* A long catalog name can use both halves of the same quick-bar cell.
 * Split only on a UTF-8 boundary, after selecting the language bank. */
static void quick_name(int x, int cy, int width, uint32_t color, const char *s) {
    if (menu_units(s) * 16 <= width * 100) {
        menu_text(x, cy, width, 20, color, s, 0);
        return;
    }
    char text[112];
    char *end = title_add(text, text + sizeof(text) - 1, s);
    char *mid = text + (end - text) / 2;
    while (mid < end && ((uint8_t)*mid & 0xC0) == 0x80) ++mid;
    menu_text(x, cy + 10, width, 16, color, mid, 0);
    *mid = 0;
    menu_text(x, cy - 10, width, 16, color, text, 0);
}

__attribute__((noinline))
static void quick_options(const S1UiItem *it) {
    int count = ui_choices(it), current = ui_index(it);
    int first = ui_first(current, count, UI_VISIBLE);
    int x = UI_QX + 8, w = 406;
    for (int i = 0; i < UI_VISIBLE && first + i < count; ++i) {
        char val[112], num[12];
        int idx = first + i, y = UI_CHOICES + i * UI_CHOICE_H, cy = y + UI_CHOICE_H / 2;
        int active = idx == current;
        choice(it, idx, val, sizeof(val));
        digits(num, idx + 1);
        if (active)
            paint->rect(x, y + 2, w, UI_CHOICE_H - 4, GOLD);
        else
            paint->rect(x, y + UI_CHOICE_H - 1, w, 1, 0xFFFFFF27u);
        paint->clip_text(x + 4, cy, 46, 17, active ? INK : MUTED, num, 1);
        quick_name(x + 58, cy, w - 158, active ? INK : PAPER, val);
        if (active) paint->clip_text(x + w - 94, cy, 90, 16, INK, "当前|ACTIVE", 1);
    }
    divider_scroll(x + w + 5, UI_CHOICES + 4, UI_CHOICE_H * UI_VISIBLE - 8, first, UI_VISIBLE, count);
}

static void stock_menu(const S1UiRuntimeState *st) {
    const char *title, *text;
    uint8_t row, col;
    int typing = host->text_input(&title, &text, 0, &row, &col);
    paint->clear(typing ? 0x101216FFu : MENU_BG);
    if (typing) {
        keyboard(st->active_tab, title, text, row, col);
        return;
    }
    UiMenu m;
    ui_project(&m);
    uint16_t cursor;
    const S1UiItem *picker = host->picker(&cursor);
    int count = picker ? ui_choices(picker) : m.group_count;
    menu_header(&m, st->active_tab, picker, count ? 1 + (picker ? cursor : m.group) : 0, count);
    rails(&m, st);
    int n = picker ? count : m.count;
    int pos = picker ? cursor : m.row;
    int first = ui_first(pos, n, UI_ROWS);
    for (int i = 0; i < UI_ROWS; ++i) {
        int idx = first + i;
        int cy = (ui_rows[i] + ui_rows[i + 1]) / 2;
        const S1UiItem *it = !picker && idx < n ? m.items[idx] : 0;
        uint32_t fg = row_ink(i, idx < n && idx == pos, m.focus == UI_ITEM,
                              it && (it->flags & S1_UI_FLAG_DISABLED));
        if (it) parameter(it, cy, fg);
        else if (picker && idx < n) menu_option(picker, idx, cy, fg);
    }
}

static void quick_header(const UiQuick *q, const S1UiItem *it, int owner, int adjust) {
    static const int8_t star[] = {0, -16, 5, -5, 17, -5, 8, 3, 11, 15, 0, 8, -11, 15, -8, 3, -17, -5, -5, -5};
    char buf[96];
    paint->rect(UI_QX, UI_QY, UI_QW, UI_QEND - UI_QY, 0x101216A6u);
    paint->rect(UI_QX, UI_QY, UI_QW, UI_QHEAD - UI_QY, 0x080A0D91u);
    paint->rect(UI_QX, UI_QY, 5, UI_QHEAD - UI_QY, GOLD);
    if (q->name) {
        choice(q->name, ui_index(q->name), buf, sizeof(buf));
        paint->clip_text(45, 96, 52, 17, GOLD, host->tab_title(owner), 1);
        paint->rect(102, 84, 2, 24, CHIP);
        paint->clip_text(118, 96, 228, 23, PAPER, buf, 0);
        paint->path(378, 96, star, 10, ui_index(q->name) ? GOLD : DISABLED, q->favorite);
    } else
        paint->clip_text(49, 96, 290, 23, PAPER, host->tab_title(owner), 0);
    paint->rect(UI_QCLOSE, 80, 1, 32, CHIP);
    paint->clip_text(UI_QCLOSE, 96, 54, 22, PAPER, "X", 1);
    if (q->mode) {
        choice(q->mode, ui_index(q->mode), buf, sizeof(buf));
        paint->rect(47, 135, 122, 30, CHIP);
        paint->clip_text(47, 150, 122, 17, PAPER, buf, 1);
    }
    if (q->dither) {
        int on = ui_index(q->dither);
        paint->rect(176, 135, 116, 30, CHIP);
        paint->clip_text(176, 150, 116, 16, on ? PAPER : MUTED, on ? "抖动 开|Dither ON" : "抖动 关|Dither OFF", 1);
    }
    if (q->strength) {
        paint->format_int(q->strength, buf, sizeof(buf));
        slider(q->strength, 308, 150, 58, GOLD, SLIDER_BADGE);
        paint->clip_text(371, 150, 76, 17, PAPER, buf, 1);
    }
    paint->clip_text(50, 189, 214, 19, adjust ? GOLD : PAPER, it->label, 0);
    paint->clip_text(264, 189, 181, 16, MUTED, adjust ? "左右调整|Left / Right" : "向下调整|Down: Adjust", 1);
}

static void quick_body(const S1UiItem *it) {
    char buf[96];
    buf[0] = 0;
    if (it->type == S1_UI_INT) {
        paint->format_int(it, buf, sizeof(buf));
        paint->clip_text(60, 265, 370, 44, GOLD, buf, 1);
        slider(it, UI_QBAR, UI_QBAR_Y, UI_QBAR_W, GOLD, SLIDER_LARGE);
        for (int i = 0; i <= 10; ++i) paint->rect(UI_QBAR + UI_QBAR_W * i / 10 - 1, 352, 2, i % 5 ? 6 : 12, MUTED);
        paint->clip_text(48, 397, 60, 26, PAPER, "-", 1);
        paint->clip_text(382, 397, 60, 26, PAPER, "+", 1);
    } else if (it->type == S1_UI_ACTION) {
        paint->clip_text(52, 326, 386, 24, GOLD, it->u.action.btn_text, 1);
    } else if (it->type == S1_UI_INFO) {
        if (it->u.info.fmt_value) it->u.info.fmt_value(buf, sizeof(buf));
        paint->clip_text(52, 326, 386, 21, PAPER, buf, 1);
    } else
        quick_options(it);
}

__attribute__((noinline)) static void render_quick_bar(const S1UiRuntimeState *st) {
    if (st->disp_peek) return;
    const S1UiItem *items[UI_CAP];
    int n = host->items(items, UI_CAP);
    int cur = host->cursor(), adjust = host->row2();
    if (!n) return;
    if (cur >= n) cur = n - 1;
    UiQuick q;
    ui_quick_info(&q, items[cur]);
    quick_header(&q, items[cur], st->active_float_idx, adjust);
    quick_body(items[cur]);

    paint->rect(UI_QX, UI_STRIP, UI_W - 2 * UI_QX, UI_STRIP_END - UI_STRIP, 0x101216ADu);
    arrow(53, 572, 0, MUTED);
    arrow(971, 572, 1, MUTED);
    int first = ui_first(cur, n, UI_VISIBLE);
    for (int i = 0; i < UI_VISIBLE && first + i < n; ++i) {
        int x = UI_CELL_X + i * UI_CELL_W, active = first + i == cur;
        const S1UiItem *it = items[first + i];
        if (active) {
            paint->rect(x + 2, 540, UI_CELL_W - 4, 64, adjust ? 0x3B3321FFu : GOLD);
            if (adjust) paint->rect(x + 2, 600, UI_CELL_W - 4, 4, GOLD);
        } else if (i)
            paint->rect(x, 550, 1, 44, 0xFFFFFF38u);
        uint32_t fg = active ? (adjust ? GOLD : INK) : PAPER;
        paint->clip_text(x + 8, 572, UI_CELL_W - 16, 20, it->flags & S1_UI_FLAG_DISABLED ? DISABLED : fg, it->label, 1);
    }
    paint->rect(UI_HINT_X, UI_HINT_Y, UI_W - UI_QX - UI_HINT_X, UI_STRIP - 4 - UI_HINT_Y, 0x1012168Cu);
    paint->clip_text(496, UI_STRIP - 23, 490, 17, PAPER,
          q.lut ? "SET 确认并关闭     DISP 暂隐     BACK 返回|SET Apply & Close     DISP Hide     BACK Return"
                : "SET 选择     DISP 暂隐     BACK 返回|SET Select     DISP Hide     BACK Return",
          1);
}

static int draw_ready(const S1UiSkinDraw *d) {
    return d && d->clear && d->rect && d->path && d->text && d->clip_text &&
           d->translate && d->format_int;
}

static int render_stock_menu(const S1UiSkinDraw *draw) {
    if (!draw_ready(draw)) return 0;
    paint = draw;
    stock_menu(host->state);
    paint = 0;
    return 1;
}

static int render_stock_bar(const S1UiSkinDraw *draw) {
    if (!draw_ready(draw)) return 0;
    paint = draw;
    render_quick_bar(host->state);
    paint = 0;
    return 1;
}

static const S1UiSkinOps stock_ops = {
    .abi_version = S1_UI_SKIN_ABI, .skin_name = "UI_STOCK",
    .render_menu = render_stock_menu, .render_quick_bar = render_stock_bar,
    .menu_key_override = stock_key, .menu_touch_hit = stock_touch,
    .quick_bar_touch_hit = stock_touch, .mode_changed = stock_mode
};

__attribute__((section(".text.plugin_init")))
int plugin_init(const S1SdkApi *api) {
    if (!api || api->abi_major != 2 || api->abi_minor < 5 ||
        api->struct_size < offsetof(S1UiSkinSdk, ui_register_skin) +
                           sizeof(((const S1UiSkinSdk *)0)->ui_register_skin))
        return -1;
    const S1UiSkinSdk *sdk = (const S1UiSkinSdk *)api;
    if (!sdk->ui_skin_host || !sdk->ui_register_skin) return -1;
    const S1UiSkinHost *h = sdk->ui_skin_host();
    if (!h || h->abi_version != S1_UI_SKIN_ABI ||
        h->struct_size < offsetof(S1UiSkinHost, menu_path) || !h->state ||
        !h->module || !h->tab_file || !h->tab_title || !h->page_title || !h->items || !h->cursor ||
        !h->picker || !h->count || !h->choice || !h->confirming || !h->row2 || !h->text_input ||
        !h->lowercase || !h->select_tab || !h->set_cursor || !h->set_row2 || !h->peek ||
        !h->cancel_confirm || !h->set_picker || !h->text_key || !h->trigger || !h->adjust ||
        !h->commit || !h->slider || !h->invalidate || !h->close) return -2;
    host = h;
    int rc = sdk->ui_register_skin(STOCK_SLOT, &stock_ops);
    if (!rc) {
        s_focus = UI_MODULE;
        for (unsigned i = 0; i <= S1_UI_MAX_PLUGINS; ++i) {
            s_group[i] = 0;
            s_anchor[i] = 0;
        }
        /* Normally registered before entry. Also handle switching skins
         * while a built-in menu is already showing. */
        stock_mode(h->state->mode);
    }
    return rc;
}
