/* Lutista+ (DC-S1 V2.40) Finalized Cine Rail UI & 2-Row Live View Float ABI.
 *
 * Strictly implements .docs/lutista-ui-design-spec.md Section 4, with
 * non-breaking persistence integration (S1_UI_FLAG_PERSIST + persist_id in the
 * 16-bit reserved slot so zero extra bytes are added to S1UiItem!).
 */
#ifndef S1_UI_ABI_H
#define S1_UI_ABI_H

#include <stdint.h>

#define S1_UI_STATE_MAGIC       0x49553153u /* "S1UI" */
#define S1_UI_MAX_PLUGINS       12u
#define S1_UI_MAX_MERGED_ITEMS  32u
#define S1_UI_NAV_DEPTH         4u
#define S1_UI_ROWS_PER_PAGE     7u
#define S1_UI_TOAST_MAX         128u

typedef enum {
    S1_UI_TOGGLE = 0,  /* 开/关 */
    S1_UI_ENUM,        /* 内联多档枚举 */
    S1_UI_INT,         /* 步进数值 + 单位 */
    S1_UI_ACTION,      /* 一键触发动作 */
    S1_UI_SUBPAGE,     /* 子页 */
    S1_UI_INFO,        /* 实时状态只读行 */
    S1_UI_PICKER       /* 可展开全列表选择器（支持静态数组或动态回调，如 LUT 列表） */
} S1UiItemType;

#define S1_UI_FLAG_CONFIRM   (1u << 0) /* ACTION 二次按 MENU/SET 确认 */
#define S1_UI_FLAG_DISABLED  (1u << 1) /* 灰显不可交互 */
#define S1_UI_FLAG_PERSIST   (1u << 2) /* 自动绑定 s1_kv 持久化（键名 _u<persist_id>） */
#define S1_UI_FLAG_HIDDEN    (1u << 3) /* 动态隐藏条目（菜单与双行浮窗自动自适应跳过） */

/* Real DC-S1 physical customizable buttons (100% matched to official DC-S1 manual & 0x00C3AAB4) */
typedef enum {
    S1_UI_HOTKEY_NONE = 0,
    S1_UI_HOTKEY_FN1,    /* Front upper Fn1 (manual p.29 #3) */
    S1_UI_HOTKEY_FN2,    /* Front lower Fn2 / Preview (manual p.29 #5) */
    S1_UI_HOTKEY_AFON,   /* Rear AF-ON (manual p.27 #8) */
    S1_UI_HOTKEY_Q,      /* Rear Q button (manual p.27 #11) */
    S1_UI_HOTKEY_WB,     /* Top WB button (manual p.26 #10) */
    S1_UI_HOTKEY_ISO,    /* Top ISO button (manual p.26 #12) */
    S1_UI_HOTKEY_EXPOSE, /* Top single Exposure Comp button (manual p.26 #11) */
    S1_UI_HOTKEY_LVF,    /* Top-rear LVF button (manual p.26 #6) */
    S1_UI_HOTKEY_JOY_C,  /* Rear Joystick center press / Fn8 (manual p.27 #10) */
} S1UiHotkey;

#define S1_UI_HOTKEY_OPT_COUNT 9u

/* Spec alias names preserved for source compatibility */
#define S1_KEY_NONE S1_UI_HOTKEY_NONE
#define S1_KEY_FN1  S1_UI_HOTKEY_FN1
#define S1_KEY_FN2  S1_UI_HOTKEY_FN2
#define S1_KEY_AFON S1_UI_HOTKEY_AFON

typedef enum {
    S1_UI_TOAST_INFO = 0,
    S1_UI_TOAST_OK   = 1,
    S1_UI_TOAST_WARN = 2,
} S1UiToastKind;

#define S1_UI_TOAST_FLAG_LOW_PRI 0x80u /* Lowest priority: skipped whenever any other toast is active */

struct S1UiPage;

