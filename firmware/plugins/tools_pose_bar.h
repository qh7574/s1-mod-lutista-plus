/* Live-view pose controls. The regular menu and merged TOOLS bar still
 * own the same selection and placement. No pack discovery or timer here. */
#ifndef TOOLS_POSE_BAR_H
#define TOOLS_POSE_BAR_H

static const S1UiSkinHost *s_pose_bar_host;
static int32_t s_pose_shortcut, s_pose_bound, s_pose_color;
/* WB stays available to LUT. Stored ordinals are local, not S1KeyId. */
static const uint8_t k_pose_keys[] = {
    S1_UI_HOTKEY_NONE, S1_UI_HOTKEY_FN1, S1_UI_HOTKEY_FN2, S1_UI_HOTKEY_AFON,
    S1_UI_HOTKEY_Q, S1_UI_HOTKEY_ISO, S1_UI_HOTKEY_EXPOSE, S1_UI_HOTKEY_LVF, S1_UI_HOTKEY_JOY_C
};
static const char *const k_pose_key_opts[] = {
    "关闭|Off", "长按 Fn1|Hold Fn1", "长按 Fn2|Hold Fn2", "长按 AF-ON|Hold AF-ON",
    "长按 Q 键|Hold Q", "长按 ISO|Hold ISO", "长按曝光补偿|Hold EV",
    "长按 LVF|Hold LVF", "长按摇杆中键|Hold joystick"
};
static const char *const k_pose_colors[] = {
    "白色|White", "琥珀|Amber", "青色|Cyan", "珊瑚|Coral"
};
#define POSE_AMBER 0xFFB316FFu
#define POSE_PAPER 0xF5F7FAFFu
static const uint32_t k_pose_rgba[] = {0xFFFFFFFFu, POSE_AMBER, 0x54E3F4FFu, 0xFF778AFFu};
_Static_assert(POSE_LEN(k_pose_keys) == POSE_LEN(k_pose_key_opts), "pose shortcuts");
_Static_assert(POSE_LEN(k_pose_colors) == POSE_LEN(k_pose_rgba), "pose palette");

static void pose_bar_prepare(int enabled) {
    s_pose_shortcut = s_pose_bound = s_pose_color = 0;
    const S1UiSkinHost *h = enabled ? pose_card_host() : 0;
    s_pose_bar_host = h && h->abi_version == S1_UI_SKIN_ABI &&
        h->struct_size >= offsetof(S1UiSkinHost, link_pose_bar) + sizeof(h->link_pose_bar) &&
        h->link_pose_bar ? h : 0;
}

enum {
    PB_PREV, PB_TITLE, PB_NEXT, PB_LIBRARY, PB_CLOSE,
    PB_MOVE, PB_MIRROR, PB_TURN, PB_COLOR, PB_SCALE, PB_COUNT,
    PB_HEIGHT = S1_POSE_STRIP_HEIGHT, PB_BOTTOM = 682 - PB_HEIGHT
};
/* Shared by rendering and touch, in logical LCD coordinates. */
static const uint16_t k_pb_bounds[2][6] = {
    {0, 156, 492, 648, 870, 1024},
    {0, 214, 418, 618, 804, 1024}
};
static uint8_t s_pb_focus, s_pb_down, s_pb_cancel, s_pb_moving;
static int8_t s_pb_dir;
static unsigned s_pb_cards;
static void pose_bar_configure(int32_t unused);

static void pose_bar_unbind(void) { s_pose_shortcut = s_pose_bound = 0; }

/* No borrowed card pointers in the display callback. A pack can only
 * change in a live menu session, never while the bar is open. */
static void pose_bar_select(unsigned custom, unsigned id) {
    on_pose_float_template((int32_t)(custom ? POSE_LEN(k_pose_opts) - 1u + id : id));
}

static void pose_bar_open(void) {
    s_pb_focus = PB_TITLE;
    s_pb_moving = 0;
    s_pb_down = PB_COUNT;
    s_pb_cards = pose_custom_count();
    if (!s_pose_custom && !s_pose_template) pose_bar_select(0, 1);
}

static void pose_bar_step(int dir) {
    int id = s_pose_custom ? s_pose_custom : s_pose_template;
    int n = s_pose_custom ? (int)s_pb_cards : (int)POSE_LEN(k_pose_opts) - 1;
    if (n > 0) pose_bar_select(s_pose_custom != 0, 1 + (id - 1 + dir + n) % n);
}

