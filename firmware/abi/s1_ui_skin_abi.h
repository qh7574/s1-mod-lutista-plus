#ifndef S1_UI_SKIN_ABI_H
#define S1_UI_SKIN_ABI_H

#include <stddef.h>
#include "s1_sdk_abi.h"
#include "s1_avio_abi.h"

#define S1_UI_SKIN_ABI 1u

/* Valid during a render callback only. RGBA8, logical 1024 x 682 LCD space.
 * The core owns paths, paints, font, viewport transform and state restoration. */
typedef struct {
    void (*clear)(uint32_t rgba);
    void (*rect)(int x, int y, int w, int h, uint32_t rgba);
    /* Closed polygon: 3..10 pairs of signed offsets from (x, y). */
    void (*path)(int x, int y, const int8_t *xy, int n, uint32_t rgba, int fill);
    void (*text)(int x, int cy, int width, int size, uint32_t rgba, const char *s, int center);
    void (*clip_text)(int x, int cy, int width, int size, uint32_t rgba, const char *s, int center);
    const char *(*translate)(const char *, char *, uint32_t);
    void (*format_int)(const S1UiItem *, char *, uint32_t);
} S1UiSkinDraw;

/* Independent TOOLS panel, not a skin or another top-level module.
 * Only the two strips own touch. The host handles shutter, DISP and close. */
/* A rejected menu rebind keeps the original key and descriptor. */
enum { S1_POSE_KEY_TAKEN = 1, S1_POSE_STRIP_HEIGHT = 64 };
enum { S1_POSE_BAR_PASS, S1_POSE_BAR_HANDLED, S1_POSE_BAR_CLOSE };
typedef struct {
    void (*open)(void);
    void (*unbind)(void);
    int (*key)(uint16_t key);
    int (*touch)(uint16_t raw_x, uint16_t raw_y, uint16_t phase, uint16_t phase2);
    void (*draw)(const S1UiSkinDraw *);
} S1UiPoseBar;

/* Host-owned settings. The layout is latched on entry so navigation and
 * paint geometry cannot change in the middle of a key or touch gesture. */
enum { S1_BG_OFF, S1_BG_CLEAR, S1_BG_SHADE };
enum { S1_PHOTO_QUERY, S1_PHOTO_DIM, S1_PHOTO_BRIGHT, S1_PHOTO_PREPARE, S1_PHOTO_CANCEL };
/* Fixed-width, read-only delivery receipt. Does not contain table or SDK pointers. */
typedef struct {
    uint32_t tick;
    uint16_t elapsed;
    uint8_t target, result, blocker, submitted, preference, working;
    uint8_t sent, received, display, flash;
} S1UiConstantReceipt;

/* One fresh M-mode observation and its requested display correction.
 * All EV values except trim_steps use signed Q8; no image data. */
typedef struct {
    uint32_t ms;
    int16_t tv, av, raw, requested;
    uint8_t iso, flash, style;
    int8_t trim_steps;
} S1UiMeterReceipt;

typedef struct {
    int32_t cine;
    int32_t background[2]; /* Stock-style and built-in layouts. */
} S1UiAppearance;