typedef struct S1UiItem {
    uint8_t     type;       /* S1UiItemType */
    uint8_t     flags;      /* S1_UI_FLAG_* */
    uint16_t    persist_id; /* Optional non-zero ID within plugin when S1_UI_FLAG_PERSIST set */
    const char *label;      /* UTF-8，由原厂 FDL 字库渲染 */
    union {
        struct {
            int32_t *val;
            void (*on_change)(int32_t new_val);
        } toggle;
        struct {
            int32_t *val;
            const char *const *opts;
            uint16_t count;
            void (*on_change)(int32_t new_idx);
        } enm;
        struct {
            int32_t *val;
            int32_t min;
            int32_t max;
            int32_t step;
            int32_t coarse_mult;   /* 前拨轮粗调倍率，0 默认按 4 */
            int8_t  dec_places;    /* 小数位（如 1 表示 val*0.1） */
            const char *unit;      /* 如 "%", "EV", "IRE", "LV" */
            void (*on_change)(int32_t new_val);
        } num;
        struct {
            const char *btn_text;
            int (*on_trigger)(void *ctx);
            void *ctx;
        } action;
        struct {
            const struct S1UiPage *page;
            void (*fmt_summary)(char *buf, uint32_t cap);
        } subpage;
        struct {
            uint16_t refresh_ms;
            void (*fmt_value)(char *buf, uint32_t cap);
        } info;
        struct {
            int32_t           *val;
            const char *const *opts;       /* Static labels (NULL if get_label used) */
            uint16_t           count;      /* Static count (when get_count == NULL) */
            uint16_t           (*get_count)(void *ctx);
            void               (*get_label)(uint16_t idx, char *buf, uint32_t cap, void *ctx);
            void              *ctx;
            void               (*on_change)(int32_t new_idx);
        } picker;
    } u;
} S1UiItem;

typedef struct S1UiPage {
    const char     *title;
    const S1UiItem *items;
    uint16_t        count;
} S1UiPage;

typedef struct S1UiPluginDesc {
    const char     *tab_title;        /* 主面板顶部 Tab 短名，如 "LUT" */
    const S1UiItem *main_items;       /* 主面板控件数组 */
    uint16_t        main_count;
    const S1UiItem *float_items;      /* 可选 Live View 双行浮窗控件数组（NULL=无浮窗） */
    uint16_t        float_count;
    uint8_t         default_hotkey;   /* S1UiHotkey，默认长按呼出键 */
    uint8_t         default_float_en; /* 默认是否启用快速浮窗 (0/1) */
} S1UiPluginDesc;

typedef enum {
    S1_UI_MODE_CLOSED = 0,
    S1_UI_MODE_MENU   = 1,
    S1_UI_MODE_FLOAT  = 2,
} S1UiMode;

typedef struct S1UiRuntimeState {
    uint32_t magic;
    uint8_t  mode;             /* S1UiMode */
    uint8_t  disp_peek;        /* 1 = DISP temporary hide in Live View float */
    uint8_t  active_tab;       /* Current plugin tab index in Menu mode */
    uint8_t  active_float_idx; /* Current plugin index in Float mode */
    uint8_t  plugin_count;     /* Registered UI plugins (excluding built-in CORE) */
    uint8_t  nav_depth;        /* 0 = top-level tab, 1..S1_UI_NAV_DEPTH = subpages */
    uint8_t  global_float_en;  /* Built-in CORE master switch */
    uint8_t  dirty;            /* Needs redraw */
    uint32_t open_menu_cnt;
    uint32_t open_float_cnt;
    uint32_t render_cnt;
    uint32_t egl_epoch;
    uint32_t gpu_reinit_cnt;
    uint32_t vg_err_cnt;
    uint32_t last_vg_err;
} S1UiRuntimeState;

/* Callback for pure-ASCII English text input modal (confirmed: 1=OK, 0=Cancelled) */
typedef void (*s1_ui_text_cb_fn)(int confirmed, const char *text, void *ctx);

/* Blocking visual progress bar modal (e.g. async batch LUT cache generation) */
typedef struct S1UiProgressState {
    uint8_t  active;
    uint8_t  pct;       /* 0..100 */
    uint16_t cur;       /* Current item (1..total) */
    uint16_t total;     /* Total items */
    uint16_t reserved;
    char     title[64];
    char     detail[64];
} S1UiProgressState;

/* Integer-only Live View HUD overlay descriptor (Zero-FPU safe for plugins!) */
#define S1_LV_HUD_ST_IDLE      0u /* Standby preview: muted white/grey */
#define S1_LV_HUD_ST_ARMED     1u /* Half-press armed: bright cyan/amber */
#define S1_LV_HUD_ST_TRIGGERED 2u /* In-focus / firing: vivid green */
#define S1_LV_HUD_ST_LOCKED    3u /* Single-shot fired & latched: soft green */

