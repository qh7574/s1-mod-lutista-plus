#ifndef S1_UI_SKIN_H
#define S1_UI_SKIN_H
#include "s1_ui_skin_abi.h"

int ui_register_skin(int32_t owner_slot, const S1UiSkinOps *ops);
void ui_unregister_skin(int32_t owner_slot);
void ui_skin_shutdown(void);
void ui_skin_set_image_size(uint32_t bytes);
const S1UiSkinOps *ui_active_skin(void);
const S1UiSkinOps *ui_layout_skin(void);
const S1UiSkinHost *ui_skin_host(void);

/* Shared Main Menu fixed-width scrollable top tab strip geometry (render + touch SSOT). */
typedef struct S1UiMenuTabLayout {
    int32_t brand_w;
    int32_t pad;
    int32_t start_x;
    int32_t tab_w;
    uint8_t win_start;
    uint8_t vis_cnt;
    uint8_t has_left;
    uint8_t has_right;
} S1UiMenuTabLayout;

static inline void s1_ui_calc_menu_tabs(int32_t vp_w, int32_t vp_h,
                                        uint8_t total_tabs, uint8_t active_tab,
                                        S1UiMenuTabLayout *out) {
    int hi = (vp_h >= 900);
    int32_t brand_w = hi ? 304 : 218;
    int32_t tab_w   = hi ? 246 : 150; /* Fixed width, narrower than brand_w (fits 5 tabs cleanly) */
    int32_t pad     = hi ? 32  : 24;
    int32_t avail_w = vp_w - brand_w;
    if (avail_w < 1) avail_w = 1;

    /* No scrolling needed when all tabs fit inside avail_w directly flush against brand divider */
    int32_t max_noscroll = avail_w / tab_w;
    if (max_noscroll < 1) max_noscroll = 1;
    if ((int32_t)total_tabs <= max_noscroll) {
        out->brand_w   = brand_w;
        out->pad       = 0;
        out->start_x   = brand_w;
        out->tab_w     = tab_w;
        out->win_start = 0u;
        out->vis_cnt   = total_tabs;
        out->has_left  = 0u;
        out->has_right = 0u;
        return;
    }

    int32_t inner_w = avail_w - pad * 2;
    if (inner_w < tab_w) {
        pad = 0;
        inner_w = avail_w;
    }
    int32_t slots = inner_w / tab_w;
    if (slots < 1) slots = 1;
    if (slots > (int32_t)total_tabs) slots = (int32_t)total_tabs;

    int32_t w0 = (int32_t)active_tab - (slots / 2);
    if (w0 < 0) w0 = 0;
    if (w0 > (int32_t)total_tabs - slots) w0 = (int32_t)total_tabs - slots;

    int32_t used_w = slots * tab_w;
    int32_t extra  = (inner_w - used_w) / 2;

    out->brand_w   = brand_w;
    out->pad       = pad;
    out->start_x   = brand_w + pad + extra;
    out->tab_w     = tab_w;
    out->win_start = (uint8_t)w0;
    out->vis_cnt   = (uint8_t)slots;
    out->has_left  = (w0 > 0) ? 1u : 0u;
    out->has_right = (w0 + slots < (int32_t)total_tabs) ? 1u : 0u;
}
#endif
