/* Lutista+ (DC-S1 V2.40 / MC892) Pure Fixed-Point Star Extractor & 3-Axis Rigid Motion Solver.
 *
 * 100% Zero-FPU (integer/64-bit fixed-point), zero-libc, stack <= 512 B.
 *
 * Verified DC-S1 V2.40 IBIS (0x004C5B98) Physical Coordinate Polarity (Real-HW Measured):
 *   In standard image pixel coordinates (u: 0..W-1 right, v: 0..H-1 down, 5.94 um/px @ 6000x4000):
 *     +X command -> stationary dot moves RIGHT (+u)  => to cancel star drift +du, tx = -du * 59.4 (0.1 um)
 *     +Y command -> stationary dot moves UP    (-v)  => to cancel star drift +dv, ty = +dv * 59.4 (0.1 um)
 *     +R command -> stationary arc rotates CCW       => to cancel star CW rot +dth, tr = +dth_cw (mdeg)
 */
#ifndef ASTRO_MATH_H
#define ASTRO_MATH_H

#include <stdint.h>

#define ASTRO_MAX_STARS             32u
#define ASTRO_SENS_W                6000
#define ASTRO_SENS_H                4000
#define ASTRO_PITCH_0P1UM_X10       594   /* 5.94 um/px = 59.4 in 0.1 um units (594 / 10) */

#define ASTRO_MIN_SHIFT_Q8          90    /* 0.35 px: rejects stationary hot pixels & ground foreground */
#define ASTRO_MAX_SHIFT_Q8          40960 /* 160.0 px: covers 14mm..300mm over 5..60s intervals */
#define ASTRO_RANSAC_TOL_Q8         1280  /* 5.0 px match tolerance (handles large polar field rotation over 20-30s) */
#define ASTRO_MIN_DT_MS             3000u
#define ASTRO_MAX_DT_MS             300000u
#define ASTRO_MAX_ROLL_MDEG_1000S   25000 /* Sanity cap: +/-25 mdeg/s (Earth max ~4.18 mdeg/s; allows indoor test) */

typedef struct {
    int32_t  u_q8;  /* Centered 6000px-normalized X in Q8 (-3000<<8 .. +3000<<8) */
    int32_t  v_q8;  /* Centered 4000px-normalized Y in Q8 (-2000<<8 .. +2000<<8) */
    uint32_t flux;  /* Background-subtracted integrated luma */
} AstroStar;

typedef struct {
    int32_t  valid;               /* 1 if solved */
    uint16_t inliers;             /* Coherently moving matched stars */
    uint16_t roll_valid;          /* 1 if 3-axis roll was solved reliably */
    int32_t  vx_0p1um_per_1000s;  /* IBIS X command rate (tx_0p1um = vx * t_ms / 1e6) */
    int32_t  vy_0p1um_per_1000s;  /* IBIS Y command rate (ty_0p1um = vy * t_ms / 1e6) */
    int32_t  vr_mdeg_per_1000s;   /* IBIS Roll command rate (tr_mdeg = vr * t_ms / 1e6) */
    uint32_t speed_0p01um_s;      /* Total translation speed in 0.01 um/s (e.g., 245 = 2.45 um/s) */
    uint32_t dt_ms;               /* Exact shutter-midpoint interval between Shot 1 and Shot 2 */
} AstroSolution;

/* Self-contained 64-bit signed division (zero libgcc / __aeabi_ldivmod dependency under -nostdlib) */
static uint64_t astro_udiv64(uint64_t n, uint64_t d) {
    if (d == 0u) return 0u;
    if (d > n) return 0u;
    uint64_t q = 0u, bit = 1u;
    while ((d < n) && ((d & ((uint64_t)1u << 63u)) == 0u)) {
        d <<= 1u;
        bit <<= 1u;
    }
    while (bit != 0u) {
        if (n >= d) {
            n -= d;
            q |= bit;
        }
        d >>= 1u;
        bit >>= 1u;
    }
    return q;
}