typedef struct S1UiLvHudBox {
    uint8_t  visible;         /* 1 = draw focus box & meter, 0 = hidden */
    uint8_t  state;           /* S1_LV_HUD_ST_* */
    uint8_t  show_meter;      /* 1 = draw vertical sharpness bar beside box */
    uint8_t  has_baseline;    /* 1 = draw background baseline tick (Intrusion mode) */
    int16_t  x1_permille;     /* Focus box left   in 0..1000 viewport coords */
    int16_t  y1_permille;     /* Focus box top    in 0..1000 viewport coords */
    int16_t  x2_permille;     /* Focus box right  in 0..1000 viewport coords */
    int16_t  y2_permille;     /* Focus box bottom in 0..1000 viewport coords */
    uint16_t score_permille;  /* Current normalized sharpness 0..1000 */
    uint16_t thresh_permille; /* Current trigger threshold 0..1000 */
    uint16_t base_permille;   /* Background baseline 0..1000 (when has_baseline != 0) */
    uint16_t reserved;
} S1UiLvHudBox;

typedef void (*s1_ui_lv_hud_cb_fn)(S1UiLvHudBox *out, void *ctx);

/* Integer-only Live View Composition Guides descriptor (Zero-FPU safe!) */
typedef struct S1UiLvGuides {
    uint8_t frame;    /* 0=OFF, 1=2.39:1, 2=1.85:1, 3=16:9, 4=4:3, 5=9:16, 6=2.00:1, 7=1:1 */
    uint8_t grid;     /* 0=OFF, 1=Thirds, 2=Golden, 3=Cross, 4=4x4, 5=Diag, 6=3x3+Cross, 7=3x3+Diag */
    uint8_t safe;     /* 0=OFF, 1=90% Action, 2=80% Title, 3=Both */
    uint8_t reserved;
} S1UiLvGuides;

/* Core-only LCD queue warnings. Never accepted as a plugin's requested status. */
#define S1_LV_QUEUE_WAIT  0x5401u
#define S1_LV_QUEUE_ERROR 0x5402u

/* Live View bottom status/legend bar for EI & False Color (Zero-FPU safe!) */
typedef struct S1UiLvMonitorBar {
    uint8_t  visible;    /* 1 = show bottom status bar in Live View (hidden in Menu/Float) */
    uint8_t  fc_mode;    /* 0=OFF, 1=Video (16-235), 2=Full (0-255) */
    int8_t   ei_ev;      /* -2..+2 exact 1-EV stops */
    uint8_t  iso_locked; /* 1 = camera native ISO auto-locked */
    uint16_t ei_iso;     /* Effective EI ISO for active Photo Style (0=EI OFF, e.g. 200/1280/8000) */
    uint16_t reserved;
} S1UiLvMonitorBar;

/* Public plugin-facing UI API */
int  s1_ui_register_plugin(const S1UiPluginDesc *desc);
void s1_ui_show_toast(const char *msg, uint8_t kind);
void s1_ui_invalidate(void);
void s1_ui_open_menu(void);
void s1_ui_close(void);
int  s1_ui_open_text_input(const char *title, const char *initial, uint8_t max_len,
                           s1_ui_text_cb_fn on_done, void *ctx);
void s1_ui_set_progress(int active, uint16_t cur, uint16_t total, uint8_t pct,
                        const char *title, const char *detail);
int  s1_ui_get_progress(S1UiProgressState *out);
int  s1_ui_register_lv_hud(s1_ui_lv_hud_cb_fn cb, void *ctx);
int  s1_ui_query_lv_hud(S1UiLvHudBox *out);
int  s1_ui_set_lv_guides(const S1UiLvGuides *g);
int  s1_ui_query_lv_guides(S1UiLvGuides *out);
int  s1_ui_set_lv_monitor_bar(const S1UiLvMonitorBar *bar);
int  s1_ui_query_lv_monitor_bar(S1UiLvMonitorBar *out);

/* v2.5 Remote UI Tree Reflection (for REMOTE.S1P / Companion Web & App) */
uint32_t s1_ui_export_tree_json(char *buf, uint32_t cap);
int      s1_ui_remote_invoke(uint32_t plugin_idx, const char *path, int32_t val);
uint32_t s1_ui_remote_text_query(char *buf, uint32_t cap);
int      s1_ui_remote_text_submit(int ok, const char *text);

#endif /* S1_UI_ABI_H */
