/* Lutista+ (DC-S1 V2.40) Pure-Integer Zero-FPU Optical Glow/Halation & Analog Film Grain Engine.
 *
 * Designed to run directly inside LUT.S1P sharing its 3-Core ThreadX SMP worker pool
 * and PB3 3.06 MiB heap (zero extra plugin slot, zero FPU, zero libc, stack <= 512 B):
 *
 *   1. Glow / Halation (runs BEFORE 3D-LUT, matching physical filter/emulsion back-reflection):
 *      - Dynamic downscale (gw * gh <= 262,144 -> 600x400 on 24MP, proportional on thumbnails & 96MP)
 *      - Soft-knee quadratic highlight extraction (bright speculars bloom cleanly, midtones stay crisp)
 *      - Dual-scale separable 3-pass sliding-window Box Blur (tight core + wide tail/bounce,
 *        reproducing spektrafilm's multi-bounce diffusion & halation PSF without hard rings)
 *      - 3-Core SMP bilinear upsample + Screen blend (src + glow*(255-src)/255 -> zero harsh clip!)
 *      - Modes: Black Mist (neutral bloom), Halation (warm red-orange Cr+/Cb-/Y+), Mist + Halation
 *
 *   2. Analog Film Grain (runs AFTER 3D-LUT, modeled after andreavolpato/spektrafilm):
 *      - Physically-based asymmetric luminance-to-granularity curves derived from spektrafilm's
 *        3-sublayer Poisson-Binomial emulsion model (Fast/Med/Slow layers, scale [3.0, 1.0, 0.3]):
 *          * NEG   (Color Negative): peaks in shadows/lower-midtones (Y~64..112), fine highlights
 *          * SLIDE (Color Reversal): denser shadow dye (Y~32..96), ultra-clean highlights (Y>190)
 *          * PUSH  (High-ISO / B&W): broad shadow-to-upper-midtone granularity
 *          * CUSTOM: arbitrary 9-point anchor curve (0,32,64,96,128,160,192,224,255) from .S1F/.INI!
 *      - Seamless 128x128 (16 KiB L1-hot) Gaussian + micro-blurred + clumped organic grain tile
 *      - Per-128x128-cell dihedral symmetry (8-way rotate/flip + shot-seed hash) -> zero visible tiling
 *      - Optional subtle dye-cloud chroma grain weighted Cb > Cr (matching Blue/Yellow 3x particle area)
 */
#ifndef S1_LUT_OPTICS_H
#define S1_LUT_OPTICS_H

#include <stdint.h>
#include "s1_photo_abi.h"
#include "lut_smp_pool.h"
#include "lut_bake.h"

#define OPT_GLOW_MAX_PIXELS 98304u  /* Fits 384x256 (375x250 @ ds=16 on 24MP) -> 480 KiB heap, ~8ms blur! */
#define OPT_GRAIN_TILE_SZ   128u
#define OPT_GRAIN_TILE_MASK 127u
#define OPT_GRAIN_TILE_LEN  (OPT_GRAIN_TILE_SZ * OPT_GRAIN_TILE_SZ) /* 16,384 B (L1-hot!) */

enum {
    OPT_GLOW_OFF      = 0,
    OPT_GLOW_MIST     = 1,
    OPT_GLOW_HALATION = 2,
    OPT_GLOW_BOTH     = 3,
    OPT_GLOW_COUNT    = 4
};

enum {
    OPT_RAD_SMALL = 0,
    OPT_RAD_MED   = 1,
    OPT_RAD_LARGE = 2,
    OPT_RAD_COUNT = 3
};

enum {
    OPT_GRAIN_OFF    = 0,
    OPT_GRAIN_FINE   = 1,
    OPT_GRAIN_MED    = 2,
    OPT_GRAIN_COARSE = 3,
    OPT_GRAIN_COUNT  = 4
};

enum {
    OPT_GPROF_NEG    = 0, /* Color Negative (3-sublayer Fast/Med/Slow) */
    OPT_GPROF_SLIDE  = 1, /* Color Reversal / Slide (clean highlights, denser shadows) */
    OPT_GPROF_PUSH   = 2, /* High-ISO / B&W Pushed */
    OPT_GPROF_CUSTOM = 3, /* Custom 9-point curve from .S1F / .INI */
    OPT_GPROF_COUNT  = 4
};

/* Compact 20-byte structured optical recipe (shared by Free LUT, Presets v2, .S1F, and .INI) */
typedef struct S1OpticsParams {
    uint8_t glow_mode;     /* OPT_GLOW_* (0..3) */
    uint8_t glow_str;      /* 0..100 */
    uint8_t glow_rad;      /* OPT_RAD_* (0..2) */
    uint8_t glow_thr;      /* 0..100 (highlight knee threshold, default 60) */
    uint8_t grain_mode;    /* OPT_GRAIN_* (0..3) */
    uint8_t grain_str;     /* 0..100 */
    uint8_t grain_profile; /* OPT_GPROF_* (0..3) */
    uint8_t grain_chroma;  /* 0=Mono silver, 1=Subtle dye-cloud chroma */
    uint8_t grain_luma[9]; /* 9-point granularity weight (0..255) at Y={0,32,64,96,128,160,192,224,255} */
    uint8_t glow_no_tint;  /* 0=Halation warm red-orange tint ON (default, .S1F/KV compat), 1=Tint OFF */
    uint8_t reserved[2];
} S1OpticsParams;

/* Per-core L1-hot glow tile scratch (zero stack arrays, safe for ds>=2 up to tw=1024) */
#define OPT_GLOW_TILE_CELLS 520u
typedef struct S1OpticsGlowCore {
    uint16_t row_g[OPT_GLOW_TILE_CELLS];
    uint16_t g12[S1_BAKE_BOUNCE_TILE_W >> 1]; /* 512 pair Q12 energies (1 KiB L1-hot) */
} S1OpticsGlowCore;

/* Heap-resident scratch buffers inside S1LutHeapMem (~556 KiB in PB3 3.06 MiB heap) */
typedef struct S1OpticsHeap {
    uint16_t         glow_a[OPT_GLOW_MAX_PIXELS];    /* 192 KiB: downsampled highlight energy & ping-pong */
    uint16_t         glow_b[OPT_GLOW_MAX_PIXELS];    /* 192 KiB: separable box-blur temp */
    uint8_t          glow_core[OPT_GLOW_MAX_PIXELS]; /*  96 KiB: tight core pass before wide tail blend */
    S1OpticsGlowCore glow_scratch[3]                 __attribute__((aligned(64))); /* 9.2 KiB: per-core DDA/NEON scratch */
    int8_t           grain_h[OPT_GRAIN_TILE_SZ][OPT_GRAIN_TILE_SZ * 2u]; /* 32 KiB: double-period rows (zero wrap!) */
    int8_t           grain_t[OPT_GRAIN_TILE_SZ][OPT_GRAIN_TILE_SZ * 2u]; /* 32 KiB: 90-deg transposed double-period rows */
    uint8_t          tile_built_mode;                /* Cached grain_mode for grain_h/grain_t */
    uint8_t          tile_valid;
    uint16_t         pad;
} S1OpticsHeap;

/* Default 9-point luminance granularity profiles modeled from andreavolpato/spektrafilm
 * 3-sublayer Poisson-Binomial emulsion physics (Fast=3.0x, Med=1.0x, Slow=0.3x) + print S-curve. */
static const uint8_t k_opt_grain_curves[3][9] = {
    /* NEG (Color Negative: Portra / Gold / Vision3): fast-layer lower-midtone peak, smooth slow-layer highlight decay */
    [OPT_GPROF_NEG]   = { 24u, 118u, 215u, 255u, 228u, 168u, 102u,  48u, 10u },
    /* SLIDE (Color Reversal: Velvia / Provia / Ektachrome): dense shadow dye peak, ultra-clean bright highlights */
    [OPT_GPROF_SLIDE] = { 32u, 185u, 255u, 210u, 140u,  76u,  32u,  10u,  0u },
    /* PUSH (High-ISO / B&W Pushed: Tri-X / Portra 800+2): broad shadow+midtone silver granularity */
    [OPT_GPROF_PUSH]  = { 42u, 160u, 240u, 255u, 248u, 205u, 142u,  76u, 22u },
};

static inline void s1_optics_set_defaults(S1OpticsParams *p) {
    if (!p) return;
    p->glow_mode     = OPT_GLOW_OFF;
    p->glow_str      = 35u;
    p->glow_rad      = OPT_RAD_MED;
    p->glow_thr      = 60u;
    p->grain_mode    = OPT_GRAIN_OFF;
    p->grain_str     = 30u;
    p->grain_profile = OPT_GPROF_NEG;
    p->grain_chroma  = 0u;
    for (uint32_t i = 0u; i < 9u; ++i)
        p->grain_luma[i] = k_opt_grain_curves[OPT_GPROF_NEG][i];
    p->glow_no_tint = 0u;
    p->reserved[0] = p->reserved[1] = 0u;
}