/* All model pointers are borrowed, not owned by a skin. */
typedef struct {
    uint32_t abi_version, struct_size;
    const S1UiRuntimeState *state;
    const S1UiPluginDesc *(*module)(uint8_t tab, int merged_only);
    const char *(*tab_file)(uint8_t);
    const char *(*tab_title)(uint8_t);
    const char *(*page_title)(void);
    uint16_t (*items)(const S1UiItem **out, uint16_t cap);
    uint16_t (*cursor)(void);
    const S1UiItem *(*picker)(uint16_t *cursor);
    uint16_t (*count)(const S1UiItem *);
    void (*choice)(const S1UiItem *, uint16_t, char *, uint32_t);
    int (*confirming)(const S1UiItem *);
    int (*row2)(void);
    int (*text_input)(const char **, const char **, uint8_t *, uint8_t *, uint8_t *);
    int (*lowercase)(void);

    /* Input callbacks only. Model mutations, KV and text editing stay in core. */
    void (*select_tab)(uint8_t tab, uint8_t depth, int tab_focus);
    void (*set_cursor)(uint16_t);
    void (*set_row2)(int);
    void (*peek)(void);
    void (*cancel_confirm)(void);
    void (*set_picker)(const S1UiItem *, uint16_t);
    void (*text_key)(uint16_t key, int row, int col);
    void (*trigger)(const S1UiItem *);
    void (*adjust)(const S1UiItem *, int32_t dir, int coarse);
    void (*commit)(const S1UiItem *, int32_t);
    void (*slider)(const S1UiItem *, int32_t x, int32_t left, int32_t width);
    void (*invalidate)(void);
    void (*close)(void);

    /* Optional tail, gated by struct_size. In mode_changed(MENU), copy the
     * current submenu entries to a S1_UI_NAV_DEPTH array and return whether
     * the core has tab focus. Entries are borrowed like items(). */
    int (*menu_path)(const S1UiItem **entries);

    /* Optional photo tail, gated by struct_size. Obtain a ticket before
     * deferred I/O; publish a validated, fixed-size s1_menu_photo_abi.h
     * pixel buffer from SDK heap_alloc. Nonzero transfers ownership to core;
     * on rejection the caller still owns the allocation. Only menu render
     * callbacks may draw; nonzero means the full opaque background was drawn. */
    uint32_t (*menu_photo_ticket)(void);
    int (*menu_photo_publish)(uint32_t ticket, void *pixels);
    int (*menu_photo_draw)(void);
    /* Optional tail. Only callable by the registered skin during init. */
    const S1UiAppearance *(*bind_appearance)(void);
    /* Small sampled luminance map in LCD coordinates. No framebuffer reads. */
    int (*menu_light)(int x, int cy, int width);
    /* Optional diagnostics, independent of the image lease. */
    void (*menu_photo_note)(uint32_t ticket, uint32_t status, uint32_t detail);
    /* Optional tail. Slot 2 links once at init; the same descriptor may
     * update its S1UiHotkey and RGBA8 (core sets stroke opacity) later. */
    int (*link_pose_bar)(const S1UiPoseBar *bar, unsigned key, uint32_t rgba);
    /* Optional tail for Slot 6. Original shooting-menu wallpaper has its own
     * off-by-default setting and borrows the existing texture lease. */
    int (*bind_shooting_background)(int (*enable)(int));
    uint32_t (*shooting_photo_begin)(void);
    int (*shooting_photo_draw)(uint32_t ticket, uint32_t dpy, uint32_t ctx);
    /* Optional cache for the active Slot 6 skin. A warm turn may only
     * upload. It has no permission to paint the live image. */
    unsigned (*menu_photo_cache)(unsigned op, uint32_t ticket);
    void (*constant_receipt)(const S1UiConstantReceipt *record);
    /* Optional pre-draw observations; no file access on the painting task. */
    void (*original_observe)(uint32_t stage, uint32_t detail);
    void (*meter_receipt)(const S1UiMeterReceipt *reading);
    /* Optional v4. Ownership follows menu_photo_publish. Byte count
     * excludes the 16-byte header and the private decoder workspace. */
    int (*menu_detail_publish)(uint32_t ticket, void *block_source, uint32_t bytes);
} S1UiSkinHost;

enum { S1_SKIN_DELEGATE, S1_SKIN_HANDLED, S1_SKIN_CLOSE_SET };
typedef int (*S1UiSkinTouch)(uint16_t raw_x, uint16_t raw_y, uint16_t phase, uint16_t phase2);

typedef struct {
    uint32_t abi_version;
    const char *skin_name; /* 1..31 bytes followed by NUL */
    /* Return zero to draw the corresponding built-in panel in the same frame. */
    int (*render_menu)(const S1UiSkinDraw *);
    int (*render_quick_bar)(const S1UiSkinDraw *);
    /* Optional. Keys return S1_SKIN_*; touch returns -1 to delegate, 0 pass, 1 consume. */
    int (*menu_key_override)(uint16_t key);
    S1UiSkinTouch menu_touch_hit;
    S1UiSkinTouch quick_bar_touch_hit;
    void (*mode_changed)(uint8_t mode);
} S1UiSkinOps;