static int64_t astro_sdiv64(int64_t n, int64_t d) {
    if (d == 0) return 0;
    int neg = 0;
    uint64_t un, ud;
    if (n < 0) { neg = !neg; un = (uint64_t)(-(n + 1)) + 1u; } else { un = (uint64_t)n; }
    if (d < 0) { neg = !neg; ud = (uint64_t)(-(d + 1)) + 1u; } else { ud = (uint64_t)d; }
    uint64_t q = astro_udiv64(un, ud);
    return neg ? -(int64_t)q : (int64_t)q;
}

static uint32_t astro_isqrt64(uint64_t n) {
    uint64_t r = 0u;
    uint64_t bit = (uint64_t)1u << 62u;
    while (bit > n) bit >>= 2u;
    while (bit != 0u) {
        if (n >= r + bit) {
            n -= r + bit;
            r = (r >> 1u) + bit;
        } else {
            r >>= 1u;
        }
        bit >>= 2u;
    }
    return (uint32_t)r;
}

static inline uint8_t astro_rd_y(const uint8_t *y_base, uint32_t y_stride, uint32_t x, uint32_t y) {
    return y_base[y * y_stride + x];
}

/* Sort small byte array (<= 64 elements) via insertion sort for robust median/MAD */
static void astro_sort_u8(uint8_t *arr, uint32_t n) {
    for (uint32_t i = 1u; i < n; ++i) {
        uint8_t key = arr[i];
        int32_t j = (int32_t)i - 1;
        while (j >= 0 && arr[j] > key) {
            arr[j + 1] = arr[j];
            j--;
        }
        arr[j + 1] = key;
    }
}

/* Extract up to ASTRO_MAX_STARS bright point sources from a full luma plane.
 * Rejects single-pixel hot pixels (via 4-neighbor PSF check) and large extended blobs
 * (moon/streetlamps/clouds via outer ring check). Returns count [0..ASTRO_MAX_STARS]. */