static inline void s1_optics_clamp(S1OpticsParams *p) {
    if (!p) return;
    if (p->glow_mode >= OPT_GLOW_COUNT) p->glow_mode = OPT_GLOW_OFF;
    if (p->glow_str > 100u)             p->glow_str  = 100u;
    if (p->glow_rad >= OPT_RAD_COUNT)   p->glow_rad  = OPT_RAD_MED;
    if (p->glow_thr > 100u)             p->glow_thr  = 100u;
    if (p->grain_mode >= OPT_GRAIN_COUNT) p->grain_mode = OPT_GRAIN_OFF;
    if (p->grain_str > 100u)            p->grain_str = 100u;
    if (p->grain_profile >= OPT_GPROF_COUNT) p->grain_profile = OPT_GPROF_NEG;
    p->grain_chroma = p->grain_chroma ? 1u : 0u;
    p->glow_no_tint = p->glow_no_tint ? 1u : 0u;
}

static inline int s1_optics_glow_active(const S1OpticsParams *p) {
    return (p && p->glow_mode != OPT_GLOW_OFF && p->glow_str > 0u) ? 1 : 0;
}

static inline int s1_optics_grain_active(const S1OpticsParams *p) {
    return (p && p->grain_mode != OPT_GRAIN_OFF && p->grain_str > 0u) ? 1 : 0;
}

static inline int s1_optics_any_active(const S1OpticsParams *p) {
    return (s1_optics_glow_active(p) || s1_optics_grain_active(p)) ? 1 : 0;
}

static inline uint32_t opt_lcg(uint32_t *st) {
    *st = (*st) * 1664525u + 1013904223u;
    return *st;
}

/* Synthesize a seamless 128x128 organic silver-halide grain tile (Gaussian + spatial blur +
 * gentle low-frequency clumping matching spektrafilm's dye-cloud blur & micro-structure).
 * Pure integer, zero-FPU, ~0.5 ms once when grain_mode changes.
 * NOTE: Temporarily uses hp->glow_a/glow_b as scratch — callers MUST run while drained or BEFORE glow! */
static void s1_optics_prepare_grain(S1OpticsHeap *hp, const S1OpticsParams *p) {
    if (!hp || !p) return;
    if (hp->tile_valid && hp->tile_built_mode == p->grain_mode)
        return;
    hp->tile_valid = 0u;
#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif

    /* Use glow_a/glow_b low slices as scratch (safe: runs before/after glow) */
    int16_t *t0 = (int16_t *)hp->glow_a;
    int16_t *t1 = (int16_t *)hp->glow_b;
    uint32_t seed = 0x51A9F31Du ^ ((uint32_t)p->grain_mode * 0x9E3779B9u);

    /* 1. Zero-mean CLT Gaussian base (sum of 4 uniform [-128..127] draws -> [-512..508]) */
    for (uint32_t i = 0u; i < OPT_GRAIN_TILE_LEN; ++i) {
        int32_t s = 0;
        for (uint32_t k = 0u; k < 4u; ++k) {
            uint32_t r = opt_lcg(&seed) >> 24;
            s += (int32_t)r - 128;
        }
        t0[i] = (int16_t)s;
    }

    /* 2. Seamless wrap-around separable blur matching dye-cloud size:
     *    Fine   : 1 pass [1, 6, 1] / 8  (crisp fine silver)
     *    Medium : 1 pass [1, 2, 1] / 4  (classic 35mm ISO 400 organic clusters)
     *    Coarse : 2 pass [1, 2, 1] / 4  (pushed / high-ISO chunky silver) */
    uint32_t passes = (p->grain_mode == OPT_GRAIN_COARSE) ? 2u : 1u;
    int fine = (p->grain_mode == OPT_GRAIN_FINE) ? 1 : 0;
    for (uint32_t pass = 0u; pass < passes; ++pass) {
        /* Horizontal */
        for (uint32_t y = 0u; y < OPT_GRAIN_TILE_SZ; ++y) {
            uint32_t row = y * OPT_GRAIN_TILE_SZ;
            for (uint32_t x = 0u; x < OPT_GRAIN_TILE_SZ; ++x) {
                int32_t l = t0[row + ((x - 1u) & OPT_GRAIN_TILE_MASK)];
                int32_t c = t0[row + x];
                int32_t r = t0[row + ((x + 1u) & OPT_GRAIN_TILE_MASK)];
                t1[row + x] = (int16_t)(fine ? ((l + c * 6 + r + 4) >> 3) : ((l + c * 2 + r + 2) >> 2));
            }
        }
        /* Vertical */
        for (uint32_t y = 0u; y < OPT_GRAIN_TILE_SZ; ++y) {
            uint32_t ru = ((y - 1u) & OPT_GRAIN_TILE_MASK) * OPT_GRAIN_TILE_SZ;
            uint32_t rc = y * OPT_GRAIN_TILE_SZ;
            uint32_t rd = ((y + 1u) & OPT_GRAIN_TILE_MASK) * OPT_GRAIN_TILE_SZ;
            for (uint32_t x = 0u; x < OPT_GRAIN_TILE_SZ; ++x) {
                int32_t u = t1[ru + x];
                int32_t c = t1[rc + x];
                int32_t d = t1[rd + x];
                t0[rc + x] = (int16_t)(fine ? ((u + c * 6 + d + 4) >> 3) : ((u + c * 2 + d + 2) >> 2));
            }
        }
    }

    /* 3. Subtle low-frequency clumping modulation (~12% amplitude, matching spektrafilm micro-structure) */
    for (uint32_t y = 0u; y < OPT_GRAIN_TILE_SZ; ++y) {
        uint32_t row = y * OPT_GRAIN_TILE_SZ;
        for (uint32_t x = 0u; x < OPT_GRAIN_TILE_SZ; ++x) {
            /* 8x8 super-cell smooth wave via deterministic hash */
            uint32_t h = ((x >> 3) * 73856093u) ^ ((y >> 3) * 19349663u) ^ 0x5F3759DFu;
            int32_t mod = 256 + (int32_t)((h >> 24) & 63u) - 32; /* 0.875 .. 1.125 */
            t0[row + x] = (int16_t)((t0[row + x] * mod) >> 8);
        }
    }

    /* 4. Remove residual DC mean & normalize RMS to exact target sigma = 40.0 in int8 [-127..+127] */
    int64_t sum = 0;
    for (uint32_t i = 0u; i < OPT_GRAIN_TILE_LEN; ++i) sum += t0[i];
    int32_t mean = (int32_t)(sum / (int64_t)OPT_GRAIN_TILE_LEN);

    uint64_t sq = 0u;
    for (uint32_t i = 0u; i < OPT_GRAIN_TILE_LEN; ++i) {
        int32_t v = (int32_t)t0[i] - mean;
        t0[i] = (int16_t)v;
        sq += (uint64_t)(v * v);
    }
    uint32_t var = (uint32_t)(sq / OPT_GRAIN_TILE_LEN);
    /* Integer sqrt(var) */
    uint32_t rms = 1u;
    if (var > 1u) {
        uint32_t g = var >> 1;
        for (uint32_t it = 0u; it < 16u && g > 0u; ++it) {
            uint32_t ng = (g + var / g) >> 1;
            if (ng >= g) break;
            g = ng;
        }
        rms = g ? g : 1u;
    }

    for (uint32_t y = 0u; y < OPT_GRAIN_TILE_SZ; ++y) {
        uint32_t row = y * OPT_GRAIN_TILE_SZ;
        for (uint32_t x = 0u; x < OPT_GRAIN_TILE_SZ; ++x) {
            int32_t v = ((int32_t)t0[row + x] * 40) / (int32_t)rms;
            if (v < -127) v = -127;
            if (v >  127) v =  127;
            int8_t s8 = (int8_t)v;
            hp->grain_h[y][x]                     = s8;
            hp->grain_h[y][x + OPT_GRAIN_TILE_SZ] = s8;
            hp->grain_t[x][y]                     = s8;
            hp->grain_t[x][y + OPT_GRAIN_TILE_SZ] = s8;
        }
    }
    hp->tile_built_mode = p->grain_mode;
#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif
    hp->tile_valid = 1u;
}

/* ============================================================================
 * Stage 1: Dual-Scale 3-Pass Separable Box-Blur Glow / Halation Engine
 * ============================================================================ */