/* Live View portrait overlay. Units: +/-100% of remaining travel for offsets,
 * 40..100% of fit for scale. Mirror in subject space, then rotate on screen.
 * The core copies 2..80 signed pairs in [-100,100]; x == -128 lifts the pen.
 * Repeat a path's first point to close it. NULL clears the overlay. */
#define S1_LV_POSE_MAX_POINTS 80u
#define S1_LV_POSE_BREAK      (-128)
typedef struct {
    int8_t x, y, quarter_turn; /* Screen offsets; -1 left, 0 upright, +1 right */
    uint8_t mirror, scale, count;
} S1UiLvPose;

/* Same placement units as v1. The core copies 2..240 unaligned-safe
 * little-endian int16 pairs in [-1000,1000] during the call.
 * (-32768,0) lifts the pen. A nonzero detail_at is the first detail vertex,
 * immediately after a lift; zero draws the entire input as the main line. */
#define S1_LV_POSE_V2_MAX_POINTS 240u
#define S1_LV_POSE_V2_BREAK      (-32768)
typedef struct {
    S1UiLvPose base;
    uint8_t detail_at;
} S1UiLvPoseV2;

/* v3 uses the v2 coordinate encoding and placement (base.count is unused).
 * The core copies the geometry; the caller may discard it after the call. */
#define S1_LV_POSE_V3_MAX_POINTS 1536u
typedef struct {
    S1UiLvPose base;
    uint16_t count, detail_at;
} S1UiLvPoseV3;

/* Optional tool subpage. The provider stores its own settings and reports
 * the last digital accessory response. It cannot assert physical emission. */
enum { S1_SHOE_HIDDEN, S1_SHOE_NOT_READY, S1_SHOE_READY, S1_SHOE_WAIT, S1_SHOE_PRIORITY,
       S1_SHOE_REMOTE = 8 };
typedef struct {
    const S1UiPage *page;
    void (*summary)(char *, uint32_t);
    unsigned (*badge)(void);
} S1UiFlashPage;

/* Optional slot 7 service, separate from the original page descriptor.
 * PENDING is a nonblocking query on shutter release. STAGE may update RAM
 * KV only on uiTSK. SAVED acknowledges an actual successful A/B save.
 * None of these callbacks may request a flush. */
enum { S1_FLASH_LOG_PENDING, S1_FLASH_LOG_STAGE, S1_FLASH_LOG_SAVED };
typedef int (*S1UiFlashLog)(unsigned event);

/* Optional v2.5 extension. Keep the size and offsets of S1SdkApi intact:
 * existing plugins may use sizeof(S1SdkApi) as their minimum table size.
 * Check base.struct_size before accessing the tail. Registration is valid
 * only in plugin_init; the core unregisters the owner before deinit. */
typedef struct {
    S1SdkApi base;
    const S1UiSkinHost *(*ui_skin_host)(void);
    int (*ui_register_skin)(int32_t owner_slot, const S1UiSkinOps *ops);
    int (*ui_set_lv_guides)(const S1UiLvGuides *g);
    int (*ui_set_lv_monitor_bar)(const S1UiLvMonitorBar *bar);
    S1AvioHandle    (*avio_register)(const S1AvioLayerSpec *spec);
    int             (*avio_unregister)(S1AvioHandle h);
    int             (*avio_set_layer)(S1AvioHandle h, int active, const uint16_t *beef_buf);
    const uint16_t *(*avio_get_lower_table)(S1AvioHandle h);
    int (*ui_set_lv_pose)(const S1UiLvPose *pose, const int8_t (*xy)[2]);
    int (*style_film)(unsigned op);
    int (*ui_set_lv_pose_v2)(const S1UiLvPoseV2 *pose, const void *xy_le); /* NULL pose clears */
    /* TOOLS explicitly reserves the Core workspace on v3 pack load, releases
     * on unload. Updates and rendering never allocate a workspace. */
    int (*ui_reserve_lv_pose_v3)(int enable);
    int (*ui_set_lv_pose_v3)(const S1UiLvPoseV3 *pose, const void *xy_le);
    /* Optional tail. Levels and renderer have the same lifetime as the
     * layer source. Ordinary layers omit both. Only one can be supplied. */
    int (*avio_set_preview)(S1AvioHandle, int, const uint16_t *, const uint8_t *, s1_avio_render_fn);
    /* The owning plugin publishes its session selector, NULL on unload. */
    void (*ui_link_ambient)(const S1UiItem *);
    /* S1UiHotkey or NONE to unbind. -1 queries current availability.
     * The callback receives 1 to toggle, 0 to cancel a pending override.
     * It runs on the key input path and may only queue display work. */
    int (*ui_preview_shortcut)(int key, void (*request)(int));
    /* During init only. TOOLS supplies the hidden row, FLASH its contents. */
    int (*ui_link_flash)(S1UiItem *row, const S1UiFlashPage *provider);
    int (*ui_link_flash_log)(S1UiFlashLog service);
} S1UiSkinSdk;

