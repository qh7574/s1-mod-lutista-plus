#ifndef S1_UI_POSE_GEOMETRY_H
#define S1_UI_POSE_GEOMETRY_H

#include "s1_ui_skin_abi.h"

static inline int s1_pose_coord(const uint8_t *xy, unsigned i, int v2) {
    if (!v2) return (int8_t)xy[i];
    unsigned u = (unsigned)xy[2u*i] | ((unsigned)xy[2u*i + 1u] << 8);
    return (int)u - (int)((u & 0x8000u) << 1);
}

/* The v1 file had two extra restrictions not enforced by the v1 SDK:
 * canonical lift Y and non-flat overall bounds. Keep both old contracts. */
static inline int s1_pose_geometry_valid(const uint8_t *xy, unsigned count, unsigned detail_at,
                                         unsigned version, int file) {
    int v2 = version >= 2u;
    unsigned limit = version == 3u ? S1_LV_POSE_V3_MAX_POINTS :
                     v2 ? S1_LV_POSE_V2_MAX_POINTS : S1_LV_POSE_MAX_POINTS;
    if (!xy || count < 2u || count > limit ||
        (detail_at && (!v2 || detail_at < 3u || detail_at >= count - 1u))) return 0;
    int span = v2 ? 1000 : 100;
    int lift = v2 ? S1_LV_POSE_V2_BREAK : S1_LV_POSE_BREAK;
    int xmin = span+1, xmax = -span-1, ymin = span+1, ymax = -span-1;
    int prev_x = 0, prev_y = 0, edge = 0;
    unsigned run = 0;
    for (unsigned i = 0; i < count; ++i) {
        int x = s1_pose_coord(xy, 2u*i, v2), y = s1_pose_coord(xy, 2u*i + 1u, v2);
        if (x == lift) {
            if (run < 2u || ((v2 || file) && y)) return 0;
            run = 0;
            continue;
        }
        if (i + 1u == detail_at || x < -span || x > span || y < -span || y > span) return 0;
        if (i == detail_at && detail_at) {
            if (!edge) return 0;
            edge = 0;
        }
        if (run && (x != prev_x || y != prev_y)) edge = 1;
        prev_x = x;
        prev_y = y;
        ++run;
        if (!v2 && file) {
            if (x < xmin) xmin = x;
            if (x > xmax) xmax = x;
            if (y < ymin) ymin = y;
            if (y > ymax) ymax = y;
        }
    }
    return run >= 2u && (v2 ? edge : !file || (xmin < xmax && ymin < ymax));
}

#endif
