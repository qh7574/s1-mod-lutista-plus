/* Pure-integer Live View Composition Guides layout engine (Zero-FPU, bounded OpenVG ops).
 * Supports 7 aspect-ratio frame lines (+OFF), 7 grids (+OFF), and 2 independent safe areas.
 * Adapted from CraneBW's s1_guides.h (PR #2). */
#ifndef S1_GUIDES_H
#define S1_GUIDES_H

#include <stdint.h>
#include "s1_ui_abi.h"

typedef struct S1GuideRect {
    int32_t x, y, w, h;
} S1GuideRect;

/* Map a firmware DispObj active Live View rect (ax,ay,aw,ah) inside its full_rect (fx,fy,fw,fh)
 * proportionally into the OpenVG logical viewport (vp_w, vp_h). Falls back to full viewport if invalid. */
static inline S1GuideRect s1_guide_map_disp_rect(int32_t vp_w, int32_t vp_h, uint8_t valid,
                                                 int32_t fx, int32_t fy, int32_t fw, int32_t fh,
                                                 int32_t ax, int32_t ay, int32_t aw, int32_t ah) {
    S1GuideRect full = { 0, 0, vp_w, vp_h };
    if (!valid || vp_w <= 0 || vp_h <= 0 ||
        fw < 160 || fw > 4096 || fh < 120 || fh > 4096 ||
        aw < 64 || ah < 64 || ax < fx || ay < fy ||
        ax + aw > fx + fw || ay + ah > fy + fh) {
        return full;
    }
    int32_t vx = ((ax - fx) * vp_w + fw / 2) / fw;
    int32_t vy = ((ay - fy) * vp_h + fh / 2) / fh;
    int32_t vw = (aw * vp_w + fw / 2) / fw;
    int32_t vh = (ah * vp_h + fh / 2) / fh;
    if (vx < 0) vx = 0;
    if (vy < 0) vy = 0;
    if (vx + vw > vp_w) vw = vp_w - vx;
    if (vy + vh > vp_h) vh = vp_h - vy;
    if (vw < 32 || vh < 32) return full;
    S1GuideRect out = { vx, vy, vw, vh };
    return out;
}

enum {
    S1_GUIDE_FILL   = 0u,
    S1_GUIDE_BORDER = 1u,
    S1_GUIDE_DOWN   = 2u,
    S1_GUIDE_UP     = 3u,
};

typedef struct S1GuideFill {
    S1GuideRect rect;
    uint32_t    rgba;
    uint8_t     kind;
    uint8_t     reserved[3];
} S1GuideFill;

typedef struct S1GuidePlan {
    uint32_t    count;
    S1GuideFill fills[20]; /* Hard upper bound on emitted OpenVG draw calls */
} S1GuidePlan;

/* Fit aspect ratio centered inside view (in 2-pixel steps so odd residual stays right/bottom). */
static inline int s1_guide_frame(S1GuideRect view, uint8_t frame, S1GuideRect *out) {
    static const uint8_t k_ratios[8][2] = {
        { 0u, 0u }, { 239u, 100u }, { 37u, 20u }, { 16u, 9u },
        { 4u, 3u }, { 9u, 16u },    { 2u, 1u },   { 1u, 1u }
    };
    if (!out || frame >= 8u || view.w <= 0 || view.h <= 0 ||
        view.x < 0 || view.y < 0 ||
        view.x > 32767 - view.w || view.y > 32767 - view.h)
        return 0;
    if (frame > 0u) {
        int32_t n = (int32_t)k_ratios[frame][0];
        int32_t d = (int32_t)k_ratios[frame][1];
        int32_t hw = view.w / 2;
        int32_t hh = view.h / 2;
        if (hw * d > hh * n)
            hw = (hh * n + d / 2) / d;
        else
            hh = (hw * d + n / 2) / n;
        if (hw <= 0 || hh <= 0)
            return 0;
        view.x += view.w / 2 - hw;
        view.y += view.h / 2 - hh;
        view.w  = 2 * hw;
        view.h  = 2 * hh;
    }
    *out = view;
    return 1;
}

static inline void s1_guide_push(S1GuidePlan *p, int32_t x, int32_t y, int32_t w, int32_t h,
                                 uint32_t rgba, uint8_t kind) {
    if (w > 0 && h > 0 && p->count < (uint32_t)(sizeof(p->fills) / sizeof(p->fills[0]))) {
        S1GuideFill *f = &p->fills[p->count++];
        f->rect.x = x;
        f->rect.y = y;
        f->rect.w = w;
        f->rect.h = h;
        f->rgba   = rgba;
        f->kind   = kind;
    }
}