static int pose_bar_action(unsigned cell, int dir) {
    switch (cell) {
    case PB_PREV: case PB_NEXT: pose_bar_step(cell == PB_PREV ? -1 : 1); break;
    case PB_TITLE: pose_bar_step(dir); break;
    case PB_CLOSE: return S1_POSE_BAR_CLOSE;
    case PB_MOVE: s_pb_moving ^= 1; break;
    case PB_LIBRARY:
        if (s_pb_cards) pose_bar_select(!s_pose_custom, 1);
        break;
    case PB_MIRROR:
        s_pose_mirror ^= 1;
        on_pose_adjust(0);
        break;
    case PB_TURN:
        s_pose_turn = (s_pose_turn + 3 + dir) % 3;
        on_pose_adjust(0);
        break;
    case PB_COLOR:
        s_pose_color = (s_pose_color + POSE_LEN(k_pose_colors) + dir) % POSE_LEN(k_pose_colors);
        pose_bar_configure(0);
        break;
    case PB_SCALE:
        s_pose_size += dir * 4;
        if (s_pose_size < 40) s_pose_size = 40;
        if (s_pose_size > 100) s_pose_size = 100;
        on_pose_adjust(0);
        break;
    }
    return S1_POSE_BAR_HANDLED;
}

static int pose_bar_limit(int v) {
    return v < -100 ? -100 : v > 100 ? 100 : v;
}

static int pose_bar_move(int x, int y) {
    x = pose_bar_limit(x);
    y = pose_bar_limit(y);
    if (x != s_pose_x || y != s_pose_y) {
        s_pose_x = x;
        s_pose_y = y;
        on_pose_adjust(0);
    }
    return S1_POSE_BAR_HANDLED;
}

static int pose_bar_key(uint16_t k) {
    s_pb_cancel = 1;
    int set = k == S1_KEY_ID_CENTER || k == S1_KEY_ID_JOY_CENTER;
    int up = k == S1_KEY_ID_UP || k == S1_KEY_ID_JOY_UP;
    int down = k == S1_KEY_ID_DOWN || k == S1_KEY_ID_JOY_DOWN;
    int left = k == S1_KEY_ID_LEFT || k == S1_KEY_ID_JOY_LEFT;
    int right = k == S1_KEY_ID_RIGHT || k == S1_KEY_ID_JOY_RIGHT;
    if (k == S1_KEY_ID_BACK || k == S1_KEY_ID_BACK_ALT || k == S1_KEY_ID_Q_MENU)
        return S1_POSE_BAR_CLOSE;
    if (s_pb_moving && (up || down || left || right))
        return pose_bar_move(s_pose_x + 5*(right-left), s_pose_y + 5*(down-up));
    if (set) return pose_bar_action(s_pb_focus, 1);
    if (up || down) {
        /* Move vertically to the same column. Never change a pose while
         * moving focus within the lower toolbar. */
        s_pb_focus = (up ? 0 : 5) + s_pb_focus % 5;
        if (!s_pb_cards && s_pb_focus == PB_LIBRARY) s_pb_focus = PB_TITLE;
    } else if ((left || right) && s_pb_focus >= PB_MOVE) {
        s_pb_focus = PB_MOVE + (s_pb_focus - PB_MOVE + (left ? 4 : 1)) % 5;
    } else if (k == S1_KEY_ID_FRONT_DIAL_L || k == S1_KEY_ID_FRONT_DIAL_R) {
        s_pb_moving = 0;
        do {
            s_pb_focus = (s_pb_focus + (k == S1_KEY_ID_FRONT_DIAL_L ? PB_COUNT-1 : 1)) % PB_COUNT;
        } while (s_pb_focus == PB_LIBRARY && !s_pb_cards);
    } else if (k == S1_KEY_ID_REAR_DIAL_L || k == S1_KEY_ID_REAR_DIAL_R) {
        int dir = k == S1_KEY_ID_REAR_DIAL_L ? -1 : 1;
        if (s_pb_focus >= PB_MIRROR || s_pb_focus == PB_LIBRARY)
            return pose_bar_action(s_pb_focus, dir);
        if (s_pb_focus == PB_MOVE || s_pb_focus == PB_CLOSE) {
            s_pb_moving = 0;
            s_pb_focus = PB_SCALE;
            return pose_bar_action(PB_SCALE, dir);
        }
        s_pb_focus = dir < 0 ? PB_PREV : PB_NEXT;
        pose_bar_step(dir);
    } else if (left || right || k == S1_KEY_ID_CTRL_DIAL_L || k == S1_KEY_ID_CTRL_DIAL_R) {
        s_pb_moving = 0;
        int prev = left || k == S1_KEY_ID_CTRL_DIAL_L;
        s_pb_focus = prev ? PB_PREV : PB_NEXT;
        pose_bar_step(prev ? -1 : 1);
    } else return S1_POSE_BAR_PASS;
    return S1_POSE_BAR_HANDLED;
}