static uint16_t astro_extract_stars_luma(const uint8_t *y_base, uint32_t w, uint32_t h,
                                         uint32_t y_stride, AstroStar out_stars[ASTRO_MAX_STARS]) {
    if (!y_base || !out_stars || w < 640u || h < 480u || y_stride < w)
        return 0u;

    uint32_t x0 = w / 10u;
    uint32_t x1 = w - x0;
    uint32_t y0 = h / 10u;
    uint32_t y1 = h - y0;

    /* 1. Sample 8x8 = 64 grid points across ROI for fast coarse pre-filter (25th percentile
     *    so dark ground silhouettes or bright horizon light-pollution gradients never blind
     *    star detection; exact contrast, hot-pixel, and blob rejection run locally per star!) */
    uint8_t samples[64];
    uint32_t ns = 0u;
    for (uint32_t gy = 0u; gy < 8u; ++gy) {
        uint32_t sy = y0 + ((y1 - y0) * (gy * 2u + 1u)) / 16u;
        for (uint32_t gx = 0u; gx < 8u; ++gx) {
            uint32_t sx = x0 + ((x1 - x0) * (gx * 2u + 1u)) / 16u;
            samples[ns++] = astro_rd_y(y_base, y_stride, sx, sy);
        }
    }
    astro_sort_u8(samples, ns);
    int32_t bg_p25 = (int32_t)samples[ns / 4u];
    int32_t thr_coarse = bg_p25 + 18;
    if (thr_coarse > 220) thr_coarse = 220;

    uint32_t step  = (w >= 4000u) ? 2u : 1u;
    uint32_t r_box = (w >= 4500u) ? 4u : 3u;
    uint32_t r_out = (w / 500u);
    if (r_out < 7u) r_out = 7u;
    uint32_t rd = (r_out * 7u) / 10u;
    uint32_t r_sep_q8 = (uint32_t)((20u * 256u)); /* 20 px separation in 6000px normalized coords */
    uint32_t margin = r_out + 2u;
    if (x0 < margin) x0 = margin;
    if (y0 < margin) y0 = margin;
    if (x1 + margin > w) x1 = w - margin;
    if (y1 + margin > h) y1 = h - margin;

    uint16_t count = 0u;
    for (uint32_t y = y0; y < y1; y += step) {
        const uint8_t *row = y_base + y * y_stride;
        for (uint32_t x = x0; x < x1; x += step) {
            uint8_t v = row[x];
            if ((int32_t)v < thr_coarse) continue;

            /* Fast L1-hot same-row local contrast pre-filter: skips uniform bright sky/clouds */
            uint8_t sl = row[x - r_out];
            uint8_t sr = row[x + r_out];
            int32_t side_min = (sl < sr) ? (int32_t)sl : (int32_t)sr;
            if ((int32_t)v < side_min + 16) continue;

            /* Refine local maximum in +/-step window */
            uint32_t px = x, py = y;
            uint8_t pv = v;
            for (int32_t dy = -(int32_t)step; dy <= (int32_t)step; ++dy) {
                const uint8_t *rr = y_base + (uint32_t)((int32_t)y + dy) * y_stride;
                for (int32_t dx = -(int32_t)step; dx <= (int32_t)step; ++dx) {
                    uint8_t tv = rr[(int32_t)x + dx];
                    if (tv > pv) {
                        pv = tv;
                        px = (uint32_t)((int32_t)x + dx);
                        py = (uint32_t)((int32_t)y + dy);
                    }
                }
            }
            if (px < margin || px + margin >= w || py < margin || py + margin >= h)
                continue;

            /* Verify true 5x5 local peak */
            int is_peak = 1;
            for (int32_t dy = -2; dy <= 2 && is_peak; ++dy) {
                const uint8_t *rr = y_base + (uint32_t)((int32_t)py + dy) * y_stride;
                for (int32_t dx = -2; dx <= 2; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    if (rr[(int32_t)px + dx] > pv) { is_peak = 0; break; }
                }
            }
            if (!is_peak) continue;

            /* Local outer-ring background & extended-blob rejection (immune to sky gradients & dark ground!) */
            uint8_t ring[8];
            ring[0] = astro_rd_y(y_base, y_stride, px + r_out, py);
            ring[1] = astro_rd_y(y_base, y_stride, px - r_out, py);
            ring[2] = astro_rd_y(y_base, y_stride, px, py + r_out);
            ring[3] = astro_rd_y(y_base, y_stride, px, py - r_out);
            ring[4] = astro_rd_y(y_base, y_stride, px + rd, py + rd);
            ring[5] = astro_rd_y(y_base, y_stride, px - rd, py + rd);
            ring[6] = astro_rd_y(y_base, y_stride, px + rd, py - rd);
            ring[7] = astro_rd_y(y_base, y_stride, px - rd, py - rd);
            astro_sort_u8(ring, 8u);
            int32_t ring_med = ((int32_t)ring[3] + (int32_t)ring[4]) / 2;
            int32_t contrast = (int32_t)pv - ring_med;
            if (contrast < 22) continue;

            /* Reject extended non-stellar blobs: if >= 2 of 8 ring pixels (ring[6]) are bright above ring_med */
            int32_t blob_delta = (contrast * 3) / 10;
            if (blob_delta < 12) blob_delta = 12;
            if ((int32_t)ring[6] >= ring_med + blob_delta) continue;

            /* Reject single-pixel hot pixels relative to local ring background */
            int32_t nbr_delta = contrast / 5;
            if (nbr_delta < 5) nbr_delta = 5;
            int32_t thr_nbr_loc = ring_med + nbr_delta;
            int nbr_hi = 0;
            if ((int32_t)astro_rd_y(y_base, y_stride, px - 1u, py) >= thr_nbr_loc) nbr_hi++;
            if ((int32_t)astro_rd_y(y_base, y_stride, px + 1u, py) >= thr_nbr_loc) nbr_hi++;
            if ((int32_t)astro_rd_y(y_base, y_stride, px, py - 1u) >= thr_nbr_loc) nbr_hi++;
            if ((int32_t)astro_rd_y(y_base, y_stride, px, py + 1u) >= thr_nbr_loc) nbr_hi++;
            if (nbr_hi < 2) continue;

            /* Local perimeter background */
            uint32_t bg_sum = 0u, bg_cnt = 0u;
            int32_t rb = (int32_t)r_box;
            for (int32_t d = -rb; d <= rb; ++d) {
                bg_sum += astro_rd_y(y_base, y_stride, (uint32_t)((int32_t)px + d), (uint32_t)((int32_t)py - rb));
                bg_sum += astro_rd_y(y_base, y_stride, (uint32_t)((int32_t)px + d), (uint32_t)((int32_t)py + rb));
                bg_cnt += 2u;
            }
            for (int32_t d = -rb + 1; d <= rb - 1; ++d) {
                bg_sum += astro_rd_y(y_base, y_stride, (uint32_t)((int32_t)px - rb), (uint32_t)((int32_t)py + d));
                bg_sum += astro_rd_y(y_base, y_stride, (uint32_t)((int32_t)px + rb), (uint32_t)((int32_t)py + d));
                bg_cnt += 2u;
            }
            int32_t bg_loc = (int32_t)(bg_sum / bg_cnt);

            /* Intensity-weighted sub-pixel Q8 centroid over inner (2*rb-1)x(2*rb-1) */
            int64_t sum_w = 0, sum_dx = 0, sum_dy = 0;
            for (int32_t dy = -rb + 1; dy <= rb - 1; ++dy) {
                const uint8_t *rr = y_base + (uint32_t)((int32_t)py + dy) * y_stride;
                for (int32_t dx = -rb + 1; dx <= rb - 1; ++dx) {
                    int32_t val = (int32_t)rr[(int32_t)px + dx] - bg_loc;
                    if (val > 0) {
                        sum_w  += val;
                        sum_dx += (int64_t)val * (int64_t)(dx << 8);
                        sum_dy += (int64_t)val * (int64_t)(dy << 8);
                    }
                }
            }
            if (sum_w <= 20) continue;

            int32_t cx_q8 = (int32_t)(px << 8) + (int32_t)astro_sdiv64(sum_dx, sum_w);
            int32_t cy_q8 = (int32_t)(py << 8) + (int32_t)astro_sdiv64(sum_dy, sum_w);

            /* Isotropic sensor-crop normalization to centered 5.94 um/px sensor Q8 coords:
             *   - 3:2 or wider (16:9 / 65:24, w*2 >= h*3): full 6000px sensor width -> scale = 6000 / w
             *   - narrower than 3:2 (4:3 / 1:1, w*2 < h*3): full 4000px sensor height -> scale = 4000 / h
             * Keep numerator positive before centering so integer division truncates uniformly across
             * all four quadrants (no sign-flip step at image centerlines; bit-exact with 3:2). */
            int64_t sc_num = (w * 2u >= h * 3u) ? (int64_t)ASTRO_SENS_W : (int64_t)ASTRO_SENS_H;
            int64_t sc_den = (w * 2u >= h * 3u) ? (int64_t)w            : (int64_t)h;
            int32_t u_q8 = (int32_t)astro_sdiv64((int64_t)cx_q8 * sc_num, sc_den)
                         - (int32_t)astro_sdiv64((int64_t)(w << 7) * sc_num, sc_den);
            int32_t v_q8 = (int32_t)astro_sdiv64((int64_t)cy_q8 * sc_num, sc_den)
                         - (int32_t)astro_sdiv64((int64_t)(h << 7) * sc_num, sc_den);
            uint32_t flux = (uint32_t)sum_w;

            /* Merge/dedup with existing stars within r_sep_q8 */
            int merged = 0;
            for (uint16_t k = 0u; k < count; ++k) {
                int32_t du = u_q8 - out_stars[k].u_q8;
                int32_t dv = v_q8 - out_stars[k].v_q8;
                if (du < 0) du = -du;
                if (dv < 0) dv = -dv;
                if ((uint32_t)du < r_sep_q8 && (uint32_t)dv < r_sep_q8) {
                    if (flux > out_stars[k].flux) {
                        out_stars[k].u_q8 = u_q8;
                        out_stars[k].v_q8 = v_q8;
                        out_stars[k].flux = flux;
                    }
                    merged = 1;
                    break;
                }
            }
            if (merged) continue;

            if (count < ASTRO_MAX_STARS) {
                out_stars[count].u_q8 = u_q8;
                out_stars[count].v_q8 = v_q8;
                out_stars[count].flux = flux;
                count++;
            } else {
                /* Replace weakest star if brighter */
                uint16_t min_i = 0u;
                for (uint16_t k = 1u; k < count; ++k) {
                    if (out_stars[k].flux < out_stars[min_i].flux) min_i = k;
                }
                if (flux > out_stars[min_i].flux) {
                    out_stars[min_i].u_q8 = u_q8;
                    out_stars[min_i].v_q8 = v_q8;
                    out_stars[min_i].flux = flux;
                }
            }
        }
    }
    return count;
}

