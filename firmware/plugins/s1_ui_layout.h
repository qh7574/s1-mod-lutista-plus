#ifndef S1_UI_LAYOUT_H
#define S1_UI_LAYOUT_H

#include "s1_ui_abi.h"

/* Shared half-open LCD coordinates. Input and drawing use the same windows. */
enum {
    UI_W = 1024, UI_H = 682, UI_X = 11, UI_SEAM = 128, UI_PARAMS = 233,
    UI_LIST = 247, UI_END = 1010, UI_TOP = 56, UI_BOTTOM = 667,
    UI_TABS = 6, UI_GROUPS = 7, UI_ROWS = 8, UI_GROUP_X = 137, UI_GROUP_W = 87,
    UI_BAR = 720, UI_BAR_W = 170,
    UI_KEYS_X = 32, UI_KEYS_Y = 158, UI_KEY_W = 96, UI_KEY_H = 112, UI_KEYS_END = 630,
    UI_QX = 30, UI_QY = 68, UI_QW = 430, UI_QEND = 444,
    UI_QCLOSE = 406, UI_QSTAR = 350, UI_QHEAD = 124,
    UI_CHOICES = 212, UI_CHOICE_H = 46, UI_VISIBLE = 5,
    UI_QBAR = 64, UI_QBAR_W = 362, UI_QBAR_Y = 332,
    UI_HINT_X = 488, UI_HINT_Y = 490,
    UI_STRIP = 532, UI_STRIP_END = 612, UI_CELL_X = 72, UI_CELL_W = 176,
    UI_CAP = 32
};

enum { UI_MODULE, UI_GROUP, UI_ITEM };
enum { UI_GENERIC, UI_LUT, UI_UNLOCK, UI_TOOLS, UI_BACKUP, UI_REMOTE, UI_CORE };
enum {
    GENERAL, BASIC, FREE, PRESETS, OUTPUT, CATALOG, VIDEO, CARDS,
    CURTAIN, FOCUS, EXPORT, CONFIG, SYSTEM, QUICK
};

/* MC892 V2.40: the three columns have independent, non-uniform pitches.
 * Tab spans are the openings, excluding the 5 px horizontal arms. */
typedef struct { uint16_t top, end; } UiBand;
static const UiBand ui_tabs[UI_TABS] = {
    {93, 177}, {176, 259}, {258, 341}, {341, 424}, {423, 506}, {505, 589}
};
static const UiBand ui_groups[UI_GROUPS] = {
    {56, 124}, {134, 202}, {213, 280}, {291, 359}, {369, 437}, {447, 515}, {525, 593}
};
static const uint16_t ui_rows[UI_ROWS + 1] = {75, 149, 223, 296, 370, 444, 518, 592, UI_BOTTOM};

typedef struct {
    const S1UiItem *items[UI_CAP], *parent;
    uint8_t flat[UI_CAP], groups[UI_GROUPS];
    uint8_t focus, group, group_count, row, count;
} UiMenu;

typedef struct {
    const S1UiItem *name, *strength, *mode, *dither;
    uint8_t lut, favorite;
} UiQuick;

static inline int ui_first(int cur, int count, int rows) {
    int first = cur - rows / 2;
    if (first > count - rows) first = count - rows;
    return first > 0 ? first : 0;
}

static inline int ui_index(const S1UiItem *it) {
    if (it->type == S1_UI_PICKER && it->u.picker.val) return *it->u.picker.val;
    if (it->type == S1_UI_ENUM && it->u.enm.val) return *it->u.enm.val;
    if (it->type == S1_UI_TOGGLE && it->u.toggle.val) return !!*it->u.toggle.val;
    return 0;
}

#endif