/* Pure-integer O(1)-per-pixel horizontal + vertical sliding-window box blur on uint16_t[gw*gh] */
static void opt_box_blur_pass(uint16_t *src, uint16_t *tmp, uint32_t gw, uint32_t gh, uint32_t rad) {
    if (rad == 0u || gw < 3u || gh < 3u) return;
    if (rad >= gw) rad = gw - 1u;
    if (rad >= gh) rad = gh - 1u;
    uint32_t win = 2u * rad + 1u;
    /* Reciprocal in Q16 to eliminate inner-loop division (ARMv7 Cortex-A9 has no fast IDIV!) */
    uint32_t inv_q16 = (65536u + (win >> 1)) / win;

    /* Horizontal: src -> tmp */
    for (uint32_t y = 0u; y < gh; ++y) {
        const uint16_t *srow = src + y * gw;
        uint16_t       *drow = tmp + y * gw;
        uint32_t acc = (uint32_t)srow[0] * (rad + 1u);
        for (uint32_t k = 1u; k <= rad; ++k) acc += srow[k];
        drow[0] = (uint16_t)((acc * inv_q16 + 32768u) >> 16);
        for (uint32_t x = 1u; x < gw; ++x) {
            uint32_t x_sub = (x > rad) ? (x - rad - 1u) : 0u;
            uint32_t x_add = (x + rad < gw) ? (x + rad) : (gw - 1u);
            acc = acc + srow[x_add] - srow[x_sub];
            drow[x] = (uint16_t)((acc * inv_q16 + 32768u) >> 16);
        }
    }

    /* Vertical: tmp -> src */
    for (uint32_t x = 0u; x < gw; ++x) {
        uint32_t acc = (uint32_t)tmp[x] * (rad + 1u);
        for (uint32_t k = 1u; k <= rad; ++k) acc += tmp[k * gw + x];
        src[x] = (uint16_t)((acc * inv_q16 + 32768u) >> 16);
        for (uint32_t y = 1u; y < gh; ++y) {
            uint32_t y_sub = (y > rad) ? (y - rad - 1u) : 0u;
            uint32_t y_add = (y + rad < gh) ? (y + rad) : (gh - 1u);
            acc = acc + tmp[y_add * gw + x] - tmp[y_sub * gw + x];
            src[y * gw + x] = (uint16_t)((acc * inv_q16 + 32768u) >> 16);
        }
    }
}

typedef struct OptGlowDownJob {
    const S1PhotoPass *pass;
    uint16_t          *dst;
    S1BakeBounce      *bounce;   /* 3 per-core Cached L1 burst tiles (critical on Uncached DRAM!) */
    uint32_t           gw;
    uint32_t           gh;
    uint32_t           ds;
    uint32_t           thr_y;    /* 0..240 */
    uint32_t           inv_span; /* Q16 reciprocal of (255 - thr_y) */
} OptGlowDownJob;

static void opt_glow_down_chunk(void *ctx, uint32_t gy0, uint32_t gy1, uint32_t worker_idx) {
    const OptGlowDownJob *j = (const OptGlowDownJob *)ctx;
    const S1PhotoPass *pass = j->pass;
    const uint32_t ds = j->ds;
    const uint32_t w  = pass->w;
    const uint32_t h  = pass->bake_h;
    const uint32_t ys = pass->y_stride;
    const uint8_t *ybase = (const uint8_t *)s1_bake_va(pass->y_va);
    S1BakeBounce *bb = j->bounce ? &j->bounce[(worker_idx < 3u) ? worker_idx : 0u] : 0;
    const int use_bounce = (bb && !pass->y_cached) ? 1 : 0;
    const uint32_t sx_step = (ds >= 4u) ? (ds >> 2) : 1u;

    for (uint32_t gy = gy0; gy < gy1; ++gy) {
        uint32_t fy = gy * ds + (ds >> 1);
        if (fy >= h) fy = h - 1u;
        uint16_t *out = j->dst + gy * j->gw;
        const uint8_t *row_dram = ybase + fy * ys;

        if (pass->y_cached) {
            s1_bake_dcache_clean_inv_nodsb(pass->y_va + fy * ys, pass->row_span);
            s1_bake_dsb();
        }

        uint32_t gx = 0u;
        for (uint32_t tx = 0u; tx < w && gx < j->gw; tx += S1_BAKE_BOUNCE_TILE_W) {
            uint32_t tw = w - tx;
            if (tw > S1_BAKE_BOUNCE_TILE_W) tw = S1_BAKE_BOUNCE_TILE_W;
            const uint8_t *rp = row_dram + tx;
            if (use_bounce) {
                s1_burst_copy(bb->y0, rp, tw);
                rp = bb->y0;
            }
            while (gx < j->gw) {
                uint32_t fx0 = gx * ds;
                if (fx0 >= tx + tw) break;
                uint32_t fx1 = fx0 + ds;
                if (fx1 > tx + tw) fx1 = tx + tw;
                uint32_t peak = 0u, acc = 0u, cnt = 0u;
                for (uint32_t fx = (fx0 > tx ? fx0 : tx); fx < fx1; fx += sx_step) {
                    uint32_t v = rp[fx - tx];
                    if (v > peak) peak = v;
                    acc += v;
                    cnt++;
                }
                uint32_t avg = cnt ? (acc / cnt) : 0u;
                uint32_t yv  = (avg * 166u + peak * 90u) >> 8;
                if (yv <= j->thr_y) {
                    out[gx] = 0u;
                } else {
                    /* Hybrid optical soft-knee in Q12 (0.44*x + 0.56*x^2 -> 0..4071): responsive
                     * on real highlights & V-Log without blowing out midtones! */
                    uint32_t norm = ((yv - j->thr_y) * j->inv_span) >> 8;
                    if (norm > 255u) norm = 255u;
                    uint32_t e12 = norm * 7u + ((norm * norm * 9u) >> 8);
                    out[gx] = (uint16_t)(e12 > 4095u ? 4095u : e12);
                }
                gx++;
            }
        }
    }
}

/* Read-only per-pass Glow descriptor shared by fused L1-tile kernels & standalone pure-optics Glow */
typedef struct S1OpticsGlowCtx {
    const uint16_t   *glow;
    const uint8_t   (*bn_u8)[32];
    S1OpticsGlowCore *scratch; /* Array of 3 per-core scratch structs in PB3 heap */
    uint32_t          gw;
    uint32_t          gh;
    uint32_t          inv_ds_q16;
    uint32_t          tot_y_q8; /* mist_q8 + (hal_q8 * 140 >> 8), 0..396 */
    uint32_t          hal_q8;   /* 0..256 */
    uint8_t           is_nv16;
} S1OpticsGlowCtx;

/* Pass 1 helper: vertical grid blend + instant clean-tile skip + piecewise-linear cell-span DDA
 * into per-core L1 g12[0..(tw>>1)-1] (Q12: 0..4095). Returns 0 if entire tile has zero glow! */
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
__attribute__((optimize("O2"), hot, noinline))
#endif
static int opt_glow_fill_row_g12(const S1OpticsGlowCtx *gc, uint32_t tx, uint32_t tw,
                                 uint32_t y, uint32_t worker_idx) {
    const uint32_t gw  = gc->gw, gh = gc->gh, inv = gc->inv_ds_q16;
    const uint32_t pairs = tw >> 1;
    if (pairs == 0u || pairs > (S1_BAKE_BOUNCE_TILE_W >> 1)) return 0;

    uint32_t fy_q8 = (y * inv) >> 8;
    uint32_t gy0   = fy_q8 >> 8;
    uint32_t wy1   = fy_q8 & 255u;
    if (gy0 + 1u >= gh) { gy0 = (gh >= 2u) ? (gh - 2u) : 0u; wy1 = 256u; }
    uint32_t wy0   = 256u - wy1;
    const uint16_t *gr0 = gc->glow + gy0 * gw;
    const uint16_t *gr1 = gc->glow + (gy0 + (gh >= 2u ? 1u : 0u)) * gw;

    uint32_t fx     = tx * inv;
    uint32_t gx_s   = fx >> 16;
    uint32_t gx_e   = (((tx + tw - 1u) * inv) >> 16) + 1u;
    if (gx_s >= gw) gx_s = gw - 1u;
    if (gx_e >= gw) gx_e = gw - 1u;
    uint32_t n_c = gx_e - gx_s + 1u;
    if (n_c > OPT_GLOW_TILE_CELLS) n_c = OPT_GLOW_TILE_CELLS;

    S1OpticsGlowCore *sc = &gc->scratch[(worker_idx < 3u) ? worker_idx : 0u];
    uint16_t *rg  = sc->row_g;
    uint16_t *g12 = sc->g12;

    uint32_t any_g = 0u;
    for (uint32_t k = 0u; k < n_c; ++k) {
        uint32_t v = ((uint32_t)gr0[gx_s + k] * wy0 + (uint32_t)gr1[gx_s + k] * wy1) >> 8;
        if (v > 4095u) v = 4095u;
        rg[k] = (uint16_t)v;
        any_g |= v;
    }
    if (any_g == 0u) return 0;

    /* Cell-span linear DDA at pair resolution (step2 = 2*inv -> 2 insns / 2 pixels!) */
    const uint32_t step2    = inv << 1;
    const uint32_t max_fx16 = (gw >= 2u) ? ((gw - 1u) << 16) : 0u;
    uint32_t p = 0u;
    while (p < pairs && fx < max_fx16) {
        uint32_t gx  = fx >> 16;
        uint32_t lgx = gx - gx_s;
        if (lgx + 1u >= n_c) break;
        uint32_t cell_end = (gx + 1u) << 16;
        int32_t  v0   = (int32_t)rg[lgx];
        int32_t  dv   = (int32_t)rg[lgx + 1u] - v0;
        int32_t  cur  = (v0 << 16) + dv * (int32_t)(fx & 65535u);
        int32_t  step = dv * (int32_t)step2;
        while (p < pairs && fx < cell_end) {
            g12[p++] = (uint16_t)((uint32_t)cur >> 16);
            cur += step;
            fx  += step2;
        }
    }
    if (p < pairs) {
        uint16_t ve = rg[n_c - 1u];
        while (p < pairs) g12[p++] = ve;
    }
    return 1;
}

