/* TOOLS.S1P Submodule 3: Live View Composition Guides (Frame Lines, Grids, Safe Areas).
 *
 * Pure integer Zero-FPU, zero-libc. Pushes {frame, grid, safe} to Core Live View renderer
 * via s1_sdk_set_lv_guides() — never touches photo/video pixels.
 * Optional per-feature Quick Float exposure controlled by s_gd_float_en (inside Guide Settings):
 *   OFF (default) -> zero guide entries in TOOLS Quick Float
 *   ON            -> exposes Guides master toggle (+ Frame/Grid/Safe when master is ON) in
 *                    TOOLS Quick Float, participating in Core's unified hotkey auto-merge!
 */
#ifndef TOOLS_GUIDES_H
#define TOOLS_GUIDES_H

#include <stdint.h>
#include "s1_ui_skin_abi.h"

#define GD_FRAME_COUNT 8u
#define GD_GRID_COUNT  8u
#define GD_SAFE_COUNT  4u

static const char *const k_gd_frame_opts[GD_FRAME_COUNT] = {
    "关闭|OFF",
    "2.39:1",
    "1.85:1",
    "16:9",
    "4:3",
    "9:16",
    "2.00:1",
    "1:1",
};

static const char *const k_gd_grid_opts[GD_GRID_COUNT] = {
    "关闭|OFF",
    "三分线|Thirds",
    "黄金分割|Golden",
    "中心十字|Center Cross",
    "4x4 网格|4x4 Grid",
    "对角线|Diagonals",
    "三分 + 十字|3x3 + Cross",
    "三分 + 对角|3x3 + Diag",
};

static const char *const k_gd_safe_opts[GD_SAFE_COUNT] = {
    "关闭|OFF",
    "90% 动作区|90% Action",
    "80% 字幕区|80% Title",
    "双安全区|Both",
};

static int32_t s_gd_enabled  = 0;
static int32_t s_gd_frame    = 0;
static int32_t s_gd_grid     = 0;
static int32_t s_gd_safe     = 0;
static int32_t s_gd_float_en = 0;

static void tools_sync_guides_float_visibility(void);

static void gd_clamp_state(void) {
    s_gd_enabled  = s_gd_enabled  ? 1 : 0;
    s_gd_float_en = s_gd_float_en ? 1 : 0;
    if (s_gd_frame < 0 || s_gd_frame >= (int32_t)GD_FRAME_COUNT) s_gd_frame = 0;
    if (s_gd_grid  < 0 || s_gd_grid  >= (int32_t)GD_GRID_COUNT)  s_gd_grid  = 0;
    if (s_gd_safe  < 0 || s_gd_safe  >= (int32_t)GD_SAFE_COUNT)  s_gd_safe  = 0;
}

static void gd_push_core(void) {
    gd_clamp_state();
    S1UiLvGuides g;
    if (s_gd_enabled) {
        g.frame    = (uint8_t)s_gd_frame;
        g.grid     = (uint8_t)s_gd_grid;
        g.safe     = (uint8_t)s_gd_safe;
        g.reserved = 0u;
    } else {
        g.frame = 0u;
        g.grid  = 0u;
        g.safe  = 0u;
        g.reserved = 0u;
    }
    (void)s1_sdk_set_lv_guides(s_tools_api, &g);
}

static uint32_t gd_app(char *dst, uint32_t pos, uint32_t cap, const char *s) {
    if (!dst || !s || cap == 0u) return pos;
    while (*s && pos + 1u < cap) dst[pos++] = *s++;
    dst[pos] = '\0';
    return pos;
}

static uint32_t gd_app_part(char *dst, uint32_t pos, uint32_t cap, const char *bilingual, int en) {
    if (!dst || !bilingual || cap == 0u) return pos;
    const char *sep = 0;
    for (const char *p = bilingual; *p; ++p) {
        if (*p == '|') { sep = p; break; }
    }
    if (!sep) return gd_app(dst, pos, cap, bilingual);
    const char *s = en ? (sep + 1) : bilingual;
    const char *e = en ? 0 : sep;
    while (*s && (!e || s < e) && pos + 1u < cap) dst[pos++] = *s++;
    dst[pos] = '\0';
    return pos;
}

static void gd_fmt_settings_summary(char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    if (!s_gd_enabled) {
        (void)gd_app(buf, 0u, cap, "关闭|OFF");
        return;
    }
    gd_clamp_state();
    if (!s_gd_frame && !s_gd_grid && !s_gd_safe) {
        (void)gd_app(buf, 0u, cap, "开启 (未选)|ON (None)");
        return;
    }
    /* Fit all three values in the built-in LCD's 278 px cell. Leave the
     * full labels in the pickers, Quick Float and Remote option lists. */
    static const char *const grid[GD_GRID_COUNT] = {
        0, "三分线|Thirds", "黄金分割|Golden", "中心十字|Cross", "4x4",
        "对角线|Diag", "三分+十字|3x3+Ctr", "三分+对角|3x3+X",
    };
    static const char *const safe[GD_SAFE_COUNT] = { 0, "90%", "80%", "双区|Both" };
    const char *parts[] = { s_gd_frame ? k_gd_frame_opts[s_gd_frame] : 0,
                            grid[s_gd_grid], safe[s_gd_safe] };
    uint32_t p = 0;
    for (int en = 0; en < 2; ++en) {
        if (en) p = gd_app(buf, p, cap, "|");
        uint32_t start = p;
        for (unsigned i = 0; i < 3; ++i) {
            if (!parts[i]) continue;
            if (p != start) p = gd_app(buf, p, cap, " ");
            p = gd_app_part(buf, p, cap, parts[i], en);
        }
    }
}

static void on_gd_enabled_chg(int32_t nv) {
    s_gd_enabled = nv ? 1 : 0;
    tools_sync_guides_float_visibility();
    gd_push_core();
    if (s_gd_enabled && !s_gd_frame && !s_gd_grid && !s_gd_safe && s_tools_api && s_tools_api->ui_show_toast) {
        s_tools_api->ui_show_toast(
            "构图辅助已开启\n请选择画幅线、网格或安全区|Guides ON\nSelect frame, grid or safe area",
            S1_UI_TOAST_INFO);
    }
}

static void on_gd_param_chg(int32_t nv) {
    (void)nv;
    gd_push_core();
}

static void on_gd_float_en_chg(int32_t nv) {
    s_gd_float_en = nv ? 1 : 0;
    tools_sync_guides_float_visibility();
    if (s_tools_api && s_tools_api->ui_show_toast) {
        s_tools_api->ui_show_toast(
            s_gd_float_en ? "已加入 TOOLS 快捷浮窗|Added to TOOLS Quick Float"
                          : "已移出 TOOLS 快捷浮窗|Removed from TOOLS Quick Float",
            S1_UI_TOAST_INFO);
    }
}

static void gd_reset_defaults(void) {
    s_gd_enabled  = 0;
    s_gd_frame    = 0;
    s_gd_grid     = 0;
    s_gd_safe     = 0;
    s_gd_float_en = 0;
}

static void gd_init(void) {
    tools_sync_guides_float_visibility();
    gd_push_core();
}

static void gd_on_deinit(uint32_t reason) {
    (void)reason;
    S1UiLvGuides off = { 0u, 0u, 0u, 0u };
    (void)s1_sdk_set_lv_guides(s_tools_api, &off);
}

#endif /* TOOLS_GUIDES_H */
