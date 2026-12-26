#ifndef S1_UI_SKIN_ABI_H
#define S1_UI_SKIN_ABI_H

#include "s1_sdk_abi.h"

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

/* Optional v2.5 extension. Keep the size and offsets of S1SdkApi intact:
 * existing plugins may use sizeof(S1SdkApi) as their minimum table size.
 * Check base.struct_size before accessing the tail. Registration is valid
 * only in plugin_init; the core unregisters the owner before deinit. */
typedef struct {
    S1SdkApi base;
    const S1UiSkinHost *(*ui_skin_host)(void);
    int (*ui_register_skin)(int32_t owner_slot, const S1UiSkinOps *ops);
} S1UiSkinSdk;

#endif