#define S1_SKIN_SDK_HAS(api, field) \
    ((api) && (api)->abi_major == 2u && (api)->abi_minor >= 5u && \
     (api)->struct_size >= offsetof(S1UiSkinSdk, field) + sizeof(((const S1UiSkinSdk *)0)->field))

static inline int s1_sdk_set_lv_guides(const S1SdkApi *api, const S1UiLvGuides *g) {
    if (!S1_SKIN_SDK_HAS(api, ui_set_lv_guides)) return -1;
    const S1UiSkinSdk *sdk = (const S1UiSkinSdk *)api;
    return sdk->ui_set_lv_guides ? sdk->ui_set_lv_guides(g) : -1;
}

static inline int s1_sdk_set_lv_monitor_bar(const S1SdkApi *api, const S1UiLvMonitorBar *bar) {
    if (!S1_SKIN_SDK_HAS(api, ui_set_lv_monitor_bar)) return -1;
    const S1UiSkinSdk *sdk = (const S1UiSkinSdk *)api;
    return sdk->ui_set_lv_monitor_bar ? sdk->ui_set_lv_monitor_bar(bar) : -1;
}

static inline int s1_sdk_has_avio(const S1SdkApi *api) {
    if (!S1_SKIN_SDK_HAS(api, avio_get_lower_table)) return 0;
    const S1UiSkinSdk *sdk = (const S1UiSkinSdk *)api;
    return (sdk->avio_register && sdk->avio_unregister &&
            sdk->avio_set_layer && sdk->avio_get_lower_table) ? 1 : 0;
}

static inline S1AvioHandle s1_sdk_avio_register(const S1SdkApi *api, const S1AvioLayerSpec *spec) {
    return s1_sdk_has_avio(api) ? ((const S1UiSkinSdk *)api)->avio_register(spec) : S1_AVIO_INVALID_HANDLE;
}

static inline int s1_sdk_avio_unregister(const S1SdkApi *api, S1AvioHandle h) {
    return s1_sdk_has_avio(api) ? ((const S1UiSkinSdk *)api)->avio_unregister(h) : -1;
}

static inline int s1_sdk_avio_set_layer(const S1SdkApi *api, S1AvioHandle h, int active, const uint16_t *beef_buf) {
    return s1_sdk_has_avio(api) ? ((const S1UiSkinSdk *)api)->avio_set_layer(h, active, beef_buf) : -1;
}

static inline int s1_sdk_avio_set_preview(const S1SdkApi *api, S1AvioHandle h, int active,
                                         const uint16_t *buf, const uint8_t *levels, s1_avio_render_fn render) {
    const S1UiSkinSdk *sdk = (const S1UiSkinSdk *)api;
    if (S1_SKIN_SDK_HAS(api, avio_set_preview) && sdk->avio_set_preview)
        return sdk->avio_set_preview(h, active, buf, levels, render);
    /* Older cores still accept ordinary LUTs and monitors. Never turn
     * an input adjustment into an opaque overlay on those cores. */
    if (levels) {
        (void)s1_sdk_avio_set_layer(api, h, 0, 0);
        return -1;
    }
    return s1_sdk_avio_set_layer(api, h, active, buf);
}

static inline const uint16_t *s1_sdk_avio_get_lower_table(const S1SdkApi *api, S1AvioHandle h) {
    return s1_sdk_has_avio(api) ? ((const S1UiSkinSdk *)api)->avio_get_lower_table(h) : 0;
}

#endif
