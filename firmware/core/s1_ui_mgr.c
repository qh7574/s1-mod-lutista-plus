/* Lutista+ (DC-S1 V2.40) Cine Rail Menu Panel & 2-Row Live View Quick Float Manager.
 *
 * Strictly implements .docs/lutista-ui-design-spec.md + lutista-ui-prototype.html:
 *   1. Native Menu Entry: Hooks Setup -> Others -> Online Manual (0x005CAFD4 %4==0)
 *   2. Top Plugin Tabs + built-in CORE tab; 7-row scrollable list; SUBPAGE stack
 *   3. Auto-injected per-plugin float controls ("快速浮窗呼出开关" & "浮窗呼出快捷键")
 *      whenever float_items != NULL, with cross-plugin hotkey conflict detection Toast!
 *   4. Live View 2-Row Translucent Float:
 *        - Triggered by long-press (~450ms) of plugin's bound Fn key (short press
 *          re-injected cleanly to stock; disabled float -> zero-overhead passthrough!)
 *        - Row 1 (options): LEFT / RIGHT / FRONT_DIAL
 *        - Row 2 (concrete choices/value): UP / DOWN / REAR_DIAL / MENU-SET
 *        - DISP: temporary peek hide/restore
 *        - BACK: close float + flush KV
 *        - HALF/FULL shutter: close and pass to stock without a config write
 *   5. Auto KV persistence via s1_kv for S1_UI_FLAG_PERSIST items + float settings
 *      + CORE global float master switch (no save in shutter callbacks or rendering).
 */
#include <stdint.h>
#include "s1_ui_abi.h"
#include "s1_key_abi.h"
#include "s1_kv_abi.h"
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"
#include "s1_hook.h"
#include "s1_ui_skin.h"
#include "s1_ui_pose_geometry.h"

typedef struct {
    uint8_t               in_use;
    int8_t                owner_slot;
    char                  file_name[16];
    S1KvHandle            kv;
    const S1UiPluginDesc *desc;
    int32_t               float_en;
    int32_t               float_hotkey; /* 0..8 -> FN1/FN2/AFON/Q/WB/ISO/EV/LVF/JOY_C */
    S1UiItem              inj_float_en;
    S1UiItem              inj_float_key;
    uint16_t              menu_cursor;
    uint16_t              float_cursor;
} S1UiPluginRec;

typedef struct {
    const S1UiPage *page;
    const S1UiItem *entry;
    uint16_t        cursor;
} S1UiNavFrame;

/* Session-only bookmark. The navigation frames survive close and Quick Float;
 * their borrowed pointers must match the live menu tree before reuse. */
typedef struct {
    const S1UiItem *item;
    uint16_t choice;
    uint8_t valid, tab, depth, tab_focus, picker;
} S1UiMenuPosition;

typedef struct {
    const S1UiItem *item;
    uint16_t cursor;
    uint8_t  valid;
    uint8_t  row2_focus;
} S1UiFloatPosition;

typedef struct {
    uint8_t  active;
    uint8_t  kind;
    uint32_t until_tick;
    char     msg[S1_UI_TOAST_MAX];
} S1UiToast;

static const char *const S_HOTKEY_OPTS[S1_UI_HOTKEY_OPT_COUNT] = {
    "长按 Fn1|Hold Fn1",
    "长按 Fn2|Hold Fn2",
    "长按 AF-ON|Hold AF-ON",
    "长按 Q 键|Hold Q",
    "长按 WB|Hold WB",
    "长按 ISO|Hold ISO",
    "长按曝光补偿|Hold EV",
    "长按 LVF|Hold LVF",
    "长按摇杆中键|Hold JoyBtn"
};

static S1UiRuntimeState s_ui;
static S1UiPluginRec    s_plugins[S1_UI_MAX_PLUGINS];
static S1UiNavFrame     s_nav[S1_UI_NAV_DEPTH];
static S1UiMenuPosition s_menu_position;
static S1UiFloatPosition s_float_pos[S1_UI_HOTKEY_OPT_COUNT];
static S1UiToast        s_toast;
static S1UiProgressState s_prog;
static s1_ui_lv_hud_cb_fn s_lv_hud_cb = 0;
static void              *s_lv_hud_ctx = 0;
static S1UiLvGuides       s_lv_guides;
static S1LvPoseSnapshot   s_lv_pose;
static S1LvPoseInk       *s_lv_ink;
static uint32_t           s_lv_pose_revision; /* Low bits: visible, v3 */
static uint32_t           s_lv_pose_lock;
static S1UiLvMonitorBar   s_lv_mon_bar;
static S1KvHandle       s_core_kv = S1_KV_INVALID_HANDLE;
static int32_t          s_global_float_en = 1;
static uint16_t         s_core_cursor = 0u;
static const S1UiItem  *s_confirm_item = 0;
static const S1UiItem  *s_picker_item = 0;
static uint16_t         s_picker_cursor = 0u;
static uint8_t          s_tab_focus = 0u;
static uint8_t          s_float_row2_focus = 0u;
static int32_t          s_active_float_hk = -1;
static uint16_t         s_float_hk_cursor[S1_UI_HOTKEY_OPT_COUNT];

/* --- LCD Touch tracking state (uiTSK thread, zero locks needed) --- */
static uint8_t          s_touch_active  = 0u; /* 1 = current DOWN started inside our UI */
static uint8_t          s_touch_dragged = 0u; /* 1 = vertical list scroll drag occurred */
static uint8_t          s_touch_slider  = 0u; /* 1 = dragging an S1_UI_INT slider bar */
static int32_t          s_touch_last_y  = 0;

static void ui_reset_touch_state(void) {
    s_touch_active  = 0u;
    s_touch_dragged = 0u;
    s_touch_slider  = 0u;
    s_touch_last_y  = 0;
}

/* --- Pure-ASCII English 4x10 Grid Text Input Modal --- */
#define S1_TXT_ROWS 4u
#define S1_TXT_COLS 10u
#define S1_TXT_CAP  24u
/* Cells 0..37 are literal ASCII chars; 38 = DEL (backspace); 39 = OK (confirm) */
static const char k_txt_grid[40] = {
    '0','1','2','3','4','5','6','7','8','9',
    'A','B','C','D','E','F','G','H','I','J',
    'K','L','M','N','O','P','Q','R','S','T',
    'U','V','W','X','Y','Z','_','-','<','#'
};

static uint8_t          s_txt_open = 0u;
static uint8_t          s_txt_lower = 0u;
static uint8_t          s_txt_max  = 15u;
static uint8_t          s_txt_row  = 1u;
static uint8_t          s_txt_col  = 0u;
static char             s_txt_title[64];

/* Remote text-input interceptor (when triggered from Web UI, capture without popping camera keyboard) */
static uint8_t          s_rtxt_capture = 0u;
static uint8_t          s_rtxt_pending = 0u;
static uint8_t          s_rtxt_max     = 15u;
static char             s_rtxt_title[64];
static char             s_rtxt_init[S1_TXT_CAP];
static s1_ui_text_cb_fn s_rtxt_cb      = 0;
static void            *s_rtxt_ctx     = 0;
static char             s_txt_buf[S1_TXT_CAP];
static s1_ui_text_cb_fn s_txt_cb   = 0;
static void            *s_txt_ctx  = 0;
static int32_t          s_loading_slot = -1;
static char             s_loading_file[16];
static uint32_t         s_last_tick = 0u;

/* One immutable dispatch table. Loading and teardown are serialized by the
 * slot loader; a frame acquires a single snapshot before calling the skin. */
static S1UiSkinOps s_skin_ops;
static int32_t s_skin_owner = -1;
static uint32_t s_skin_image_size;
/* Consume only the repeat/release following a SET close. */
static uint16_t s_set_tail;
static uint8_t s_save_pending, s_save_queued, s_save_full_seen;
static uint32_t s_save_epoch;
static void ui_close(int from_shutter);
static int ui_flush_all_kv(void);
static int shutter_held(void);
static int ui_lv_overlay_allowed(void);
static void ui_disconnect_pose_bar(void);

void ui_skin_set_image_size(uint32_t bytes) { s_skin_image_size = bytes; }

const S1UiSkinOps *ui_active_skin(void) {
    return __atomic_load_n(&s_skin_owner, __ATOMIC_ACQUIRE) >= 0 ? &s_skin_ops : 0;
}

#ifndef S1_HOST_TEST
static int skin_span(uintptr_t addr, uint32_t size) {
    uint32_t base = S1_PLUGIN_SLOT_VA(s_loading_slot);
    return addr >= base && size <= s_skin_image_size && addr - base <= s_skin_image_size - size;
}

static int skin_code(uintptr_t pc) {
    return !pc || ((pc & 1u) && skin_span(pc - 1u, 2u));
}
#endif

int ui_register_skin(int32_t owner_slot, const S1UiSkinOps *ops) {
    if (owner_slot < 0 || owner_slot >= (int32_t)S1_PLUGIN_MAX_SLOTS ||
        owner_slot != s_loading_slot || !ops || ui_active_skin()) return -1;
#ifndef S1_HOST_TEST
    if (((uintptr_t)ops & 3u) || !skin_span((uintptr_t)ops, sizeof(*ops))) return -2;
#endif
    if (ops->abi_version != S1_UI_SKIN_ABI || !ops->skin_name ||
        !ops->render_menu || !ops->render_quick_bar) return -3;
    unsigned len = 0;
    for (; len < 32; ++len) {
#ifndef S1_HOST_TEST
        if (!skin_span((uintptr_t)ops->skin_name, len + 1u)) return -2;
#endif
        if (!ops->skin_name[len]) break;
    }
    if (!len || len == 32) return -3;
#ifndef S1_HOST_TEST
    if (!skin_code((uintptr_t)ops->render_menu) || !skin_code((uintptr_t)ops->render_quick_bar) ||
        !skin_code((uintptr_t)ops->menu_key_override) || !skin_code((uintptr_t)ops->mode_changed) ||
        !skin_code((uintptr_t)ops->menu_touch_hit) || !skin_code((uintptr_t)ops->quick_bar_touch_hit))
        return -2;
#endif
    s_skin_ops = *ops;
    __atomic_store_n(&s_skin_owner, owner_slot, __ATOMIC_RELEASE);
    return 0;
}

