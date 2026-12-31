#ifndef S1_UI_SKIN_H
#define S1_UI_SKIN_H
#include "s1_ui_skin_abi.h"

int ui_link_flash(S1UiItem *row, const S1UiFlashPage *provider);
int ui_link_flash_log(S1UiFlashLog service);
unsigned ui_flash_badge(void);
int ui_register_skin(int32_t owner_slot, const S1UiSkinOps *ops);
void ui_unregister_skin(int32_t owner_slot);
void ui_skin_shutdown(void);
void ui_skin_set_image_size(uint32_t bytes);
const S1UiSkinOps *ui_active_skin(void);
int ui_stock_layout_active(void);
const S1UiSkinHost *ui_skin_host(void);
#endif