enum { PB_DRAG = PB_COUNT + 1, PB_MINUS_END = 870, PB_PLUS_START = 956 };

static int pose_bar_touch(uint16_t rx, uint16_t ry, uint16_t phase, uint16_t second) {
    /* Same 640 x 480 touch packet as the stock-style menu. A release
     * may carry a lifted contact. Never turn it into a top-left tap. */
    static int16_t x0, y0, pos_x, pos_y;
    int valid = rx < 640 && ry < 480;
    int x = (rx * 1024 + 512) / 640, y = (ry * 682 + 341) / 480;
    unsigned cell = PB_COUNT;
    if (valid && (y < PB_HEIGHT || y >= PB_BOTTOM)) {
        unsigned row = y >= PB_BOTTOM, i = 0;
        while (i < 4 && x >= k_pb_bounds[row][i+1]) ++i;
        cell = row * 5 + i;
    }
    int dir = cell != PB_SCALE ? 1 : x < PB_MINUS_END ? -1 : x >= PB_PLUS_START;
    if (phase == 1) {
        s_pb_down = cell;
        s_pb_dir = dir;
        s_pb_cancel = 0;
        x0 = x; y0 = y;
        if (cell != PB_COUNT) s_pb_focus = cell;
        else if (s_pb_moving && valid) {
            pos_x = s_pose_x; pos_y = s_pose_y;
            s_pb_down = PB_DRAG;
        }
    }
    if (s_pb_down == PB_COUNT) return S1_POSE_BAR_PASS;
    unsigned start = s_pb_down;
    if (second || (!valid && phase != 2)) s_pb_cancel = 1;
    if (phase == 2) s_pb_down = PB_COUNT;
    if (start == PB_DRAG) {
        if (valid && !s_pb_cancel && (phase == 2 || phase == 3))
            return pose_bar_move(pos_x + (x-x0)/3, pos_y + (y-y0)/2);
    } else {
        /* Allow a small slide at the border, but never cross-activate
         * a neighbour or convert a drag to a click. */
        if (valid && (cell != start || s_pb_dir != dir) &&
            (x-x0 > 8 || x0-x > 8 || y-y0 > 8 || y0-y > 8)) s_pb_cancel = 1;
        if (phase == 2 && !s_pb_cancel) {
            if (start != PB_MOVE) s_pb_moving = 0;
            if (s_pb_dir) return pose_bar_action(start, s_pb_dir);
        }
    }
    return S1_POSE_BAR_HANDLED;
}

static void pose_bar_strip(const S1UiSkinDraw *d, unsigned row) {
    const uint16_t *edges = k_pb_bounds[row];
    int y = row ? PB_BOTTOM : 0;
    d->rect(0, y, 1024, PB_HEIGHT, 0x090B0FDFu);
    d->rect(0, row ? y : PB_HEIGHT - 1, 1024, 1, 0xFFFFFF60u);
    for (int i = 1; i < 5; ++i) d->rect(edges[i], y + 10, 1, PB_HEIGHT - 20, 0xFFFFFF4Du);
    if (row != s_pb_focus / 5u) return;
    int col = s_pb_focus % 5, x = edges[col] + 4, w = edges[col + 1] - x - 4;
    d->rect(x, y + 3, w, 2, POSE_AMBER);
    d->rect(x, y + PB_HEIGHT - 5, w, 2, POSE_AMBER);
    d->rect(x, y + 5, 2, PB_HEIGHT - 10, POSE_AMBER);
    d->rect(x + w - 2, y + 5, 2, PB_HEIGHT - 10, POSE_AMBER);
}

/* Center the pair, keeping the ordinal outside the name's clip budget. */
static void pose_bar_caption(const S1UiSkinDraw *d, int y, unsigned custom) {
    char buf[12], title[48];
    unsigned id = custom ? custom : (unsigned)s_pose_template;
    unsigned total = custom ? s_pb_cards : POSE_LEN(k_pose_opts) - 1;
    const char *name = custom ? s_pose_title : d->translate(k_pose_opts[id], title, sizeof(title));
    /* Card names may be 23 wide ASCII glyphs. Allow a full em each and
     * abbreviate on a UTF-8 boundary rather than obscuring either neighbor. */
    int w = 0, size = 26, count = 0, cut = 0;
    for (int i = 0; name[i]; ++i) {
        uint8_t c = (uint8_t)name[i];
        if ((c & 0xC0u) == 0x80u) continue;
        if (count++ == 10) cut = i;
        w += custom || c >= 0x80u ? 26 : 16;
    }
    if (w > 216) {
        if (count > 12) {
            for (int i = 0; i < cut; ++i) title[i] = name[i];
            gd_app(title, cut, sizeof(title), "..");
            name = title;
            count = 12;
        }
        size = 216 / count;
        w = size * count;
    }
    unsigned p = mon_app_u32(buf, 0, sizeof(buf), id);
    buf[p++] = '/';
    int digits = 16 * mon_app_u32(buf, p, sizeof(buf), total);
    int x = (k_pb_bounds[0][1] + k_pb_bounds[0][2] - w - 16 - digits) / 2;
    d->clip_text(x, y, w, size, POSE_AMBER, name, 1);
    d->clip_text(x + w + 16, y, digits, 25, POSE_AMBER, buf, 1);
}

