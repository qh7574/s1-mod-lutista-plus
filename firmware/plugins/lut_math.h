/* Lutista+ (DC-S1 V2.40) Pure-Integer 3D LUT Math & Dual-LUT Pre-Composition Engine.
 *
 * 100% Zero-FPU (compiles cleanly with -mfloat-abi=soft and on x86 host tests):
 *   - S1L1 binary container format (64B header + 9^3 0xBEEF + 17^3 or 33^3 Direct-YCbCr)
 *   - Exact tetrahedral interpolation in Q8 (16-bit intermediate precision) so
 *     Dual-LUT composition (LUT1 -> LUT2) avoids 8-bit double-quantization loss
 *   - Hardware-verified 9^3 6-bit RGB 8-octant 0xBEEF v1 generator derived from
 *     the high-precision composite Direct-YCbCr table (eliminates 6-bit + 6-bit banding!)
 */
#ifndef S1_LUT_MATH_H
#define S1_LUT_MATH_H

#include <stdint.h>

/* S1L1 container constants (matches S5L1 layout with S1L1 magic) */
#define S1L_MAGIC              0x314C3153u /* "S1L1" */
#define S1L_VERSION            1u
#define S1L_FLAG_BEEF9         0x01u
#define S1L_FLAG_YCBCR17       0x02u
#define S1L_FLAG_YCBCR33       0x04u
#define S1L_HEADER_SIZE        64u
#define S1L_BEEF9_WORDS        1472u               /* 2,944 B */
#define S1L_BEEF9_BYTES        (S1L_BEEF9_WORDS * 2u)
#define S1L_YCBCR17_NODES      (17u * 17u * 17u)   /* 4,913  (19,652 B) */
#define S1L_YCBCR33_NODES      (33u * 33u * 33u)   /* 35,937 (143,748 B) */
#define S1L17_TOTAL_SIZE       (S1L_HEADER_SIZE + S1L_BEEF9_BYTES + S1L_YCBCR17_NODES * 4u)
#define S1L33_TOTAL_SIZE       (S1L_HEADER_SIZE + S1L_BEEF9_BYTES + S1L_YCBCR33_NODES * 4u)
#define S1L_CACHE_MAGIC        0x48434143u         /* "CACH" in reserved[0..19] */
#define S1L_HDR_STYLE_IDX      23u                 /* reserved[23] = S1StyleId */

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t flags;
    uint32_t crc32;
    char     title[24];
    uint8_t  reserved[24];
} S1LHeader;

typedef struct {
    uint32_t magic;    /* S1L_CACHE_MAGIC */
    uint32_t src_size;
    uint32_t head_crc;
    uint32_t tail_crc;
    uint32_t src_grid;
} S1LCacheMeta;

static inline uint8_t s1_clamp_u8(int32_t v) {
    if (v < 0) return 0u;
    if (v > 255) return 255u;
    return (uint8_t)v;
}

static inline int32_t s1_clamp_q8(int32_t v) {
    if (v < 0) return 0;
    if (v > (255 << 8)) return (255 << 8);
    return v;
}

/* Compute exact AVIO 0xBEEF v1 8-octant slot index for (ri, gi, bi) in 0..8.
 * Verified 729/729 bit-exact against DC-S1 V2.40 03_program.bin @ 0x00166000 / 0x00186000
 * and octant-size table @ 0x00B74548 ({125, 100, 100, 80, 100, 80, 80, 64})!
 *
 * Layout inside each octant (oct = (go << 2) | (bo << 1) | ro):
 *   1. Core 4x4x4 (rx<4, gx<4, bx<4): gx*16 + bx*4 + rx  (slots 0..63)
 *   2. Boundary faces (gx==4, bx==4, rx==4) when corresponding parity is even (0)
 *   3. Boundary edges (gb, gr, br) when both parities are even
 *   4. Corner (8,8,8) at slot 124 of octant 0 */
