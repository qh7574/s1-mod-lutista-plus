/* Included by s1_ui_mgr.c. Reuse the existing detector, FLOAT lifecycle
 * and display path, but never collect these controls into a merged bar. */
#ifndef S1_UI_POSE_BAR_H
#define S1_UI_POSE_BAR_H

enum { UI_POSE_FLOAT = -2 };
static const S1UiPoseBar *s_pose_bar;
static int32_t s_pose_hk = -1;
static uint8_t s_pose_tab, s_pose_armed;
static uint32_t s_pose_rgb = 0xFFFFFF00u;

/* A template selected in the normal guide menu has its own lifetime.
 * Once taken into the panel, keep its geometry but show it only with
 * that panel, including transitions straight to another quick bar. */
static uint8_t s_pose_paired;

int ui_pose_active(void) {
    return s_ui.mode == S1_UI_MODE_FLOAT && s_active_float_hk == UI_POSE_FLOAT;
}

/* On an event-driven filter LONG can arrive on release, after even a
 * complete press/release of the shutter. Do not reopen on that old hold. */
static void ui_pose_press(uint16_t k, int shutter) {
    if (shutter || k == S1_KEY_ID_PLAY || k == S1_KEY_ID_MOVIE)
        s_pose_armed = 0;
    else if (k == hotkey_enum_to_key_id(s_pose_hk))
        s_pose_armed = !s_prog.active && s_ui.mode != S1_UI_MODE_MENU && !shutter_held();
}

static void ui_disconnect_pose_bar(void) {
    if (!s_pose_bar) return;
    if (ui_pose_active()) ui_close(0);
    __atomic_store_n(&s_pose_bar, 0, __ATOMIC_RELEASE);
    if (s_pose_hk >= 0 && s_lp_handles[s_pose_hk] != S1_KEY_INVALID_HANDLE) {
        (void)s1_key_unregister(s_lp_handles[s_pose_hk]);
        s_lp_handles[s_pose_hk] = S1_KEY_INVALID_HANDLE;
    }
    s_pose_hk = -1;
    __atomic_store_n(&s_pose_rgb, 0xFFFFFF00u, __ATOMIC_RELAXED);
}

static int ui_float_owns_key(int32_t hk);

static int ui_link_pose_bar(const S1UiPoseBar *bar, unsigned key, uint32_t rgba) {
    if (!bar || key > S1_UI_HOTKEY_OPT_COUNT || key == S1_UI_HOTKEY_WB) return -1;
    if (!s_pose_bar) {
        if (s_loading_slot != 2) return -1;
#ifndef S1_HOST_TEST
        if (((uintptr_t)bar & 3u) || !skin_span((uintptr_t)bar, sizeof(*bar)) ||
            !skin_code((uintptr_t)bar->open) || !skin_code((uintptr_t)bar->unbind) ||
            !skin_code((uintptr_t)bar->key) || !skin_code((uintptr_t)bar->touch) ||
            !skin_code((uintptr_t)bar->draw)) return -1;
#endif
        if (!bar->open || !bar->unbind || !bar->key || !bar->touch || !bar->draw) return -1;
        uint8_t tab = 0;
        while (tab < s_ui.plugin_count && s_plugins[tab].owner_slot != 2) ++tab;
        if (tab == s_ui.plugin_count) return -1;
        s_pose_tab = tab;
        __atomic_store_n(&s_pose_bar, bar, __ATOMIC_RELEASE);
    } else if (bar != s_pose_bar) return -1;
    __atomic_store_n(&s_pose_rgb, rgba & 0xFFFFFF00u, __ATOMIC_RELAXED);
    if (s_pose_hk != (int32_t)key - 1) {
        if (key && s_ui.mode == S1_UI_MODE_MENU && ui_float_owns_key((int32_t)key - 1)) {
            s1_ui_show_toast("按键已占用，保留原绑定|Key busy, binding kept", S1_UI_TOAST_WARN);
            return S1_POSE_KEY_TAKEN;
        }
        s_pose_armed = 0;
        s_pose_hk = (int32_t)key - 1;
        ui_sync_long_press_bindings();
        if (s_pose_hk >= 0 && !s_global_float_en && s_ui.mode == S1_UI_MODE_MENU)
            s1_ui_show_toast("请开启浮窗总开关|Enable Global Quick Float", S1_UI_TOAST_WARN);
    }
    return 0;
}

/* Reconcile both registration orders and subsequent menu changes. Existing
 * bars keep their keys even when all of their optional rows are hidden. */
static void ui_pose_unbind(void) {
    s_pose_armed = 0;
    s_pose_hk = -1;
    s_pose_bar->unbind();
    if (s_ui.mode == S1_UI_MODE_MENU)
        s1_ui_show_toast("该键不可用，姿态快捷键已关闭|Key unavailable; Pose shortcut off", S1_UI_TOAST_WARN);
}

static int ui_pose_key(const S1KeyEventInfo *ev) {
    uint16_t k = ev->key_id;
    if (!ui_lv_overlay_allowed() || k == S1_KEY_ID_PLAY || k == S1_KEY_ID_MOVIE) {
        ui_close(0);
        return S1_KEY_PASS;
    }
    int set = k == S1_KEY_ID_CENTER || k == S1_KEY_ID_JOY_CENTER;
    if ((set || k == S1_KEY_ID_DISP) && ev->ev_type != S1_KEY_EV_PRESS) return S1_KEY_CONSUME;
    if (k == S1_KEY_ID_DISP) {
        s_ui.disp_peek ^= 1u;
    } else {
        int rc = s_pose_bar->key(k);
        if (rc == S1_POSE_BAR_PASS) return S1_KEY_PASS;
        if (rc == S1_POSE_BAR_CLOSE) {
            if (set) s_set_tail = k;
            ui_close(0);
            return S1_KEY_CONSUME;
        }
        s_ui.disp_peek = 0;
    }
    s1_ui_invalidate();
    return S1_KEY_CONSUME;
}

static int ui_pose_touch(uint16_t x, uint16_t y, uint16_t st1, uint16_t st2) {
    if (s_ui.disp_peek || !ui_lv_overlay_allowed()) return 0;
    int rc = s_pose_bar->touch(x, y, st1, st2);
    if (rc == S1_POSE_BAR_CLOSE) ui_close(0);
    else if (rc == S1_POSE_BAR_HANDLED) s1_ui_invalidate();
    return rc != S1_POSE_BAR_PASS;
}

uint32_t ui_pose_rgb(void) {
    return __atomic_load_n(&s_pose_rgb, __ATOMIC_RELAXED);
}

int ui_draw_pose_bar(const S1UiSkinDraw *draw, int has_guide) {
    if (!ui_pose_active()) return 0;
    const S1UiPoseBar *bar = __atomic_load_n(&s_pose_bar, __ATOMIC_ACQUIRE);
    if (has_guide && bar && !s_ui.disp_peek && ui_lv_overlay_allowed()) bar->draw(draw);
    return 1;
}

#endif