#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
static inline uint16x8_t opt_bn8_to_q12_neon(uint8x8_t bn) {
    return vaddw_u8(vshll_n_u8(bn, 4), vshr_n_u8(bn, 4));
}

static inline uint16x8_t opt_mul_shr8_u16_neon(uint16x8_t a, uint16x4_t b) {
    uint16x4_t lo = vshrn_n_u32(vmull_u16(vget_low_u16(a), b), 8);
    uint16x4_t hi = vshrn_n_u32(vmull_u16(vget_high_u16(a), b), 8);
    return vcombine_u16(lo, hi);
}

static inline uint16x8_t opt_mlal_shr12_u16_neon(uint16x8_t a, uint16x8_t b, uint16x8_t d12) {
    uint32x4_t lo = vmlal_u16(vmovl_u16(vget_low_u16(d12)),  vget_low_u16(a),  vget_low_u16(b));
    uint32x4_t hi = vmlal_u16(vmovl_u16(vget_high_u16(d12)), vget_high_u16(a), vget_high_u16(b));
    return vcombine_u16(vshrn_n_u32(lo, 12), vshrn_n_u32(hi, 12));
}
#endif

/* Pass 2A: 8-bit NEON Screen Blend + Q12 Blue Noise + Halation from pre-filled g12[] */
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
__attribute__((optimize("O2"), hot, noinline))
#endif
static void opt_glow_blend_u8_from_g12(const S1OpticsGlowCtx *gc, uint8_t *yp, int8_t *cp,
                                       uint32_t tx, uint32_t tw, uint32_t y,
                                       uint32_t worker_idx, int do_c) {
    const uint16_t *g12   = gc->scratch[(worker_idx < 3u) ? worker_idx : 0u].g12;
    const uint32_t  pairs = tw >> 1;
    const uint32_t  tot_y = gc->tot_y_q8;
    const uint32_t  hal   = (do_c && cp) ? gc->hal_q8 : 0u;
    const uint8_t  *bn_y  = gc->bn_u8 ? gc->bn_u8[y & 31u] : 0;
    const uint8_t  *bn_c  = gc->bn_u8 ? gc->bn_u8[((gc->is_nv16 ? y : (y >> 1)) + 11u) & 31u] : 0;

    uint32_t p = 0u;
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
    if ((tx & 15u) == 0u) {
        const uint16x8_t v4095 = vdupq_n_u16(4095u);
        const uint16x8_t v2048 = vdupq_n_u16(2048u);
        const uint16x4_t vtot  = vdup_n_u16((uint16_t)tot_y);
        const uint16x4_t vhal  = vdup_n_u16((uint16_t)hal);
        const uint16x8_t vcb_k = vdupq_n_u16(24u);
        const uint16x8_t vcr_k = vdupq_n_u16(52u);
        for (; p + 8u <= pairs; p += 8u) {
            uint16x8_t vg = vld1q_u16(g12 + p);
            uint32_t lx = p << 1;
            if (tot_y > 0u) {
                uint16x8_t vgy = vminq_u16(opt_mul_shr8_u16_neon(vg, vtot), v4095);
                uint16x8_t d0 = v2048, d1 = v2048;
                if (bn_y) {
                    uint8x8x2_t vbn = vld2_u8(bn_y + ((tx + lx) & 16u));
                    d0 = opt_bn8_to_q12_neon(vbn.val[0]);
                    d1 = opt_bn8_to_q12_neon(vbn.val[1]);
                }
                uint8x8x2_t vy = vld2_u8(yp + lx);
                uint16x8_t dy0 = opt_mlal_shr12_u16_neon(vgy, vmovl_u8(vmvn_u8(vy.val[0])), d0);
                uint16x8_t dy1 = opt_mlal_shr12_u16_neon(vgy, vmovl_u8(vmvn_u8(vy.val[1])), d1);
                vy.val[0] = vqadd_u8(vy.val[0], vmovn_u16(dy0));
                vy.val[1] = vqadd_u8(vy.val[1], vmovn_u16(dy1));
                vst2_u8(yp + lx, vy);
            }
            if (hal > 0u) {
                uint16x8_t vgh = opt_mul_shr8_u16_neon(vg, vhal);
                uint16x8_t dc0 = v2048, dc1 = v2048;
                if (bn_c) {
                    uint32_t cidx = (tx >> 1) + p;
                    dc0 = opt_bn8_to_q12_neon(vld1_u8(bn_c + (cidx & 24u)));
                    dc1 = opt_bn8_to_q12_neon(vld1_u8(bn_c + ((cidx + 16u) & 24u)));
                }
                uint8x8_t dcb = vmovn_u16(opt_mlal_shr12_u16_neon(vgh, vcb_k, dc0));
                uint8x8_t dcr = vmovn_u16(opt_mlal_shr12_u16_neon(vgh, vcr_k, dc1));
                int8x8x2_t vc = vld2_s8(cp + lx);
                vc.val[0] = vqsub_s8(vc.val[0], vreinterpret_s8_u8(dcb));
                vc.val[1] = vqadd_s8(vc.val[1], vreinterpret_s8_u8(dcr));
                vst2_s8(cp + lx, vc);
            }
        }
    }
#endif
    for (; p < pairs; ++p) {
        uint32_t g = g12[p];
        if (g == 0u) continue;
        uint32_t lx  = p << 1;
        uint32_t px0 = tx + lx;
        if (tot_y > 0u) {
            uint32_t g_y12 = (g * tot_y) >> 8;
            if (g_y12 > 4095u) g_y12 = 4095u;
            uint32_t d0 = bn_y ? (((uint32_t)bn_y[px0 & 31u] << 4) + ((uint32_t)bn_y[px0 & 31u] >> 4)) : 2048u;
            uint32_t d1 = bn_y ? (((uint32_t)bn_y[(px0 + 1u) & 31u] << 4) + ((uint32_t)bn_y[(px0 + 1u) & 31u] >> 4)) : 2048u;
            uint32_t s0 = yp[lx], s1 = yp[lx + 1u];
            uint32_t o0 = s0 + ((g_y12 * (255u - s0) + d0) >> 12);
            uint32_t o1 = s1 + ((g_y12 * (255u - s1) + d1) >> 12);
            yp[lx]      = (uint8_t)(o0 > 255u ? 255u : o0);
            yp[lx + 1u] = (uint8_t)(o1 > 255u ? 255u : o1);
        }
        if (hal > 0u) {
            uint32_t gh12 = (g * hal) >> 8;
            uint32_t dc0  = bn_c ? (((uint32_t)bn_c[(px0 >> 1) & 31u] << 4) + ((uint32_t)bn_c[(px0 >> 1) & 31u] >> 4)) : 2048u;
            uint32_t dc1  = bn_c ? (((uint32_t)bn_c[((px0 >> 1) + 16u) & 31u] << 4) + ((uint32_t)bn_c[((px0 >> 1) + 16u) & 31u] >> 4)) : 2048u;
            uint32_t dcb  = (gh12 * 24u + dc0) >> 12;
            uint32_t dcr  = (gh12 * 52u + dc1) >> 12;
            int32_t cb = (int32_t)cp[lx]      - (int32_t)dcb;
            int32_t cr = (int32_t)cp[lx + 1u] + (int32_t)dcr;
            if (cb < -128) cb = -128; else if (cb > 127) cb = 127;
            if (cr < -128) cr = -128; else if (cr > 127) cr = 127;
            cp[lx]      = (int8_t)cb;
            cp[lx + 1u] = (int8_t)cr;
        }
    }
}

/* Fused 8-bit L1-tile glow callback (for STD & <2560 previews inside s1_bake_strip_worker) */
static void opt_glow_apply_tile_u8(const void *vctx, uint8_t *py, int8_t *pc,
                                   uint32_t tx, uint32_t tw, uint32_t y,
                                   uint32_t worker_idx, int do_c) {
    const S1OpticsGlowCtx *gc = (const S1OpticsGlowCtx *)vctx;
    if (!opt_glow_fill_row_g12(gc, tx, tw, y, worker_idx))
        return;
    opt_glow_blend_u8_from_g12(gc, py, pc, tx, tw, y, worker_idx, do_c);
}