static inline uint32_t s1_beef9_slot_off(uint32_t ri, uint32_t gi, uint32_t bi) {
    static const uint16_t k_oct_base[8] = { 0u, 125u, 225u, 325u, 405u, 505u, 585u, 665u };
    uint32_t ro = ri & 1u, go = gi & 1u, bo = bi & 1u;
    uint32_t oct  = (go << 2) | (bo << 1) | ro;
    uint32_t rx   = ri >> 1, gx = gi >> 1, bx = bi >> 1;
    uint32_t base = (uint32_t)k_oct_base[oct];

    if (rx < 4u && gx < 4u && bx < 4u)
        return base + gx * 16u + bx * 4u + rx;

    uint32_t off = 64u;
    if (go == 0u) {
        if (gx == 4u && rx < 4u && bx < 4u) return base + off + bx * 4u + rx;
        off += 16u;
    }
    if (bo == 0u) {
        if (bx == 4u && rx < 4u && gx < 4u) return base + off + gx * 4u + rx;
        off += 16u;
    }
    if (ro == 0u) {
        if (rx == 4u && gx < 4u && bx < 4u) return base + off + gx * 4u + bx;
        off += 16u;
    }
    if (go == 0u && bo == 0u) {
        if (gx == 4u && bx == 4u && rx < 4u) return base + off + rx;
        off += 4u;
    }
    if (go == 0u && ro == 0u) {
        if (gx == 4u && rx == 4u && bx < 4u) return base + off + bx;
        off += 4u;
    }
    if (bo == 0u && ro == 0u) {
        if (bx == 4u && rx == 4u && gx < 4u) return base + off + gx;
        off += 4u;
    }
    return base + off; /* Corner (8,8,8) -> 124 */
}

/* Map Q8 channel value [0 .. 255<<8] onto Direct-YCbCr grid nodes (0, 16..240, 255 for 17^3;
 * 0, 8..248, 255 for 33^3) so neutral 128 lands EXACTLY on node 8/16 and 0..255 is 0-LSB exact! */
static inline void s1_lut_axis_q8(int32_t v_q8, uint32_t grid, uint32_t *out_i, uint32_t *out_f) {
    uint32_t v = (uint32_t)s1_clamp_q8(v_q8);
    uint32_t sh = (grid == 33u) ? 3u : 4u;
    uint32_t gm1 = grid - 1u;
    uint32_t last_lo = ((gm1 - 1u) << sh) << 8; /* 240<<8 (17^3) or 248<<8 (33^3) */
    if (v < last_lo) {
        uint32_t sc = v >> sh;
        *out_i = sc >> 8;
        *out_f = sc & 0xFFu;
    } else {
        uint32_t span = (grid == 33u) ? 7u : 15u;
        uint32_t f = ((v - last_lo) + (span >> 1)) / span;
        if (f > 256u) f = 256u;
        *out_i = gm1 - 1u;
        *out_f = f;
    }
}

/* High-precision Q8 tetrahedral evaluation of a Direct-YCbCr 17^3 or 33^3 table.
 * Input:  y_q8, cb_q8, cr_q8 in [0 .. 255<<8].
 * Output: *out_y_q8, *out_cb_q8, *out_cr_q8 in [0 .. 255<<8]. */
