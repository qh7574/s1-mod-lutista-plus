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
#endif