/* Pass 2B: Fused 10-bit Q2 (0..1020) NEON Screen Blend + Halation callback (for 24MP V-Log Deband path:
 * adds Q12 glow directly in 10-bit Q2 space before 3D-LUT -> 4x finer halo precision + zero extra DDR!) */
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
__attribute__((optimize("O2"), hot, noinline))
#endif
static void opt_glow_apply_tile_q2(const void *vctx, uint16_t *y_q2,
                                   uint16_t *cb_q2, uint16_t *cr_q2,
                                   uint32_t tx, uint32_t tw, uint32_t y,
                                   uint32_t worker_idx, int do_c) {
    const S1OpticsGlowCtx *gc = (const S1OpticsGlowCtx *)vctx;
    if (!opt_glow_fill_row_g12(gc, tx, tw, y, worker_idx))
        return;
    const uint16_t *g12   = gc->scratch[(worker_idx < 3u) ? worker_idx : 0u].g12;
    const uint32_t  pairs = tw >> 1;
    const uint32_t  tot_y = gc->tot_y_q8;
    const uint32_t  hal   = (do_c && cb_q2 && cr_q2) ? gc->hal_q8 : 0u;
    const uint8_t  *bn_y  = gc->bn_u8 ? gc->bn_u8[y & 31u] : 0;
    const uint8_t  *bn_c  = gc->bn_u8 ? gc->bn_u8[((gc->is_nv16 ? y : (y >> 1)) + 11u) & 31u] : 0;

    uint32_t p = 0u;
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
    if ((tx & 15u) == 0u) {
        const uint16x8_t v4095 = vdupq_n_u16(4095u);
        const uint16x8_t v1020 = vdupq_n_u16(1020u);
        const uint16x8_t v2048 = vdupq_n_u16(2048u);
        const uint16x4_t vtot  = vdup_n_u16((uint16_t)tot_y);
        const uint16x4_t vhal  = vdup_n_u16((uint16_t)hal);
        const uint16x8_t vcb_k = vdupq_n_u16(96u);
        const uint16x8_t vcr_k = vdupq_n_u16(208u);
        for (; p + 8u <= pairs; p += 8u) {
            uint16x8_t vg = vld1q_u16(g12 + p);
            uint32_t lx = p << 1;
            if (tot_y > 0u) {
                uint16x8_t vgy = vminq_u16(opt_mul_shr8_u16_neon(vg, vtot), v4095);
                uint16x8_t d0 = v2048, d1 = v2048;
                if (bn_y) {
                    uint8x8x2_t vbn = vld2_u8(bn_y + ((tx + lx) & 16u));
                    d0 = opt_bn8_to_q12_neon(vbn.val[0]);
                    d1 = opt_bn8_to_q12_neon(vbn.val[1]);
                }
                uint16x8x2_t vy = vld2q_u16(y_q2 + lx);
                uint16x8_t dy0 = opt_mlal_shr12_u16_neon(vgy, vqsubq_u16(v1020, vy.val[0]), d0);
                uint16x8_t dy1 = opt_mlal_shr12_u16_neon(vgy, vqsubq_u16(v1020, vy.val[1]), d1);
                vy.val[0] = vminq_u16(vaddq_u16(vy.val[0], dy0), v1020);
                vy.val[1] = vminq_u16(vaddq_u16(vy.val[1], dy1), v1020);
                vst2q_u16(y_q2 + lx, vy);
            }
            if (hal > 0u) {
                uint16x8_t vgh = opt_mul_shr8_u16_neon(vg, vhal);
                uint16x8_t dc0 = v2048, dc1 = v2048;
                if (bn_c) {
                    uint32_t cidx = (tx >> 1) + p;
                    dc0 = opt_bn8_to_q12_neon(vld1_u8(bn_c + (cidx & 24u)));
                    dc1 = opt_bn8_to_q12_neon(vld1_u8(bn_c + ((cidx + 16u) & 24u)));
                }
                uint16x8_t dcb = opt_mlal_shr12_u16_neon(vgh, vcb_k, dc0);
                uint16x8_t dcr = opt_mlal_shr12_u16_neon(vgh, vcr_k, dc1);
                vst1q_u16(cb_q2 + p, vqsubq_u16(vld1q_u16(cb_q2 + p), dcb));
                vst1q_u16(cr_q2 + p, vminq_u16(vaddq_u16(vld1q_u16(cr_q2 + p), dcr), v1020));
            }
        }
    }
#endif
    for (; p < pairs; ++p) {
        uint32_t g = g12[p];
        if (g == 0u) continue;
        uint32_t lx  = p << 1;
        uint32_t px0 = tx + lx;
        if (tot_y > 0u) {
            uint32_t g_y12 = (g * tot_y) >> 8;
            if (g_y12 > 4095u) g_y12 = 4095u;
            uint32_t d0 = bn_y ? (((uint32_t)bn_y[px0 & 31u] << 4) + ((uint32_t)bn_y[px0 & 31u] >> 4)) : 2048u;
            uint32_t d1 = bn_y ? (((uint32_t)bn_y[(px0 + 1u) & 31u] << 4) + ((uint32_t)bn_y[(px0 + 1u) & 31u] >> 4)) : 2048u;
            uint32_t s0 = y_q2[lx], s1 = y_q2[lx + 1u];
            uint32_t inv0 = (s0 < 1020u) ? (1020u - s0) : 0u;
            uint32_t inv1 = (s1 < 1020u) ? (1020u - s1) : 0u;
            uint32_t o0 = s0 + ((g_y12 * inv0 + d0) >> 12);
            uint32_t o1 = s1 + ((g_y12 * inv1 + d1) >> 12);
            y_q2[lx]      = (uint16_t)(o0 > 1020u ? 1020u : o0);
            y_q2[lx + 1u] = (uint16_t)(o1 > 1020u ? 1020u : o1);
        }
        if (hal > 0u) {
            uint32_t gh12 = (g * hal) >> 8;
            uint32_t dc0  = bn_c ? (((uint32_t)bn_c[(px0 >> 1) & 31u] << 4) + ((uint32_t)bn_c[(px0 >> 1) & 31u] >> 4)) : 2048u;
            uint32_t dc1  = bn_c ? (((uint32_t)bn_c[((px0 >> 1) + 16u) & 31u] << 4) + ((uint32_t)bn_c[((px0 >> 1) + 16u) & 31u] >> 4)) : 2048u;
            uint32_t dcb  = (gh12 * 96u + dc0) >> 12;
            uint32_t dcr  = (gh12 * 208u + dc1) >> 12;
            uint32_t cb   = cb_q2[p];
            uint32_t cr   = cr_q2[p] + dcr;
            cb_q2[p] = (uint16_t)((cb > dcb) ? (cb - dcb) : 0u);
            cr_q2[p] = (uint16_t)((cr > 1020u) ? 1020u : cr);
        }
    }
}

typedef struct OptGlowApplyJob {
    const S1PhotoPass     *pass;
    S1BakeBounce          *bounce;
    const S1OpticsGlowCtx *gc;
} OptGlowApplyJob;