static inline void s1_lut_eval_tetra_q8(const uint32_t *tbl, uint32_t grid,
                                        int32_t y_q8, int32_t cb_q8, int32_t cr_q8,
                                        int32_t *out_y, int32_t *out_cb, int32_t *out_cr) {
    uint32_t yi, fy, cbi, fcb, cri, fcr;
    s1_lut_axis_q8(y_q8,  grid, &yi,  &fy);
    s1_lut_axis_q8(cb_q8, grid, &cbi, &fcb);
    s1_lut_axis_q8(cr_q8, grid, &cri, &fcr);

    uint32_t s_cb = grid;
    uint32_t s_cr = grid * grid;
    uint32_t base = cri * s_cr + cbi * s_cb + yi;

    uint32_t v0 = tbl[base];
    uint32_t v3 = tbl[base + s_cr + s_cb + 1u];
    uint32_t v1, v2;
    uint32_t w1, w2, w3;

    if (fy >= fcb) {
        if (fcb >= fcr) {
            v1 = tbl[base + 1u];
            v2 = tbl[base + s_cb + 1u];
            w1 = fy; w2 = fcb; w3 = fcr;
        } else if (fy >= fcr) {
            v1 = tbl[base + 1u];
            v2 = tbl[base + s_cr + 1u];
            w1 = fy; w2 = fcr; w3 = fcb;
        } else {
            v1 = tbl[base + s_cr];
            v2 = tbl[base + s_cr + 1u];
            w1 = fcr; w2 = fy; w3 = fcb;
        }
    } else {
        if (fcr > fcb) {
            v1 = tbl[base + s_cr];
            v2 = tbl[base + s_cr + s_cb];
            w1 = fcr; w2 = fcb; w3 = fy;
        } else if (fcr > fy) {
            v1 = tbl[base + s_cb];
            v2 = tbl[base + s_cr + s_cb];
            w1 = fcb; w2 = fcr; w3 = fy;
        } else {
            v1 = tbl[base + s_cb];
            v2 = tbl[base + s_cb + 1u];
            w1 = fcb; w2 = fy; w3 = fcr;
        }
    }

    uint32_t k0 = 256u - w1;
    uint32_t k1 = w1 - w2;
    uint32_t k2 = w2 - w3;
    uint32_t k3 = w3;

    /* Result naturally has 8 fractional bits (sum(k) == 256)! */
    *out_y  = (int32_t)((v0 & 0xFFu) * k0 + (v1 & 0xFFu) * k1 +
                        (v2 & 0xFFu) * k2 + (v3 & 0xFFu) * k3);
    *out_cb = (int32_t)(((v0 >> 8) & 0xFFu) * k0 + ((v1 >> 8) & 0xFFu) * k1 +
                        ((v2 >> 8) & 0xFFu) * k2 + ((v3 >> 8) & 0xFFu) * k3);
    *out_cr = (int32_t)(((v0 >> 16) & 0xFFu) * k0 + ((v1 >> 16) & 0xFFu) * k1 +
                        ((v2 >> 16) & 0xFFu) * k2 + ((v3 >> 16) & 0xFFu) * k3);
}

/* Fill an exact identity Direct-YCbCr table of size grid^3 (17 or 33). */
static inline void s1_lut_fill_identity(uint32_t *out_tbl, uint32_t grid) {
    uint32_t sh = (grid == 33u) ? 3u : 4u;
    uint32_t idx = 0u;
    for (uint32_t cr_i = 0u; cr_i < grid; ++cr_i) {
        uint32_t id_cr = (cr_i == grid - 1u) ? 255u : (cr_i << sh);
        for (uint32_t cb_i = 0u; cb_i < grid; ++cb_i) {
            uint32_t id_cb = (cb_i == grid - 1u) ? 255u : (cb_i << sh);
            for (uint32_t y_i = 0u; y_i < grid; ++y_i) {
                uint32_t id_y = (y_i == grid - 1u) ? 255u : (y_i << sh);
                out_tbl[idx++] = id_y | (id_cb << 8) | (id_cr << 16);
            }
        }
    }
}

/* Build AVIO 9^3 6-bit RGB 0xBEEF v1 table from any 17^3 or 33^3 Direct-YCbCr table.
 * Uses BT.601 Full-Range RGB <-> YCbCr matching Panasonic's photo pipeline. */
static inline void s1_lut_build_beef9_from_ycbcr(const uint32_t *ycbcr_tbl, uint32_t grid,
                                                 uint16_t out_beef9[S1L_BEEF9_WORDS]) {
    for (uint32_t i = 0u; i < S1L_BEEF9_WORDS; ++i)
        out_beef9[i] = 0u;

    for (uint32_t bi = 0u; bi < 9u; ++bi) {
        int32_t b = (int32_t)((bi == 8u) ? 255u : (bi * 32u));
        for (uint32_t gi = 0u; gi < 9u; ++gi) {
            int32_t g = (int32_t)((gi == 8u) ? 255u : (gi * 32u));
            for (uint32_t ri = 0u; ri < 9u; ++ri) {
                int32_t r = (int32_t)((ri == 8u) ? 255u : (ri * 32u));

                /* BT.601 Full-Range RGB -> YCbCr (Q8) */
                int32_t y_q8  =  77 * r + 150 * g +  29 * b;
                int32_t cb_q8 = -43 * r -  85 * g + 128 * b + (128 << 8);
                int32_t cr_q8 = 128 * r - 107 * g -  21 * b + (128 << 8);

                int32_t oy_q8, ocb_q8, ocr_q8;
                s1_lut_eval_tetra_q8(ycbcr_tbl, grid, y_q8, cb_q8, cr_q8,
                                     &oy_q8, &ocb_q8, &ocr_q8);

                int32_t yo  = (oy_q8  + 128) >> 8;
                int32_t cbo = ((ocb_q8 + 128) >> 8) - 128;
                int32_t cro = ((ocr_q8 + 128) >> 8) - 128;

                uint32_t ro = s1_clamp_u8(yo + ((359 * cro + 128) >> 8));
                uint32_t go = s1_clamp_u8(yo - ((88 * cbo + 183 * cro + 128) >> 8));
                uint32_t bo = s1_clamp_u8(yo + ((454 * cbo + 128) >> 8));

                uint32_t r6 = (ro * 63u + 127u) / 255u;
                uint32_t g6 = (go * 63u + 127u) / 255u;
                uint32_t b6 = (bo * 63u + 127u) / 255u;

                uint32_t slot = s1_beef9_slot_off(ri, gi, bi);
                out_beef9[2u + slot * 2u]      = (uint16_t)((r6 & 0x3Fu) | ((b6 & 0x3Fu) << 6) | ((g6 & 0x0Fu) << 12));
                out_beef9[2u + slot * 2u + 1u] = (uint16_t)((g6 >> 4) & 0x03u);
            }
        }
    }
    out_beef9[0] = 0xBEEFu;
    out_beef9[1] = 1u;
}