/* Solve 3-axis IBIS velocity commands from two star lists separated by exact dt_ms.
 * Uses RANSAC translation consensus + closed-form 2D Procrustes rigid least squares. */
static int astro_solve_rigid_motion(const AstroStar *s1, uint16_t n1,
                                    const AstroStar *s2, uint16_t n2,
                                    uint32_t dt_ms, AstroSolution *out) {
    if (!out) return 0;
    out->valid = 0;
    out->inliers = 0u;
    out->roll_valid = 0u;
    out->vx_0p1um_per_1000s = 0;
    out->vy_0p1um_per_1000s = 0;
    out->vr_mdeg_per_1000s = 0;
    out->speed_0p01um_s = 0u;
    out->dt_ms = dt_ms;

    if (!s1 || !s2 || n1 < 2u || n2 < 2u || dt_ms < ASTRO_MIN_DT_MS || dt_ms > ASTRO_MAX_DT_MS)
        return 0;

    int64_t min_d2 = (int64_t)ASTRO_MIN_SHIFT_Q8 * (int64_t)ASTRO_MIN_SHIFT_Q8;
    int64_t max_d2 = (int64_t)ASTRO_MAX_SHIFT_Q8 * (int64_t)ASTRO_MAX_SHIFT_Q8;
    int64_t tol_d2 = (int64_t)ASTRO_RANSAC_TOL_Q8 * (int64_t)ASTRO_RANSAC_TOL_Q8;

    uint16_t best_cnt = 0u;
    int64_t  best_err = 0x7FFFFFFFFFFFFFFFLL;
    int32_t  best_du = 0, best_dv = 0;

    /* Stage A: RANSAC translation consensus (rejects hot pixels & stationary ground objects) */
    for (uint16_t i = 0u; i < n1; ++i) {
        for (uint16_t j = 0u; j < n2; ++j) {
            int32_t du0 = s2[j].u_q8 - s1[i].u_q8;
            int32_t dv0 = s2[j].v_q8 - s1[i].v_q8;
            int64_t d2  = (int64_t)du0 * (int64_t)du0 + (int64_t)dv0 * (int64_t)dv0;
            if (d2 < min_d2 || d2 > max_d2) continue;

            uint16_t cnt = 0u;
            int64_t  err_sum = 0;
            uint32_t used2 = 0u;
            for (uint16_t k = 0u; k < n1; ++k) {
                int32_t pu = s1[k].u_q8 + du0;
                int32_t pv = s1[k].v_q8 + dv0;
                int32_t best_m = -1;
                int64_t best_m_d2 = tol_d2 + 1;
                for (uint16_t m = 0u; m < n2; ++m) {
                    if ((used2 & (1u << m)) != 0u) continue;
                    int32_t eu = s2[m].u_q8 - pu;
                    int32_t ev = s2[m].v_q8 - pv;
                    int64_t ed2 = (int64_t)eu * (int64_t)eu + (int64_t)ev * (int64_t)ev;
                    if (ed2 < best_m_d2) {
                        best_m_d2 = ed2;
                        best_m = (int32_t)m;
                    }
                }
                if (best_m >= 0) {
                    used2 |= (1u << (uint32_t)best_m);
                    cnt++;
                    err_sum += best_m_d2;
                }
            }
            if (cnt > best_cnt || (cnt == best_cnt && err_sum < best_err)) {
                best_cnt = cnt;
                best_err = err_sum;
                best_du  = du0;
                best_dv  = dv0;
            }
        }
    }

    if (best_cnt < 2u) return 0;

    /* Collect final matched inlier pairs */
    uint8_t  match_j[ASTRO_MAX_STARS];
    uint16_t match_i[ASTRO_MAX_STARS];
    uint16_t n_in = 0u;
    uint32_t used2 = 0u;
    int64_t  sum_u1 = 0, sum_v1 = 0, sum_u2 = 0, sum_v2 = 0;

    for (uint16_t k = 0u; k < n1; ++k) {
        int32_t pu = s1[k].u_q8 + best_du;
        int32_t pv = s1[k].v_q8 + best_dv;
        int32_t best_m = -1;
        int64_t best_m_d2 = tol_d2 + 1;
        for (uint16_t m = 0u; m < n2; ++m) {
            if ((used2 & (1u << m)) != 0u) continue;
            int32_t eu = s2[m].u_q8 - pu;
            int32_t ev = s2[m].v_q8 - pv;
            int64_t ed2 = (int64_t)eu * (int64_t)eu + (int64_t)ev * (int64_t)ev;
            if (ed2 < best_m_d2) {
                best_m_d2 = ed2;
                best_m = (int32_t)m;
            }
        }
        if (best_m >= 0) {
            used2 |= (1u << (uint32_t)best_m);
            match_i[n_in] = k;
            match_j[n_in] = (uint8_t)best_m;
            sum_u1 += s1[k].u_q8;
            sum_v1 += s1[k].v_q8;
            sum_u2 += s2[best_m].u_q8;
            sum_v2 += s2[best_m].v_q8;
            n_in++;
        }
    }
    if (n_in < 2u) return 0;

    /* Stage B: Closed-form 2D Procrustes rotation (CW positive in image u-right, v-down)
     * plus 1 rigid-transform re-match pass so extreme-corner stars under large polar field
     * rotation (e.g. near Polaris over 20-30s) are recovered cleanly across the entire frame! */
    int64_t dth_cw_mdeg_x1000 = 0; /* 0.001 mdeg = 1e-6 deg precision */
    uint16_t roll_ok = 0u;
    int64_t du_center_q8 = 0, dv_center_q8 = 0;

    for (int pass = 0; pass < 2; ++pass) {
        int32_t mu1 = (int32_t)astro_sdiv64(sum_u1, (int64_t)n_in);
        int32_t mv1 = (int32_t)astro_sdiv64(sum_v1, (int64_t)n_in);
        int32_t mu2 = (int32_t)astro_sdiv64(sum_u2, (int64_t)n_in);
        int32_t mv2 = (int32_t)astro_sdiv64(sum_v2, (int64_t)n_in);

        int64_t num = 0, den = 0;
        for (uint16_t k = 0u; k < n_in; ++k) {
            int64_t px = (int64_t)(s1[match_i[k]].u_q8 - mu1) >> 4; /* Q4: +/-48000 */
            int64_t py = (int64_t)(s1[match_i[k]].v_q8 - mv1) >> 4;
            int64_t qx = (int64_t)(s2[match_j[k]].u_q8 - mu2) >> 4;
            int64_t qy = (int64_t)(s2[match_j[k]].v_q8 - mv2) >> 4;
            num += (px * qy - py * qx);
            den += (px * px + py * py);
        }

        dth_cw_mdeg_x1000 = 0;
        roll_ok = 0u;
        int64_t min_den = (int64_t)n_in * (int64_t)(400 * 16) * (int64_t)(400 * 16);
        if (n_in >= 3u && den >= min_den) {
            /* 1 rad = 57,295.7795 mdeg -> * 57295780 yields 0.001 mdeg */
            int64_t cand_x1000 = astro_sdiv64(num * 57295780LL, den);
            int64_t rate_mdeg_1000s = astro_sdiv64(cand_x1000 * 1000LL, (int64_t)dt_ms);
            if (rate_mdeg_1000s >= -ASTRO_MAX_ROLL_MDEG_1000S &&
                rate_mdeg_1000s <=  ASTRO_MAX_ROLL_MDEG_1000S) {
                dth_cw_mdeg_x1000 = cand_x1000;
                roll_ok = 1u;
            }
        }

        /* Frame-center translation (compensating centroid offset under CW rotation) */
        du_center_q8 = (int64_t)(mu2 - mu1) + astro_sdiv64((int64_t)mv1 * dth_cw_mdeg_x1000, 57295780LL);
        dv_center_q8 = (int64_t)(mv2 - mv1) - astro_sdiv64((int64_t)mu1 * dth_cw_mdeg_x1000, 57295780LL);

        if (pass != 0 || !roll_ok) break;

        /* Re-match all stars using solved rigid (du_center, dv_center, dth) within 2.5 px */
        uint8_t  rm_j[ASTRO_MAX_STARS];
        uint16_t rm_i[ASTRO_MAX_STARS];
        uint16_t rn = 0u;
        uint32_t rused2 = 0u;
        int64_t  rsu1 = 0, rsv1 = 0, rsu2 = 0, rsv2 = 0;
        const int64_t rtol_d2 = (int64_t)(640LL * 640LL); /* 2.5 px rigid residual tolerance */

        for (uint16_t k = 0u; k < n1; ++k) {
            int32_t pu = s1[k].u_q8 + (int32_t)du_center_q8 -
                         (int32_t)astro_sdiv64((int64_t)s1[k].v_q8 * dth_cw_mdeg_x1000, 57295780LL);
            int32_t pv = s1[k].v_q8 + (int32_t)dv_center_q8 +
                         (int32_t)astro_sdiv64((int64_t)s1[k].u_q8 * dth_cw_mdeg_x1000, 57295780LL);
            int32_t best_m = -1;
            int64_t best_m_d2 = rtol_d2 + 1;
            for (uint16_t m = 0u; m < n2; ++m) {
                if ((rused2 & (1u << m)) != 0u) continue;
                int32_t eu = s2[m].u_q8 - pu;
                int32_t ev = s2[m].v_q8 - pv;
                int64_t ed2 = (int64_t)eu * (int64_t)eu + (int64_t)ev * (int64_t)ev;
                if (ed2 < best_m_d2) {
                    best_m_d2 = ed2;
                    best_m = (int32_t)m;
                }
            }
            if (best_m >= 0) {
                rused2 |= (1u << (uint32_t)best_m);
                rm_i[rn] = k;
                rm_j[rn] = (uint8_t)best_m;
                rsu1 += s1[k].u_q8;
                rsv1 += s1[k].v_q8;
                rsu2 += s2[best_m].u_q8;
                rsv2 += s2[best_m].v_q8;
                rn++;
            }
        }
        if (rn <= n_in) break;
        for (uint16_t k = 0u; k < rn; ++k) {
            match_i[k] = rm_i[k];
            match_j[k] = rm_j[k];
        }
        n_in   = rn;
        sum_u1 = rsu1; sum_v1 = rsv1; sum_u2 = rsu2; sum_v2 = rsv2;
    }

    /* Stage C: Physical IBIS Command Rates (verified real-HW signs: X=-1, Y=+1, Roll=+1)
     * 1 px = 5.94 um = 59.4 in 0.1 um units -> (q8 * 594 * 100) / 256 = 0.0001 um */
    int64_t du_0p1um_x1000 = astro_sdiv64(du_center_q8 * (int64_t)(ASTRO_PITCH_0P1UM_X10 * 100), 256LL);
    int64_t dv_0p1um_x1000 = astro_sdiv64(dv_center_q8 * (int64_t)(ASTRO_PITCH_0P1UM_X10 * 100), 256LL);

    int64_t vx_rate = -astro_sdiv64(du_0p1um_x1000 * 1000LL, (int64_t)dt_ms);
    int64_t vy_rate = +astro_sdiv64(dv_0p1um_x1000 * 1000LL, (int64_t)dt_ms);
    int64_t vr_rate = +astro_sdiv64(dth_cw_mdeg_x1000 * 1000LL, (int64_t)dt_ms);

    /* Total translation speed in 0.01 um/s: hypot(vx_rate, vy_rate) / 100 */
    uint64_t spd2 = (uint64_t)(vx_rate * vx_rate) + (uint64_t)(vy_rate * vy_rate);
    uint32_t spd_0p01um_s = astro_isqrt64(spd2) / 100u;

    /* Reject nonsensical hyper-speeds (> 80 um/s, >1000mm telephoto equivalent) */
    if (spd_0p01um_s > 8000u) return 0;

    out->inliers             = n_in;
    out->roll_valid          = roll_ok;
    out->vx_0p1um_per_1000s  = (int32_t)vx_rate;
    out->vy_0p1um_per_1000s  = (int32_t)vy_rate;
    out->vr_mdeg_per_1000s   = (int32_t)vr_rate;
    out->speed_0p01um_s      = spd_0p01um_s;
    out->dt_ms               = dt_ms;
    out->valid               = 1; /* Publish last for cross-core SMP visibility */
    return 1;
}

#endif /* ASTRO_MATH_H */