void ui_unregister_skin(int32_t owner_slot) {
    if (owner_slot == 2) ui_disconnect_pose_bar();
    if (owner_slot < 0 || owner_slot != __atomic_load_n(&s_skin_owner, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&s_skin_owner, -1, __ATOMIC_RELEASE);
    ui_reset_touch_state();
    s_ui.dirty = 1;
}

void ui_skin_shutdown(void) {
    ui_disconnect_pose_bar();
    ui_unregister_skin(__atomic_load_n(&s_skin_owner, __ATOMIC_ACQUIRE));
}

static void skin_mode_changed(void) {
    const S1UiSkinOps *ops = ui_active_skin();
    if (ops && ops->mode_changed) ops->mode_changed(s_ui.mode);
}

/* Dynamic Core telemetry buffers for CORE tab INFO rows */
static void fmt_core_entry(char *buf, uint32_t cap);
static void fmt_core_slots(char *buf, uint32_t cap);
static void fmt_core_tick(char *buf, uint32_t cap);
static int  act_core_save(void *ctx);
static void on_global_float_chg(int32_t v);

static const S1UiItem S_CORE_ITEMS[5] = {
    {
        .type = S1_UI_TOGGLE,
        .flags = S1_UI_FLAG_PERSIST,
        .persist_id = 1u,
        .label = "浮窗总开关|Global Quick Float",
        .u.toggle = { &s_global_float_en, on_global_float_chg }
    },
    {
        .type = S1_UI_ACTION,
        .flags = 0u,
        .persist_id = 0u,
        .label = "立即保存全部配置到卡|Flush KV Config Now",
        .u.action = { "保存|SAVE", act_core_save, 0 }
    },
    {
        .type = S1_UI_INFO,
        .flags = 0u,
        .persist_id = 0u,
        .label = "原生菜单入口|Native Menu Entry",
        .u.info = { 0u, fmt_core_entry }
    },
    {
        .type = S1_UI_INFO,
        .flags = 0u,
        .persist_id = 0u,
        .label = "槽位 / 活跃 Hook|Plugins / Hooks",
        .u.info = { 500u, fmt_core_slots }
    },
    {
        .type = S1_UI_INFO,
        .flags = 0u,
        .persist_id = 0u,
        .label = "uiTSK 实时心跳|uiTSK Heartbeat",
        .u.info = { 500u, fmt_core_tick }
    }
};

#ifndef S1_HOST_TEST
typedef void (*fw_online_manual_fn)(uint32_t mode, uint32_t flag);
static fw_online_manual_fn s_next_online_manual = 0;
static S1HookId            s_online_manual_id = S1_HOOK_INVALID_ID;

typedef void (*fw_touch_msg_free_fn)(void *msg_buf);
static fw_touch_msg_free_fn s_next_touch_free = 0;
static S1HookId             s_touch_free_id = S1_HOOK_INVALID_ID;
extern void s1_ui_render_get_viewport(int32_t *out_w, int32_t *out_h);
#endif

static S1KeyHandle s_ui_key_all_h = S1_KEY_INVALID_HANDLE;
static S1KeyHandle s_lp_handles[S1_UI_HOTKEY_OPT_COUNT] = {
    S1_KEY_INVALID_HANDLE, S1_KEY_INVALID_HANDLE, S1_KEY_INVALID_HANDLE,
    S1_KEY_INVALID_HANDLE, S1_KEY_INVALID_HANDLE, S1_KEY_INVALID_HANDLE,
    S1_KEY_INVALID_HANDLE, S1_KEY_INVALID_HANDLE, S1_KEY_INVALID_HANDLE
};

static void ui_str_copy(char *dst, uint32_t cap, const char *src) {
    if (!dst || cap == 0u) return;
    if (!src) { dst[0] = '\0'; return; }
    uint32_t i = 0u;
    while (src[i] && i < cap - 1u) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static uint32_t ui_append_str(char *dst, uint32_t pos, uint32_t cap, const char *s) {
    if (!dst || !s || cap == 0u) return pos;
    while (*s && pos + 1u < cap) dst[pos++] = *s++;
    dst[pos] = '\0';
    return pos;
}

static uint32_t ui_append_u32(char *dst, uint32_t pos, uint32_t cap, uint32_t v) {
    char tmp[12];
    uint32_t n = 0u;
    if (v == 0u) tmp[n++] = '0';
    else {
        while (v > 0u && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
    while (n > 0u && pos + 1u < cap) dst[pos++] = tmp[--n];
    if (cap > 0u) dst[pos] = '\0';
    return pos;
}

static void make_persist_key(uint16_t pid, char out[16]) {
    uint32_t p = 0u;
    out[p++] = '_';
    out[p++] = 'u';
    p = ui_append_u32(out, p, 16u, pid);
    out[p] = '\0';
}

static void fmt_core_entry(char *buf, uint32_t cap) {
    ui_str_copy(buf, cap, "设置→其他→在线使用手册");
}

static void fmt_core_slots(char *buf, uint32_t cap) {
    uint32_t p = 0u;
    p = ui_append_u32(buf, p, cap, s_ui.plugin_count);
    p = ui_append_str(buf, p, cap, "/12 UI · ");
    p = ui_append_u32(buf, p, cap, s1_hook_active_count());
    (void)ui_append_str(buf, p, cap, " Hooks");
}

static void fmt_core_tick(char *buf, uint32_t cap) {
    uint32_t p = 0u;
    p = ui_append_str(buf, p, cap, "TICK #");
    (void)ui_append_u32(buf, p, cap, s_last_tick);
}

static int act_core_save(void *ctx) {
    (void)ctx;
    int rc = shutter_held() ? S1_KV_ERR_IO : ui_flush_all_kv();
    s1_ui_show_toast(rc == S1_KV_OK ? "全部配置已写入 S1_UD_A/B.BIN" : "KV 写入失败",
                     rc == S1_KV_OK ? S1_UI_TOAST_OK : S1_UI_TOAST_WARN);
    return rc;
}

static void ui_sync_long_press_bindings(void);
static void ui_notify_float_change(uint8_t changed_idx);

static void on_inj_float_hotkey_chg(int32_t nv) {
    (void)nv;
    ui_sync_long_press_bindings();
    if (s_ui.active_tab < s_ui.plugin_count)
        ui_notify_float_change(s_ui.active_tab);
}

static void on_global_float_chg(int32_t v) {
    s_ui.global_float_en = v ? 1u : 0u;
    if (s_core_kv >= 0) (void)s1_kv_set_i32(s_core_kv, "_g_flt", v ? 1 : 0);
    ui_sync_long_press_bindings();
}

static uint16_t hotkey_enum_to_key_id(int32_t hk) {
    switch (hk) {
        case 0: return S1_KEY_ID_FN1;
        case 1: return S1_KEY_ID_FN2;
        case 2: return S1_KEY_ID_AF_ON;
        case 3: return S1_KEY_ID_Q_MENU;
        case 4: return S1_KEY_ID_WB;
        case 5: return S1_KEY_ID_ISO;
        case 6: return S1_KEY_ID_EXPOSE;
        case 7: return S1_KEY_ID_LVF;
        case 8: return S1_KEY_ID_JOY_CENTER;
        default: return 0u;
    }
}

static int32_t default_hotkey_to_opt_idx(uint8_t hk) {
    if (hk >= S1_UI_HOTKEY_FN1 && hk <= S1_UI_HOTKEY_JOY_C)
        return (int32_t)(hk - S1_UI_HOTKEY_FN1);
    return 0;
}

static int ui_float_owns_key(int32_t hk) {
    for (uint8_t i = 0; i < s_ui.plugin_count; ++i) {
        const S1UiPluginRec *r = &s_plugins[i];
        if (r->in_use && r->desc && r->desc->float_items && r->desc->float_count &&
            r->float_en && r->float_hotkey == hk) return 1;
    }
    return 0;
}

#include "s1_ui_pose_bar.h"

static int ui_is_full_list_item(const S1UiItem *it) {
    if (!it) return 0;
    if (it->type == S1_UI_PICKER) return 1;
    if (it->type == S1_UI_ENUM && it->u.enm.count > 2u) return 1;
    return 0;
}

static void ui_commit_full_list_item(const S1UiItem *it, int32_t idx) {
    if (!it) return;
    if (it->type == S1_UI_PICKER && it->u.picker.val) {
        *it->u.picker.val = idx;
        if (it->u.picker.on_change) it->u.picker.on_change(idx);
    } else if (it->type == S1_UI_ENUM && it->u.enm.val) {
        *it->u.enm.val = idx;
        if (it->u.enm.on_change) it->u.enm.on_change(idx);
    }
}

uint16_t s1_ui_picker_count(const S1UiItem *it) {
    if (!it) return 0u;
    if (it->type == S1_UI_ENUM) return it->u.enm.count;
    if (it->type != S1_UI_PICKER) return 0u;
    if (it->u.picker.get_count) return it->u.picker.get_count(it->u.picker.ctx);
    return it->u.picker.count;
}

void s1_ui_picker_label(const S1UiItem *it, uint16_t idx, char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    buf[0] = '\0';
    if (!it) return;
    if (it->type == S1_UI_ENUM) {
        if (it->u.enm.opts && idx < it->u.enm.count && it->u.enm.opts[idx])
            ui_str_copy(buf, cap, it->u.enm.opts[idx]);
        return;
    }
    if (it->type != S1_UI_PICKER) return;
    if (it->u.picker.get_label) {
        it->u.picker.get_label(idx, buf, cap, it->u.picker.ctx);
        return;
    }
    uint16_t cnt = it->u.picker.count;
    if (it->u.picker.opts && idx < cnt && it->u.picker.opts[idx])
        ui_str_copy(buf, cap, it->u.picker.opts[idx]);
}

const S1UiItem *s1_ui_get_active_picker(uint16_t *out_cursor) {
    if (out_cursor) *out_cursor = s_picker_cursor;
    return s_picker_item;
}

int s1_ui_is_tab_focused(void) {
    return (s_ui.mode == S1_UI_MODE_MENU && s_ui.nav_depth == 0u && s_picker_item == 0 && s_tab_focus != 0u) ? 1 : 0;
}

int s1_ui_is_float_row2_focused(void) {
    return (s_ui.mode == S1_UI_MODE_FLOAT && s_float_row2_focus != 0u) ? 1 : 0;
}

/* --- UTF-8-Safe Balanced 2-Line Wrapper (shared by render_toast & host tests) --- */
static uint32_t ui_utf8_clen(const char *s, uint32_t pos) {
    uint8_t c = (uint8_t)s[pos];
    if (c == 0u) return 0u;
    uint32_t n = (c < 0x80u) ? 1u : ((c & 0xE0u) == 0xC0u ? 2u : ((c & 0xF0u) == 0xE0u ? 3u : 4u));
    for (uint32_t j = 1u; j < n; ++j) {
        if (s[pos + j] == '\0') return j;
    }
    return n;
}

static int32_t ui_utf8_cpx(uint8_t lead, uint8_t sz) {
    return (lead < 0x80u) ? (((int32_t)sz * 60) / 100) : (int32_t)sz;
}

static int ui_is_soft_break(const char *s, uint32_t pos, uint32_t clen) {
    if (clen == 1u) {
        char c = s[pos];
        return (c == ' ' || c == ',' || c == ';' || c == ':' || c == '/' || c == '-' || c == ')');
    }
    if (clen == 3u) {
        uint8_t b0 = (uint8_t)s[pos], b1 = (uint8_t)s[pos + 1u], b2 = (uint8_t)s[pos + 2u];
        /* Chinese punctuation: ，；：）！ (EF BC 8C/9B/9A/89/81) and 。、 (E3 80 82/81) */
        if (b0 == 0xEFu && b1 == 0xBCu &&
            (b2 == 0x8Cu || b2 == 0x9Bu || b2 == 0x9Au || b2 == 0x89u || b2 == 0x81u))
            return 1;
        if (b0 == 0xE3u && b1 == 0x80u && (b2 == 0x82u || b2 == 0x81u))
            return 1;
    }
    return 0;
}

static void ui_fit_utf8_line(const char *s, uint8_t sz, int32_t max_px, char *dst, uint32_t cap) {
    if (!dst || cap < 4u) { if (dst && cap > 0u) dst[0] = '\0'; return; }
    int32_t px = 0;
    int32_t ell_px = ((int32_t)sz * 120) / 100;
    uint32_t p = 0u, safe_p = 0u;
    int trunc = 0;
    while (s[p]) {
        uint32_t clen = ui_utf8_clen(s, p);
        int32_t cw = ui_utf8_cpx((uint8_t)s[p], sz);
        if (px + cw > max_px || p + clen >= cap) { trunc = 1; break; }
        if (px + cw + ell_px <= max_px && p + clen + 2u < cap) safe_p = p + clen;
        for (uint32_t j = 0u; j < clen; ++j) dst[p + j] = s[p + j];
        p += clen;
        px += cw;
    }
    if (trunc) {
        dst[safe_p] = '.';
        dst[safe_p + 1u] = '.';
        dst[safe_p + 2u] = '\0';
    } else {
        dst[p] = '\0';
    }
}

int s1_ui_wrap_two_lines(const char *s, uint8_t sz, int32_t max_px,
                         char *line1, uint32_t cap1, char *line2, uint32_t cap2) {
    if (line1 && cap1) line1[0] = '\0';
    if (line2 && cap2) line2[0] = '\0';
    if (!s || !s[0] || !line1 || cap1 < 4u || !line2 || cap2 < 4u) return 0;

    /* Honor explicit '\n' hard line break (e.g. "已连接 AP模式\n192.168.54.1:8080") */
    for (uint32_t nl = 0u; s[nl]; ++nl) {
        if (s[nl] == '\n') {
            char tmp1[128];
            uint32_t c1 = (nl < sizeof(tmp1) - 1u) ? nl : (uint32_t)(sizeof(tmp1) - 1u);
            for (uint32_t i = 0u; i < c1; ++i) tmp1[i] = s[i];
            tmp1[c1] = '\0';
            ui_fit_utf8_line(tmp1, sz, max_px, line1, cap1);
            const char *rest = s + nl + 1u;
            while (*rest == '\n') rest++;
            if (*rest) {
                ui_fit_utf8_line(rest, sz, max_px, line2, cap2);
                return line2[0] ? 2 : 1;
            }
            return 1;
        }
    }

    int32_t tot_px = 0;
    uint32_t tot_len = 0u;
    while (s[tot_len]) {
        uint32_t clen = ui_utf8_clen(s, tot_len);
        tot_px += ui_utf8_cpx((uint8_t)s[tot_len], sz);
        tot_len += clen;
    }
    if (tot_px <= max_px && tot_len < cap1) {
        for (uint32_t i = 0u; i < tot_len; ++i) line1[i] = s[i];
        line1[tot_len] = '\0';
        return 1;
    }

    int32_t half_px = (tot_px + 1) / 2;
    int32_t bal_target = half_px + (int32_t)sz;
    if (bal_target > max_px) bal_target = max_px;
    if (tot_px > (max_px * 3) / 2) bal_target = max_px;

    uint32_t p = 0u;
    int32_t px = 0;
    uint32_t last_fit = 0u;
    uint32_t bal_fit = 0u;
    uint32_t best_soft = 0u;
    int32_t best_soft_diff = 0x7FFFFFFF;

    while (s[p]) {
        uint32_t clen = ui_utf8_clen(s, p);
        int32_t cw = ui_utf8_cpx((uint8_t)s[p], sz);
        if (px + cw > max_px || p + clen >= cap1) break;
        px += cw;
        uint32_t next_p = p + clen;
        last_fit = next_p;
        if (px <= bal_target) bal_fit = next_p;
        if (ui_is_soft_break(s, p, clen) && px >= tot_px / 3 && next_p < tot_len) {
            int32_t diff = px - half_px;
            if (diff < 0) diff = -diff;
            if (diff < best_soft_diff) {
                best_soft_diff = diff;
                best_soft = next_p;
            }
        }
        p = next_p;
    }

    uint32_t split = best_soft ? best_soft : (bal_fit ? bal_fit : last_fit);
    if (split == 0u) split = ui_utf8_clen(s, 0u);
    if (split >= cap1) split = last_fit;

    uint32_t l2_start = split;
    while (s[l2_start] == ' ') l2_start++;

    uint32_t l1_end = split;
    if (s[l2_start]) {
        /* Trim dangling line-end commas ('，' / ',') & spaces on 2-line splits so line 1 stays optically centered */
        for (;;) {
            if (l1_end > 0u && (s[l1_end - 1u] == ' ' || s[l1_end - 1u] == ',')) {
                l1_end--;
            } else if (l1_end >= 3u &&
                       (uint8_t)s[l1_end - 3u] == 0xEFu &&
                       (uint8_t)s[l1_end - 2u] == 0xBCu &&
                       (uint8_t)s[l1_end - 1u] == 0x8Cu) {
                l1_end -= 3u;
            } else {
                break;
            }
        }
        if (l1_end == 0u) l1_end = split;
    } else {
        while (l1_end > 0u && s[l1_end - 1u] == ' ') l1_end--;
    }
    for (uint32_t i = 0u; i < l1_end; ++i) line1[i] = s[i];
    line1[l1_end] = '\0';

    if (!s[l2_start]) return 1;

    ui_fit_utf8_line(s + l2_start, sz, max_px, line2, cap2);
    return line2[0] ? 2 : 1;
}

static void ui_persist_items_list(S1KvHandle kv, const S1UiItem *items, uint16_t count,
                                  int save, uint8_t depth) {
    if (!items || count == 0u || depth >= S1_UI_NAV_DEPTH) return;
    for (uint16_t i = 0u; i < count; ++i) {
        const S1UiItem *it = &items[i];
        if (it->type == S1_UI_SUBPAGE) {
            if (it->u.subpage.page && it->u.subpage.page->items && it->u.subpage.page->count > 0u) {
                ui_persist_items_list(kv, it->u.subpage.page->items, it->u.subpage.page->count,
                                      save, (uint8_t)(depth + 1u));
            }
            continue;
        }
        if (!(it->flags & S1_UI_FLAG_PERSIST) || it->persist_id == 0u) continue;
        char k[16];
        make_persist_key(it->persist_id, k);
        int32_t *vp = 0;
        if (it->type == S1_UI_TOGGLE) vp = it->u.toggle.val;
        else if (it->type == S1_UI_ENUM) vp = it->u.enm.val;
        else if (it->type == S1_UI_PICKER) vp = it->u.picker.val;
        else if (it->type == S1_UI_INT) vp = it->u.num.val;
        if (!vp) continue;

        if (save) {
            (void)s1_kv_set_i32(kv, k, *vp);
        } else {
            int32_t v = 0;
            if (s1_kv_get_i32(kv, k, &v) == S1_KV_OK) {
                if (it->type == S1_UI_TOGGLE) v = v ? 1 : 0;
                else if (it->type == S1_UI_ENUM && it->u.enm.count > 0u) {
                    if (v < 0 || v >= (int32_t)it->u.enm.count) v = 0;
                } else if (it->type == S1_UI_PICKER) {
                    uint16_t pcnt = s1_ui_picker_count(it);
                    if (pcnt > 0u && (v < 0 || v >= (int32_t)pcnt)) v = 0;
                } else if (it->type == S1_UI_INT) {
                    if (v < it->u.num.min) v = it->u.num.min;
                    if (v > it->u.num.max) v = it->u.num.max;
                }
                *vp = v;
            }
        }
    }
}

static void ui_persist_plugin_items(S1UiPluginRec *rec, int save) {
    if (!rec || !rec->in_use || rec->kv < 0 || !rec->desc) return;
    if (rec->desc->float_items && rec->desc->float_count > 0u) {
        if (save) {
            (void)s1_kv_set_i32(rec->kv, "_flt_en", rec->float_en ? 1 : 0);
            (void)s1_kv_set_i32(rec->kv, "_flt_hk", rec->float_hotkey);
        } else {
            int32_t v = 0;
            if (s1_kv_get_i32(rec->kv, "_flt_en", &v) == S1_KV_OK) rec->float_en = v ? 1 : 0;
            if (s1_kv_get_i32(rec->kv, "_flt_hk", &v) == S1_KV_OK && v >= 0 && v < (int32_t)S1_UI_HOTKEY_OPT_COUNT) rec->float_hotkey = v;
        }
    }
    ui_persist_items_list(rec->kv, rec->desc->main_items, rec->desc->main_count, save, 0u);
}

static int ui_flush_all_kv(void) {
    if (s_core_kv >= 0) (void)s1_kv_set_i32(s_core_kv, "_g_flt", s_global_float_en ? 1 : 0);
    for (uint8_t i = 0u; i < s_ui.plugin_count; ++i)
        ui_persist_plugin_items(&s_plugins[i], 1);
    int rc = s1_kv_flush();
    if (rc == S1_KV_OK) {
        s_save_pending = 0u;
        s_save_full_seen = 0u;
    }
    return rc;
}

static int shutter_held(void) {
    return s1_key_is_phys_held(S1_KEY_ID_SHUTTER_HALF) ||
           s1_key_is_phys_held(S1_KEY_ID_SHUTTER_FULL);
}

static void queue_shutter_save(void);

static int shutter_save_window(void) {
    if (s1_key_get_screen_state() != S1_KEY_SCOPE_LIVEVIEW) return 0;
#ifndef S1_HOST_TEST
#define UI_WORD(va) (*(const volatile uint32_t *)(uintptr_t)(va))
    if (UI_WORD(S1_FW_STORAGE_RPC_READY_VA) != 1u ||
        UI_WORD(S1_VA_LOW_BATT_FLAG_U32) || UI_WORD(S1_VA_POFF_REASON_U32) ||
        ((UI_WORD(S1_VA_SHUTTER_STATE_U32) | UI_WORD(S1_VA_LAST_HW_PKT_B0)) & 0x300u) ||
        *(const volatile uint8_t *)(uintptr_t)S1_RAM_LV_DISP_MODE != 1u)
        return 0;
#undef UI_WORD
#endif
    return s1_photo_config_idle();
}

static void save_after_release(void *ctx) {
    s_save_queued = 0u;
    if (!s_save_pending || s_save_full_seen || s_prog.active ||
        s_ui.mode != S1_UI_MODE_CLOSED || shutter_held()) return;
    if ((uint32_t)(uintptr_t)ctx != s_save_epoch) {
        queue_shutter_save();
        return;
    }
    /* RPC ready is not an exposure, media-drain or flash-ready signal.
     * No automatic write for a pending save touched by FULL; slow-sync,
     * bulb and card activity cannot be inferred from elapsed time. */
    if (shutter_save_window()) (void)ui_flush_all_kv();
}

static void queue_shutter_save(void) {
    /* Existing UI scheduler, one outstanding job. No retry timer if busy,
     * unknown, or queue full. The next release or normal save can re-evaluate. */
    if (s_save_pending && !s_save_full_seen && !s_save_queued && !shutter_held())
        s_save_queued = s1_sched_post_deferred(750u, save_after_release,
                                             (void *)(uintptr_t)s_save_epoch) == 0;
}

static uint16_t ui_collect_merged_float(int32_t hk_idx, const S1UiItem **out_ptrs,
                                        uint8_t *out_owners, uint16_t max_ptrs) {
    if (hk_idx < 0 || hk_idx >= (int32_t)S1_UI_HOTKEY_OPT_COUNT) return 0u;
    uint16_t n = 0u;
    for (uint8_t p = 0u; p < s_ui.plugin_count && n < max_ptrs; ++p) {
        const S1UiPluginRec *r = &s_plugins[p];
        if (!r->in_use || !r->desc || !r->desc->float_items || r->desc->float_count == 0u)
            continue;
        if (!r->float_en || r->float_hotkey != hk_idx)
            continue;
        for (uint16_t i = 0u; i < r->desc->float_count && n < max_ptrs; ++i) {
            if (r->desc->float_items[i].flags & S1_UI_FLAG_HIDDEN) continue;
            if (out_ptrs)   out_ptrs[n]   = &r->desc->float_items[i];
            if (out_owners) out_owners[n] = p;
            n++;
        }
    }
    return n;
}

static void ui_resolve_float_owner(uint16_t cursor) {
    uint8_t owners[S1_UI_MAX_MERGED_ITEMS];
    uint16_t cnt = ui_collect_merged_float(s_active_float_hk, 0, owners, S1_UI_MAX_MERGED_ITEMS);
    if (cnt == 0u) return;
    if (cursor >= cnt) cursor = (uint16_t)(cnt - 1u);
    s_ui.active_float_idx = owners[cursor];
}

static void ui_notify_float_change(uint8_t changed_idx) {
    if (!s_global_float_en) {
        s1_ui_show_toast("浮窗总开关已关闭\n请前往 CORE 页开启|Global Quick Float is OFF\nEnable in CORE tab",
                         S1_UI_TOAST_WARN);
        return;
    }
    const S1UiPluginRec *a = &s_plugins[changed_idx];
    if (!a->in_use || !a->float_en || !a->desc || !a->desc->float_items) return;
    uint8_t shared = 0u;
    char msg[S1_UI_TOAST_MAX];
    uint32_t p = 0u;
    p = ui_append_str(msg, p, sizeof(msg), "浮窗已合并: ");
    for (uint8_t i = 0u; i < s_ui.plugin_count; ++i) {
        const S1UiPluginRec *b = &s_plugins[i];
        if (!b->in_use || !b->float_en || !b->desc || !b->desc->float_items) continue;
        if (b->float_hotkey != a->float_hotkey) continue;
        if (shared > 0u) p = ui_append_str(msg, p, sizeof(msg), " + ");
        p = ui_append_str(msg, p, sizeof(msg), b->desc->tab_title);
        shared++;
    }
    if (shared >= 2u)
        s1_ui_show_toast(msg, S1_UI_TOAST_INFO);
}

static uint16_t menu_find(const S1UiItem *const *rows, uint16_t n, const S1UiItem *item);

static void remember_float(void) {
    if (s_active_float_hk < 0 || s_active_float_hk >= (int32_t)S1_UI_HOTKEY_OPT_COUNT) return;
    const S1UiItem *items[S1_UI_MAX_MERGED_ITEMS];
    uint16_t cnt = ui_collect_merged_float(s_active_float_hk, items, 0, S1_UI_MAX_MERGED_ITEMS);
    uint16_t cur = s_float_hk_cursor[s_active_float_hk];
    S1UiFloatPosition *fp = &s_float_pos[s_active_float_hk];
    fp->valid      = 1u;
    fp->cursor     = cur;
    fp->item       = (cur < cnt) ? items[cur] : 0;
    fp->row2_focus = s_float_row2_focus ? 1u : 0u;
}

static void restore_float(int32_t hk_idx, const S1UiItem *const *items, uint16_t cnt) {
    uint16_t cur = 0u;
    uint8_t  r2  = 0u;
    if (hk_idx >= 0 && hk_idx < (int32_t)S1_UI_HOTKEY_OPT_COUNT && cnt > 0u) {
        const S1UiFloatPosition *fp = &s_float_pos[hk_idx];
        if (fp->valid) {
            uint16_t found = menu_find(items, cnt, fp->item);
            if (found < cnt && !(items[found]->flags & S1_UI_FLAG_DISABLED)) {
                cur = found;
                r2  = fp->row2_focus ? 1u : 0u;
            } else {
                uint16_t base = (fp->cursor < cnt) ? fp->cursor : (uint16_t)(cnt - 1u);
                unsigned best = S1_UI_MAX_MERGED_ITEMS;
                for (uint16_t i = 0u; i < cnt; ++i) {
                    unsigned dist = (i > base) ? (unsigned)(i - base) : (unsigned)(base - i);
                    if (!(items[i]->flags & S1_UI_FLAG_DISABLED) && dist <= best) {
                        best = dist;
                        cur  = i;
                    }
                }
                r2 = 0u;
            }
        }
    }
    s_float_hk_cursor[hk_idx] = cur;
    s_float_row2_focus = r2;
}

static int on_liveview_long_press(const S1KeyEventInfo *ev, void *ctx) {
    int32_t hk_idx = (int32_t)(intptr_t)ctx;
    if (ev->key_id == s_set_tail) return S1_KEY_CONSUME;
    if (hk_idx == s_pose_hk) {
        if (!s_pose_armed) return S1_KEY_CONSUME;
        s_pose_armed = 0;
        if (ui_pose_active()) {
            ui_close(0);
            return S1_KEY_CONSUME;
        }
    }
    /* Permit a direct swap only between the pose panel and a real quick
     * bar. Do not run a close/save or change ordinary bar-to-bar behavior. */
    if (s_ui.mode != S1_UI_MODE_CLOSED) {
        if (s_ui.mode != S1_UI_MODE_FLOAT || (hk_idx != s_pose_hk &&
            (!ui_pose_active() || !ui_collect_merged_float(hk_idx, 0, 0, 1u))))
            return S1_KEY_PASS;
    }
    if (!s_global_float_en) return S1_KEY_PASS;
    if (hk_idx < 0 || hk_idx >= (int32_t)S1_UI_HOTKEY_OPT_COUNT) return S1_KEY_PASS;

    if (hk_idx == s_pose_hk && s_pose_bar) {
        if (s_prog.active || shutter_held() || (ev->raw_b0_trig & 0x300u) || !ui_lv_overlay_allowed())
            return S1_KEY_CONSUME;
        if (s_ui.mode == S1_UI_MODE_FLOAT) remember_float();
        s_float_row2_focus = 0;
        s_pose_bar->open();
        __atomic_store_n(&s_pose_paired, 1u, __ATOMIC_RELEASE);
        s_active_float_hk = UI_POSE_FLOAT;
        s_ui.active_float_idx = s_pose_tab;
    } else {
        const S1UiItem *items[S1_UI_MAX_MERGED_ITEMS];
        uint16_t cnt = ui_collect_merged_float(hk_idx, items, 0, S1_UI_MAX_MERGED_ITEMS);
        if (cnt == 0u) return S1_KEY_PASS;
        s_active_float_hk = hk_idx;
        restore_float(hk_idx, items, cnt);
        ui_resolve_float_owner(s_float_hk_cursor[hk_idx]);
    }

    s_ui.mode = S1_UI_MODE_FLOAT;
    s_ui.disp_peek = 0u;
    s_ui.open_float_cnt++;
    s_confirm_item = 0;
    ui_reset_touch_state();
    s1_key_set_ui_intercept(0u);
    skin_mode_changed();
    s1_ui_invalidate();
    return S1_KEY_CONSUME;
}

static void ui_sync_long_press_bindings(void) {
    /* Only register long-press hooks for hotkeys actively bound by an enabled float plugin!
     * When disabled (or global master OFF), NO hook is registered -> 100% native passthrough! */
    uint8_t need[S1_UI_HOTKEY_OPT_COUNT];
    for (uint32_t k = 0u; k < S1_UI_HOTKEY_OPT_COUNT; ++k) need[k] = 0u;
    if (s_global_float_en || s_pose_hk >= 0) {
        for (uint8_t i = 0u; i < s_ui.plugin_count; ++i) {
            const S1UiPluginRec *r = &s_plugins[i];
            if (r->in_use && r->desc && r->desc->float_items && r->desc->float_count > 0u &&
                r->float_en && r->float_hotkey >= 0 && r->float_hotkey < (int32_t)S1_UI_HOTKEY_OPT_COUNT) {
                need[r->float_hotkey] = 1u;
            }
        }
        if (s_pose_hk >= 0) {
            if (need[s_pose_hk]) ui_pose_unbind();
            else need[s_pose_hk] = 1u;
        }
    }
    s1_key_set_loading_owner(-1);
    for (int32_t hk = 0; hk < (int32_t)S1_UI_HOTKEY_OPT_COUNT; ++hk) {
        if (!s_global_float_en) need[hk] = 0;
        if (need[hk] && s_lp_handles[hk] == S1_KEY_INVALID_HANDLE) {
            S1KeyHookSpec sp = {
                .key_id = hotkey_enum_to_key_id(hk),
                .events = S1_KEY_EV_LONG_PRESS,
                .scope = S1_KEY_SCOPE_LIVEVIEW,
                .long_press_ms = S1_KEY_DEFAULT_LONG_PRESS_MS,
                .priority = 240u,
                .reserved = 0u,
                .cb = on_liveview_long_press,
                .ctx = (void *)(intptr_t)hk,
            };
            s_lp_handles[hk] = s1_key_register(&sp);
        } else if (!need[hk] && s_lp_handles[hk] != S1_KEY_INVALID_HANDLE) {
            (void)s1_key_unregister(s_lp_handles[hk]);
            s_lp_handles[hk] = S1_KEY_INVALID_HANDLE;
        }
    }
    if (s_global_float_en && s_pose_hk >= 0 && s_lp_handles[s_pose_hk] == S1_KEY_INVALID_HANDLE)
        ui_pose_unbind();
}

/* --- Active item resolution (includes core-injected float controls & dynamic hiding) --- */
static uint16_t menu_items(uint8_t depth, const S1UiItem **out_ptrs, uint16_t max_ptrs) {
    if (depth > 0u) {
        const S1UiPage *pg = s_nav[depth - 1u].page;
        uint16_t n = 0u;
        for (uint16_t i = 0u; i < pg->count && n < max_ptrs; ++i) {
            if (pg->items[i].flags & S1_UI_FLAG_HIDDEN) continue;
            out_ptrs[n++] = &pg->items[i];
        }
        return n;
    }
    /* Built-in CORE tab is always last (index == s_ui.plugin_count) */
    if (s_ui.active_tab >= s_ui.plugin_count) {
        uint16_t n = 0u;
        for (uint16_t i = 0u; i < 5u && n < max_ptrs; ++i)
            out_ptrs[n++] = &S_CORE_ITEMS[i];
        return n;
    }
    const S1UiPluginRec *r = &s_plugins[s_ui.active_tab];
    uint16_t n = 0u;
    for (uint16_t i = 0u; i < r->desc->main_count && n < max_ptrs; ++i) {
        if (r->desc->main_items[i].flags & S1_UI_FLAG_HIDDEN) continue;
        out_ptrs[n++] = &r->desc->main_items[i];
    }
    if (r->desc->float_items && r->desc->float_count > 0u) {
        if (n < max_ptrs) out_ptrs[n++] = &r->inj_float_en;
        if (n < max_ptrs) out_ptrs[n++] = &r->inj_float_key;
    }
    return n;
}

uint16_t s1_ui_get_active_items(const S1UiItem **out_ptrs, uint16_t max_ptrs) {
    if (!out_ptrs || max_ptrs == 0u) return 0u;
    if (s_ui.mode == S1_UI_MODE_FLOAT)
        return ui_collect_merged_float(s_active_float_hk, out_ptrs, 0, max_ptrs);
    return menu_items(s_ui.nav_depth, out_ptrs, max_ptrs);
}

static uint16_t *menu_cursor(uint8_t depth) {
    if (depth > 0u) return &s_nav[depth - 1u].cursor;
    if (s_ui.active_tab >= s_ui.plugin_count) return &s_core_cursor;
    return &s_plugins[s_ui.active_tab].menu_cursor;
}

uint16_t s1_ui_get_active_cursor(void) {
    if (s_ui.mode == S1_UI_MODE_FLOAT) {
        if (s_active_float_hk >= 0 && s_active_float_hk < (int32_t)S1_UI_HOTKEY_OPT_COUNT)
            return s_float_hk_cursor[s_active_float_hk];
        return 0u;
    }
    return *menu_cursor(s_ui.nav_depth);
}

static void set_active_cursor(uint16_t c) {
    if (s_ui.mode == S1_UI_MODE_FLOAT) {
        if (s_active_float_hk >= 0 && s_active_float_hk < (int32_t)S1_UI_HOTKEY_OPT_COUNT) {
            s_float_hk_cursor[s_active_float_hk] = c;
            ui_resolve_float_owner(c);
        }
    } else {
        *menu_cursor(s_ui.nav_depth) = c;
    }
}

static void adjust_item(const S1UiItem *it, int32_t dir, int coarse) {
    if (!it || (it->flags & S1_UI_FLAG_DISABLED)) return;
    if (it->type == S1_UI_TOGGLE && it->u.toggle.val) {
        int32_t nv = (*it->u.toggle.val) ? 0 : 1;
        *it->u.toggle.val = nv;
        if (it->u.toggle.on_change) it->u.toggle.on_change(nv);
        /* Check if this was a core-injected float toggle */
        if (s_ui.mode == S1_UI_MODE_MENU && s_ui.nav_depth == 0u && s_ui.active_tab < s_ui.plugin_count &&
            it == &s_plugins[s_ui.active_tab].inj_float_en) {
            ui_sync_long_press_bindings();
            if (!nv || s_global_float_en)
                s1_ui_show_toast(nv ? "快速浮窗已开启|Quick Float ON" : "快速浮窗已关闭（透传原厂）|Quick Float OFF", S1_UI_TOAST_INFO);
            if (nv) ui_notify_float_change(s_ui.active_tab);
        }
    } else if (it->type == S1_UI_ENUM && it->u.enm.val && it->u.enm.count > 0u) {
        int32_t n = (int32_t)it->u.enm.count;
        int32_t nv = (*it->u.enm.val + (dir > 0 ? 1 : -1) + n) % n;
        *it->u.enm.val = nv;
        if (it->u.enm.on_change) it->u.enm.on_change(nv);
    } else if (it->type == S1_UI_PICKER && it->u.picker.val) {
        uint16_t pcnt = s1_ui_picker_count(it);
        if (pcnt > 0u) {
            int32_t n = (int32_t)pcnt;
            int32_t nv = (*it->u.picker.val + (dir > 0 ? 1 : -1) + n) % n;
            *it->u.picker.val = nv;
            if (it->u.picker.on_change) it->u.picker.on_change(nv);
        }
    } else if (it->type == S1_UI_INT && it->u.num.val) {
        int32_t step = it->u.num.step > 0 ? it->u.num.step : 1;
        if (coarse) {
            int32_t mult = it->u.num.coarse_mult > 0 ? it->u.num.coarse_mult : 4;
            step *= mult;
        }
        int32_t nv = *it->u.num.val + (dir > 0 ? step : -step);
        if (nv < it->u.num.min) nv = it->u.num.min;
        if (nv > it->u.num.max) nv = it->u.num.max;
        if (nv != *it->u.num.val) {
            *it->u.num.val = nv;
            if (it->u.num.on_change) it->u.num.on_change(nv);
        }
    }
    s_ui.dirty = 1u;
}

static void trigger_item(const S1UiItem *it) {
    if (!it || (it->flags & S1_UI_FLAG_DISABLED)) return;
    if (it->type == S1_UI_TOGGLE || (it->type == S1_UI_ENUM && it->u.enm.count <= 2u)) {
        adjust_item(it, 1, 0);
    } else if (ui_is_full_list_item(it)) {
        int32_t *vp = (it->type == S1_UI_ENUM) ? it->u.enm.val : it->u.picker.val;
        if (vp) {
            if (s_ui.mode == S1_UI_MODE_FLOAT) {
                /* In Float mode, picker already live-previews on scroll; SET confirms & returns to Row 1 */
                s_float_row2_focus = 0u;
                s_ui.dirty = 1u;
            } else {
                uint16_t pcnt = s1_ui_picker_count(it);
                if (pcnt > 0u) {
                    int32_t v = *vp;
                    if (v < 0 || v >= (int32_t)pcnt) v = 0;
                    s_picker_item = it;
                    s_picker_cursor = (uint16_t)v;
                    s_ui.dirty = 1u;
                }
            }
        }
    } else if (it->type == S1_UI_SUBPAGE && it->u.subpage.page &&
               s_ui.mode == S1_UI_MODE_MENU && s_ui.nav_depth < S1_UI_NAV_DEPTH) {
        s_nav[s_ui.nav_depth].page = it->u.subpage.page;
        s_nav[s_ui.nav_depth].entry = it;
        s_nav[s_ui.nav_depth].cursor = 0u;
        s_ui.nav_depth++;
        s_ui.dirty = 1u;
    } else if (it->type == S1_UI_ACTION && it->u.action.on_trigger) {
        if ((it->flags & S1_UI_FLAG_CONFIRM) && s_confirm_item != it) {
            s_confirm_item = it;
            s1_ui_show_toast("再按一次 MENU/SET 确认|Press MENU/SET again to confirm", S1_UI_TOAST_WARN);
            return;
        }
        s_confirm_item = 0;
        (void)it->u.action.on_trigger(it->u.action.ctx);
        s_ui.dirty = 1u;
    }
}

/* The built-in keyboard and skins share the same edit and submit logic. */
static void skin_text_key(uint16_t k, int row, int col) {
    if (!s_txt_open) return;
    if ((unsigned)row < S1_TXT_ROWS && (unsigned)col < S1_TXT_COLS) {
        s_txt_row = row;
        s_txt_col = col;
    }
    if (k == S1_KEY_ID_LEFT || k == S1_KEY_ID_JOY_LEFT || k == S1_KEY_ID_FRONT_DIAL_L) {
        s_txt_col = (uint8_t)((s_txt_col + S1_TXT_COLS - 1u) % S1_TXT_COLS);
        s_ui.dirty = 1u;
    } else if (k == S1_KEY_ID_RIGHT || k == S1_KEY_ID_JOY_RIGHT || k == S1_KEY_ID_FRONT_DIAL_R) {
        s_txt_col = (uint8_t)((s_txt_col + 1u) % S1_TXT_COLS);
        s_ui.dirty = 1u;
    } else if (k == S1_KEY_ID_UP || k == S1_KEY_ID_JOY_UP || k == S1_KEY_ID_REAR_DIAL_L) {
        s_txt_row = (uint8_t)((s_txt_row + S1_TXT_ROWS - 1u) % S1_TXT_ROWS);
        s_ui.dirty = 1u;
    } else if (k == S1_KEY_ID_DOWN || k == S1_KEY_ID_JOY_DOWN || k == S1_KEY_ID_REAR_DIAL_R) {
        s_txt_row = (uint8_t)((s_txt_row + 1u) % S1_TXT_ROWS);
        s_ui.dirty = 1u;
    } else if (k == S1_KEY_ID_FN1) {
        uint32_t len = 0u;
        while (s_txt_buf[len]) len++;
        if (len > 0u) s_txt_buf[len - 1u] = '\0';
        s_ui.dirty = 1u;
    } else if (k == S1_KEY_ID_DISP || k == S1_KEY_ID_FN2) {
        s_txt_lower ^= 1u;
        s_ui.dirty = 1u;
    } else if (k == S1_KEY_ID_CENTER || k == S1_KEY_ID_JOY_CENTER) {
        uint32_t idx = (uint32_t)s_txt_row * S1_TXT_COLS + (uint32_t)s_txt_col;
        uint32_t len = 0u;
        while (s_txt_buf[len]) len++;
        if (idx == 38u) { /* DEL */
            if (len > 0u) s_txt_buf[len - 1u] = '\0';
        } else if (idx == 39u) { /* OK */
            s1_ui_text_cb_fn cb = s_txt_cb;
            void *cctx = s_txt_ctx;
            s_txt_open = 0u;
            s_txt_cb = 0;
            s_txt_ctx = 0;
            if (cb) cb(1, s_txt_buf, cctx);
        } else if (idx < 38u && len < (uint32_t)s_txt_max && len + 1u < S1_TXT_CAP) {
            char ch = k_txt_grid[idx];
            if (s_txt_lower && ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
            s_txt_buf[len] = ch;
            s_txt_buf[len + 1u] = '\0';
        }
        s_ui.dirty = 1u;
    } else if (k == S1_KEY_ID_BACK || k == S1_KEY_ID_BACK_ALT || k == S1_KEY_ID_Q_MENU) {
        s1_ui_text_cb_fn cb = s_txt_cb;
        void *cctx = s_txt_ctx;
        s_txt_open = 0u;
        s_txt_cb = 0;
        s_txt_ctx = 0;
        if (cb) cb(0, s_txt_buf, cctx);
        s_ui.dirty = 1u;
    }
}

static int ui_on_key(const S1KeyEventInfo *ev, void *ctx) {
    (void)ctx;
    uint16_t k = ev->key_id;
    int shutter = k == S1_KEY_ID_SHUTTER_HALF || k == S1_KEY_ID_SHUTTER_FULL;
    if (s_pose_hk >= 0 && s_global_float_en && ev->ev_type == S1_KEY_EV_PRESS)
        ui_pose_press(k, shutter);
    /* Observe FULL before the closed-mode early return, but only for a
     * pending save or an overlay this press is about to close. */
    if (k == S1_KEY_ID_SHUTTER_FULL && ev->ev_type == S1_KEY_EV_PRESS &&
        (s_save_pending || (!s_prog.active && s_ui.mode != S1_UI_MODE_CLOSED && !ui_pose_active())))
        s_save_full_seen = 1u;
    if (ev->ev_type == S1_KEY_EV_RELEASE) {
        if (shutter && s_save_pending && !shutter_held()) {
            ++s_save_epoch;
            queue_shutter_save();
        }
        if (ev->key_id != s_set_tail) return S1_KEY_PASS;
        if (!s1_key_is_phys_held(ev->key_id)) s_set_tail = 0;
        return S1_KEY_CONSUME;
    }
    if (ev->key_id == s_set_tail) {
        if (ev->ev_type == S1_KEY_EV_REPEAT) return S1_KEY_CONSUME;
        s_set_tail = 0;
    }
    s_last_tick = ev->tick;
    if (s_toast.active && (int32_t)(ev->tick - s_toast.until_tick) >= 0) {
        s_toast.active = 0u;
        s_ui.dirty = 1u;
    }
    /* Hard input lockout while blocking progress modal is active (e.g. batch LUT cache build) */
    if (s_prog.active)
        return S1_KEY_CONSUME_ALL;
    if (s_ui.mode == S1_UI_MODE_CLOSED) return S1_KEY_PASS;

    /* A co-key must not run a save/action first or clear the shutter bits. */
    if (!shutter && (ev->raw_b0_trig & 0x300u)) return S1_KEY_CONSUME;
    if (shutter) {
        ui_close(1);
        return S1_KEY_PASS;
    }
    if (s_ui.mode == S1_UI_MODE_FLOAT && s_pose_hk >= 0 && k == hotkey_enum_to_key_id(s_pose_hk))
        return S1_KEY_PASS; /* Keep deferral and short-press reinjection in the key service. */
    if (ui_pose_active()) return ui_pose_key(ev);

    if (k != S1_KEY_ID_CENTER && k != S1_KEY_ID_JOY_CENTER)
        s_confirm_item = 0;

    const S1UiSkinOps *skin = ui_active_skin();
    if (skin && skin->menu_key_override) {
        int center = k == S1_KEY_ID_CENTER || k == S1_KEY_ID_JOY_CENTER;
        if (center && ev->ev_type != S1_KEY_EV_PRESS) return S1_KEY_CONSUME_ALL;
        int rc = skin->menu_key_override(k);
        if (rc == S1_SKIN_CLOSE_SET && center) {
            s_set_tail = k;
            s1_ui_close();
            return S1_KEY_CONSUME_ALL;
        }
        if (rc == S1_SKIN_HANDLED) return S1_KEY_CONSUME_ALL;
    }

    /* DISP temporary peek hide/restore in Live View Float */
    if (k == S1_KEY_ID_DISP && s_ui.mode == S1_UI_MODE_FLOAT) {
        s_ui.disp_peek = s_ui.disp_peek ? 0u : 1u;
        s1_ui_invalidate();
        return S1_KEY_CONSUME_ALL;
    }

    const S1UiItem *items[S1_UI_MAX_MERGED_ITEMS];
    uint16_t cnt = s1_ui_get_active_items(items, S1_UI_MAX_MERGED_ITEMS);
    uint16_t cur = s1_ui_get_active_cursor();
    if (cnt > 0u && cur >= cnt) { cur = (uint16_t)(cnt - 1u); set_active_cursor(cur); }
    const S1UiItem *focused = (cnt > 0u) ? items[cur] : 0;

    if (s_ui.mode == S1_UI_MODE_FLOAT) {
        /* Unified 2-Row Float Mapping:
         *   Rear Control Wheel: ALWAYS equivalent to LEFT / RIGHT (CCW=LEFT, CW=RIGHT)
         *   Front/Rear Dials (ALWAYS active regardless of D-pad row focus):
         *     FRONT_DIAL -> switch Row 1 tab; REAR_DIAL -> adjust Row 2 option/value
         *   Directional keys (unified with Main Menu Tab Bar + List):
         *     Row 1 focused: LEFT/RIGHT switch tab, DOWN/SET enter Row 2
         *     Row 2 focused: LEFT/RIGHT adjust option/value, UP return to Row 1, SET trigger
         */
        if (k == S1_KEY_ID_CTRL_DIAL_L)      k = S1_KEY_ID_LEFT;
        else if (k == S1_KEY_ID_CTRL_DIAL_R) k = S1_KEY_ID_RIGHT;

        if (k == S1_KEY_ID_FRONT_DIAL_L) {
            if (cnt > 0u) set_active_cursor((uint16_t)((cur + cnt - 1u) % cnt));
            s_ui.dirty = 1u;
        } else if (k == S1_KEY_ID_FRONT_DIAL_R) {
            if (cnt > 0u) set_active_cursor((uint16_t)((cur + 1u) % cnt));
            s_ui.dirty = 1u;
        } else if (k == S1_KEY_ID_REAR_DIAL_L) {
            adjust_item(focused, -1, 0);
        } else if (k == S1_KEY_ID_REAR_DIAL_R) {
            adjust_item(focused, 1, 0);
        } else if (k == S1_KEY_ID_BACK || k == S1_KEY_ID_BACK_ALT || k == S1_KEY_ID_Q_MENU) {
            s1_ui_close();
            return S1_KEY_CONSUME_ALL;
        } else if (!s_float_row2_focus) {
            if (k == S1_KEY_ID_LEFT || k == S1_KEY_ID_JOY_LEFT) {
                if (cnt > 0u) set_active_cursor((uint16_t)((cur + cnt - 1u) % cnt));
                s_ui.dirty = 1u;
            } else if (k == S1_KEY_ID_RIGHT || k == S1_KEY_ID_JOY_RIGHT) {
                if (cnt > 0u) set_active_cursor((uint16_t)((cur + 1u) % cnt));
                s_ui.dirty = 1u;
            } else if (k == S1_KEY_ID_DOWN || k == S1_KEY_ID_JOY_DOWN ||
                       k == S1_KEY_ID_CENTER || k == S1_KEY_ID_JOY_CENTER) {
                s_float_row2_focus = 1u;
                s_ui.dirty = 1u;
            }
        } else {
            if (k == S1_KEY_ID_LEFT || k == S1_KEY_ID_JOY_LEFT) {
                adjust_item(focused, -1, 0);
            } else if (k == S1_KEY_ID_RIGHT || k == S1_KEY_ID_JOY_RIGHT) {
                adjust_item(focused, 1, 0);
            } else if (k == S1_KEY_ID_UP || k == S1_KEY_ID_JOY_UP) {
                s_float_row2_focus = 0u;
                s_ui.dirty = 1u;
            } else if (k == S1_KEY_ID_CENTER || k == S1_KEY_ID_JOY_CENTER) {
                if (focused && (focused->type == S1_UI_TOGGLE ||
                                (focused->type == S1_UI_ENUM && focused->u.enm.count <= 2u) ||
                                focused->type == S1_UI_ACTION)) {
                    trigger_item(focused);
                } else {
                    /* PICKER / INT / multi-option ENUM already apply live on scroll:
                     * SET confirms current choice and returns focus to Row 1 Tab bar! */
                    s_float_row2_focus = 0u;
                    s_ui.dirty = 1u;
                }
            }
        }
        if (s_ui.dirty) s1_ui_invalidate();
        return S1_KEY_CONSUME_ALL;
    }

    /* Rear Control Wheel in Main Menu: ALWAYS equivalent to UP / DOWN (CCW=UP, CW=DOWN) */
    if (s_ui.mode == S1_UI_MODE_MENU) {
        if (k == S1_KEY_ID_CTRL_DIAL_L)      k = S1_KEY_ID_UP;
        else if (k == S1_KEY_ID_CTRL_DIAL_R) k = S1_KEY_ID_DOWN;
    }

    /* Pure-ASCII English Text Input Modal (highest priority in Menu mode) */
    if (s_ui.mode == S1_UI_MODE_MENU && s_txt_open) {
        skin_text_key(k, -1, -1);
        if (s_ui.dirty) s1_ui_invalidate();
        return S1_KEY_CONSUME_ALL;
    }

    /* Expanded S1_UI_PICKER full-list selector overlay in Menu mode */
    if (s_ui.mode == S1_UI_MODE_MENU && s_picker_item != 0) {
        uint16_t pcnt = s1_ui_picker_count(s_picker_item);
        if (pcnt == 0u) {
            s_picker_item = 0;
            s1_ui_invalidate();
            return S1_KEY_CONSUME_ALL;
        }
        if (s_picker_cursor >= pcnt) s_picker_cursor = (uint16_t)(pcnt - 1u);

        if (k == S1_KEY_ID_UP || k == S1_KEY_ID_JOY_UP ||
            k == S1_KEY_ID_REAR_DIAL_L || k == S1_KEY_ID_FRONT_DIAL_L) {
            s_picker_cursor = (uint16_t)((s_picker_cursor + pcnt - 1u) % pcnt);
            s_ui.dirty = 1u;
        } else if (k == S1_KEY_ID_DOWN || k == S1_KEY_ID_JOY_DOWN ||
                   k == S1_KEY_ID_REAR_DIAL_R || k == S1_KEY_ID_FRONT_DIAL_R) {
            s_picker_cursor = (uint16_t)((s_picker_cursor + 1u) % pcnt);
            s_ui.dirty = 1u;
        } else if (k == S1_KEY_ID_CENTER || k == S1_KEY_ID_JOY_CENTER) {
            ui_commit_full_list_item(s_picker_item, (int32_t)s_picker_cursor);
            s_picker_item = 0;
            s_ui.dirty = 1u;
        } else if (k == S1_KEY_ID_BACK || k == S1_KEY_ID_BACK_ALT ||
                   k == S1_KEY_ID_LEFT || k == S1_KEY_ID_JOY_LEFT || k == S1_KEY_ID_Q_MENU) {
            s_picker_item = 0;
            s_ui.dirty = 1u;
        }
        if (s_ui.dirty) s1_ui_invalidate();
        return S1_KEY_CONSUME_ALL;
    }

    /* Menu Main Panel Mapping (.docs spec Section 3 + Focusable Top Tab Bar) */
    if (s_ui.nav_depth == 0u && s_tab_focus) {
        uint8_t total_tabs = (uint8_t)(s_ui.plugin_count + 1u);
        if (k == S1_KEY_ID_LEFT || k == S1_KEY_ID_JOY_LEFT ||
            k == S1_KEY_ID_FRONT_DIAL_L || k == S1_KEY_ID_REAR_DIAL_L) {
            s_ui.active_tab = (uint8_t)((s_ui.active_tab + total_tabs - 1u) % total_tabs);
            s_ui.dirty = 1u;
        } else if (k == S1_KEY_ID_RIGHT || k == S1_KEY_ID_JOY_RIGHT ||
                   k == S1_KEY_ID_FRONT_DIAL_R || k == S1_KEY_ID_REAR_DIAL_R) {
            s_ui.active_tab = (uint8_t)((s_ui.active_tab + 1u) % total_tabs);
            s_ui.dirty = 1u;
        } else if (k == S1_KEY_ID_DOWN || k == S1_KEY_ID_JOY_DOWN ||
                   k == S1_KEY_ID_CENTER || k == S1_KEY_ID_JOY_CENTER) {
            s_tab_focus = 0u;
            set_active_cursor(0u);
            s_ui.dirty = 1u;
        } else if (k == S1_KEY_ID_UP || k == S1_KEY_ID_JOY_UP) {
            s_tab_focus = 0u;
            if (cnt > 0u) set_active_cursor((uint16_t)(cnt - 1u));
            s_ui.dirty = 1u;
        } else if (k == S1_KEY_ID_BACK || k == S1_KEY_ID_BACK_ALT || k == S1_KEY_ID_Q_MENU) {
            s1_ui_close();
            return S1_KEY_CONSUME_ALL;
        }
        if (s_ui.dirty) s1_ui_invalidate();
        return S1_KEY_CONSUME_ALL;
    }

    if (k == S1_KEY_ID_UP || k == S1_KEY_ID_JOY_UP) {
        if (s_ui.nav_depth == 0u && cur == 0u) {
            s_tab_focus = 1u;
        } else if (cnt > 0u) {
            set_active_cursor((uint16_t)((cur + cnt - 1u) % cnt));
        }
        s_ui.dirty = 1u;
    } else if (k == S1_KEY_ID_DOWN || k == S1_KEY_ID_JOY_DOWN) {
        if (s_ui.nav_depth == 0u && cnt > 0u && cur + 1u >= cnt) {
            s_tab_focus = 1u;
        } else if (cnt > 0u) {
            set_active_cursor((uint16_t)((cur + 1u) % cnt));
        }
        s_ui.dirty = 1u;
    } else if (k == S1_KEY_ID_LEFT || k == S1_KEY_ID_JOY_LEFT || k == S1_KEY_ID_REAR_DIAL_L) {
        if (!(ui_is_full_list_item(focused) && (k == S1_KEY_ID_LEFT || k == S1_KEY_ID_JOY_LEFT)))
            adjust_item(focused, -1, 0);
    } else if (k == S1_KEY_ID_RIGHT || k == S1_KEY_ID_JOY_RIGHT || k == S1_KEY_ID_REAR_DIAL_R) {
        if ((k == S1_KEY_ID_RIGHT || k == S1_KEY_ID_JOY_RIGHT) && focused &&
            (focused->type == S1_UI_SUBPAGE || ui_is_full_list_item(focused)))
            trigger_item(focused);
        else
            adjust_item(focused, 1, 0);
    } else if (k == S1_KEY_ID_FRONT_DIAL_L || k == S1_KEY_ID_FRONT_DIAL_R) {
        int32_t dir = (k == S1_KEY_ID_FRONT_DIAL_R) ? 1 : -1;
        if (s_ui.nav_depth == 0u) {
            uint8_t total_tabs = (uint8_t)(s_ui.plugin_count + 1u); /* +1 for CORE */
            s_ui.active_tab = (uint8_t)((s_ui.active_tab + total_tabs + (dir > 0 ? 1u : (total_tabs - 1u))) % total_tabs);
            s_ui.dirty = 1u;
        } else if (focused && focused->type == S1_UI_INT) {
            adjust_item(focused, dir, 1); /* coarse step */
        } else {
            adjust_item(focused, dir, 0);
        }
    } else if (k == S1_KEY_ID_CENTER || k == S1_KEY_ID_JOY_CENTER) {
        trigger_item(focused);
    } else if (k == S1_KEY_ID_BACK || k == S1_KEY_ID_BACK_ALT || k == S1_KEY_ID_Q_MENU) {
        if (s_ui.nav_depth > 0u) {
            s_ui.nav_depth--;
            s_ui.dirty = 1u;
        } else {
            s1_ui_close();
            return S1_KEY_CONSUME_ALL;
        }
    }
    if (s_ui.dirty) s1_ui_invalidate();
    return S1_KEY_CONSUME_ALL;
}

static void touch_set_int_from_x(const S1UiItem *it, int32_t vx, int32_t bar_x, int32_t bar_w) {
    if (!it || it->type != S1_UI_INT || !it->u.num.val || bar_w <= 0) return;
    if (it->flags & S1_UI_FLAG_DISABLED) return;
    int32_t rel = vx - bar_x;
    if (rel < 0) rel = 0;
    if (rel > bar_w) rel = bar_w;
    int32_t span = it->u.num.max - it->u.num.min;
    int32_t step = (it->u.num.step > 0) ? it->u.num.step : 1;
    int32_t nv = it->u.num.min;
    if (span > 0) {
        int32_t raw = (rel * span + (bar_w / 2)) / bar_w;
        int32_t snapped = ((raw + (step / 2)) / step) * step;
        nv = it->u.num.min + snapped;
    }
    if (nv < it->u.num.min) nv = it->u.num.min;
    if (nv > it->u.num.max) nv = it->u.num.max;
    if (nv != *it->u.num.val) {
        *it->u.num.val = nv;
        if (it->u.num.on_change) it->u.num.on_change(nv);
        s_ui.dirty = 1u;
    }
}

/* Unified LCD Touch Handler (executes on uiTSK thread via 0x005F1654 BL hook).
 *   - Progress modal: consumes 100% of touch (zero passthrough).
 *   - Main Menu     : interactive touch + consumes 100% of touch (zero passthrough to stock!).
 *   - 2-Row Float   : interactive touch INSIDE Float rect; OUTSIDE Float passes 100% to stock!
 * Returns 1 if touch was consumed (suppress stock), 0 to pass through to stock firmware. */
__attribute__((noinline))
int s1_ui_on_touch(uint16_t raw_x, uint16_t raw_y, uint16_t state1, uint16_t state2) {
    if (s_prog.active) {
        ui_reset_touch_state();
        return 1;
    }
    if (s_ui.mode == S1_UI_MODE_CLOSED) {
        ui_reset_touch_state();
        return 0;
    }
    if (ui_pose_active()) return ui_pose_touch(raw_x, raw_y, state1, state2);

    const S1UiSkinOps *skin = ui_active_skin();
    if (skin) {
        S1UiSkinTouch hit = s_ui.mode == S1_UI_MODE_MENU ? skin->menu_touch_hit : skin->quick_bar_touch_hit;
        if (hit) {
            int rc = hit(raw_x, raw_y, state1, state2);
            if (rc >= 0) return rc != 0;
        }
    }
    int32_t vp_w = 1024, vp_h = 682;
#ifndef S1_HOST_TEST
    s1_ui_render_get_viewport(&vp_w, &vp_h);
#endif
    if (raw_x > 639u) raw_x = 639u;
    if (raw_y > 479u) raw_y = 479u;
    int32_t vx = ((int32_t)raw_x * vp_w) / 640;
    int32_t vy = ((int32_t)raw_y * vp_h) / 480;
    int hi = (vp_h >= 900);

    const S1UiItem *items[S1_UI_MAX_MERGED_ITEMS];
    uint16_t cnt = s1_ui_get_active_items(items, S1_UI_MAX_MERGED_ITEMS);
    uint16_t cur = s1_ui_get_active_cursor();
    if (cnt > 0u && cur >= cnt) { cur = (uint16_t)(cnt - 1u); set_active_cursor(cur); }

    /* --- 1. Live View 2-Row Float: consume INSIDE box, passthrough OUTSIDE box --- */
    if (s_ui.mode == S1_UI_MODE_FLOAT) {
        if (s_ui.disp_peek || cnt == 0u) {
            ui_reset_touch_state();
            return 0;
        }
        int32_t mx = hi ? 40 : 20;
        int32_t fw = vp_w - mx * 2;
        int32_t hdr_h = hi ? 54 : 38;
        int32_t r1_h  = hi ? 100 : 72;
        int32_t r2_h  = hi ? 96 : 68;
        int32_t fh    = hdr_h + r1_h + r2_h;
        int32_t bot_gap = (vp_h <= 720) ? 70 : (vp_h / 10);
        int32_t fy    = vp_h - fh - bot_gap;
        int32_t r1_y  = fy + hdr_h;
        int32_t r2_y  = r1_y + r1_h;
        int32_t bar_x = mx + 32;
        int32_t bar_w = fw - (hi ? 260 : 195);
        int inside = (vx >= mx && vx < mx + fw && vy >= fy && vy < fy + fh);
        const S1UiItem *act = items[cur];

        if (state1 == 1u) { /* DOWN */
            if (!inside) {
                ui_reset_touch_state();
                return 0; /* Passthrough to stock Live View (Touch AF/AE!) */
            }
            s_touch_active  = 1u;
            s_touch_dragged = 0u;
            s_touch_slider  = 0u;
            s_touch_last_y  = vy;
            if (vy >= r2_y && act->type == S1_UI_INT &&
                vx >= bar_x - 20 && vx <= bar_x + bar_w + 20) {
                s_float_row2_focus = 1u;
                s_touch_slider = 1u;
                touch_set_int_from_x(act, vx, bar_x, bar_w);
            }
            if (s_ui.dirty) s1_ui_invalidate();
            return 1;
        }
        if (state1 == 3u) { /* MOVE */
            if (!s_touch_active) return 0;
            if (s_touch_slider) {
                touch_set_int_from_x(act, vx, bar_x, bar_w);
                if (s_ui.dirty) s1_ui_invalidate();
            }
            return 1;
        }
        if (state1 == 2u) { /* UP */
            if (!s_touch_active) return 0;
            uint8_t was_slider = s_touch_slider;
            ui_reset_touch_state();
            if (!was_slider && inside) {
                if (vy < r1_y) {
                    /* Tap far-right [X] close box on micro-header -> close Float */
                    if (vx >= mx + fw - (hi ? 92 : 68)) {
                        s1_ui_close();
                        return 1;
                    }
                } else if (vy < r2_y) {
                    /* Row 1 Tab bar tap */
                    const uint16_t R1_SLOTS = 5u;
                    uint16_t r1_vis = (cnt > R1_SLOTS) ? R1_SLOTS : cnt;
                    int32_t r1_w0 = 0;
                    if (cnt > R1_SLOTS) {
                        r1_w0 = (int32_t)cur - 2;
                        if (r1_w0 < 0) r1_w0 = 0;
                        if (r1_w0 > (int32_t)(cnt - R1_SLOTS)) r1_w0 = (int32_t)(cnt - R1_SLOTS);
                    }
                    int32_t inner_x = mx + 24;
                    int32_t col_w = (fw - 48) / (int32_t)R1_SLOTS;
                    s_float_row2_focus = 0u;
                    if (vx < inner_x) {
                        set_active_cursor((uint16_t)((cur + cnt - 1u) % cnt));
                    } else if (vx >= inner_x + (int32_t)r1_vis * col_w) {
                        set_active_cursor((uint16_t)((cur + 1u) % cnt));
                    } else {
                        int32_t k = (vx - inner_x) / col_w;
                        if (k >= 0 && k < (int32_t)r1_vis)
                            set_active_cursor((uint16_t)(r1_w0 + k));
                    }
                    s_ui.dirty = 1u;
                } else {
                    /* Row 2 Option / Value bar tap */
                    const int32_t R2_SIDE_PAD = 28;
                    const int32_t R2_PILL_GAP = 8;
                    const int32_t R2_PILL_W   = (fw - R2_SIDE_PAD * 2 - 3 * R2_PILL_GAP) / 4;
                    s_float_row2_focus = 1u;
                    s_ui.dirty = 1u;
                    if (act->type == S1_UI_TOGGLE && act->u.toggle.val) {
                        int32_t bx = mx + R2_SIDE_PAD;
                        int32_t nv = -1;
                        if (vx >= bx && vx < bx + R2_PILL_W) nv = 0;
                        else if (vx >= bx + R2_PILL_W + R2_PILL_GAP && vx < bx + R2_PILL_W * 2 + R2_PILL_GAP) nv = 1;
                        if (nv >= 0 && nv != (*act->u.toggle.val ? 1 : 0)) {
                            *act->u.toggle.val = nv;
                            if (act->u.toggle.on_change) act->u.toggle.on_change(nv);
                        }
                    } else if ((act->type == S1_UI_ENUM && act->u.enm.val && act->u.enm.count > 0u) ||
                               (act->type == S1_UI_PICKER && act->u.picker.val)) {
                        uint16_t n_opts = (act->type == S1_UI_ENUM) ? act->u.enm.count : s1_ui_picker_count(act);
                        if (n_opts > 0u) {
                            int32_t vi = (act->type == S1_UI_ENUM) ? *act->u.enm.val : *act->u.picker.val;
                            if (vi < 0 || vi >= (int32_t)n_opts) vi = 0;
                            uint16_t max_vis = (n_opts > 4u) ? 4u : n_opts;
                            int32_t w0 = 0;
                            if (n_opts > max_vis) {
                                w0 = vi - 1;
                                if (w0 < 0) w0 = 0;
                                if (w0 > (int32_t)(n_opts - max_vis)) w0 = (int32_t)(n_opts - max_vis);
                            }
                            if (vx < mx + R2_SIDE_PAD) {
                                adjust_item(act, -1, 0);
                            } else if (vx >= mx + fw - R2_SIDE_PAD) {
                                adjust_item(act, 1, 0);
                            } else {
                                int32_t px0 = mx + R2_SIDE_PAD;
                                for (uint16_t k = 0u; k < max_vis; ++k) {
                                    if (vx >= px0 && vx < px0 + R2_PILL_W) {
                                        int32_t target = w0 + (int32_t)k;
                                        if (act->type == S1_UI_ENUM) {
                                            *act->u.enm.val = target;
                                            if (act->u.enm.on_change) act->u.enm.on_change(target);
                                        } else {
                                            *act->u.picker.val = target;
                                            if (act->u.picker.on_change) act->u.picker.on_change(target);
                                        }
                                        break;
                                    }
                                    px0 += R2_PILL_W + R2_PILL_GAP;
                                }
                            }
                        }
                    } else if (act->type == S1_UI_INT) {
                        touch_set_int_from_x(act, vx, bar_x, bar_w);
                    } else if (act->type == S1_UI_ACTION) {
                        int32_t bw = hi ? 230 : 175;
                        if (vx >= mx + fw - bw - 30) trigger_item(act);
                    }
                }
            }
            if (s_ui.dirty) s1_ui_invalidate();
            return 1;
        }
        return s_touch_active ? 1 : 0;
    }

    /* --- 2. Main Menu Panel (incl. Picker & ASCII Input): ALWAYS return 1 (ZERO passthrough!) --- */
    int32_t hdr_h   = hi ? 112 : 82;
    int32_t ftr_h   = hi ? 64 : 48;
    int32_t brand_w = hi ? 304 : 218;
    int32_t list_y  = hdr_h + 6;
    int32_t list_h  = vp_h - hdr_h - ftr_h - 12;
    int32_t row_h   = list_h / (int32_t)S1_UI_ROWS_PER_PAGE;
    int32_t lx      = 2, lw = vp_w - 4;
    int32_t val_x   = lx + lw - (hi ? 470 : 330);
    int32_t bar_w   = hi ? 224 : 150;
    int32_t bar_x   = val_x - (hi ? 20 : 10);

    if (state1 == 0u) return 1;

    if (state1 == 1u) { /* DOWN */
        s_touch_active  = 1u;
        s_touch_dragged = 0u;
        s_touch_slider  = 0u;
        s_touch_last_y  = vy;
        if (!s_txt_open && !s_picker_item && cnt > 0u &&
            vy >= list_y && vy < list_y + (int32_t)S1_UI_ROWS_PER_PAGE * row_h) {
            uint16_t win_start = 0u;
            if (cnt > S1_UI_ROWS_PER_PAGE) {
                int32_t ws = (int32_t)cur - 3;
                if (ws < 0) ws = 0;
                if (ws > (int32_t)(cnt - S1_UI_ROWS_PER_PAGE)) ws = (int32_t)(cnt - S1_UI_ROWS_PER_PAGE);
                win_start = (uint16_t)ws;
            }
            int32_t r = (vy - list_y) / row_h;
            uint16_t idx = (uint16_t)(win_start + (uint16_t)r);
            if (r >= 0 && r < (int32_t)S1_UI_ROWS_PER_PAGE && idx < cnt &&
                items[idx]->type == S1_UI_INT &&
                vx >= bar_x - 20 && vx <= bar_x + bar_w + 20) {
                s_tab_focus = 0u;
                set_active_cursor(idx);
                s_touch_slider = 1u;
                touch_set_int_from_x(items[idx], vx, bar_x, bar_w);
                s_ui.dirty = 1u;
            }
        }
        if (s_ui.dirty) s1_ui_invalidate();
        return 1;
    }

    if (state1 == 3u) { /* MOVE */
        if (!s_touch_active) return 1;
        if (s_touch_slider && !s_txt_open && !s_picker_item && cnt > 0u) {
            touch_set_int_from_x(items[cur], vx, bar_x, bar_w);
        } else if (!s_txt_open && row_h > 0) {
            int32_t dy = vy - s_touch_last_y;
            int32_t thresh = (row_h * 2) / 3;
            if (thresh < 20) thresh = 20;
            if (dy <= -thresh || dy >= thresh) {
                s_touch_dragged = 1u;
                s_touch_last_y = vy;
                int32_t step_dir = (dy < 0) ? 1 : -1;
                if (s_picker_item) {
                    uint16_t pcnt = s1_ui_picker_count(s_picker_item);
                    if (pcnt > 0u) {
                        int32_t nc = (int32_t)s_picker_cursor + step_dir;
                        if (nc < 0) nc = 0;
                        if (nc >= (int32_t)pcnt) nc = (int32_t)pcnt - 1;
                        if ((uint16_t)nc != s_picker_cursor) {
                            s_picker_cursor = (uint16_t)nc;
                            s_ui.dirty = 1u;
                        }
                    }
                } else if (cnt > 0u) {
                    int32_t nc = (int32_t)cur + step_dir;
                    if (nc < 0) nc = 0;
                    if (nc >= (int32_t)cnt) nc = (int32_t)cnt - 1;
                    s_tab_focus = 0u;
                    if ((uint16_t)nc != cur) {
                        set_active_cursor((uint16_t)nc);
                        s_ui.dirty = 1u;
                    }
                }
            }
        }
        if (s_ui.dirty) s1_ui_invalidate();
        return 1;
    }

    if (state1 == 2u) { /* UP */
        if (!s_touch_active) return 1; /* Ignore trailing UP from opening menu via touch */
        uint8_t was_drag   = s_touch_dragged;
        uint8_t was_slider = s_touch_slider;
        ui_reset_touch_state();
        if (was_drag || was_slider) return 1;

        /* 2a. ASCII 4x10 Text Input Modal */
        if (s_txt_open) {
            if ((vx < brand_w && vy < hdr_h) || vy >= vp_h - ftr_h) {
                s1_ui_text_cb_fn cb = s_txt_cb;
                void *cctx = s_txt_ctx;
                s_txt_open = 0u; s_txt_cb = 0; s_txt_ctx = 0;
                if (cb) cb(0, s_txt_buf, cctx);
                s_ui.dirty = 1u;
            } else {
                int32_t bx  = hi ? 44 : 28;
                int32_t bw  = vp_w - (hi ? 88 : 56);
                int32_t by  = hdr_h + (hi ? 24 : 16);
                int32_t bh  = hi ? 74 : 52;
                int32_t gap = hi ? 8 : 6;
                int32_t case_w = hi ? 148 : 104;
                int32_t case_x = bx + bw - case_w;
                int32_t gy  = by + bh + (hi ? 24 : 16);
                int32_t cw  = (bw - gap * 9) / 10;
                int32_t ch  = (vp_h - hdr_h - ftr_h - bh - (hi ? 88 : 60) - gap * 3) / 4;
                if (vx >= case_x && vx < bx + bw && vy >= by && vy < by + bh) {
                    s_txt_lower ^= 1u;
                    s_ui.dirty = 1u;
                } else if (vx >= bx && vy >= gy && cw > 0 && ch > 0) {
                    int32_t c = (vx - bx) / (cw + gap);
                    int32_t r = (vy - gy) / (ch + gap);
                    if (c >= 0 && c < (int32_t)S1_TXT_COLS && r >= 0 && r < (int32_t)S1_TXT_ROWS) {
                        s_txt_row = (uint8_t)r;
                        s_txt_col = (uint8_t)c;
                        uint32_t idx = (uint32_t)r * S1_TXT_COLS + (uint32_t)c;
                        uint32_t len = 0u;
                        while (s_txt_buf[len]) len++;
                        if (idx == 38u) {
                            if (len > 0u) s_txt_buf[len - 1u] = '\0';
                        } else if (idx == 39u) {
                            s1_ui_text_cb_fn cb = s_txt_cb;
                            void *cctx = s_txt_ctx;
                            s_txt_open = 0u; s_txt_cb = 0; s_txt_ctx = 0;
                            if (cb) cb(1, s_txt_buf, cctx);
                        } else if (idx < 38u && len < (uint32_t)s_txt_max && len + 1u < S1_TXT_CAP) {
                            char ch_c = k_txt_grid[idx];
                            if (s_txt_lower && ch_c >= 'A' && ch_c <= 'Z') ch_c = (char)(ch_c + 32);
                            s_txt_buf[len] = ch_c;
                            s_txt_buf[len + 1u] = '\0';
                        }
                        s_ui.dirty = 1u;
                    }
                }
            }
            if (s_ui.dirty) s1_ui_invalidate();
            return 1;
        }

        /* 2b. Expanded S1_UI_PICKER Full-List Overlay */
        if (s_picker_item != 0) {
            uint16_t pcnt = s1_ui_picker_count(s_picker_item);
            if ((vx < brand_w && vy < hdr_h) || vy >= vp_h - ftr_h || pcnt == 0u) {
                s_picker_item = 0;
                s_ui.dirty = 1u;
            } else if (vy >= list_y && vy < list_y + (int32_t)S1_UI_ROWS_PER_PAGE * row_h) {
                uint16_t win_start = 0u;
                if (pcnt > S1_UI_ROWS_PER_PAGE) {
                    int32_t ws = (int32_t)s_picker_cursor - 3;
                    if (ws < 0) ws = 0;
                    if (ws > (int32_t)(pcnt - S1_UI_ROWS_PER_PAGE)) ws = (int32_t)(pcnt - S1_UI_ROWS_PER_PAGE);
                    win_start = (uint16_t)ws;
                }
                int32_t r = (vy - list_y) / row_h;
                uint16_t idx = (uint16_t)(win_start + (uint16_t)r);
                if (r >= 0 && r < (int32_t)S1_UI_ROWS_PER_PAGE && idx < pcnt) {
                    ui_commit_full_list_item(s_picker_item, (int32_t)idx);
                    s_picker_item = 0;
                    s_ui.dirty = 1u;
                }
            }
            if (s_ui.dirty) s1_ui_invalidate();
            return 1;
        }

        /* 2c. Main Menu Top Header / Tabs / List / Footer */
        if ((vx < brand_w && vy < hdr_h) || vy >= vp_h - ftr_h) {
            if (s_ui.nav_depth > 0u) {
                s_ui.nav_depth--;
                s_confirm_item = 0;
                s_ui.dirty = 1u;
            } else {
                s1_ui_close();
                return 1;
            }
        } else if (vy < hdr_h && s_ui.nav_depth == 0u && vx >= brand_w) {
            uint8_t total_tabs = (uint8_t)(s_ui.plugin_count + 1u);
            int32_t avail_w = vp_w - brand_w;
            int32_t tab_w = hi ? 248 : 182;
            if (total_tabs > 0u && (int32_t)total_tabs * tab_w > avail_w)
                tab_w = avail_w / (int32_t)total_tabs;
            if (tab_w > 0) {
                int32_t t = (vx - brand_w) / tab_w;
                if (t >= 0 && t < (int32_t)total_tabs) {
                    s_ui.active_tab = (uint8_t)t;
                    s_tab_focus = 0u;
                    s_confirm_item = 0;
                    s_ui.dirty = 1u;
                }
            }
        } else if (cnt > 0u && vy >= list_y && vy < list_y + (int32_t)S1_UI_ROWS_PER_PAGE * row_h) {
            uint16_t win_start = 0u;
            if (cnt > S1_UI_ROWS_PER_PAGE) {
                int32_t ws = (int32_t)cur - 3;
                if (ws < 0) ws = 0;
                if (ws > (int32_t)(cnt - S1_UI_ROWS_PER_PAGE)) ws = (int32_t)(cnt - S1_UI_ROWS_PER_PAGE);
                win_start = (uint16_t)ws;
            }
            int32_t r = (vy - list_y) / row_h;
            uint16_t idx = (uint16_t)(win_start + (uint16_t)r);
            if (r >= 0 && r < (int32_t)S1_UI_ROWS_PER_PAGE && idx < cnt) {
                const S1UiItem *it = items[idx];
                s_tab_focus = 0u;
                set_active_cursor(idx);
                if (s_confirm_item != it) s_confirm_item = 0;
                s_ui.dirty = 1u;
                if (it->type == S1_UI_INT) {
                    if (vx >= bar_x - 20 && vx <= bar_x + bar_w + 20)
                        touch_set_int_from_x(it, vx, bar_x, bar_w);
                } else if (it->type != S1_UI_INFO) {
                    trigger_item(it);
                }
            }
        }
        if (s_ui.dirty) s1_ui_invalidate();
        return 1;
    }

    return 1;
}

#ifndef S1_HOST_TEST
typedef struct {
    uint16_t x1;
    uint16_t y1;
    uint16_t x1_4k;
    uint16_t y1_4k;
    uint16_t state1;
    uint16_t x2;
    uint16_t y2;
    uint16_t x2_4k;
    uint16_t y2_4k;
    uint16_t state2;
    uint16_t flags;
} S1FwTouchPkt;

static void ui_on_touch_msg_free(void *msg_buf) {
    /* Always release RTOS touch message buffer first so pool never leaks */
    if (s_next_touch_free)
        s_next_touch_free(msg_buf);

    int was_menu = (s_prog.active || s_ui.mode == S1_UI_MODE_MENU);
    volatile S1FwTouchPkt *tp = (volatile S1FwTouchPkt *)(uintptr_t)S1_RAM_TOUCH_PKT;
    uint16_t x1 = tp->x1, y1 = tp->y1, st1 = tp->state1, st2 = tp->state2;
    if (s1_ui_on_touch(x1, y1, st1, st2)) {
        tp->state1 = 0u;
        tp->state2 = 0u;
        tp->flags  = 0u;
        if (was_menu || s_prog.active || s_ui.mode == S1_UI_MODE_MENU) {
            volatile uint32_t *tstate = (volatile uint32_t *)(uintptr_t)S1_RAM_TOUCH_STATE;
            tstate[3] = 0u; /* +0x0C: stock touch_down */
            tstate[5] = 0u; /* +0x14: stock touch_dragging */
        }
    }
}
#endif

#if !defined(S1_HOST_TEST) || defined(S1_UI_FRAMES)
static void ui_on_online_manual_open(uint32_t mode, uint32_t flag) {
    (void)mode;
    (void)flag;
    s1_ui_open_menu();
}
#endif

int s1_ui_init(void) {
    s_save_pending = s_save_queued = s_save_full_seen = 0u;
    s_save_epoch = 0u;
    ui_skin_shutdown();
    (void)s1_ui_set_lv_pose(0, 0);
    s_menu_position.valid = 0u;
    s_set_tail = 0;
    s_ui.magic = S1_UI_STATE_MAGIC;
    s_ui.mode = S1_UI_MODE_CLOSED;
    s_ui.disp_peek = 0u;
    s_ui.active_tab = 0u;
    s_ui.active_float_idx = 0u;
    s_ui.plugin_count = 0u;
    s_ui.nav_depth = 0u;
    s_ui.global_float_en = 1u;
    s_ui.dirty = 0u;
    s_ui.open_menu_cnt = 0u;
    s_ui.open_float_cnt = 0u;
    s_ui.render_cnt = 0u;
    s_ui.egl_epoch = 0u;
    s_ui.gpu_reinit_cnt = 0u;
    s_ui.vg_err_cnt = 0u;
    s_ui.last_vg_err = 0u;
    s_confirm_item = 0;
    s_picker_item = 0;
    s_picker_cursor = 0u;
    s_txt_open = 0u;
    s_txt_cb = 0;
    s_txt_ctx = 0;
    s_tab_focus = 0u;
    s_float_row2_focus = 0u;
    s_active_float_hk = -1;
    for (uint32_t k = 0u; k < S1_UI_HOTKEY_OPT_COUNT; ++k) {
        s_float_hk_cursor[k] = 0u;
        s_float_pos[k].valid = 0u;
        s_float_pos[k].item = 0;
        s_float_pos[k].cursor = 0u;
        s_float_pos[k].row2_focus = 0u;
    }
    ui_reset_touch_state();
    s1_key_set_ui_intercept(0u);
    s_toast.active = 0u;
    s_prog.active = 0u;
    s_prog.pct = 0u;
    s_prog.cur = 0u;
    s_prog.total = 0u;
    s_prog.title[0] = '\0';
    s_prog.detail[0] = '\0';
    s_lv_hud_cb = 0;
    s_lv_hud_ctx = 0;
    s_lv_guides.frame = 0u;
    s_lv_guides.grid = 0u;
    s_lv_guides.safe = 0u;
    s_lv_guides.reserved = 0u;
    s_lv_mon_bar.visible    = 0u;
    s_lv_mon_bar.fc_mode    = 0u;
    s_lv_mon_bar.ei_ev      = 0;
    s_lv_mon_bar.iso_locked = 0u;
    s_lv_mon_bar.ei_iso     = 0u;
    s_lv_mon_bar.reserved   = 0u;
    s_core_cursor = 0u;

    for (uint32_t i = 0u; i < S1_UI_MAX_PLUGINS; ++i) s_plugins[i].in_use = 0u;
    for (uint32_t i = 0u; i < S1_UI_HOTKEY_OPT_COUNT; ++i) s_lp_handles[i] = S1_KEY_INVALID_HANDLE;

    s_core_kv = s1_kv_open_internal(S1_KV_SYS_MOD_NAME, 1u);
    int32_t gflt = 1;
    if (s_core_kv >= 0) (void)s1_kv_get_i32(s_core_kv, "_g_flt", &gflt);
    s_global_float_en = gflt ? 1 : 0;
    s_ui.global_float_en = (uint8_t)s_global_float_en;

    /* High-priority (250) UI key interceptor for Menu/Float active states */
    s1_key_set_loading_owner(-1);
    S1KeyHookSpec all_sp = {
        .key_id = S1_KEY_ID_ANY,
        .events = S1_KEY_EV_PRESS | S1_KEY_EV_REPEAT | S1_KEY_EV_RELEASE,
        .scope = S1_KEY_SCOPE_ALL,
        .long_press_ms = 0u,
        .priority = 250u,
        .reserved = 0u,
        .cb = ui_on_key,
        .ctx = 0,
    };
    s_ui_key_all_h = s1_key_register(&all_sp);

#ifndef S1_HOST_TEST
    s1_hook_set_loading_owner(-1);
    (void)s1_hook_bl(S1_SITE_ONLINE_MANUAL_CALL, (void *)ui_on_online_manual_open,
                     &s_online_manual_id, (void **)&s_next_online_manual);
    (void)s1_hook_bl(S1_SITE_TOUCH_MSG_FREE, (void *)ui_on_touch_msg_free,
                     &s_touch_free_id, (void **)&s_next_touch_free);
    {
        extern void s1_ui_sync_stock_labels(void);
        s1_ui_sync_stock_labels();
    }
#endif
    return 0;
}

/* Verified stock OSD UTF-16LE overrides for Online Manual (0x084F title, 0x0850 desc).
 * Resident in S1_DK.BIN .rodata (0x00E0xxxx < 0x0F000000) so PB1 0x01032B40/0x01032B0E
 * returns them directly with zero code hooks and automatic language-switch persistence! */
static const uint16_t k_osd_man_title_sc[] = {
    'L','u','t','i','s','t','a','+',' ', 0x8BBEu, 0x7F6Eu, 0u
};
static const uint16_t k_osd_man_desc_sc[] = {
    0x6253u, 0x5F00u, ' ','L','u','t','i','s','t','a','+', '\n',
    0x8BBEu, 0x7F6Eu, 0x4E0Eu, 0x63D2u, 0x4EF6u, 0x83DCu, 0x5355u, 0u
};
static const uint16_t k_osd_man_title_tc[] = {
    'L','u','t','i','s','t','a','+',' ', 0x8A2Du, 0x5B9Au, 0u
};
static const uint16_t k_osd_man_desc_tc[] = {
    0x958Bu, 0x555Fu, ' ','L','u','t','i','s','t','a','+', '\n',
    0x8A2Du, 0x5B9Au, 0x8207u, 0x5916u, 0x639Bu, 0x9078u, 0x55AEu, 0u
};
static const uint16_t k_osd_man_title_en[] = {
    'L','u','t','i','s','t','a','+',' ','S','e','t','t','i','n','g','s', 0u
};
static const uint16_t k_osd_man_desc_en[] = {
    0x0013u, 'O','p','e','n',' ','L','u','t','i','s','t','a','+',' ','s','e','t','t','i','n','g','s', '\n',
    0x0013u, 'a','n','d',' ','p','l','u','g','i','n',' ','m','e','n','u','.', 0u
};

static void ui_select_manual_strings(uint8_t lang, const uint16_t **out_title, const uint16_t **out_desc) {
    if (lang == S1_OSD_LANG_ZH_SC) {
        *out_title = k_osd_man_title_sc;
        *out_desc  = k_osd_man_desc_sc;
    } else if (lang == S1_OSD_LANG_ZH_TC) {
        *out_title = k_osd_man_title_tc;
        *out_desc  = k_osd_man_desc_tc;
    } else {
        *out_title = k_osd_man_title_en;
        *out_desc  = k_osd_man_desc_en;
    }
}

#ifdef S1_HOST_TEST
void s1_ui_host_sync_stock_labels(uint8_t lang, uintptr_t *tbl_entry_title, uintptr_t *tbl_entry_desc) {
    if (!tbl_entry_title || !tbl_entry_desc || *tbl_entry_title == 0u || *tbl_entry_desc == 0u)
        return;
    const uint16_t *t = 0, *d = 0;
    ui_select_manual_strings(lang, &t, &d);
    *tbl_entry_title = (uintptr_t)t;
    *tbl_entry_desc  = (uintptr_t)d;
}
#endif

void s1_ui_sync_stock_labels(void) {
#ifndef S1_HOST_TEST
    if (*(const volatile uint32_t *)(uintptr_t)S1_DOMAIN_PB1_BASE != S1_DOMAIN_PB1_MAGIC)
        return;
    if (*(const volatile uint32_t *)(uintptr_t)S1_OSD_STR_READY_VA == 0u)
        return;
    uint8_t lang = *(const volatile uint8_t *)(uintptr_t)S1_OSD_CUR_LANG_VA;
    if (lang >= S1_OSD_LANG_COUNT)
        return;
    uint32_t tbl_va = *(const volatile uint32_t *)(uintptr_t)(S1_OSD_STR_TBL_PTRS_VA + (uint32_t)lang * 4u);
    if (tbl_va != S1_OSD_STR_TBL_RAM_VA)
        return;
    volatile uint32_t *tbl = (volatile uint32_t *)(uintptr_t)tbl_va;
    uint32_t cur_t = tbl[S1_OSD_STR_ID_MANUAL_TITLE];
    uint32_t cur_d = tbl[S1_OSD_STR_ID_MANUAL_DESC];
    if (cur_t == 0u || cur_d == 0u)
        return;
    const uint16_t *want_t_ptr = 0, *want_d_ptr = 0;
    ui_select_manual_strings(lang, &want_t_ptr, &want_d_ptr);
    uint32_t want_t = (uint32_t)(uintptr_t)want_t_ptr;
    uint32_t want_d = (uint32_t)(uintptr_t)want_d_ptr;
    if (cur_t != want_t) tbl[S1_OSD_STR_ID_MANUAL_TITLE] = want_t;
    if (cur_d != want_d) tbl[S1_OSD_STR_ID_MANUAL_DESC]  = want_d;
#endif
}

void s1_ui_set_loading_owner(int32_t slot, const char *file_name) {
    s_loading_slot = slot;
    ui_str_copy(s_loading_file, sizeof(s_loading_file), file_name ? file_name : "");
}

int s1_ui_register_plugin(const S1UiPluginDesc *desc) {
    if (!desc || !desc->tab_title || s_ui.plugin_count >= S1_UI_MAX_PLUGINS)
        return -1;

    uint8_t idx = s_ui.plugin_count++;
    S1UiPluginRec *r = &s_plugins[idx];
    r->in_use = 1u;
    r->owner_slot = (int8_t)s_loading_slot;
    ui_str_copy(r->file_name, sizeof(r->file_name), s_loading_file[0] ? s_loading_file : desc->tab_title);
    r->kv = s1_kv_open_internal(r->file_name, 0u);
    r->desc = desc;
    r->float_en = desc->default_float_en ? 1 : 0;
    r->float_hotkey = default_hotkey_to_opt_idx(desc->default_hotkey);
    r->menu_cursor = 0u;
    r->float_cursor = 0u;

    /* Prepare auto-injected float controls (spec Section 2.1) */
    r->inj_float_en.type = S1_UI_TOGGLE;
    r->inj_float_en.flags = 0u;
    r->inj_float_en.persist_id = 0u;
    r->inj_float_en.label = "快速浮窗呼出开关|Live View Quick Float";
    r->inj_float_en.u.toggle.val = &r->float_en;
    r->inj_float_en.u.toggle.on_change = 0;

    r->inj_float_key.type = S1_UI_PICKER;
    r->inj_float_key.flags = 0u;
    r->inj_float_key.persist_id = 0u;
    r->inj_float_key.label = "浮窗呼出快捷键|Float Hotkey";
    r->inj_float_key.u.picker.val       = &r->float_hotkey;
    r->inj_float_key.u.picker.opts      = S_HOTKEY_OPTS;
    r->inj_float_key.u.picker.count     = S1_UI_HOTKEY_OPT_COUNT;
    r->inj_float_key.u.picker.get_count = 0;
    r->inj_float_key.u.picker.get_label = 0;
    r->inj_float_key.u.picker.ctx       = 0;
    r->inj_float_key.u.picker.on_change = on_inj_float_hotkey_chg;

    /* Restore persisted values from s1_kv before first render! */
    ui_persist_plugin_items(r, 0);
    ui_sync_long_press_bindings();
    return (int)idx;
}

static uint32_t ui_now_tick_ms(void) {
#ifdef S1_HOST_TEST
    return s_last_tick;
#else
    return *(const volatile uint32_t *)(uintptr_t)S1_RAM_UI_TICK;
#endif
}

#define S1_RAM_MENU_DIRTY 0x026D22D8u /* Verified 03_program.bin @ 0x00584254 / 0x00584372 */

static void ui_mark_menu_dirty_fast(void) {
    s_ui.dirty = 1u;
#ifndef S1_HOST_TEST
    *(volatile uint32_t *)(uintptr_t)S1_RAM_MENU_DIRTY = 1u;
#endif
}

void s1_ui_show_toast(const char *msg, uint8_t kind) {
    if (!msg) return;
    uint32_t now = ui_now_tick_ms();
    int low_pri = (kind & S1_UI_TOAST_FLAG_LOW_PRI) ? 1 : 0;
    uint8_t base_kind = (uint8_t)(kind & ~S1_UI_TOAST_FLAG_LOW_PRI);
    if (low_pri && s_toast.active && (int32_t)(now - s_toast.until_tick) < 0)
        return; /* Lowest priority: never override any active toast */
    ui_str_copy(s_toast.msg, sizeof(s_toast.msg), msg);
    s_toast.kind = base_kind;
    /* Verified 0x026D6E2C = 77.16 Hz (~12.96 ms/tick) -> 77 ticks = 1.00 second */
    s_toast.until_tick = now + 77u;
#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif
    s_toast.active = 1u;
    if (s_ui.mode == S1_UI_MODE_MENU)
        ui_mark_menu_dirty_fast();
    else
        s1_ui_invalidate();
}

void s1_ui_set_progress(int active, uint16_t cur, uint16_t total, uint8_t pct,
                        const char *title, const char *detail) {
    if (!active) {
        uint8_t was_active = s_prog.active;
        s_prog.active = 0u;
        s1_key_set_ui_intercept(s_ui.mode == S1_UI_MODE_MENU ? 1u : 0u);
#ifndef S1_HOST_TEST
        __asm__ volatile("dmb sy" ::: "memory");
#endif
        if (was_active)
            ui_mark_menu_dirty_fast();
        return;
    }
    if (pct > 100u) pct = 100u;
    int need_redraw = (!s_prog.active || s_prog.cur != cur || s_prog.total != total ||
                       pct == 100u || pct >= (uint8_t)(s_prog.pct + 15u) || pct < s_prog.pct);
    s_prog.cur   = cur;
    s_prog.total = total;
    s_prog.pct   = pct;
    if (title)  ui_str_copy(s_prog.title,  sizeof(s_prog.title),  title);
    if (detail) ui_str_copy(s_prog.detail, sizeof(s_prog.detail), detail);
    s1_key_set_ui_intercept(1u);
#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif
    s_prog.active = 1u;
    if (need_redraw)
        ui_mark_menu_dirty_fast();
}

int s1_ui_get_progress(S1UiProgressState *out) {
    if (!s_prog.active) return 0;
#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif
    if (out) {
        uint8_t *d = (uint8_t *)out;
        const uint8_t *s = (const uint8_t *)&s_prog;
        for (uint32_t i = 0u; i < (uint32_t)sizeof(s_prog); ++i) d[i] = s[i];
    }
    return 1;
}

void s1_ui_invalidate(void) {
    s_ui.dirty = 1u;
#ifndef S1_HOST_TEST
    typedef void (*fw_commit_ui_fn)(void);
    ((fw_commit_ui_fn)(uintptr_t)(S1_FW_COMMIT_UI | 1u))();
#endif
}

static uint16_t menu_find(const S1UiItem *const *rows, uint16_t n, const S1UiItem *item) {
    uint16_t i = 0u;
    while (i < n && rows[i] != item) ++i;
    return i;
}

/* Resolve from the root, stopping at the first retired, hidden or disabled
 * edge. Never dereference a remembered page through an unverified edge. */
static uint8_t menu_path_depth(uint8_t depth, int restore) {
    const S1UiItem *rows[S1_UI_MAX_MERGED_ITEMS];
    uint8_t d = 0u;
    for (; d < depth; ++d) {
        uint16_t n = menu_items(d, rows, S1_UI_MAX_MERGED_ITEMS);
        uint16_t i = menu_find(rows, n, s_nav[d].entry);
        if (i == n || rows[i]->flags & S1_UI_FLAG_DISABLED ||
            rows[i]->type != S1_UI_SUBPAGE || rows[i]->u.subpage.page != s_nav[d].page)
            break;
        if (restore) *menu_cursor(d) = i;
    }
    return d;
}

static void remember_menu(void) {
    const S1UiItem *rows[S1_UI_MAX_MERGED_ITEMS];
    uint8_t depth = menu_path_depth(s_ui.nav_depth, 0);
    uint16_t n = menu_items(depth, rows, S1_UI_MAX_MERGED_ITEMS);
    uint16_t cursor = *menu_cursor(depth);
    s_menu_position.valid = 1u;
    /* CORE is not tied to the tab index used before plugin registration. */
    s_menu_position.tab = s_ui.active_tab < s_ui.plugin_count ? s_ui.active_tab : S1_UI_MAX_PLUGINS;
    s_menu_position.depth = depth;
    s_menu_position.tab_focus = s_tab_focus;
    s_menu_position.item = cursor < n ? rows[cursor] : 0;
    s_menu_position.picker = !s_txt_open && depth == s_ui.nav_depth &&
                             s_picker_item && s_picker_item == s_menu_position.item;
    s_menu_position.choice = s_picker_cursor;
}

static void restore_menu(void) {
    const S1UiMenuPosition *p = &s_menu_position;
    s_tab_focus = 1u;
    if (!p->valid || (p->tab != S1_UI_MAX_PLUGINS && p->tab >= s_ui.plugin_count)) {
        s_ui.active_tab = 0u;
        return;
    }
    s_ui.active_tab = p->tab == S1_UI_MAX_PLUGINS ? s_ui.plugin_count : p->tab;
    uint8_t depth = menu_path_depth(p->depth, 1);
    s_ui.nav_depth = depth;
    s_tab_focus = !depth && p->tab_focus;
    const S1UiItem *rows[S1_UI_MAX_MERGED_ITEMS];
    uint16_t n = menu_items(depth, rows, S1_UI_MAX_MERGED_ITEMS);
    uint16_t *cursor = menu_cursor(depth);
    uint16_t row = menu_find(rows, n, depth == p->depth ? p->item : 0);
    if (row == n || rows[row]->flags & S1_UI_FLAG_DISABLED) {
        /* Keep the nearest usable row to the old position (prefer the next
         * row on a tie); an all-disabled page still supports Back. */
        *cursor = *cursor < n ? *cursor : n ? n - 1u : 0u;
        unsigned best = S1_UI_MAX_MERGED_ITEMS;
        for (uint16_t i = 0; i < n; ++i) {
            unsigned distance = i > *cursor ? i - *cursor : *cursor - i;
            if (!(rows[i]->flags & S1_UI_FLAG_DISABLED) && distance <= best) {
                best = distance;
                row = i;
            }
        }
        if (best == S1_UI_MAX_MERGED_ITEMS) {
            s_tab_focus = !depth;
            return;
        }
    } else if (p->picker && depth == p->depth && ui_is_full_list_item(rows[row])) {
        const S1UiItem *it = rows[row];
        int32_t *val = it->type == S1_UI_ENUM ? it->u.enm.val : it->u.picker.val;
        uint16_t count = val ? s1_ui_picker_count(it) : 0u;
        if (count) {
            s_picker_item = it;
            s_picker_cursor = p->choice < count ? p->choice : count - 1u;
        }
    }
    *cursor = row;
}

void s1_ui_open_menu(void) {
    if (s_ui.mode == S1_UI_MODE_MENU || (s_ui.mode != S1_UI_MODE_CLOSED && ui_active_skin())) return;
    s_ui.mode = S1_UI_MODE_MENU;
    s_ui.disp_peek = 0u;
    s_ui.nav_depth = 0u;
    s_confirm_item = 0;
    s_picker_item = 0;
    s_txt_open = 0u;
    s_txt_cb = 0;
    s_txt_ctx = 0;
    restore_menu();
    s_float_row2_focus = 0u;
    ui_reset_touch_state();
    s1_key_set_ui_intercept(1u);
    s_ui.open_menu_cnt++;
    skin_mode_changed();
    s1_ui_invalidate();
}

static void ui_close(int from_shutter) {
    if (s_ui.mode == S1_UI_MODE_CLOSED) return;
    int pose_bar = ui_pose_active();
    s_pose_armed = 0;
    if (s_ui.mode == S1_UI_MODE_MENU) {
        remember_menu();
        if (s_confirm_item) s_toast.active = 0u;
    } else if (s_ui.mode == S1_UI_MODE_FLOAT) {
        remember_float();
        if (s_confirm_item) s_toast.active = 0u;
    }
    s_ui.mode = S1_UI_MODE_CLOSED;
    skin_mode_changed();
    s_ui.disp_peek = 0u;
    s_ui.nav_depth = 0u;
    s_confirm_item = 0;
    s_picker_item = 0;
    s_txt_open = 0u;
    s_txt_cb = 0;
    s_txt_ctx = 0;
    s_tab_focus = 0u;
    s_float_row2_focus = 0u;
    s_active_float_hk = -1;
    for (uint32_t k = 0u; k < S1_UI_HOTKEY_OPT_COUNT; ++k) s_float_hk_cursor[k] = 0u;
    ui_reset_touch_state();
    s1_key_set_ui_intercept(s_prog.active ? 1u : 0u);
    /* The standalone bar changes the live guide only. Let the next normal
     * menu save persist placement, without scheduling I/O on a bar exit. */
    if (pose_bar) {
        s1_ui_invalidate();
        return;
    }
    if (from_shutter || shutter_held()) {
        s_save_pending = 1u;
        /* A non-shutter close can also start a save while FULL is held. */
        if (s1_key_is_phys_held(S1_KEY_ID_SHUTTER_FULL)) s_save_full_seen = 1u;
    } else {
        (void)ui_flush_all_kv();
    }
    s1_ui_invalidate();
}

void s1_ui_close(void) {
    ui_close(0);
}

int s1_ui_open_text_input(const char *title, const char *initial, uint8_t max_len,
                          s1_ui_text_cb_fn on_done, void *ctx) {
    if (!on_done) return -1;
    if (max_len == 0u || max_len >= S1_TXT_CAP) max_len = 15u;
    if (s_rtxt_capture) {
        /* Triggered remotely from Web/App: capture callback & prompt metadata instead of opening camera keyboard */
        s_rtxt_max = max_len;
        ui_str_copy(s_rtxt_title, sizeof(s_rtxt_title), title ? title : "输入英文名|Enter Name");
        ui_str_copy(s_rtxt_init,  sizeof(s_rtxt_init),  initial ? initial : "");
        uint32_t rlen = 0u;
        while (s_rtxt_init[rlen]) rlen++;
        if (rlen > (uint32_t)s_rtxt_max) s_rtxt_init[s_rtxt_max] = '\0';
        s_rtxt_cb      = on_done;
        s_rtxt_ctx     = ctx;
        s_rtxt_pending = 1u;
        return 0;
    }
    if (s_ui.mode != S1_UI_MODE_MENU) return -1;
    s_txt_max = max_len;
    s_txt_row = 1u;
    s_txt_col = 0u;
    ui_str_copy(s_txt_title, sizeof(s_txt_title), title ? title : "输入英文名|Enter Name");
    ui_str_copy(s_txt_buf, sizeof(s_txt_buf), initial ? initial : "");
    uint32_t len = 0u;
    while (s_txt_buf[len]) len++;
    if (len > (uint32_t)s_txt_max) s_txt_buf[s_txt_max] = '\0';
    s_txt_cb   = on_done;
    s_txt_ctx  = ctx;
    s_txt_lower = 0u;
    s_txt_open = 1u;
    s_picker_item = 0;
    s_confirm_item = 0;
    s1_ui_invalidate();
    return 0;
}

int s1_ui_get_text_input_lower(void) {
    return (int)s_txt_lower;
}

int s1_ui_get_text_input_state(const char **out_title, const char **out_buf,
                               uint8_t *out_max, uint8_t *out_row, uint8_t *out_col) {
    if (!s_txt_open) return 0;
    if (out_title) *out_title = s_txt_title;
    if (out_buf)   *out_buf   = s_txt_buf;
    if (out_max)   *out_max   = s_txt_max;
    if (out_row)   *out_row   = s_txt_row;
    if (out_col)   *out_col   = s_txt_col;
    return 1;
}

const S1UiRuntimeState *s1_ui_get_state(void) {
    return &s_ui;
}

const char *s1_ui_get_toast(uint8_t *out_kind) {
    if (!s_toast.active) return 0;
    if ((int32_t)(ui_now_tick_ms() - s_toast.until_tick) >= 0) {
        s_toast.active = 0u;
        return 0;
    }
    if (out_kind) *out_kind = s_toast.kind;
    return s_toast.msg;
}

const char *s1_ui_get_tab_title(uint8_t tab_idx) {
    if (tab_idx < s_ui.plugin_count && s_plugins[tab_idx].desc)
        return s_plugins[tab_idx].desc->tab_title;
    return "CORE";
}

const char *s1_ui_get_tab_file(uint8_t tab_idx) {
    if (tab_idx < s_ui.plugin_count)
        return s_plugins[tab_idx].file_name;
    return "S1_DK.BIN";
}

int s1_ui_is_confirming(const S1UiItem *it) {
    return (it && s_confirm_item == it) ? 1 : 0;
}

const char *s1_ui_get_subpage_title(void) {
    if (s_ui.nav_depth == 0u) return 0;
    return s_nav[s_ui.nav_depth - 1u].page->title;
}

int s1_ui_register_lv_hud(s1_ui_lv_hud_cb_fn cb, void *ctx) {
    s_lv_hud_cb  = cb;
    s_lv_hud_ctx = cb ? ctx : 0;
    return 0;
}

int s1_ui_query_lv_hud(S1UiLvHudBox *out) {
    if (!s_lv_hud_cb) return 0;
    S1UiLvHudBox tmp;
    S1UiLvHudBox *dst = out ? out : &tmp;
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(S1UiLvHudBox); ++i) p[i] = 0u;
    s_lv_hud_cb(dst, s_lv_hud_ctx);
    return dst->visible ? 1 : 0;
}

int s1_ui_set_lv_guides(const S1UiLvGuides *g) {
    uint8_t frame = 0u, grid = 0u, safe = 0u;
    if (g) {
        if (g->frame >= 8u || g->grid >= 8u || g->safe >= 4u) return -1;
        frame = g->frame;
        grid  = g->grid;
        safe  = g->safe;
    }
    s_lv_guides.frame = frame;
    s_lv_guides.grid  = grid;
    s_lv_guides.safe  = safe;
    s_lv_guides.reserved = 0u;
#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif
    s1_ui_invalidate();
    return 0;
}

static int ui_lv_overlay_allowed(void) {
    if (s1_key_get_screen_state() != S1_KEY_SCOPE_LIVEVIEW) return 0;
#ifndef S1_HOST_TEST
    if (*(const volatile uint8_t *)(uintptr_t)S1_RAM_LV_DISP_MODE != 1u) return 0;
#endif
    return 1;
}

int s1_ui_query_lv_guides(S1UiLvGuides *out) {
    S1UiLvGuides snap = s_lv_guides;
    if ((!snap.frame && !snap.grid && !snap.safe) || !ui_lv_overlay_allowed()) return 0;
    if (out) *out = snap;
    return 1;
}

/* Publish copied geometry, never a plugin pointer. Writers only hold the lock
 * for the copy; the render side tries it once on a changed revision. */
static inline uint32_t lv_pose_irq_save(void) {
    uint32_t cpsr = 0;
#ifndef S1_HOST_TEST
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
#endif
    return cpsr;
}

static inline void lv_pose_irq_restore(uint32_t cpsr) {
#ifndef S1_HOST_TEST
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
#else
    (void)cpsr;
#endif
}

static uint32_t lv_pose_lock(void) {
    for (;;) {
        uint32_t cpsr = lv_pose_irq_save();
        if (!__sync_lock_test_and_set(&s_lv_pose_lock, 1u)) return cpsr;
        lv_pose_irq_restore(cpsr);
    }
}

static void lv_pose_unlock(uint32_t cpsr) {
    __sync_lock_release(&s_lv_pose_lock);
    lv_pose_irq_restore(cpsr);
}

static void lv_pose_revision_store(uint32_t old, unsigned flags) {
    if (!flags || !ui_pose_active()) __atomic_store_n(&s_pose_paired, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&s_lv_pose_revision, ((old + 4u) & ~3u) | flags, __ATOMIC_RELEASE);
}

static inline void lv_pose_copy_params(S1UiLvPose *dst, const S1UiLvPose *src) {
    dst->x = src->x;
    dst->y = src->y;
    dst->quarter_turn = src->quarter_turn;
    dst->mirror = src->mirror;
    dst->scale = src->scale;
    dst->count = src->count;
}

static int lv_pose_params_valid(const S1UiLvPose *pose) {
    return pose->x >= -100 && pose->x <= 100 && pose->y >= -100 && pose->y <= 100 &&
           pose->quarter_turn >= -1 && pose->quarter_turn <= 1 && pose->mirror <= 1u &&
           pose->scale >= 40u && pose->scale <= 100u;
}

static int lv_pose_publish(const S1UiLvPose *pose, const uint8_t *xy, uint8_t detail_at, int v2) {
    if (pose && (!lv_pose_params_valid(pose) ||
                 !s1_pose_geometry_valid(xy, pose->count, detail_at, v2 ? 2u : 1u, 0))) return -1;

    uint32_t cpsr = lv_pose_lock();
    uint32_t revision = __atomic_load_n(&s_lv_pose_revision, __ATOMIC_RELAXED);
    int changed = (revision & 3u) != (unsigned)(pose != 0);
    /* A clear also cancels a v3 publication currently copying into a bank. */
    if (!pose && s_lv_ink && s_lv_ink->writing != S1_POSE_INK_NONE) changed = 1;
    if (pose) {
        S1UiLvPose *old = &s_lv_pose.pose;
        changed |= old->x != pose->x || old->y != pose->y || old->quarter_turn != pose->quarter_turn ||
                   old->mirror != pose->mirror || old->scale != pose->scale || old->count != pose->count ||
                   s_lv_pose.detail_at != detail_at || s_lv_pose.v2 != v2;
        lv_pose_copy_params(old, pose);
        s_lv_pose.detail_at = detail_at;
        s_lv_pose.v2 = (uint8_t)v2;
        for (unsigned i = 0; i < pose->count; ++i) {
            int x = s1_pose_coord(xy, 2u*i, v2), y = s1_pose_coord(xy, 2u*i + 1u, v2);
            changed |= s_lv_pose.xy[i][0] != x || s_lv_pose.xy[i][1] != y;
            s_lv_pose.xy[i][0] = (int16_t)x;
            s_lv_pose.xy[i][1] = (int16_t)y;
        }
    }
    if (changed)
        lv_pose_revision_store(revision, pose != 0);
    lv_pose_unlock(cpsr);
    if (changed) s1_ui_invalidate();
    return 0;
}

int s1_ui_set_lv_pose(const S1UiLvPose *pose, const int8_t (*xy)[2]) {
    return lv_pose_publish(pose, (const uint8_t *)xy, 0u, 0);
}

int s1_ui_set_lv_pose_v2(const S1UiLvPoseV2 *pose, const void *xy_le) {
    return lv_pose_publish(pose ? &pose->base : 0, xy_le, pose ? pose->detail_at : 0u, 1);
}

/* No geometry copies or heap operations under the metadata lock. The three
 * banks let one writer always find a bank other than the current and pinned
 * ones. The single overlay renderer never waits for a writer or for teardown. */
static void lv_ink_unref(S1LvPoseInk *ink) {
    if (__atomic_sub_fetch(&ink->refs, 1u, __ATOMIC_ACQ_REL) == 0u) ink->free(ink);
}

int s1_ui_reserve_lv_pose_v3(int enable, void *(*alloc)(uint32_t, uint32_t), void (*free)(void *)) {
    uint32_t cpsr = lv_pose_lock();
    S1LvPoseInk *ink = s_lv_ink;
    if (!enable) {
        s_lv_ink = 0;
        uint32_t revision = __atomic_load_n(&s_lv_pose_revision, __ATOMIC_RELAXED);
        int changed = (revision & S1_POSE_REV_INK) != 0u;
        if (changed) lv_pose_revision_store(revision, 0);
        lv_pose_unlock(cpsr);
        if (ink) lv_ink_unref(ink);
        if (changed) s1_ui_invalidate();
        return 0;
    }
    lv_pose_unlock(cpsr);
    if (ink) return 0;
    ink = alloc(sizeof(*ink), S1_HEAP_MIN_ALIGN);
    if (!ink) return -1;
    ink->free = free;
    ink->refs = 1u;
    ink->reading = ink->writing = ink->selected = S1_POSE_INK_NONE;
    ink->path.revision = 0u;
    cpsr = lv_pose_lock();
    if (!s_lv_ink) {
        s_lv_ink = ink;
        ink = 0;
    }
    lv_pose_unlock(cpsr);
    if (ink) lv_ink_unref(ink);
    return 0;
}

int s1_ui_set_lv_pose_v3(const S1UiLvPoseV3 *pose, const void *xy_le) {
    if (!pose || !lv_pose_params_valid(&pose->base) ||
        !s1_pose_geometry_valid(xy_le, pose->count, pose->detail_at, 3u, 0)) return -1;

    uint32_t cpsr = lv_pose_lock();
    S1LvPoseInk *ink = s_lv_ink;
    if (!ink || ink->writing != S1_POSE_INK_NONE) {
        lv_pose_unlock(cpsr);
        return -1;
    }
    uint32_t revision = __atomic_load_n(&s_lv_pose_revision, __ATOMIC_RELAXED);
    unsigned reading = __atomic_load_n(&ink->reading, __ATOMIC_ACQUIRE), bank = 0;
    while (bank == reading || bank == ink->selected) ++bank;
    ink->writing = bank;
    __atomic_add_fetch(&ink->refs, 1u, __ATOMIC_RELAXED);
    lv_pose_unlock(cpsr);

    S1LvPoseInkSnapshot *dst = &ink->snap[bank];
    lv_pose_copy_params(&dst->pose.base, &pose->base);
    dst->pose.count = pose->count;
    dst->pose.detail_at = pose->detail_at;
    for (unsigned i = 0; i < pose->count; ++i) {
        dst->xy[i][0] = (int16_t)s1_pose_coord(xy_le, 2u*i, 1);
        dst->xy[i][1] = (int16_t)s1_pose_coord(xy_le, 2u*i + 1u, 1);
    }

    cpsr = lv_pose_lock();
    int current = s_lv_ink == ink &&
                  revision == __atomic_load_n(&s_lv_pose_revision, __ATOMIC_RELAXED);
    if (current) {
        ink->selected = bank;
        lv_pose_revision_store(revision, 1u | S1_POSE_REV_INK);
    }
    ink->writing = S1_POSE_INK_NONE;
    lv_pose_unlock(cpsr);
    lv_ink_unref(ink);
    if (current) s1_ui_invalidate();
    return current ? 0 : -1;
}

S1LvPoseInk *s1_ui_acquire_pose_ink(uint32_t revision, const S1LvPoseInkSnapshot **snap) {
    if ((revision & 3u) != (1u | S1_POSE_REV_INK)) return 0;
    uint32_t cpsr = lv_pose_irq_save();
    if (__sync_lock_test_and_set(&s_lv_pose_lock, 1u)) {
        lv_pose_irq_restore(cpsr);
        return 0;
    }
    S1LvPoseInk *ink = s_lv_ink;
    if (revision != __atomic_load_n(&s_lv_pose_revision, __ATOMIC_RELAXED) || !ink ||
        __atomic_load_n(&ink->reading, __ATOMIC_RELAXED) != S1_POSE_INK_NONE) {
        ink = 0;
    } else {
        __atomic_add_fetch(&ink->refs, 1u, __ATOMIC_RELAXED);
        __atomic_store_n(&ink->reading, ink->selected, __ATOMIC_RELAXED);
        *snap = &ink->snap[ink->selected];
    }
    lv_pose_unlock(cpsr);
    return ink;
}

void s1_ui_release_pose_ink(S1LvPoseInk *ink) {
    __atomic_store_n(&ink->reading, S1_POSE_INK_NONE, __ATOMIC_RELEASE);
    lv_ink_unref(ink);
}

uint32_t s1_ui_lv_pose_revision(void) {
    uint32_t revision = __atomic_load_n(&s_lv_pose_revision, __ATOMIC_RELAXED);
    if (__atomic_load_n(&s_pose_paired, __ATOMIC_ACQUIRE) && !ui_pose_active()) return 0;
    return (revision & 1u) && ui_lv_overlay_allowed() ? revision : 0u;
}

int s1_ui_read_lv_pose(S1LvPoseSnapshot *out, uint32_t revision) {
    if ((revision & 3u) != 1u) return 0;
    uint32_t cpsr = lv_pose_irq_save();
    if (__sync_lock_test_and_set(&s_lv_pose_lock, 1u)) {
        lv_pose_irq_restore(cpsr);
        return 0;
    }
    int current = revision == __atomic_load_n(&s_lv_pose_revision, __ATOMIC_RELAXED);
    if (current) {
        lv_pose_copy_params(&out->pose, &s_lv_pose.pose);
        out->detail_at = s_lv_pose.detail_at;
        out->v2 = s_lv_pose.v2;
        for (unsigned i = 0; i < out->pose.count; ++i) {
            out->xy[i][0] = s_lv_pose.xy[i][0];
            out->xy[i][1] = s_lv_pose.xy[i][1];
        }
    }
    __sync_lock_release(&s_lv_pose_lock);
    lv_pose_irq_restore(cpsr);
    return current;
}

int s1_ui_set_lv_monitor_bar(const S1UiLvMonitorBar *bar) {
    if (!bar) {
        s_lv_mon_bar.visible    = 0u;
        s_lv_mon_bar.fc_mode    = 0u;
        s_lv_mon_bar.ei_ev      = 0;
        s_lv_mon_bar.iso_locked = 0u;
        s_lv_mon_bar.ei_iso     = 0u;
        s_lv_mon_bar.reserved   = 0u;
    } else {
        if (bar->ei_ev < -2 || bar->ei_ev > 2 || bar->fc_mode > 2u)
            return -1;
        s_lv_mon_bar.visible    = bar->visible ? 1u : 0u;
        s_lv_mon_bar.fc_mode    = bar->fc_mode;
        s_lv_mon_bar.ei_ev      = bar->ei_ev;
        s_lv_mon_bar.iso_locked = bar->iso_locked ? 1u : 0u;
        s_lv_mon_bar.ei_iso     = bar->ei_iso;
        s_lv_mon_bar.reserved   = 0u;
    }
#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif
    s1_ui_invalidate();
    return 0;
}

int s1_ui_query_lv_monitor_bar(S1UiLvMonitorBar *out) {
    S1UiLvMonitorBar snap = s_lv_mon_bar;
    if (!snap.visible || (!snap.ei_iso && !snap.fc_mode)) return 0;
    if (s1_key_get_screen_state() != S1_KEY_SCOPE_LIVEVIEW) return 0;
#ifndef S1_HOST_TEST
    if (*(const volatile uint8_t *)(uintptr_t)S1_RAM_LV_DISP_MODE != 1u) return 0;
#endif
    if (out) *out = snap;
    return 1;
}

/* ---------- v2.5 Remote UI Tree Reflection (for REMOTE.S1P / Companion Web & App) ---------- */
typedef struct UiJsonWr {
    char    *buf;
    uint32_t pos;
    uint32_t cap;
} UiJsonWr;

static void uj_putc(UiJsonWr *w, char c) {
    if (w->pos + 1u < w->cap) w->buf[w->pos++] = c;
}

static void uj_puts(UiJsonWr *w, const char *s) {
    if (!s) return;
    while (*s) uj_putc(w, *s++);
}

static void uj_i32(UiJsonWr *w, int32_t v) {
    if (v < 0) {
        uj_putc(w, '-');
        uint32_t uv = (uint32_t)(-(v + 1)) + 1u;
        w->pos = ui_append_u32(w->buf, w->pos, w->cap, uv);
    } else {
        w->pos = ui_append_u32(w->buf, w->pos, w->cap, (uint32_t)v);
    }
}

/* Emit JSON-escaped string; when strip_pipe != 0, keep only the Chinese/primary half before '|' */
static void uj_str(UiJsonWr *w, const char *s, int strip_pipe) {
    uj_putc(w, '"');
    if (s) {
        while (*s) {
            char c = *s++;
            if (strip_pipe && c == '|') break;
            if (c == '"' || c == '\\') { uj_putc(w, '\\'); uj_putc(w, c); }
            else if (c == '\n') uj_puts(w, "\\n");
            else if (c == '\r') {}
            else if ((uint8_t)c >= 32u) uj_putc(w, c);
        }
    }
    uj_putc(w, '"');
}

static void uj_emit_items(UiJsonWr *w, const S1UiItem *items, uint16_t count,
                          const char *pfx, uint8_t depth) {
    uj_putc(w, '[');
    uint32_t emitted = 0u;
    for (uint16_t i = 0u; i < count; ++i) {
        const S1UiItem *it = &items[i];
        if (it->flags & S1_UI_FLAG_HIDDEN) continue;
        if (w->pos + 128u >= w->cap) break;

        char ipath[24];
        uint32_t pp = 0u;
        if (pfx && pfx[0]) {
            pp = ui_append_str(ipath, pp, sizeof(ipath), pfx);
            if (pp + 1u < sizeof(ipath)) { ipath[pp++] = '.'; ipath[pp] = '\0'; }
        }
        pp = ui_append_u32(ipath, pp, sizeof(ipath), i);
        (void)pp;

        if (emitted > 0u) uj_putc(w, ',');
        emitted++;
        uj_puts(w, "{\"p\":"); uj_str(w, ipath, 0);
        uj_puts(w, ",\"t\":"); uj_i32(w, (int32_t)it->type);
        uj_puts(w, ",\"l\":"); uj_str(w, it->label, 1);
        if (it->flags & S1_UI_FLAG_DISABLED) uj_puts(w, ",\"dis\":1");

        if (it->type == S1_UI_TOGGLE && it->u.toggle.val) {
            uj_puts(w, ",\"v\":"); uj_i32(w, *it->u.toggle.val ? 1 : 0);
        } else if (it->type == S1_UI_ENUM && it->u.enm.val) {
            uj_puts(w, ",\"v\":"); uj_i32(w, *it->u.enm.val);
            uj_puts(w, ",\"opts\":[");
            for (uint16_t k = 0u; k < it->u.enm.count && k < 64u; ++k) {
                if (k > 0u) uj_putc(w, ',');
                uj_str(w, it->u.enm.opts ? it->u.enm.opts[k] : "", 1);
            }
            uj_putc(w, ']');
        } else if (it->type == S1_UI_PICKER && it->u.picker.val) {
            uint16_t cnt = it->u.picker.get_count ? it->u.picker.get_count(it->u.picker.ctx)
                                                  : it->u.picker.count;
            uj_puts(w, ",\"v\":"); uj_i32(w, *it->u.picker.val);
            uj_puts(w, ",\"opts\":[");
            for (uint16_t k = 0u; k < cnt && k < 64u; ++k) {
                if (w->pos + 64u >= w->cap) break;
                if (k > 0u) uj_putc(w, ',');
                if (it->u.picker.get_label) {
                    char lb[48];
                    lb[0] = '\0';
                    it->u.picker.get_label(k, lb, sizeof(lb), it->u.picker.ctx);
                    uj_str(w, lb, 1);
                } else {
                    uj_str(w, it->u.picker.opts ? it->u.picker.opts[k] : "", 1);
                }
            }
            uj_putc(w, ']');
        } else if (it->type == S1_UI_INT && it->u.num.val) {
            uj_puts(w, ",\"v\":");    uj_i32(w, *it->u.num.val);
            uj_puts(w, ",\"min\":");  uj_i32(w, it->u.num.min);
            uj_puts(w, ",\"max\":");  uj_i32(w, it->u.num.max);
            uj_puts(w, ",\"step\":"); uj_i32(w, it->u.num.step > 0 ? it->u.num.step : 1);
            uj_puts(w, ",\"dec\":");  uj_i32(w, (int32_t)it->u.num.dec_places);
            if (it->u.num.unit) { uj_puts(w, ",\"u\":"); uj_str(w, it->u.num.unit, 0); }
        } else if (it->type == S1_UI_ACTION) {
            uj_puts(w, ",\"btn\":"); uj_str(w, it->u.action.btn_text ? it->u.action.btn_text : "执行", 1);
        } else if (it->type == S1_UI_INFO) {
            char iv[64];
            iv[0] = '\0';
            if (it->u.info.fmt_value) it->u.info.fmt_value(iv, sizeof(iv));
            uj_puts(w, ",\"txt\":"); uj_str(w, iv, 1);
        } else if (it->type == S1_UI_SUBPAGE && it->u.subpage.page) {
            if (it->u.subpage.fmt_summary) {
                char sm[48];
                sm[0] = '\0';
                it->u.subpage.fmt_summary(sm, sizeof(sm));
                uj_puts(w, ",\"sum\":"); uj_str(w, sm, 1);
            }
            if (depth < 2u) {
                uj_puts(w, ",\"items\":");
                uj_emit_items(w, it->u.subpage.page->items, it->u.subpage.page->count, ipath, (uint8_t)(depth + 1u));
            }
        }
        uj_putc(w, '}');
    }
    uj_putc(w, ']');
}

uint32_t s1_ui_export_tree_json(char *buf, uint32_t cap) {
    if (!buf || cap < 16u) return 0u;
    UiJsonWr w = { buf, 0u, cap };
    uj_putc(&w, '[');
    uint32_t emitted = 0u;
    for (uint8_t i = 0u; i < s_ui.plugin_count; ++i) {
        const S1UiPluginRec *rec = &s_plugins[i];
        if (!rec->in_use || !rec->desc) continue;
        if (w.pos + 128u >= w.cap) break;
        if (emitted > 0u) uj_putc(&w, ',');
        emitted++;
        uj_puts(&w, "{\"idx\":"); uj_i32(&w, (int32_t)i);
        uj_puts(&w, ",\"title\":"); uj_str(&w, rec->desc->tab_title, 1);
        uj_puts(&w, ",\"file\":");  uj_str(&w, rec->file_name, 0);
        uj_puts(&w, ",\"items\":");
        uj_emit_items(&w, rec->desc->main_items, rec->desc->main_count, "", 0u);
        uj_putc(&w, '}');
    }
    uj_putc(&w, ']');
    buf[w.pos] = '\0';
    return w.pos;
}

static void ui_remote_persist(const S1UiPluginRec *rec, const S1UiItem *it, int32_t v) {
    if (!rec || !it || !(it->flags & S1_UI_FLAG_PERSIST) || it->persist_id == 0u) return;
    if (rec->kv == S1_KV_INVALID_HANDLE) return;
    char key[16];
    make_persist_key(it->persist_id, key);
    (void)s1_kv_set_i32(rec->kv, key, v);
}

int s1_ui_remote_invoke(uint32_t plugin_idx, const char *path, int32_t val) {
    if (plugin_idx >= s_ui.plugin_count || !path || !path[0]) return -1;
    const S1UiPluginRec *rec = &s_plugins[plugin_idx];
    if (!rec->in_use || !rec->desc) return -1;

    const S1UiItem *items = rec->desc->main_items;
    uint16_t count = rec->desc->main_count;
    const S1UiItem *target = 0;

    const char *p = path;
    for (uint8_t depth = 0u; depth < 4u; ++depth) {
        if (*p < '0' || *p > '9') return -2;
        uint32_t idx = 0u;
        while (*p >= '0' && *p <= '9') {
            idx = idx * 10u + (uint32_t)(*p - '0');
            p++;
        }
        if (idx >= count || !items) return -3;
        target = &items[idx];
        if (*p == '\0') break;
        if (*p != '.') return -2;
        p++;
        if (target->type != S1_UI_SUBPAGE || !target->u.subpage.page) return -4;
        items = target->u.subpage.page->items;
        count = target->u.subpage.page->count;
    }

    if (!target || (target->flags & S1_UI_FLAG_DISABLED)) return -5;

    if (target->type == S1_UI_TOGGLE && target->u.toggle.val) {
        int32_t nv = val ? 1 : 0;
        *target->u.toggle.val = nv;
        ui_remote_persist(rec, target, nv);
        if (target->u.toggle.on_change) target->u.toggle.on_change(nv);
    } else if (target->type == S1_UI_ENUM && target->u.enm.val && target->u.enm.count > 0u) {
        int32_t nv = val;
        if (nv < 0) nv = 0;
        if (nv >= (int32_t)target->u.enm.count) nv = (int32_t)target->u.enm.count - 1;
        *target->u.enm.val = nv;
        ui_remote_persist(rec, target, nv);
        if (target->u.enm.on_change) target->u.enm.on_change(nv);
    } else if (target->type == S1_UI_PICKER && target->u.picker.val) {
        uint16_t cnt = target->u.picker.get_count
            ? target->u.picker.get_count(target->u.picker.ctx)
            : target->u.picker.count;
        if (cnt == 0u) return -6;
        int32_t nv = val;
        if (nv < 0) nv = 0;
        if (nv >= (int32_t)cnt) nv = (int32_t)cnt - 1;
        *target->u.picker.val = nv;
        ui_remote_persist(rec, target, nv);
        if (target->u.picker.on_change) target->u.picker.on_change(nv);
    } else if (target->type == S1_UI_INT && target->u.num.val) {
        int32_t nv = val;
        if (nv < target->u.num.min) nv = target->u.num.min;
        if (nv > target->u.num.max) nv = target->u.num.max;
        *target->u.num.val = nv;
        ui_remote_persist(rec, target, nv);
        if (target->u.num.on_change) target->u.num.on_change(nv);
    } else if (target->type == S1_UI_ACTION && target->u.action.on_trigger) {
        s_rtxt_pending = 0u;
        s_rtxt_cb      = 0;
        s_rtxt_ctx     = 0;
        s_rtxt_capture = 1u;
        int rc = target->u.action.on_trigger(target->u.action.ctx);
        s_rtxt_capture = 0u;
        s1_ui_invalidate();
        if (s_rtxt_pending) return 1;
        return rc;
    } else {
        return -7;
    }

    s1_ui_invalidate();
    return 0;
}

uint32_t s1_ui_remote_text_query(char *buf, uint32_t cap) {
    if (!buf || cap < 32u || !s_rtxt_pending) return 0u;
    UiJsonWr w = { buf, 0u, cap };
    uj_puts(&w, "{\"ok\":1,\"input\":{\"title\":");
    uj_str(&w, s_rtxt_title, 1);
    uj_puts(&w, ",\"initial\":");
    uj_str(&w, s_rtxt_init, 0);
    uj_puts(&w, ",\"max\":");
    uj_i32(&w, (int32_t)s_rtxt_max);
    uj_puts(&w, "}}");
    buf[w.pos] = '\0';
    return w.pos;
}

int s1_ui_remote_text_submit(int ok, const char *text) {
    if (!s_rtxt_pending || !s_rtxt_cb) return -1;
    s1_ui_text_cb_fn cb = s_rtxt_cb;
    void *cctx          = s_rtxt_ctx;
    uint8_t max_len     = s_rtxt_max;
    s_rtxt_pending      = 0u;
    s_rtxt_cb           = 0;
    s_rtxt_ctx          = 0;

    char clean[S1_TXT_CAP];
    uint32_t p = 0u;
    if (ok && text) {
        while (text[p] && p < (uint32_t)max_len && p + 1u < S1_TXT_CAP) {
            uint8_t ch = (uint8_t)text[p];
            clean[p] = (ch >= 32u && ch <= 126u) ? (char)ch : '_';
            p++;
        }
    }
    clean[p] = '\0';

    /* Wrap callback with capture=1 so chained 2-step inputs (e.g. name -> threshold) work seamlessly! */
    s_rtxt_capture = 1u;
    cb(ok ? 1 : 0, clean, cctx);
    s_rtxt_capture = 0u;
    s1_ui_invalidate();
    return s_rtxt_pending ? 1 : 0;
}

static const S1UiPluginDesc *skin_module(uint8_t tab, int merged_only) {
    static const S1UiPluginDesc core = {
        .tab_title = "CORE", .main_items = S_CORE_ITEMS,
        .main_count = sizeof(S_CORE_ITEMS) / sizeof(S_CORE_ITEMS[0])
    };
    if (tab >= s_ui.plugin_count) return !merged_only && tab == s_ui.plugin_count ? &core : 0;
    const S1UiPluginRec *r = &s_plugins[tab];
    if (merged_only && (!r->float_en || r->float_hotkey != s_active_float_hk)) return 0;
    return r->desc;
}

static void skin_select_tab(uint8_t tab, uint8_t depth, int tab_focus) {
    if (s_ui.mode != S1_UI_MODE_MENU || tab > s_ui.plugin_count || depth > s_ui.nav_depth ||
        (depth && tab != s_ui.active_tab)) return;
    s_ui.active_tab = tab;
    s_ui.nav_depth = depth;
    s_tab_focus = !!tab_focus;
    s_ui.dirty = 1;
}

static void skin_commit(const S1UiItem *it, int32_t idx) {
    if (it && !(it->flags & (S1_UI_FLAG_DISABLED | S1_UI_FLAG_HIDDEN)))
        ui_commit_full_list_item(it, idx);
}

static void skin_row2(int active) { s_float_row2_focus = !!active; }
static void skin_peek(void) { s_ui.disp_peek ^= 1; }
static void skin_cancel(void) { s_confirm_item = 0; }
static void skin_picker(const S1UiItem *item, uint16_t cursor) {
    if (item && item != s_picker_item) return;
    s_picker_item = item;
    s_picker_cursor = cursor;
    s_ui.dirty = 1;
}

static int skin_menu_path(const S1UiItem **entries) {
    if (s_ui.mode != S1_UI_MODE_MENU) return 0;
    for (uint8_t i = 0; i < s_ui.nav_depth; ++i) entries[i] = s_nav[i].entry;
    return s1_ui_is_tab_focused();
}

const S1UiSkinHost *ui_skin_host(void) {
    static const S1UiSkinHost host = {
        .abi_version = S1_UI_SKIN_ABI, .struct_size = sizeof(S1UiSkinHost), .state = &s_ui,
        .module = skin_module, .tab_file = s1_ui_get_tab_file, .tab_title = s1_ui_get_tab_title,
        .page_title = s1_ui_get_subpage_title, .items = s1_ui_get_active_items,
        .cursor = s1_ui_get_active_cursor, .picker = s1_ui_get_active_picker,
        .count = s1_ui_picker_count, .choice = s1_ui_picker_label,
        .confirming = s1_ui_is_confirming, .row2 = s1_ui_is_float_row2_focused,
        .text_input = s1_ui_get_text_input_state, .lowercase = s1_ui_get_text_input_lower,
        .select_tab = skin_select_tab, .set_cursor = set_active_cursor, .set_row2 = skin_row2,
        .peek = skin_peek, .cancel_confirm = skin_cancel, .set_picker = skin_picker,
        .text_key = skin_text_key, .trigger = trigger_item, .adjust = adjust_item,
        .commit = skin_commit, .slider = touch_set_int_from_x,
        .invalidate = s1_ui_invalidate, .close = s1_ui_close, .menu_path = skin_menu_path,
        .link_pose_bar = ui_link_pose_bar,
    };
    return &host;
}