/* Compose Dual LUT (LUT1 @ pct1 -> LUT2 @ pct2) in Q8 intermediate precision
 * into a single Direct-YCbCr table + optional simultaneous 17^3 sub-grid + 9^3 0xBEEF Live View.
 *   - max_out_grid: 17 (17^3 Fast, exact 2x even-node extract from 33^3 cache -> zero SD rebuild!)
 *                or 33 (33^3 Fine when either source is 33^3; also populates out_ycbcr17 & out_y17
 *                   so preview/thumbnail passes can run L1-hot 17^3 automatically!).
 * Either lut1 or lut2 may be NULL (or have pct == 0).
 * Returns out_grid (17 or 33) and sets *out_is_mono. */
static inline uint32_t s1_lut_compose_dual_ex(
    const uint32_t *lut1, uint32_t grid1, int32_t pct1,
    const uint32_t *lut2, uint32_t grid2, int32_t pct2,
    uint32_t max_out_grid,
    uint32_t *out_ycbcr, uint32_t *out_ycbcr17, uint8_t *out_y17,
    uint16_t out_beef9[S1L_BEEF9_WORDS], uint8_t *out_is_mono)
{
    int use1 = (lut1 != 0 && (grid1 == 17u || grid1 == 33u) && pct1 > 0);
    int use2 = (lut2 != 0 && (grid2 == 17u || grid2 == 33u) && pct2 > 0);
    if (pct1 > 100) pct1 = 100;
    if (pct2 > 100) pct2 = 100;

    uint32_t nat_grid = ((use1 && grid1 == 33u) || (use2 && grid2 == 33u)) ? 33u : 17u;
    uint32_t out_grid = (max_out_grid == 17u) ? 17u : nat_grid;
    uint32_t sh = (out_grid == 33u) ? 3u : 4u;
    uint32_t a1 = (uint32_t)((pct1 * 256 + 50) / 100);
    uint32_t a2 = (uint32_t)((pct2 * 256 + 50) / 100);

    int is_mono = 1;
    uint32_t idx = 0u;

    for (uint32_t cr_i = 0u; cr_i < out_grid; ++cr_i) {
        int32_t id_cr = (int32_t)((cr_i == out_grid - 1u) ? 255u : (cr_i << sh));
        for (uint32_t cb_i = 0u; cb_i < out_grid; ++cb_i) {
            int32_t id_cb = (int32_t)((cb_i == out_grid - 1u) ? 255u : (cb_i << sh));
            for (uint32_t y_i = 0u; y_i < out_grid; ++y_i) {
                int32_t id_y = (int32_t)((y_i == out_grid - 1u) ? 255u : (y_i << sh));

                int32_t cy = id_y  << 8;
                int32_t cc = id_cb << 8;
                int32_t cr = id_cr << 8;

                if (use1) {
                    int32_t ty, tc, tr;
                    if (grid1 == out_grid) {
                        uint32_t raw = lut1[idx];
                        ty = (int32_t)(raw & 0xFFu) << 8;
                        tc = (int32_t)((raw >> 8) & 0xFFu) << 8;
                        tr = (int32_t)((raw >> 16) & 0xFFu) << 8;
                    } else if (out_grid == 17u && grid1 == 33u) {
                        /* Exact 2x subset: 17^3 nodes (0,16..240,255) == even nodes of 33^3! */
                        uint32_t raw = lut1[(cr_i << 1) * 1089u + (cb_i << 1) * 33u + (y_i << 1)];
                        ty = (int32_t)(raw & 0xFFu) << 8;
                        tc = (int32_t)((raw >> 8) & 0xFFu) << 8;
                        tr = (int32_t)((raw >> 16) & 0xFFu) << 8;
                    } else {
                        s1_lut_eval_tetra_q8(lut1, grid1, cy, cc, cr, &ty, &tc, &tr);
                    }
                    if (a1 == 256u) {
                        cy = ty; cc = tc; cr = tr;
                    } else {
                        cy = cy + (((ty - cy) * (int32_t)a1 + 128) >> 8);
                        cc = cc + (((tc - cc) * (int32_t)a1 + 128) >> 8);
                        cr = cr + (((tr - cr) * (int32_t)a1 + 128) >> 8);
                    }
                }

                if (use2) {
                    int32_t ty, tc, tr;
                    if (!use1 && grid2 == out_grid) {
                        uint32_t raw = lut2[idx];
                        ty = (int32_t)(raw & 0xFFu) << 8;
                        tc = (int32_t)((raw >> 8) & 0xFFu) << 8;
                        tr = (int32_t)((raw >> 16) & 0xFFu) << 8;
                    } else if (!use1 && out_grid == 17u && grid2 == 33u) {
                        uint32_t raw = lut2[(cr_i << 1) * 1089u + (cb_i << 1) * 33u + (y_i << 1)];
                        ty = (int32_t)(raw & 0xFFu) << 8;
                        tc = (int32_t)((raw >> 8) & 0xFFu) << 8;
                        tr = (int32_t)((raw >> 16) & 0xFFu) << 8;
                    } else {
                        s1_lut_eval_tetra_q8(lut2, grid2, cy, cc, cr, &ty, &tc, &tr);
                    }
                    if (a2 == 256u) {
                        cy = ty; cc = tc; cr = tr;
                    } else {
                        cy = cy + (((ty - cy) * (int32_t)a2 + 128) >> 8);
                        cc = cc + (((tc - cc) * (int32_t)a2 + 128) >> 8);
                        cr = cr + (((tr - cr) * (int32_t)a2 + 128) >> 8);
                    }
                }

                uint32_t oy = s1_clamp_u8((cy + 128) >> 8);
                uint32_t oc = s1_clamp_u8((cc + 128) >> 8);
                uint32_t or_ = s1_clamp_u8((cr + 128) >> 8);
                uint32_t packed = oy | (oc << 8) | (or_ << 16);
                if ((packed & 0x00FFFF00u) != 0x00808000u)
                    is_mono = 0;
                out_ycbcr[idx] = packed;
                if (out_grid == 17u) {
                    if (out_ycbcr17) out_ycbcr17[idx] = packed;
                    if (out_y17)     out_y17[idx]     = (uint8_t)oy;
                } else if (((cr_i | cb_i | y_i) & 1u) == 0u) {
                    uint32_t idx17 = (cr_i >> 1) * 289u + (cb_i >> 1) * 17u + (y_i >> 1);
                    if (out_ycbcr17) out_ycbcr17[idx17] = packed;
                    if (out_y17)     out_y17[idx17]     = (uint8_t)oy;
                }
                idx++;
            }
        }
    }

    if (out_is_mono) *out_is_mono = (uint8_t)is_mono;
    if (out_beef9)
        s1_lut_build_beef9_from_ycbcr(out_ycbcr, out_grid, out_beef9);
    return out_grid;
}

static inline uint32_t s1_lut_compose_dual(
    const uint32_t *lut1, uint32_t grid1, int32_t pct1,
    const uint32_t *lut2, uint32_t grid2, int32_t pct2,
    uint32_t *out_ycbcr, uint8_t *out_y17,
    uint16_t out_beef9[S1L_BEEF9_WORDS], uint8_t *out_is_mono)
{
    return s1_lut_compose_dual_ex(lut1, grid1, pct1, lut2, grid2, pct2, 33u,
                                  out_ycbcr, 0, out_y17, out_beef9, out_is_mono);
}

#endif /* S1_LUT_MATH_H */