static inline void s1_guide_outline(S1GuidePlan *p, S1GuideRect r, uint32_t color) {
    s1_guide_push(p, r.x,           r.y,           r.w, 1,       color, S1_GUIDE_FILL);
    s1_guide_push(p, r.x,           r.y + r.h - 1, r.w, 1,       color, S1_GUIDE_FILL);
    s1_guide_push(p, r.x,           r.y + 1,       1,   r.h - 2, color, S1_GUIDE_FILL);
    s1_guide_push(p, r.x + r.w - 1, r.y + 1,       1,   r.h - 2, color, S1_GUIDE_FILL);
}

static inline int32_t s1_guide_cut(int32_t extent, uint8_t grid) {
    /* 1 = Rule of Thirds (1/3); 2 = Golden Ratio (~0.381966 = 12516/32768) */
    return (grid == 1u) ? (extent / 3) : (((extent - 1) * 12516 + 16384) >> 15);
}

static inline void s1_guide_layout(S1GuidePlan *p, S1GuideRect view, const S1UiLvGuides *g) {
    S1GuideRect r;
    p->count = 0u;
    if (!g || (!g->frame && !g->grid && !g->safe)) return;
    if (!s1_guide_frame(view, g->frame, &r)) return;

    int32_t x = r.x, y = r.y, w = r.w, h = r.h;
    if (g->frame > 0u) {
        /* 53% black semi-transparent letterbox / pillarbox matte */
        s1_guide_push(p, view.x, view.y, view.w, y - view.y, 0x00000088u, S1_GUIDE_FILL);
        s1_guide_push(p, view.x, y + h, view.w, view.y + view.h - y - h, 0x00000088u, S1_GUIDE_FILL);
        s1_guide_push(p, view.x, y, x - view.x, h, 0x00000088u, S1_GUIDE_FILL);
        s1_guide_push(p, x + w, y, view.x + view.w - x - w, h, 0x00000088u, S1_GUIDE_FILL);
        if (g->grid >= 4u && w >= 12 && h >= 12) {
            /* Single inset stroke keeps total primitives <= 20 even with 4x4 + Both Safe Areas */
            s1_guide_push(p, x + 1, y + 1, w - 2, h - 2, 0xFFFFFFC0u, S1_GUIDE_BORDER);
        } else {
            s1_guide_outline(p, r, 0xFFFFFFC0u);
        }
    }

    if (w < 12 || h < 12) return;
    const uint32_t ink = 0xFFFFFFB0u;

    /* Thirds / Golden / 3x3+Cross / 3x3+Diag */
    if (g->grid == 1u || g->grid == 2u || g->grid == 6u || g->grid == 7u) {
        uint8_t cut = (g->grid == 2u) ? 2u : 1u;
        int32_t dx = s1_guide_cut(w, cut);
        int32_t dy = s1_guide_cut(h, cut);
        s1_guide_push(p, x + dx,         y,          1, h, ink, S1_GUIDE_FILL);
        s1_guide_push(p, x + w - 1 - dx, y,          1, h, ink, S1_GUIDE_FILL);
        s1_guide_push(p, x,              y + dy,     w, 1, ink, S1_GUIDE_FILL);
        s1_guide_push(p, x,              y + h - 1 - dy, w, 1, ink, S1_GUIDE_FILL);
    }
    /* 4x4 Grid */
    if (g->grid == 4u) {
        for (int32_t i = 1; i <= 3; ++i) {
            s1_guide_push(p, x + i * w / 4, y,             1, h, ink, S1_GUIDE_FILL);
            s1_guide_push(p, x,             y + i * h / 4, w, 1, ink, S1_GUIDE_FILL);
        }
    }
    /* Diagonals / 3x3+Diag */
    if (g->grid == 5u || g->grid == 7u) {
        s1_guide_push(p, x + 2, y + 2, w - 4, h - 4, ink, S1_GUIDE_DOWN);
        s1_guide_push(p, x + 2, y + 2, w - 4, h - 4, ink, S1_GUIDE_UP);
    }
    /* Center Cross / 3x3+Cross */
    if (g->grid == 3u || g->grid == 6u) {
        int32_t arm = ((w < h ? w : h) / 24) + 1;
        s1_guide_push(p, x + w / 2 - arm, y + h / 2,       2 * arm + 1, 1,           ink, S1_GUIDE_FILL);
        s1_guide_push(p, x + w / 2,       y + h / 2 - arm, 1,           2 * arm + 1, ink, S1_GUIDE_FILL);
    }
    /* Safe Areas: bit 0 = 90% Action (cyan), bit 1 = 80% Title (amber) */
    for (int32_t bit = 1; bit <= 2; ++bit) {
        if (!(g->safe & (uint8_t)bit)) continue;
        int32_t dx = (w * bit + 10) / 20;
        int32_t dy = (h * bit + 10) / 20;
        S1GuideRect safe = { x + dx, y + dy, w - 2 * dx, h - 2 * dy };
        s1_guide_outline(p, safe, (bit == 1) ? 0x74E1FFD0u : 0xFFBF4AD0u);
    }
}

#endif /* S1_GUIDES_H */