static void opt_glow_apply_chunk(void *ctx, uint32_t y0, uint32_t y1, uint32_t worker_idx) {
    const OptGlowApplyJob *j    = (const OptGlowApplyJob *)ctx;
    const S1PhotoPass     *pass = j->pass;
    const S1OpticsGlowCtx *gc   = j->gc;
    const uint32_t w   = pass->w;
    const uint32_t ys  = pass->y_stride;
    const uint32_t cs  = pass->c_stride;
    const int is_nv16  = pass->is_nv16 ? 1 : 0;
    uint32_t wi = (worker_idx < 3u) ? worker_idx : 0u;
    S1BakeBounce *bb = j->bounce ? &j->bounce[wi] : 0;
    const int bounce_y = (bb && !pass->y_cached) ? 1 : 0;
    const int bounce_c = (bb && !pass->c_cached) ? 1 : 0;

    if (pass->y_cached) {
        for (uint32_t y = y0; y < y1; ++y)
            s1_bake_dcache_clean_inv_nodsb(pass->y_va + y * ys, pass->row_span);
    }
    if (gc->hal_q8 > 0u && pass->c_cached) {
        uint32_t cy0 = is_nv16 ? y0 : (y0 >> 1);
        uint32_t cy1 = is_nv16 ? y1 : ((y1 + 1u) >> 1);
        for (uint32_t cy = cy0; cy < cy1; ++cy)
            s1_bake_dcache_clean_inv_nodsb(pass->c_va + cy * cs, pass->row_span);
    }
    if (pass->y_cached || (gc->hal_q8 > 0u && pass->c_cached))
        s1_bake_dsb();

    for (uint32_t y = y0; y < y1; ++y) {
        uint8_t *y_dram = (uint8_t *)s1_bake_va(pass->y_va + y * ys);
        int do_c = (gc->hal_q8 > 0u && (is_nv16 || ((y & 1u) == 0u))) ? 1 : 0;
        int8_t *c_dram = do_c ? (int8_t *)s1_bake_va(pass->c_va + (is_nv16 ? y : (y >> 1)) * cs) : 0;

        for (uint32_t tx = 0u; tx < w; tx += S1_BAKE_BOUNCE_TILE_W) {
            uint32_t tw = w - tx;
            if (tw > S1_BAKE_BOUNCE_TILE_W) tw = S1_BAKE_BOUNCE_TILE_W;

            /* Clean-tile skip BEFORE Uncached DRAM burst load & store! */
            if (!opt_glow_fill_row_g12(gc, tx, tw, y, wi)) continue;

            uint8_t *yp = y_dram + tx;
            int8_t  *cp = do_c ? (c_dram + tx) : 0;
            if (bounce_y) { s1_burst_copy(bb->y0, yp, tw); yp = bb->y0; }
            if (do_c && bounce_c) { s1_burst_copy((uint8_t *)bb->c, (const uint8_t *)cp, tw); cp = bb->c; }

            opt_glow_blend_u8_from_g12(gc, yp, cp, tx, tw, y, wi, do_c);

            if (bounce_y) s1_burst_copy(y_dram + tx, bb->y0, tw);
            if (do_c && bounce_c) s1_burst_copy((uint8_t *)(c_dram + tx), (const uint8_t *)bb->c, tw);
        }
    }

    if (pass->y_cached) {
        for (uint32_t y = y0; y < y1; ++y)
            s1_bake_dcache_clean_nodsb(pass->y_va + y * ys, pass->row_span);
    }
    if (gc->hal_q8 > 0u && pass->c_cached) {
        uint32_t cy0 = is_nv16 ? y0 : (y0 >> 1);
        uint32_t cy1 = is_nv16 ? y1 : ((y1 + 1u) >> 1);
        for (uint32_t cy = cy0; cy < cy1; ++cy)
            s1_bake_dcache_clean_nodsb(pass->c_va + cy * cs, pass->row_span);
    }
    if (pass->y_cached || (gc->hal_q8 > 0u && pass->c_cached))
        s1_bake_dsb();
}

/* Soft-saturating Reinhard HDR energy boost (exact Q12, zero uint32 overflow for gain_q4 <= 255):
 * compensates 2D r^2 box-blur dilution of 8-bit clipped lamps while naturally self-limiting large skies! */
static inline uint32_t opt_reinhard_q12(uint32_t v, uint32_t gain_q4) {
    if (v == 0u) return 0u;
    uint32_t num = v * gain_q4;
    return (num * 4095u) / (num + 65536u);
}

/* Prepare downsampled + dual-scale blurred glow energy map in hp->glow_a[] and populate ctx.
 * Returns 1 if ready for fused or standalone apply, 0 if inactive/skipped. */
static int s1_optics_prepare_glow_ctx(S1OpticsGlowCtx *ctx, S1SmpPool *smp, const S1SdkApi *api,
                                      const S1PhotoPass *pass, S1OpticsHeap *hp,
                                      S1BakeBounce *bounce, const uint8_t (*bn_u8)[32],
                                      const S1OpticsParams *p, int single_core) {
    if (!ctx || !pass || !hp || !s1_optics_glow_active(p)) return 0;
    if (pass->decimated || pass->slice_count != 1u || pass->w < 64u || pass->bake_h < 64u) return 0;

    /* Dynamic downscale so gw * gh <= OPT_GLOW_MAX_PIXELS (375x250 @ ds=16 on 24MP) */
    uint32_t ds = 2u;
    while ((((pass->w + ds - 1u) / ds) * ((pass->bake_h + ds - 1u) / ds)) > OPT_GLOW_MAX_PIXELS)
        ds++;
    uint32_t gw = (pass->w + ds - 1u) / ds;
    uint32_t gh = (pass->bake_h + ds - 1u) / ds;
    if (gw < 8u || gh < 8u) return 0;

    /* V-Log aware highlight threshold & ceiling (V-Log clips near Y~208 instead of 255!) */
    int is_vlog = (pass->photo_style_raw == 0x0Au || pass->photo_style_raw == 0x24u) ? 1 : 0;
    uint32_t top_y = is_vlog ? 208u : 255u;
    uint32_t thr_y = is_vlog ? (60u + ((uint32_t)p->glow_thr * 124u) / 100u)
                             : (75u + ((uint32_t)p->glow_thr * 155u) / 100u);
    if (thr_y + 15u > top_y) thr_y = top_y - 15u;
    uint32_t span = top_y - thr_y;
    uint32_t inv_span = (65536u + (span >> 1)) / span;

    OptGlowDownJob dj = { pass, hp->glow_a, bounce, gw, gh, ds, thr_y, inv_span };
    if (single_core || !smp || gh < 64u)
        opt_glow_down_chunk(&dj, 0u, gh, 0u);
    else
        s1_smp_pool_run(smp, api, gh, 16u, 64u, opt_glow_down_chunk, &dj);

    /* Dual-scale multi-bounce PSF with radius-matched Reinhard HDR boost:
     *   24MP (gw=375): Mist Small/Med/Large -> r_core = 4/6/8 (64..128px), r_wide = 14/28/52 (224..832px).
     *   Halation-only uses tighter r_core/r_wide so warm red-orange halo hugs specular edges cleanly. */
    static const uint8_t k_rc_pm[2][3]   = { { 11u, 16u, 22u }, {  8u, 13u, 19u } };
    static const uint8_t k_rw_pm[2][3]   = { { 37u, 75u, 139u }, { 27u, 48u, 85u } };
    static const uint8_t k_gc_q4[2][3]   = { { 28u, 40u, 56u }, { 24u, 36u, 48u } };
    static const uint8_t k_gw_q4[2][3]   = { { 56u, 104u, 184u }, { 40u, 68u, 112u } };
    static const uint8_t k_c_wt[2][3]    = { { 128u, 112u, 96u }, { 160u, 144u, 128u } };
    uint32_t kind   = (p->glow_mode == OPT_GLOW_HALATION) ? 1u : 0u;
    uint32_t ri     = (p->glow_rad < 3u) ? (uint32_t)p->glow_rad : 1u;
    uint32_t r_core = (gw * (uint32_t)k_rc_pm[kind][ri] + 500u) / 1000u;
    if (r_core < 2u) r_core = 2u;
    if (r_core > 16u) r_core = 16u;
    uint32_t r_wide = (gw * (uint32_t)k_rw_pm[kind][ri] + 500u) / 1000u;
    if (r_wide < r_core * 2u) r_wide = r_core * 2u;
    if (r_wide > 72u) r_wide = 72u;

    /* Pass A: Tight core (2 box passes) + mild Reinhard HDR recovery -> stash in glow_core[] */
    opt_box_blur_pass(hp->glow_a, hp->glow_b, gw, gh, r_core);
    opt_box_blur_pass(hp->glow_a, hp->glow_b, gw, gh, r_core);
    uint32_t npix  = gw * gh;
    uint32_t gc_q4 = k_gc_q4[kind][ri];
    for (uint32_t i = 0u; i < npix; ++i) {
        uint32_t c8 = opt_reinhard_q12(hp->glow_a[i], gc_q4) >> 4;
        hp->glow_core[i] = (uint8_t)(c8 > 255u ? 255u : c8);
    }

    /* Pass B: Wide veiling tail (2 wider box passes on top of core -> dreamy Black Mist aura) */
    opt_box_blur_pass(hp->glow_a, hp->glow_b, gw, gh, r_wide);
    opt_box_blur_pass(hp->glow_a, hp->glow_b, gw, gh, r_wide);

    /* Combine HDR-recovered core + wide veil (self-limiting on large bright skies, lush on lamps!) */
    uint32_t gw_q4 = k_gw_q4[kind][ri];
    uint32_t c_wt  = k_c_wt[kind][ri];
    uint32_t w_wt  = 256u - c_wt;
    for (uint32_t i = 0u; i < npix; ++i) {
        uint32_t c12 = ((uint32_t)hp->glow_core[i]) << 4;
        uint32_t w12 = opt_reinhard_q12(hp->glow_a[i], gw_q4);
        uint32_t b12 = (c12 * c_wt + w12 * w_wt) >> 8;
        hp->glow_a[i] = (uint16_t)(b12 > 4095u ? 4095u : b12);
    }

    uint32_t str_q8   = ((uint32_t)p->glow_str * 256u + 50u) / 100u;
    uint32_t mist_q8  = (p->glow_mode == OPT_GLOW_MIST || p->glow_mode == OPT_GLOW_BOTH)
                            ? ((str_q8 * 308u) >> 8) : 0u;
    int want_hal      = (p->glow_mode == OPT_GLOW_HALATION || p->glow_mode == OPT_GLOW_BOTH) ? 1 : 0;
    uint32_t hal_y_q8 = want_hal ? ((str_q8 * (p->glow_no_tint ? 210u : 184u)) >> 8) : 0u;
    uint32_t hal_c_q8 = (want_hal && !p->glow_no_tint) ? str_q8 : 0u;
    if (is_vlog && hal_c_q8 > 0u)
        hal_c_q8 = (hal_c_q8 * 154u) >> 8; /* ~0.60x pre-LUT V-Log chroma-gain compensation */

    ctx->glow       = hp->glow_a;
    ctx->bn_u8      = bn_u8;
    ctx->scratch    = hp->glow_scratch;
    ctx->gw         = gw;
    ctx->gh         = gh;
    ctx->inv_ds_q16 = (65536u + (ds >> 1)) / ds;
    ctx->tot_y_q8   = mist_q8 + hal_y_q8;
    ctx->hal_q8     = hal_c_q8;
    ctx->is_nv16    = pass->is_nv16;
    return 1;
}

