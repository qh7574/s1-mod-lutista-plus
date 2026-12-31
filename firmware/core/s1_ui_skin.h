#ifndef S1_UI_SKIN_H
#define S1_UI_SKIN_H
#include "s1_ui_skin_abi.h"

int ui_register_skin(int32_t owner_slot, const S1UiSkinOps *ops);
void ui_unregister_skin(int32_t owner_slot);
void ui_skin_shutdown(void);
void ui_skin_set_image_size(uint32_t bytes);
const S1UiSkinOps *ui_active_skin(void);
const S1UiSkinHost *ui_skin_host(void);

typedef struct {
    S1UiLvPose pose;
    uint8_t detail_at, v2;
    int16_t xy[S1_LV_POSE_V2_MAX_POINTS][2];
} S1LvPoseSnapshot;

int s1_ui_set_lv_pose(const S1UiLvPose *pose, const int8_t (*xy)[2]);
int s1_ui_set_lv_pose_v2(const S1UiLvPoseV2 *pose, const void *xy_le);
uint32_t s1_ui_lv_pose_revision(void);
uint32_t ui_pose_rgb(void);
int ui_pose_active(void);
int ui_draw_pose_bar(const S1UiSkinDraw *draw, int has_guide);
int s1_ui_read_lv_pose(S1LvPoseSnapshot *out, uint32_t revision);

#define S1_POSE_REV_INK 2u
#define S1_POSE_DMP_POINTS 240u
/* At most six repeated endpoints at cuts in uninterrupted strokes. */
#define S1_POSE_INK_VERTICES (S1_LV_POSE_V3_MAX_POINTS + 6u)
#define S1_POSE_INK_BATCHES 16u
#define S1_POSE_INK_NONE 3u
typedef struct {
    S1UiLvPoseV3 pose;
    int16_t xy[S1_LV_POSE_V3_MAX_POINTS][2];
} S1LvPoseInkSnapshot;

typedef struct {
    uint32_t revision;
    int32_t sw, vh, sh;
    uint8_t frame, batches, main_batches;
    struct { uint16_t first, count; } batch[S1_POSE_INK_BATCHES];
    uint8_t seg[S1_POSE_INK_VERTICES];
    int16_t xy[S1_POSE_INK_VERTICES][2];
} S1LvPoseInkPath;

typedef struct {
    void (*free)(void *);
    uint32_t refs, reading;
    unsigned writing, selected;
    S1LvPoseInkSnapshot snap[3];
    S1LvPoseInkPath path;
} S1LvPoseInk;

int s1_ui_reserve_lv_pose_v3(int enable, void *(*alloc)(uint32_t, uint32_t), void (*free)(void *));
int s1_ui_set_lv_pose_v3(const S1UiLvPoseV3 *pose, const void *xy_le);
S1LvPoseInk *s1_ui_acquire_pose_ink(uint32_t revision, const S1LvPoseInkSnapshot **snap);
void s1_ui_release_pose_ink(S1LvPoseInk *ink);
#endif