static void pose_bar_draw(const S1UiSkinDraw *d) {
    static const int8_t prev[] = {5,-11, -6,0, 5,11, 5,6, -1,0, 5,-6};
    static const int8_t next[] = {-5,-11, 6,0, -5,11, -5,6, 1,0, -5,-6};
    static const char *const turns[] = {"旋转 0°|Rotate 0°", "左转 90°|Left 90°", "右转 90°|Right 90°"};
    unsigned custom = s_pose_custom;
    int y = PB_HEIGHT / 2;
    pose_bar_strip(d, 0);
    d->path(28, y, prev, 6, POSE_PAPER, 1);
    d->clip_text(39, y, 104, 26, POSE_PAPER, "上一姿|Prev", 1);
    pose_bar_caption(d, y, custom);
    d->clip_text(505, y, 104, 26, POSE_PAPER, "下一姿|Next", 1);
    d->path(620, y, next, 6, POSE_PAPER, 1);
    d->clip_text(658, y, 202, 25, POSE_PAPER, !s_pb_cards ? "图库 1/1|Library 1/1" :
                 custom ? "图库 2/2|Library 2/2" : "图库 1/2|Library 1/2", 1);
    d->clip_text(880, y, 134, 26, 0xFF7770FFu, "关闭|Off", 1);
    pose_bar_strip(d, 1);
    y += PB_BOTTOM;
    d->clip_text(10, y - 12, 194, 22, s_pb_moving ? POSE_AMBER : POSE_PAPER,
                 s_pb_moving ? "完成移动|Done" : "移动|Move", 1);
    d->clip_text(10, y + 12, 194, 18, 0xCAD3DFFFu,
                 s_pb_moving ? "方向键或拖动|Arrows or drag" : custom ? "POSE.S1G" : "内置图库|Built-in", 1);
    d->clip_text(224, y, 184, 25, s_pose_mirror ? POSE_AMBER : POSE_PAPER,
                 s_pose_mirror ? "已镜像|Mirrored" : "镜像|Mirror", 1);
    d->clip_text(428, y, 180, 25, s_pose_turn ? POSE_AMBER : POSE_PAPER, turns[s_pose_turn], 1);
    d->rect(655, y - 8, 16, 16, k_pose_rgba[s_pose_color]);
    d->clip_text(677, y, 112, 25, k_pose_rgba[s_pose_color], k_pose_colors[s_pose_color], 1);
    char buf[8];
    unsigned p = mon_app_u32(buf, 0, sizeof(buf), s_pose_size);
    gd_app(buf, p, sizeof(buf), "%");
    d->rect(PB_MINUS_END, y - 13, 1, 26, 0xFFFFFF4Du);
    d->rect(PB_PLUS_START, y - 13, 1, 26, 0xFFFFFF4Du);
    d->rect(828, y - 1, 18, 2, POSE_PAPER);
    d->clip_text(PB_MINUS_END, y, PB_PLUS_START-PB_MINUS_END, 24, POSE_PAPER, buf, 1);
    d->rect(981, y - 1, 18, 2, POSE_PAPER);
    d->rect(989, y - 9, 2, 18, POSE_PAPER);
}

static const S1UiPoseBar k_pose_bar = {
    pose_bar_open, pose_bar_unbind, pose_bar_key, pose_bar_touch, pose_bar_draw
};

static void pose_bar_configure(int32_t unused) {
    (void)unused;
    if (!s_pose_bar_host) return;
    if ((unsigned)s_pose_shortcut >= POSE_LEN(k_pose_keys)) s_pose_shortcut = 0;
    if ((unsigned)s_pose_color >= POSE_LEN(k_pose_rgba)) s_pose_color = 0;
    int rc = s_pose_bar_host->link_pose_bar(&k_pose_bar, k_pose_keys[s_pose_shortcut],
                                            k_pose_rgba[s_pose_color]);
    if (rc < 0) s_pose_bar_host = 0;
    else if (rc == S1_POSE_KEY_TAKEN) s_pose_shortcut = s_pose_bound;
    else s_pose_bound = s_pose_shortcut;
}

#endif