static void s1_optics_apply_glow_ex(S1SmpPool *smp, const S1SdkApi *api,
                                    S1PhotoPass *pass, S1OpticsHeap *hp,
                                    S1BakeBounce *bounce,
                                    const uint8_t (*bn_u8)[32],
                                    const S1OpticsParams *p, int single_core) {
    S1OpticsGlowCtx gc;
    if (!s1_optics_prepare_glow_ctx(&gc, smp, api, pass, hp, bounce, bn_u8, p, single_core))
        return;
    OptGlowApplyJob aj = { pass, bounce, &gc };
    if (single_core || !smp || pass->bake_h < 256u)
        opt_glow_apply_chunk(&aj, 0u, pass->bake_h, 0u);
    else
        s1_smp_pool_run(smp, api, pass->bake_h, 16u, 256u, opt_glow_apply_chunk, &aj);
    pass->modified = 1u;
}

static inline void s1_optics_apply_glow(S1SmpPool *smp, const S1SdkApi *api,
                                        S1PhotoPass *pass, S1OpticsHeap *hp,
                                        S1BakeBounce *bounce,
                                        const S1OpticsParams *p, int single_core) {
    s1_optics_apply_glow_ex(smp, api, pass, hp, bounce, 0, p, single_core);
}

/* ============================================================================
 * Stage 3: Analog Film Grain (16-px ARMv7 NEON vtbl4_u8 + Double-Period Tiles)
 * Shared by BOTH in-tile LUT fusion (zero extra DDR!) and standalone grain pass.
 * ============================================================================ */

typedef struct S1OpticsGrainCtx {
    const int8_t (*tile_h)[OPT_GRAIN_TILE_SZ * 2u];
    const int8_t (*tile_t)[OPT_GRAIN_TILE_SZ * 2u];
    uint8_t        w32[32] __attribute__((aligned(8))); /* 32-bucket Y>>3 pre-multiplied weights (0..160) */
} S1OpticsGrainCtx;

/* Prepare 40-byte read-only per-pass grain descriptor (stateless curve evaluation,
 * 100% race-free across CH0 & CH1 lanes and NEVER stale on profile/film changes!).
 * When allow_rebuild==0 (tiny CH1 lane), refuses to touch glow_a/b if tile isn't ready. */
static __attribute__((noinline)) int s1_optics_build_grain_ctx_ex(S1OpticsGrainCtx *ctx, S1OpticsHeap *hp,
                                                                   const S1OpticsParams *p, uint32_t pass_w,
                                                                   int allow_rebuild) {
    if (!ctx || !hp || !s1_optics_grain_active(p)) return 0;
    if (!hp->tile_valid || hp->tile_built_mode != p->grain_mode) {
        if (!allow_rebuild) return 0;
        s1_optics_prepare_grain(hp, p);
    }

    static const uint32_t k_mode_gain[4] = { 0u, 80u, 118u, 160u };
    uint32_t amp_q8 = (k_mode_gain[p->grain_mode] * (uint32_t)p->grain_str + 50u) / 100u;
    if (amp_q8 == 0u) return 0;
    if (pass_w < 1024u)
        amp_q8 = (amp_q8 * 170u) >> 8;

    ctx->tile_h = (const int8_t (*)[OPT_GRAIN_TILE_SZ * 2u])hp->grain_h;
    ctx->tile_t = (const int8_t (*)[OPT_GRAIN_TILE_SZ * 2u])hp->grain_t;
    const uint8_t *src = (p->grain_profile < 3u) ? k_opt_grain_curves[p->grain_profile] : p->grain_luma;
    for (uint32_t b = 0u; b < 32u; ++b) {
        uint32_t yc   = (b << 3) + 4u; /* Exact center of bucket [8b .. 8b+7] */
        uint32_t seg  = yc >> 5;       /* 0..7 */
        uint32_t frac = yc & 31u;
        uint32_t lv   = ((uint32_t)src[seg] * (32u - frac) + (uint32_t)src[seg + 1u] * frac + 16u) >> 5;
        if (lv > 255u) lv = 255u;
        uint32_t w    = (lv * amp_q8 + 128u) >> 8;
        ctx->w32[b]   = (uint8_t)(w > 255u ? 255u : w);
    }
    return 1;
}

static inline int s1_optics_build_grain_ctx(S1OpticsGrainCtx *ctx, S1OpticsHeap *hp,
                                            const S1OpticsParams *p, uint32_t pass_w) {
    return s1_optics_build_grain_ctx_ex(ctx, hp, p, pass_w, 1);
}

/* Hot L1-tile grain kernel: 16px ARMv7 NEON vtbl4_u8 (zero memory gather, zero wrap branches,
 * hardware saturating clamp!). Works identically when fused inside LUT bounce tile or standalone. */
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
__attribute__((optimize("O2"), hot, noinline))
#endif
static void opt_grain_apply_tile(const void *vctx, uint8_t *py, int8_t *pc,
                                 uint32_t tx, uint32_t tw, uint32_t phys_y,
                                 uint32_t seed, int do_c) {
    const S1OpticsGrainCtx *gc = (const S1OpticsGrainCtx *)vctx;
    const uint8_t *w32 = gc->w32;
    const uint32_t cy  = phys_y >> 7;
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
    const uint8x8x4_t w_tbl = {{
        vld1_u8(w32), vld1_u8(w32 + 8), vld1_u8(w32 + 16), vld1_u8(w32 + 24)
    }};
#endif

    uint32_t lx0 = 0u;
    while (lx0 < tw) {
        uint32_t gx0 = tx + lx0;
        uint32_t x_in_blk = gx0 & OPT_GRAIN_TILE_MASK;
        uint32_t len = OPT_GRAIN_TILE_SZ - x_in_blk;
        if (len > tw - lx0) len = tw - lx0;

        uint32_t cx  = gx0 >> 7;
        uint32_t h   = (cx * 374761393u) ^ (cy * 668265263u) ^ seed;
        h = (h ^ (h >> 13)) * 1274126177u;
        uint32_t ox  = (h >> 16) & OPT_GRAIN_TILE_MASK;
        uint32_t oy  = (h >> 24) & OPT_GRAIN_TILE_MASK;
        uint32_t ori = (h >> 8) & 7u;

        uint32_t ty_base = (phys_y + oy) & OPT_GRAIN_TILE_MASK;
        if (ori & 2u) ty_base = OPT_GRAIN_TILE_MASK - ty_base;

        const int8_t *trow   = (ori & 4u) ? gc->tile_t[ty_base] : gc->tile_h[ty_base];
        uint32_t      ox_blk = (ox + x_in_blk) & OPT_GRAIN_TILE_MASK;
        int           flip_x = (ori & 1u) ? 1 : 0;

        uint8_t *yp = py + lx0;

        /* Pass A: Subtle dye-cloud chroma grain BEFORE mutating Y (uses exact pre-grain luma!) */
        if (do_c && pc) {
            const int8_t *trow_c   = gc->tile_h[(phys_y + (oy ^ 53u)) & OPT_GRAIN_TILE_MASK];
            uint32_t      ox_c_blk = ((ox ^ 77u) + (x_in_blk >> 1)) & OPT_GRAIN_TILE_MASK;
            int8_t       *cp       = pc + lx0;
            uint32_t      k        = 0u;
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
            for (; k + 16u <= len; k += 16u) {
                uint8x16_t vy    = vld1q_u8(yp + k);
                uint8x8_t  idx_c = vshrn_n_u16(vpaddlq_u8(vy), 4);
                uint8x8_t  wc8   = vtbl4_u8(w_tbl, idx_c);
                int8x8_t   nc8   = vld1_s8(trow_c + ox_c_blk + (k >> 1));
                int16x8_t  p16   = vmulq_s16(vmovl_s8(nc8), vreinterpretq_s16_u16(vmovl_u8(wc8)));
                int8x8_t   dcb   = vqmovn_s16(vrshrq_n_s16(p16, 10));
                int8x8_t   dcr   = vqmovn_s16(vrshrq_n_s16(vnegq_s16(p16), 11));
                int8x8x2_t vc    = vld2_s8(cp + k);
                vc.val[0] = vqadd_s8(vc.val[0], dcb);
                vc.val[1] = vqadd_s8(vc.val[1], dcr);
                vst2_s8(cp + k, vc);
            }
#endif
            for (; k + 1u < len; k += 2u) {
                int32_t nc  = (int32_t)trow_c[ox_c_blk + (k >> 1)];
                int32_t wc  = (int32_t)w32[((uint32_t)yp[k] + (uint32_t)yp[k + 1u]) >> 4];
                int32_t p16 = nc * wc;
                int32_t dcb = (p16 + 512) >> 10;
                int32_t dcr = (-p16 + 1024) >> 11;
                int32_t cb  = (int32_t)cp[k]      + dcb;
                int32_t cr  = (int32_t)cp[k + 1u] + dcr;
                if (cb < -128) cb = -128; else if (cb > 127) cb = 127;
                if (cr < -128) cr = -128; else if (cr > 127) cr = 127;
                cp[k]      = (int8_t)cb;
                cp[k + 1u] = (int8_t)cr;
            }
        }

        /* Pass B: Luminance silver-halide grain (16 pixels/iter NEON vtbl4_u8) */
        uint32_t k = 0u;
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
        for (; k + 16u <= len; k += 16u) {
            int8x16_t vn;
            if (flip_x) {
                int8x16_t raw = vld1q_s8(trow + ((240u - ox_blk - k) & OPT_GRAIN_TILE_MASK));
                vn = vcombine_s8(vrev64_s8(vget_high_s8(raw)), vrev64_s8(vget_low_s8(raw)));
            } else {
                vn = vld1q_s8(trow + ox_blk + k);
            }
            uint8x16_t vy  = vld1q_u8(yp + k);
            uint8x16_t idx = vshrq_n_u8(vy, 3);
            uint8x8_t  wlo = vtbl4_u8(w_tbl, vget_low_u8(idx));
            uint8x8_t  whi = vtbl4_u8(w_tbl, vget_high_u8(idx));
            int16x8_t  dlo = vrshrq_n_s16(vmulq_s16(vmovl_s8(vget_low_s8(vn)),
                                                    vreinterpretq_s16_u16(vmovl_u8(wlo))), 8);
            int16x8_t  dhi = vrshrq_n_s16(vmulq_s16(vmovl_s8(vget_high_s8(vn)),
                                                    vreinterpretq_s16_u16(vmovl_u8(whi))), 8);
            uint8x8_t  olo = vqmovun_s16(vaddq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(vy))), dlo));
            uint8x8_t  ohi = vqmovun_s16(vaddq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_high_u8(vy))), dhi));
            vst1q_u8(yp + k, vcombine_u8(olo, ohi));
        }
#endif
        for (; k < len; ++k) {
            uint32_t u = (ox_blk + k) & OPT_GRAIN_TILE_MASK;
            if (flip_x) u = OPT_GRAIN_TILE_MASK - u;
            int32_t  n  = (int32_t)trow[u];
            uint32_t yv = yp[k];
            int32_t  o  = (int32_t)yv + ((n * (int32_t)w32[yv >> 3] + 128) >> 8);
            if (o < 0) o = 0; else if (o > 255) o = 255;
            yp[k] = (uint8_t)o;
        }

        lx0 += len;
    }
}

typedef struct OptGrainJob {
    const S1PhotoPass      *pass;
    const S1PhotoSlice     *sl;
    S1BakeBounce           *bounce;
    const S1OpticsGrainCtx *gc;
    uint32_t                chroma;
    uint32_t                seed;
} OptGrainJob;

static void opt_grain_chunk(void *ctx, uint32_t r0, uint32_t r1, uint32_t worker_idx) {
    const OptGrainJob  *j    = (const OptGrainJob *)ctx;
    const S1PhotoPass  *pass = j->pass;
    const S1PhotoSlice *sl   = j->sl;
    const uint32_t w  = pass->w;
    const uint32_t ys = sl->ys;
    const uint32_t cs = sl->cs;
    const int is_nv16 = pass->is_nv16 ? 1 : 0;
    S1BakeBounce *bb = j->bounce ? &j->bounce[(worker_idx < 3u) ? worker_idx : 0u] : 0;
    const int bounce_y = (bb && !pass->y_cached) ? 1 : 0;
    const int bounce_c = (bb && !pass->c_cached) ? 1 : 0;

    if (pass->y_cached) {
        for (uint32_t r = r0; r < r1; ++r)
            s1_bake_dcache_clean_inv_nodsb(sl->y_va + r * ys, pass->row_span);
    }
    if (j->chroma && pass->c_cached) {
        uint32_t cr0 = is_nv16 ? r0 : (r0 >> 1);
        uint32_t cr1 = is_nv16 ? r1 : ((r1 + 1u) >> 1);
        for (uint32_t cr = cr0; cr < cr1; ++cr)
            s1_bake_dcache_clean_inv_nodsb(sl->c_va + cr * cs, pass->row_span);
    }
    if (pass->y_cached || (j->chroma && pass->c_cached))
        s1_bake_dsb();

    for (uint32_t r = r0; r < r1; ++r) {
        uint32_t phys_y = sl->phys_row0 + r * sl->phys_step;
        uint8_t *y_dram = (uint8_t *)s1_bake_va(sl->y_va + r * ys);
        int do_c = (j->chroma && (is_nv16 || ((r & 1u) == 0u))) ? 1 : 0;
        int8_t *c_dram = do_c ? (int8_t *)s1_bake_va(sl->c_va + (is_nv16 ? r : (r >> 1)) * cs) : 0;

        for (uint32_t tx = 0u; tx < w; tx += S1_BAKE_BOUNCE_TILE_W) {
            uint32_t tw = w - tx;
            if (tw > S1_BAKE_BOUNCE_TILE_W) tw = S1_BAKE_BOUNCE_TILE_W;

            uint8_t *yp = y_dram + tx;
            int8_t  *cp = do_c ? (c_dram + tx) : 0;
            if (bounce_y) { s1_burst_copy(bb->y0, yp, tw); yp = bb->y0; }
            if (do_c && bounce_c) { s1_burst_copy((uint8_t *)bb->c, (const uint8_t *)cp, tw); cp = bb->c; }

            opt_grain_apply_tile(j->gc, yp, cp, tx, tw, phys_y, j->seed, do_c);

            if (bounce_y) s1_burst_copy(y_dram + tx, bb->y0, tw);
            if (do_c && bounce_c) s1_burst_copy((uint8_t *)(c_dram + tx), (const uint8_t *)bb->c, tw);
        }
    }

    if (pass->y_cached) {
        for (uint32_t r = r0; r < r1; ++r)
            s1_bake_dcache_clean_nodsb(sl->y_va + r * ys, pass->row_span);
    }
    if (j->chroma && pass->c_cached) {
        uint32_t cr0 = is_nv16 ? r0 : (r0 >> 1);
        uint32_t cr1 = is_nv16 ? r1 : ((r1 + 1u) >> 1);
        for (uint32_t cr = cr0; cr < cr1; ++cr)
            s1_bake_dcache_clean_nodsb(sl->c_va + cr * cs, pass->row_span);
    }
    if (pass->y_cached || (j->chroma && pass->c_cached))
        s1_bake_dsb();
}

static void s1_optics_apply_grain(S1SmpPool *smp, const S1SdkApi *api,
                                  S1PhotoPass *pass, S1OpticsHeap *hp,
                                  S1BakeBounce *bounce,
                                  const S1OpticsParams *p, uint32_t shot_seed, int single_core) {
    S1OpticsGrainCtx gc;
    if (!pass || !s1_optics_build_grain_ctx(&gc, hp, p, pass->w)) return;

    for (uint32_t s = 0u; s < pass->slice_count; ++s) {
        const S1PhotoSlice *sl = &pass->slices[s];
        if (sl->h == 0u) continue;
        OptGrainJob gj = {
            pass, sl, bounce, &gc, p->grain_chroma, shot_seed ^ (s * 0x9E3779B9u)
        };
        if (single_core || !smp || sl->h < 128u)
            opt_grain_chunk(&gj, 0u, sl->h, 0u);
        else
            s1_smp_pool_run(smp, api, sl->h, 16u, 128u, opt_grain_chunk, &gj);
    }
    pass->modified = 1u;
}

#endif /* S1_LUT_OPTICS_H */
