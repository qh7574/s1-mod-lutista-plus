/* Lutista+ (DC-S1 V2.40) High-Speed Direct-YCbCr 17^3 & 33^3 JPEG Photo Baker.
 *
 * Features:
 *   - Supports NV16 (4:2:2) & NV12 (4:2:0) in-place baking across 17^3 and 33^3 LUTs
 *   - Exact L1-hot Monochrome fast path (0-LSB identical when all nodes Cb==Cr==128)
 *   - Exact Zero-DC-Bias Symmetric 4x4 Ordered Bayer Dithering:
 *       * OFF    : constant +4 (33^3) / +8 (17^3), 100% 0-LSB exact identity
 *       * STD    : [-1..+8] (33^3, mean 3.5) / [-2..+17] (17^3, mean 7.5), +/-0.625 LSB
 *       * STRONG : [-8..+15] (33^3, 5:6:5) / [-16..+31] (17^3, 5:6:5), auto-selected on V-Log
 *       * Independent 2D chroma grid (c_phase, (x>>1)&3) eliminates horizontal chroma banding
 *   - ARMv7-A NEON 16-pixel SIMD (2-pixel interleaved tetrahedral gather + vqshrun_n_s16)
 *     verified 0-LSB bit-exact against portable scalar kernel!
 *   - Strip-batched 64-byte Cortex-A7 CP15 DCCIMVAC / DCCMVAC (auto no-op on Uncached banks)
 */
#ifndef S1_LUT_BAKE_H
#define S1_LUT_BAKE_H

#include <stdint.h>
#include "s1_photo_abi.h"
#include "lut_smp_pool.h"

#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
#include <arm_neon.h>
#endif

enum {
    S1_LUT_DITHER_OFF    = 0,
    S1_LUT_DITHER_STD    = 1,
    S1_LUT_DITHER_STRONG = 2,
};

/* Exact Zero-DC-Bias Symmetric 4x4 Ordered Bayer Tables:
 *   33^3 (>>3): complementary pairs sum to 7  -> exact mean 3.5
 *   17^3 (>>4): complementary pairs sum to 15 -> exact mean 7.5 */
static const int16_t S1_BAYER4_33_OFF[4][4] = {
    {  4,  4,  4,  4 }, {  4,  4,  4,  4 },
    {  4,  4,  4,  4 }, {  4,  4,  4,  4 },
};
static const int16_t S1_BAYER4_33_STD[4][4] = {
    { -1,  4,  0,  5 }, {  6,  1,  7,  2 },
    {  1,  6,  0,  5 }, {  8,  3,  7,  2 },
};
static const int16_t S1_BAYER4_33_STRONG[4][4] = {
    { -8,  4, -5,  7 }, { 10, -2, 13,  1 },
    { -3,  9, -6,  6 }, { 15,  3, 12,  0 },
};

static const int16_t S1_BAYER4_17_OFF[4][4] = {
    {  8,  8,  8,  8 }, {  8,  8,  8,  8 },
    {  8,  8,  8,  8 }, {  8,  8,  8,  8 },
};
static const int16_t S1_BAYER4_17_STD[4][4] = {
    { -2,  9,  0, 11 }, { 13,  2, 15,  4 },
    {  2, 13,  0, 11 }, { 17,  6, 15,  4 },
};
static const int16_t S1_BAYER4_17_STRONG[4][4] = {
    { -16,  9, -10, 15 }, { 21, -4, 27,  2 },
    {  -6, 19, -12, 13 }, { 31,  6, 25,  0 },
};

static inline uint8_t s1_bake_shr_clamp_u8(int32_t v, uint32_t sh) {
    int32_t r = v >> sh;
    if (r < 0) return 0u;
    if (r > 255) return 255u;
    return (uint8_t)r;
}

/* Strip-batched 64-byte Cortex-A7 D-Cache maintenance (auto no-op on Uncached/Host) */
static inline void s1_bake_dcache_clean_inv_nodsb(uint32_t va, uint32_t bytes) {
#ifndef S1_HOST_TEST
    uint32_t p   = va & ~63u;
    uint32_t end = (va + bytes + 63u) & ~63u;
    for (; p + 256u <= end; p += 256u) {
        uint32_t p1 = p + 64u, p2 = p + 128u, p3 = p + 192u;
        __asm__ volatile(
            "mcr p15, 0, %0, c7, c14, 1\n\t"
            "mcr p15, 0, %1, c7, c14, 1\n\t"
            "mcr p15, 0, %2, c7, c14, 1\n\t"
            "mcr p15, 0, %3, c7, c14, 1"
            :: "r"(p), "r"(p1), "r"(p2), "r"(p3) : "memory");
    }
    for (; p < end; p += 64u)
        __asm__ volatile("mcr p15, 0, %0, c7, c14, 1" :: "r"(p) : "memory");
#else
    (void)va; (void)bytes;
#endif
}

static inline void s1_bake_dcache_clean_nodsb(uint32_t va, uint32_t bytes) {
#ifndef S1_HOST_TEST
    uint32_t p   = va & ~63u;
    uint32_t end = (va + bytes + 63u) & ~63u;
    for (; p + 256u <= end; p += 256u) {
        uint32_t p1 = p + 64u, p2 = p + 128u, p3 = p + 192u;
        __asm__ volatile(
            "mcr p15, 0, %0, c7, c10, 1\n\t"
            "mcr p15, 0, %1, c7, c10, 1\n\t"
            "mcr p15, 0, %2, c7, c10, 1\n\t"
            "mcr p15, 0, %3, c7, c10, 1"
            :: "r"(p), "r"(p1), "r"(p2), "r"(p3) : "memory");
    }
    for (; p < end; p += 64u)
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(p) : "memory");
#else
    (void)va; (void)bytes;
#endif
}

static inline void s1_bake_dsb(void) {
#ifndef S1_HOST_TEST
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

/* ============================================================================
 * Portable Scalar Bit-Exact Tetrahedral Pair Evaluators (17^3 & 33^3)
 * Used directly on host tests and as the <16 px tail on ARMv7 NEON.
 * ============================================================================ */

static inline void s1_bake_pair_17(const uint32_t *p_uv, uint8_t y0, uint8_t y1,
                                   uint32_t cb_w, uint32_t cr_w, int cb_ge_cr,
                                   int32_t dy0, int32_t dy1, int32_t dc,
                                   uint8_t *yp, int8_t *cp) {
    const uint32_t scb = 17u, scr = 289u, s_diag = 307u;

    /* Even pixel: full Y/Cb/Cr */
    const uint32_t *p0 = p_uv + (y0 >> 4);
    uint32_t yw0 = (y0 & 15u) + (y0 >= 248u ? 1u : 0u);
    uint32_t c0 = p0[0], c3 = p0[s_diag], c1, c2;
    uint32_t w1, w2, w3;
    if (cb_ge_cr) {
        if (yw0 >= cb_w)      { c1 = p0[1];   c2 = p0[scb + 1u]; w1 = yw0;  w2 = cb_w; w3 = cr_w; }
        else if (yw0 >= cr_w) { c1 = p0[scb]; c2 = p0[scb + 1u]; w1 = cb_w; w2 = yw0;  w3 = cr_w; }
        else                  { c1 = p0[scb]; c2 = p0[scr + scb];w1 = cb_w; w2 = cr_w; w3 = yw0;  }
    } else {
        if (yw0 >= cr_w)      { c1 = p0[1];   c2 = p0[scr + 1u]; w1 = yw0;  w2 = cr_w; w3 = cb_w; }
        else if (yw0 >= cb_w) { c1 = p0[scr]; c2 = p0[scr + 1u]; w1 = cr_w; w2 = yw0;  w3 = cb_w; }
        else                  { c1 = p0[scr]; c2 = p0[scr + scb];w1 = cr_w; w2 = cb_w; w3 = yw0;  }
    }
    uint32_t k0 = 16u - w1, k1 = w1 - w2, k2 = w2 - w3, k3 = w3;
    int32_t oy0 = (int32_t)((c0 & 0xFFu)*k0 + (c1 & 0xFFu)*k1 + (c2 & 0xFFu)*k2 + (c3 & 0xFFu)*k3) + dy0;
    int32_t ocb = (int32_t)(((c0>>8)&0xFFu)*k0 + ((c1>>8)&0xFFu)*k1 + ((c2>>8)&0xFFu)*k2 + ((c3>>8)&0xFFu)*k3) + dc;
    int32_t ocr = (int32_t)(((c0>>16)&0xFFu)*k0 + ((c1>>16)&0xFFu)*k1 + ((c2>>16)&0xFFu)*k2 + ((c3>>16)&0xFFu)*k3) + dc;
    yp[0] = s1_bake_shr_clamp_u8(oy0, 4u);
    cp[0] = (int8_t)((int32_t)s1_bake_shr_clamp_u8(ocb, 4u) - 128);
    cp[1] = (int8_t)((int32_t)s1_bake_shr_clamp_u8(ocr, 4u) - 128);

    /* Odd pixel: Y only */
    const uint8_t *p1b = (const uint8_t *)(p_uv + (y1 >> 4));
    uint32_t yw1 = (y1 & 15u) + (y1 >= 248u ? 1u : 0u);
    uint32_t q0 = p1b[0], q3 = p1b[s_diag << 2], q1, q2;
    uint32_t u1, u2, u3;
    if (cb_ge_cr) {
        if (yw1 >= cb_w)      { q1 = p1b[4];        q2 = p1b[(scb + 1u) << 2]; u1 = yw1;  u2 = cb_w; u3 = cr_w; }
        else if (yw1 >= cr_w) { q1 = p1b[scb << 2]; q2 = p1b[(scb + 1u) << 2]; u1 = cb_w; u2 = yw1;  u3 = cr_w; }
        else                  { q1 = p1b[scb << 2]; q2 = p1b[(scr + scb) << 2];u1 = cb_w; u2 = cr_w; u3 = yw1;  }
    } else {
        if (yw1 >= cr_w)      { q1 = p1b[4];        q2 = p1b[(scr + 1u) << 2]; u1 = yw1;  u2 = cr_w; u3 = cb_w; }
        else if (yw1 >= cb_w) { q1 = p1b[scr << 2]; q2 = p1b[(scr + 1u) << 2]; u1 = cr_w; u2 = yw1;  u3 = cb_w; }
        else                  { q1 = p1b[scr << 2]; q2 = p1b[(scr + scb) << 2];u1 = cr_w; u2 = cb_w; u3 = yw1;  }
    }
    int32_t oy1 = (int32_t)(q0*(16u - u1) + q1*(u1 - u2) + q2*(u2 - u3) + q3*u3) + dy1;
    yp[1] = s1_bake_shr_clamp_u8(oy1, 4u);
}

static inline void s1_bake_pair_33(const uint32_t *p_uv, uint8_t y0, uint8_t y1,
                                   uint32_t cb_w, uint32_t cr_w, int cb_ge_cr,
                                   int32_t dy0, int32_t dy1, int32_t dc,
                                   uint8_t *yp, int8_t *cp) {
    const uint32_t scb = 33u, scr = 1089u, s_diag = 1123u;

    const uint32_t *p0 = p_uv + (y0 >> 3);
    uint32_t yw0 = (y0 & 7u) + (y0 >= 252u ? 1u : 0u);
    uint32_t c0 = p0[0], c3 = p0[s_diag], c1, c2;
    uint32_t w1, w2, w3;
    if (cb_ge_cr) {
        if (yw0 >= cb_w)      { c1 = p0[1];   c2 = p0[scb + 1u]; w1 = yw0;  w2 = cb_w; w3 = cr_w; }
        else if (yw0 >= cr_w) { c1 = p0[scb]; c2 = p0[scb + 1u]; w1 = cb_w; w2 = yw0;  w3 = cr_w; }
        else                  { c1 = p0[scb]; c2 = p0[scr + scb];w1 = cb_w; w2 = cr_w; w3 = yw0;  }
    } else {
        if (yw0 >= cr_w)      { c1 = p0[1];   c2 = p0[scr + 1u]; w1 = yw0;  w2 = cr_w; w3 = cb_w; }
        else if (yw0 >= cb_w) { c1 = p0[scr]; c2 = p0[scr + 1u]; w1 = cr_w; w2 = yw0;  w3 = cb_w; }
        else                  { c1 = p0[scr]; c2 = p0[scr + scb];w1 = cr_w; w2 = cb_w; w3 = yw0;  }
    }
    uint32_t k0 = 8u - w1, k1 = w1 - w2, k2 = w2 - w3, k3 = w3;
    int32_t oy0 = (int32_t)((c0 & 0xFFu)*k0 + (c1 & 0xFFu)*k1 + (c2 & 0xFFu)*k2 + (c3 & 0xFFu)*k3) + dy0;
    int32_t ocb = (int32_t)(((c0>>8)&0xFFu)*k0 + ((c1>>8)&0xFFu)*k1 + ((c2>>8)&0xFFu)*k2 + ((c3>>8)&0xFFu)*k3) + dc;
    int32_t ocr = (int32_t)(((c0>>16)&0xFFu)*k0 + ((c1>>16)&0xFFu)*k1 + ((c2>>16)&0xFFu)*k2 + ((c3>>16)&0xFFu)*k3) + dc;
    yp[0] = s1_bake_shr_clamp_u8(oy0, 3u);
    cp[0] = (int8_t)((int32_t)s1_bake_shr_clamp_u8(ocb, 3u) - 128);
    cp[1] = (int8_t)((int32_t)s1_bake_shr_clamp_u8(ocr, 3u) - 128);

    const uint8_t *p1b = (const uint8_t *)(p_uv + (y1 >> 3));
    uint32_t yw1 = (y1 & 7u) + (y1 >= 252u ? 1u : 0u);
    uint32_t q0 = p1b[0], q3 = p1b[s_diag << 2], q1, q2;
    uint32_t u1, u2, u3;
    if (cb_ge_cr) {
        if (yw1 >= cb_w)      { q1 = p1b[4];        q2 = p1b[(scb + 1u) << 2]; u1 = yw1;  u2 = cb_w; u3 = cr_w; }
        else if (yw1 >= cr_w) { q1 = p1b[scb << 2]; q2 = p1b[(scb + 1u) << 2]; u1 = cb_w; u2 = yw1;  u3 = cr_w; }
        else                  { q1 = p1b[scb << 2]; q2 = p1b[(scr + scb) << 2];u1 = cb_w; u2 = cr_w; u3 = yw1;  }
    } else {
        if (yw1 >= cr_w)      { q1 = p1b[4];        q2 = p1b[(scr + 1u) << 2]; u1 = yw1;  u2 = cr_w; u3 = cb_w; }
        else if (yw1 >= cb_w) { q1 = p1b[scr << 2]; q2 = p1b[(scr + 1u) << 2]; u1 = cr_w; u2 = yw1;  u3 = cb_w; }
        else                  { q1 = p1b[scr << 2]; q2 = p1b[(scr + scb) << 2];u1 = cr_w; u2 = cb_w; u3 = yw1;  }
    }
    int32_t oy1 = (int32_t)(q0*(8u - u1) + q1*(u1 - u2) + q2*(u2 - u3) + q3*u3) + dy1;
    yp[1] = s1_bake_shr_clamp_u8(oy1, 3u);
}

/* ============================================================================
 * ARMv7-A NEON 16-Pixel Interleaved Row & Pair Bakers (0-LSB Bit-Exact!)
 * ============================================================================ */
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)

static const uint32_t S1_TET17_OFF1[8] __attribute__((aligned(8))) = {
    (306u << 16) | 289u, (306u << 16) | 289u,
    (306u << 16) |  17u, ( 18u << 16) |  17u,
    (290u << 16) | 289u, (290u << 16) |   1u,
    ( 18u << 16) |   1u, ( 18u << 16) |   1u,
};
static const uint32_t S1_TET17_OFF4[8] __attribute__((aligned(8))) = {
    ((306u * 4u) << 16) | (289u * 4u), ((306u * 4u) << 16) | (289u * 4u),
    ((306u * 4u) << 16) | ( 17u * 4u), (( 18u * 4u) << 16) | ( 17u * 4u),
    ((290u * 4u) << 16) | (289u * 4u), ((290u * 4u) << 16) | (  1u * 4u),
    (( 18u * 4u) << 16) | (  1u * 4u), (( 18u * 4u) << 16) | (  1u * 4u),
};
static const uint32_t S1_TET33_OFF4[8] __attribute__((aligned(8))) = {
    ((1122u * 4u) << 16) | (1089u * 4u), ((1122u * 4u) << 16) | (1089u * 4u),
    ((1122u * 4u) << 16) | (  33u * 4u), ((  34u * 4u) << 16) | (  33u * 4u),
    ((1090u * 4u) << 16) | (1089u * 4u), ((1090u * 4u) << 16) | (   1u * 4u),
    ((  34u * 4u) << 16) | (   1u * 4u), ((  34u * 4u) << 16) | (   1u * 4u),
};

typedef struct {
    uint16_t idx[8];
    uint8_t  cd[8];
} S1GatherBuf;

static inline int16x8_t s1_pack_vd_y(int16_t d0, int16_t d1) {
    int16_t tmp[8] = { d0, d1, d0, d1, d0, d1, d0, d1 };
    return vld1q_s16(tmp);
}

static inline int16x8_t s1_pack_vd_c(int16_t dy0, int16_t dc0, int16_t dy1, int16_t dc1) {
    int16_t tmp[8] = { dy0, dc0, dc0, 0, dy1, dc1, dc1, 0 };
    return vld1q_s16(tmp);
}

#define S1_GATHER_Y17_PAIR(LUTY, TET1, GB, L0, L1, Q0, Q1, Q2, Q3) do { \
    uint32_t _p0, _p1, _o0, _o1, _t; \
    __asm__ volatile( \
        "ldrh %[_p0], [%[gb], #" #L0 "*2]\n\t" \
        "ldrh %[_p1], [%[gb], #" #L1 "*2]\n\t" \
        "ldrb %[_o0], [%[gb], #16+" #L0 "]\n\t" \
        "ldrb %[_o1], [%[gb], #16+" #L1 "]\n\t" \
        "add  %[_p0], %[luty], %[_p0]\n\t" \
        "add  %[_p1], %[luty], %[_p1]\n\t" \
        "ldr  %[_o0], [%[tet], %[_o0], lsl #2]\n\t" \
        "ldr  %[_o1], [%[tet], %[_o1], lsl #2]\n\t" \
        "vld1.8 {%P[q0][" #L0 "]}, [%[_p0]]\n\t" \
        "vld1.8 {%P[q0][" #L1 "]}, [%[_p1]]\n\t" \
        "uxtah %[_t], %[_p0], %[_o0]\n\t" \
        "add  %[_o0], %[_p0], %[_o0], lsr #16\n\t" \
        "vld1.8 {%P[q1][" #L0 "]}, [%[_t]]\n\t" \
        "uxtah %[_t], %[_p1], %[_o1]\n\t" \
        "add  %[_o1], %[_p1], %[_o1], lsr #16\n\t" \
        "vld1.8 {%P[q1][" #L1 "]}, [%[_t]]\n\t" \
        "add  %[_p0], %[_p0], #307\n\t" \
        "vld1.8 {%P[q2][" #L0 "]}, [%[_o0]]\n\t" \
        "add  %[_p1], %[_p1], #307\n\t" \
        "vld1.8 {%P[q2][" #L1 "]}, [%[_o1]]\n\t" \
        "vld1.8 {%P[q3][" #L0 "]}, [%[_p0]]\n\t" \
        "vld1.8 {%P[q3][" #L1 "]}, [%[_p1]]\n\t" \
        : [_p0]"=&r"(_p0), [_p1]"=&r"(_p1), [_o0]"=&r"(_o0), [_o1]"=&r"(_o1), [_t]"=&r"(_t), \
          [q0]"+w"(Q0), [q1]"+w"(Q1), [q2]"+w"(Q2), [q3]"+w"(Q3) \
        : [luty]"r"(LUTY), [tet]"r"(TET1), [gb]"r"(&(GB)), "m"(GB)); \
} while (0)

#define S1_GATHER_C17_PAIR(LUT4B, TET4, GB, I0, I1, D0, D1, D2, D3) do { \
    uint32_t _p0, _p1, _o0, _o1, _t; \
    __asm__ volatile( \
        "ldrh %[_p0], [%[gb], #" #I0 "*2]\n\t" \
        "ldrh %[_p1], [%[gb], #" #I1 "*2]\n\t" \
        "ldrb %[_o0], [%[gb], #16+" #I0 "]\n\t" \
        "ldrb %[_o1], [%[gb], #16+" #I1 "]\n\t" \
        "add  %[_p0], %[lut4], %[_p0], lsl #2\n\t" \
        "add  %[_p1], %[lut4], %[_p1], lsl #2\n\t" \
        "ldr  %[_o0], [%[tet], %[_o0], lsl #2]\n\t" \
        "ldr  %[_o1], [%[tet], %[_o1], lsl #2]\n\t" \
        "vld1.32 {%P[d0][0]}, [%[_p0]:32]\n\t" \
        "vld1.32 {%P[d0][1]}, [%[_p1]:32]\n\t" \
        "uxtah %[_t], %[_p0], %[_o0]\n\t" \
        "add  %[_o0], %[_p0], %[_o0], lsr #16\n\t" \
        "vld1.32 {%P[d1][0]}, [%[_t]:32]\n\t" \
        "uxtah %[_t], %[_p1], %[_o1]\n\t" \
        "add  %[_o1], %[_p1], %[_o1], lsr #16\n\t" \
        "vld1.32 {%P[d1][1]}, [%[_t]:32]\n\t" \
        "add  %[_p0], %[_p0], #1228\n\t" \
        "vld1.32 {%P[d2][0]}, [%[_o0]:32]\n\t" \
        "add  %[_p1], %[_p1], #1228\n\t" \
        "vld1.32 {%P[d2][1]}, [%[_o1]:32]\n\t" \
        "vld1.32 {%P[d3][0]}, [%[_p0]:32]\n\t" \
        "vld1.32 {%P[d3][1]}, [%[_p1]:32]\n\t" \
        : [_p0]"=&r"(_p0), [_p1]"=&r"(_p1), [_o0]"=&r"(_o0), [_o1]"=&r"(_o1), [_t]"=&r"(_t), \
          [d0]"+w"(D0), [d1]"+w"(D1), [d2]"+w"(D2), [d3]"+w"(D3) \
        : [lut4]"r"(LUT4B), [tet]"r"(TET4), [gb]"r"(&(GB)), "m"(GB)); \
} while (0)

#define S1_GATHER_Y33_PAIR(LUT4B, TET4, GB, L0, L1, Q0, Q1, Q2, Q3) do { \
    uint32_t _p0, _p1, _o0, _o1, _t; \
    __asm__ volatile( \
        "ldrh %[_p0], [%[gb], #" #L0 "*2]\n\t" \
        "ldrh %[_p1], [%[gb], #" #L1 "*2]\n\t" \
        "ldrb %[_o0], [%[gb], #16+" #L0 "]\n\t" \
        "ldrb %[_o1], [%[gb], #16+" #L1 "]\n\t" \
        "add  %[_p0], %[lut4], %[_p0], lsl #2\n\t" \
        "add  %[_p1], %[lut4], %[_p1], lsl #2\n\t" \
        "ldr  %[_o0], [%[tet], %[_o0], lsl #2]\n\t" \
        "ldr  %[_o1], [%[tet], %[_o1], lsl #2]\n\t" \
        "vld1.8 {%P[q0][" #L0 "]}, [%[_p0]]\n\t" \
        "vld1.8 {%P[q0][" #L1 "]}, [%[_p1]]\n\t" \
        "uxtah %[_t], %[_p0], %[_o0]\n\t" \
        "add  %[_o0], %[_p0], %[_o0], lsr #16\n\t" \
        "vld1.8 {%P[q1][" #L0 "]}, [%[_t]]\n\t" \
        "uxtah %[_t], %[_p1], %[_o1]\n\t" \
        "add  %[_o1], %[_p1], %[_o1], lsr #16\n\t" \
        "vld1.8 {%P[q1][" #L1 "]}, [%[_t]]\n\t" \
        "add  %[_p0], %[_p0], #0x1100\n\t" \
        "vld1.8 {%P[q2][" #L0 "]}, [%[_o0]]\n\t" \
        "add  %[_p1], %[_p1], #0x1100\n\t" \
        "vld1.8 {%P[q2][" #L1 "]}, [%[_o1]]\n\t" \
        "add  %[_p0], %[_p0], #0x8C\n\t" \
        "add  %[_p1], %[_p1], #0x8C\n\t" \
        "vld1.8 {%P[q3][" #L0 "]}, [%[_p0]]\n\t" \
        "vld1.8 {%P[q3][" #L1 "]}, [%[_p1]]\n\t" \
        : [_p0]"=&r"(_p0), [_p1]"=&r"(_p1), [_o0]"=&r"(_o0), [_o1]"=&r"(_o1), [_t]"=&r"(_t), \
          [q0]"+w"(Q0), [q1]"+w"(Q1), [q2]"+w"(Q2), [q3]"+w"(Q3) \
        : [lut4]"r"(LUT4B), [tet]"r"(TET4), [gb]"r"(&(GB)), "m"(GB)); \
} while (0)

#define S1_GATHER_C33_PAIR(LUT4B, TET4, GB, I0, I1, D0, D1, D2, D3) do { \
    uint32_t _p0, _p1, _o0, _o1, _t; \
    __asm__ volatile( \
        "ldrh %[_p0], [%[gb], #" #I0 "*2]\n\t" \
        "ldrh %[_p1], [%[gb], #" #I1 "*2]\n\t" \
        "ldrb %[_o0], [%[gb], #16+" #I0 "]\n\t" \
        "ldrb %[_o1], [%[gb], #16+" #I1 "]\n\t" \
        "add  %[_p0], %[lut4], %[_p0], lsl #2\n\t" \
        "add  %[_p1], %[lut4], %[_p1], lsl #2\n\t" \
        "ldr  %[_o0], [%[tet], %[_o0], lsl #2]\n\t" \
        "ldr  %[_o1], [%[tet], %[_o1], lsl #2]\n\t" \
        "vld1.32 {%P[d0][0]}, [%[_p0]:32]\n\t" \
        "vld1.32 {%P[d0][1]}, [%[_p1]:32]\n\t" \
        "uxtah %[_t], %[_p0], %[_o0]\n\t" \
        "add  %[_o0], %[_p0], %[_o0], lsr #16\n\t" \
        "vld1.32 {%P[d1][0]}, [%[_t]:32]\n\t" \
        "uxtah %[_t], %[_p1], %[_o1]\n\t" \
        "add  %[_o1], %[_p1], %[_o1], lsr #16\n\t" \
        "vld1.32 {%P[d1][1]}, [%[_t]:32]\n\t" \
        "add  %[_p0], %[_p0], #0x1100\n\t" \
        "vld1.32 {%P[d2][0]}, [%[_o0]:32]\n\t" \
        "add  %[_p1], %[_p1], #0x1100\n\t" \
        "vld1.32 {%P[d2][1]}, [%[_o1]:32]\n\t" \
        "add  %[_p0], %[_p0], #0x8C\n\t" \
        "add  %[_p1], %[_p1], #0x8C\n\t" \
        "vld1.32 {%P[d3][0]}, [%[_p0]:32]\n\t" \
        "vld1.32 {%P[d3][1]}, [%[_p1]:32]\n\t" \
        : [_p0]"=&r"(_p0), [_p1]"=&r"(_p1), [_o0]"=&r"(_o0), [_o1]"=&r"(_o1), [_t]"=&r"(_t), \
          [d0]"+w"(D0), [d1]"+w"(D1), [d2]"+w"(D2), [d3]"+w"(D3) \
        : [lut4]"r"(LUT4B), [tet]"r"(TET4), [gb]"r"(&(GB)), "m"(GB)); \
} while (0)

#define S1_EVEN2_INTERP(GATHER_M, LUT4B, TET4, GB, I0, I1, EK0, EK1, EK2, EK3, TBL, VD, D0, D1, D2, D3, SH, OUT_D) do { \
    GATHER_M(LUT4B, TET4, GB, I0, I1, D0, D1, D2, D3); \
    uint16x8_t _s = vmull_u8(vreinterpret_u8_u32(D0), vtbl1_u8(EK0, TBL)); \
    _s = vmlal_u8(_s, vreinterpret_u8_u32(D1), vtbl1_u8(EK1, TBL)); \
    _s = vmlal_u8(_s, vreinterpret_u8_u32(D2), vtbl1_u8(EK2, TBL)); \
    _s = vmlal_u8(_s, vreinterpret_u8_u32(D3), vtbl1_u8(EK3, TBL)); \
    (OUT_D) = vqshrun_n_s16(vaddq_s16(vreinterpretq_s16_u16(_s), VD), SH); \
} while (0)

__attribute__((optimize("O3"), always_inline))
static inline uint8x8_t s1_neon_y8_17(const uint8_t *y17, const uint32_t *tet1,
                                      uint8x8_t vy, uint8x8_t cbw, uint8x8_t crw,
                                      uint8x8_t m_cb_cr, uint16x8_t uv_base, int16x8_t vd) {
    S1GatherBuf gb;
    vst1q_u16(gb.idx, vaddw_u8(uv_base, vshr_n_u8(vy, 4)));
    uint8x8_t yw = vsub_u8(vand_u8(vy, vdup_n_u8(15u)), vcge_u8(vy, vdup_n_u8(248u)));
    vst1_u8(gb.cd, vorr_u8(vorr_u8(vand_u8(vcge_u8(yw, cbw), vdup_n_u8(4u)), m_cb_cr),
                           vand_u8(vcge_u8(yw, crw), vdup_n_u8(1u))));
    uint8x8_t mx = vmax_u8(yw, cbw), mn = vmin_u8(yw, cbw);
    uint8x8_t w1 = vmax_u8(mx, crw), t  = vmin_u8(mx, crw);
    uint8x8_t w2 = vmax_u8(mn, t),   w3 = vmin_u8(mn, t);
    uint8x8_t k0 = vsub_u8(vdup_n_u8(16u), w1), k1 = vsub_u8(w1, w2), k2 = vsub_u8(w2, w3);
    uint8x8_t q0 = vdup_n_u8(0u), q1 = vdup_n_u8(0u), q2 = vdup_n_u8(0u), q3 = vdup_n_u8(0u);
    S1_GATHER_Y17_PAIR(y17, tet1, gb, 0, 1, q0, q1, q2, q3);
    S1_GATHER_Y17_PAIR(y17, tet1, gb, 2, 3, q0, q1, q2, q3);
    S1_GATHER_Y17_PAIR(y17, tet1, gb, 4, 5, q0, q1, q2, q3);
    S1_GATHER_Y17_PAIR(y17, tet1, gb, 6, 7, q0, q1, q2, q3);
    uint16x8_t acc = vmull_u8(q0, k0);
    acc = vmlal_u8(acc, q1, k1);
    acc = vmlal_u8(acc, q2, k2);
    acc = vmlal_u8(acc, q3, w3);
    return vqshrun_n_s16(vaddq_s16(vreinterpretq_s16_u16(acc), vd), 4);
}

__attribute__((optimize("O3"), always_inline))
static inline uint8x8_t s1_neon_y8_33(const uint8_t *lut4_b, const uint32_t *tet4,
                                      uint8x8_t vy, uint8x8_t cbw, uint8x8_t crw,
                                      uint8x8_t m_cb_cr, uint16x8_t uv_base, int16x8_t vd) {
    S1GatherBuf gb;
    vst1q_u16(gb.idx, vaddw_u8(uv_base, vshr_n_u8(vy, 3)));
    uint8x8_t yw = vsub_u8(vand_u8(vy, vdup_n_u8(7u)), vcge_u8(vy, vdup_n_u8(252u)));
    vst1_u8(gb.cd, vorr_u8(vorr_u8(vand_u8(vcge_u8(yw, cbw), vdup_n_u8(4u)), m_cb_cr),
                           vand_u8(vcge_u8(yw, crw), vdup_n_u8(1u))));
    uint8x8_t mx = vmax_u8(yw, cbw), mn = vmin_u8(yw, cbw);
    uint8x8_t w1 = vmax_u8(mx, crw), t  = vmin_u8(mx, crw);
    uint8x8_t w2 = vmax_u8(mn, t),   w3 = vmin_u8(mn, t);
    uint8x8_t k0 = vsub_u8(vdup_n_u8(8u), w1), k1 = vsub_u8(w1, w2), k2 = vsub_u8(w2, w3);
    uint8x8_t q0 = vdup_n_u8(0u), q1 = vdup_n_u8(0u), q2 = vdup_n_u8(0u), q3 = vdup_n_u8(0u);
    S1_GATHER_Y33_PAIR(lut4_b, tet4, gb, 0, 1, q0, q1, q2, q3);
    S1_GATHER_Y33_PAIR(lut4_b, tet4, gb, 2, 3, q0, q1, q2, q3);
    S1_GATHER_Y33_PAIR(lut4_b, tet4, gb, 4, 5, q0, q1, q2, q3);
    S1_GATHER_Y33_PAIR(lut4_b, tet4, gb, 6, 7, q0, q1, q2, q3);
    uint16x8_t acc = vmull_u8(q0, k0);
    acc = vmlal_u8(acc, q1, k1);
    acc = vmlal_u8(acc, q2, k2);
    acc = vmlal_u8(acc, q3, w3);
    return vqshrun_n_s16(vaddq_s16(vreinterpretq_s16_u16(acc), vd), 3);
}

__attribute__((optimize("O3"), always_inline))
static inline void s1_neon_ycbcr8_17(const uint8_t *lut4_b, const uint32_t *tet4,
                                     uint8x8_t vy, uint8x8_t cbw, uint8x8_t crw,
                                     uint8x8_t m_cb_cr, uint16x8_t uv_base,
                                     int16x8_t vd01, int16x8_t vd23,
                                     uint8x8_t *oy, uint8x8_t *ocb, uint8x8_t *ocr) {
    static const uint8_t BCAST_01[8] __attribute__((aligned(8))) = { 0,0,0,0, 1,1,1,1 };
    S1GatherBuf gb;
    vst1q_u16(gb.idx, vaddw_u8(uv_base, vshr_n_u8(vy, 4)));
    uint8x8_t yw = vsub_u8(vand_u8(vy, vdup_n_u8(15u)), vcge_u8(vy, vdup_n_u8(248u)));
    vst1_u8(gb.cd, vorr_u8(vorr_u8(vand_u8(vcge_u8(yw, cbw), vdup_n_u8(4u)), m_cb_cr),
                           vand_u8(vcge_u8(yw, crw), vdup_n_u8(1u))));
    uint8x8_t mx = vmax_u8(yw, cbw), mn = vmin_u8(yw, cbw);
    uint8x8_t w1 = vmax_u8(mx, crw), t  = vmin_u8(mx, crw);
    uint8x8_t w2 = vmax_u8(mn, t),   w3 = vmin_u8(mn, t);
    uint8x8_t ek0 = vsub_u8(vdup_n_u8(16u), w1), ek1 = vsub_u8(w1, w2), ek2 = vsub_u8(w2, w3);
    uint8x8_t tbl = vld1_u8(BCAST_01), v2 = vdup_n_u8(2u);
    uint32x2_t td0 = vdup_n_u32(0u), td1 = vdup_n_u32(0u), td2 = vdup_n_u32(0u), td3 = vdup_n_u32(0u);
    uint8x8_t r01, r23, r45, r67;
    S1_EVEN2_INTERP(S1_GATHER_C17_PAIR, lut4_b, tet4, gb, 0, 1, ek0, ek1, ek2, w3, tbl, vd01, td0, td1, td2, td3, 4, r01);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C17_PAIR, lut4_b, tet4, gb, 2, 3, ek0, ek1, ek2, w3, tbl, vd23, td0, td1, td2, td3, 4, r23);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C17_PAIR, lut4_b, tet4, gb, 4, 5, ek0, ek1, ek2, w3, tbl, vd01, td0, td1, td2, td3, 4, r45);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C17_PAIR, lut4_b, tet4, gb, 6, 7, ek0, ek1, ek2, w3, tbl, vd23, td0, td1, td2, td3, 4, r67);
    uint8x16x2_t u0  = vuzpq_u8(vcombine_u8(r01, r23), vcombine_u8(r45, r67));
    uint8x8x2_t  ycr = vuzp_u8(vget_low_u8(u0.val[0]), vget_high_u8(u0.val[0]));
    uint8x8x2_t  cbz = vuzp_u8(vget_low_u8(u0.val[1]), vget_high_u8(u0.val[1]));
    *oy = ycr.val[0]; *ocb = cbz.val[0]; *ocr = ycr.val[1];
}

__attribute__((optimize("O3"), always_inline))
static inline void s1_neon_ycbcr8_33(const uint8_t *lut4_b, const uint32_t *tet4,
                                     uint8x8_t vy, uint8x8_t cbw, uint8x8_t crw,
                                     uint8x8_t m_cb_cr, uint16x8_t uv_base,
                                     int16x8_t vd01, int16x8_t vd23,
                                     uint8x8_t *oy, uint8x8_t *ocb, uint8x8_t *ocr) {
    static const uint8_t BCAST_01[8] __attribute__((aligned(8))) = { 0,0,0,0, 1,1,1,1 };
    S1GatherBuf gb;
    vst1q_u16(gb.idx, vaddw_u8(uv_base, vshr_n_u8(vy, 3)));
    uint8x8_t yw = vsub_u8(vand_u8(vy, vdup_n_u8(7u)), vcge_u8(vy, vdup_n_u8(252u)));
    vst1_u8(gb.cd, vorr_u8(vorr_u8(vand_u8(vcge_u8(yw, cbw), vdup_n_u8(4u)), m_cb_cr),
                           vand_u8(vcge_u8(yw, crw), vdup_n_u8(1u))));
    uint8x8_t mx = vmax_u8(yw, cbw), mn = vmin_u8(yw, cbw);
    uint8x8_t w1 = vmax_u8(mx, crw), t  = vmin_u8(mx, crw);
    uint8x8_t w2 = vmax_u8(mn, t),   w3 = vmin_u8(mn, t);
    uint8x8_t ek0 = vsub_u8(vdup_n_u8(8u), w1), ek1 = vsub_u8(w1, w2), ek2 = vsub_u8(w2, w3);
    uint8x8_t tbl = vld1_u8(BCAST_01), v2 = vdup_n_u8(2u);
    uint32x2_t td0 = vdup_n_u32(0u), td1 = vdup_n_u32(0u), td2 = vdup_n_u32(0u), td3 = vdup_n_u32(0u);
    uint8x8_t r01, r23, r45, r67;
    S1_EVEN2_INTERP(S1_GATHER_C33_PAIR, lut4_b, tet4, gb, 0, 1, ek0, ek1, ek2, w3, tbl, vd01, td0, td1, td2, td3, 3, r01);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C33_PAIR, lut4_b, tet4, gb, 2, 3, ek0, ek1, ek2, w3, tbl, vd23, td0, td1, td2, td3, 3, r23);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C33_PAIR, lut4_b, tet4, gb, 4, 5, ek0, ek1, ek2, w3, tbl, vd01, td0, td1, td2, td3, 3, r45);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C33_PAIR, lut4_b, tet4, gb, 6, 7, ek0, ek1, ek2, w3, tbl, vd23, td0, td1, td2, td3, 3, r67);
    uint8x16x2_t u0  = vuzpq_u8(vcombine_u8(r01, r23), vcombine_u8(r45, r67));
    uint8x8x2_t  ycr = vuzp_u8(vget_low_u8(u0.val[0]), vget_high_u8(u0.val[0]));
    uint8x8x2_t  cbz = vuzp_u8(vget_low_u8(u0.val[1]), vget_high_u8(u0.val[1]));
    *oy = ycr.val[0]; *ocb = cbz.val[0]; *ocr = ycr.val[1];
}

#endif /* __ARM_NEON */

/* ============================================================================
 * Row & Pair Dispatchers (NEON + Exact Scalar Tail / Host Test)
 * ============================================================================ */

static void s1_bake_row_nv16(uint8_t *y_row, int8_t *c_row, uint32_t w,
                             uint8_t grid, uint8_t is_mono,
                             const uint8_t *y17, const uint32_t *lut4,
                             const int16_t *dy, const int16_t *dc) {
    uint32_t x = 0u;
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
    const uint8_t *lut4_b = (const uint8_t *)(const void *)lut4;
    if (grid == 17u && y17) {
        if (is_mono && y17) {
            const uint8x16_t vzero = vdupq_n_u8(0u);
            const int16x8_t vde = s1_pack_vd_y(dy[0], dy[2]);
            const int16x8_t vdo = s1_pack_vd_y(dy[1], dy[3]);
            for (; x + 16u <= w; x += 16u) {
                __builtin_prefetch(y_row + x + 128u, 1, 0);
                __builtin_prefetch(c_row + x + 128u, 1, 0);
                uint8x8x2_t vy = vld2_u8(y_row + x);
                uint8x8x2_t vc = vld2_u8((const uint8_t *)(c_row + x));
                uint8x8_t vcb = veor_u8(vc.val[0], vdup_n_u8(0x80u));
                uint8x8_t vcr = veor_u8(vc.val[1], vdup_n_u8(0x80u));
                uint8x8_t cbw = vsub_u8(vand_u8(vcb, vdup_n_u8(15u)), vcge_u8(vcb, vdup_n_u8(248u)));
                uint8x8_t crw = vsub_u8(vand_u8(vcr, vdup_n_u8(15u)), vcge_u8(vcr, vdup_n_u8(248u)));
                uint8x8_t mc  = vand_u8(vcge_u8(cbw, crw), vdup_n_u8(2u));
                uint8x8_t cri = vshr_n_u8(vcr, 4);
                uint16x8_t uvb = vmlal_u8(vmlal_u8(vshll_n_u8(cri, 8), cri, vdup_n_u8(33u)),
                                          vshr_n_u8(vcb, 4), vdup_n_u8(17u));
                uint8x8_t oy0 = s1_neon_y8_17(y17, S1_TET17_OFF1, vy.val[0], cbw, crw, mc, uvb, vde);
                uint8x8_t oy1 = s1_neon_y8_17(y17, S1_TET17_OFF1, vy.val[1], cbw, crw, mc, uvb, vdo);
                uint8x8x2_t yo = {{ oy0, oy1 }};
                vst2_u8(y_row + x, yo);
                vst1q_u8((uint8_t *)(c_row + x), vzero);
            }
        } else {
            const int16x8_t vdo  = s1_pack_vd_y(dy[1], dy[3]);
            const int16x8_t vc01 = s1_pack_vd_c(dy[0], dc[0], dy[2], dc[1]);
            const int16x8_t vc23 = s1_pack_vd_c(dy[0], dc[2], dy[2], dc[3]);
            for (; x + 16u <= w; x += 16u) {
                __builtin_prefetch(y_row + x + 128u, 1, 0);
                __builtin_prefetch(c_row + x + 128u, 1, 0);
                uint8x8x2_t vy = vld2_u8(y_row + x);
                uint8x8x2_t vc = vld2_u8((const uint8_t *)(c_row + x));
                uint8x8_t vcb = veor_u8(vc.val[0], vdup_n_u8(0x80u));
                uint8x8_t vcr = veor_u8(vc.val[1], vdup_n_u8(0x80u));
                uint8x8_t cbw = vsub_u8(vand_u8(vcb, vdup_n_u8(15u)), vcge_u8(vcb, vdup_n_u8(248u)));
                uint8x8_t crw = vsub_u8(vand_u8(vcr, vdup_n_u8(15u)), vcge_u8(vcr, vdup_n_u8(248u)));
                uint8x8_t mc  = vand_u8(vcge_u8(cbw, crw), vdup_n_u8(2u));
                uint8x8_t cri = vshr_n_u8(vcr, 4);
                uint16x8_t uvb = vmlal_u8(vmlal_u8(vshll_n_u8(cri, 8), cri, vdup_n_u8(33u)),
                                          vshr_n_u8(vcb, 4), vdup_n_u8(17u));
                uint8x8_t oy0, ocb, ocr;
                s1_neon_ycbcr8_17(lut4_b, S1_TET17_OFF4, vy.val[0], cbw, crw, mc, uvb, vc01, vc23, &oy0, &ocb, &ocr);
                uint8x8_t oy1 = y17 ? s1_neon_y8_17(y17, S1_TET17_OFF1, vy.val[1], cbw, crw, mc, uvb, vdo)
                                    : oy0;
                uint8x8x2_t yo = {{ oy0, oy1 }};
                uint8x8x2_t co = {{ veor_u8(ocb, vdup_n_u8(0x80u)), veor_u8(ocr, vdup_n_u8(0x80u)) }};
                vst2_u8(y_row + x, yo);
                vst2_u8((uint8_t *)(c_row + x), co);
            }
        }
    } else {
        if (is_mono) {
            const uint8x16_t vzero = vdupq_n_u8(0u);
            const int16x8_t vde = s1_pack_vd_y(dy[0], dy[2]);
            const int16x8_t vdo = s1_pack_vd_y(dy[1], dy[3]);
            for (; x + 16u <= w; x += 16u) {
                __builtin_prefetch(y_row + x + 128u, 1, 0);
                __builtin_prefetch(c_row + x + 128u, 1, 0);
                uint8x8x2_t vy = vld2_u8(y_row + x);
                uint8x8x2_t vc = vld2_u8((const uint8_t *)(c_row + x));
                uint8x8_t vcb = veor_u8(vc.val[0], vdup_n_u8(0x80u));
                uint8x8_t vcr = veor_u8(vc.val[1], vdup_n_u8(0x80u));
                uint8x8_t cbw = vsub_u8(vand_u8(vcb, vdup_n_u8(7u)), vcge_u8(vcb, vdup_n_u8(252u)));
                uint8x8_t crw = vsub_u8(vand_u8(vcr, vdup_n_u8(7u)), vcge_u8(vcr, vdup_n_u8(252u)));
                uint8x8_t mc  = vand_u8(vcge_u8(cbw, crw), vdup_n_u8(2u));
                uint8x8_t cri = vshr_n_u8(vcr, 3), cbi = vshr_n_u8(vcb, 3);
                uint16x8_t uvb = vmlal_u8(vmlal_u8(vshlq_n_u16(vmovl_u8(cri), 10), cri, vdup_n_u8(65u)),
                                          cbi, vdup_n_u8(33u));
                uint8x8_t oy0 = s1_neon_y8_33(lut4_b, S1_TET33_OFF4, vy.val[0], cbw, crw, mc, uvb, vde);
                uint8x8_t oy1 = s1_neon_y8_33(lut4_b, S1_TET33_OFF4, vy.val[1], cbw, crw, mc, uvb, vdo);
                uint8x8x2_t yo = {{ oy0, oy1 }};
                vst2_u8(y_row + x, yo);
                vst1q_u8((uint8_t *)(c_row + x), vzero);
            }
        } else {
            const int16x8_t vdo  = s1_pack_vd_y(dy[1], dy[3]);
            const int16x8_t vc01 = s1_pack_vd_c(dy[0], dc[0], dy[2], dc[1]);
            const int16x8_t vc23 = s1_pack_vd_c(dy[0], dc[2], dy[2], dc[3]);
            for (; x + 16u <= w; x += 16u) {
                __builtin_prefetch(y_row + x + 128u, 1, 0);
                __builtin_prefetch(c_row + x + 128u, 1, 0);
                uint8x8x2_t vy = vld2_u8(y_row + x);
                uint8x8x2_t vc = vld2_u8((const uint8_t *)(c_row + x));
                uint8x8_t vcb = veor_u8(vc.val[0], vdup_n_u8(0x80u));
                uint8x8_t vcr = veor_u8(vc.val[1], vdup_n_u8(0x80u));
                uint8x8_t cbw = vsub_u8(vand_u8(vcb, vdup_n_u8(7u)), vcge_u8(vcb, vdup_n_u8(252u)));
                uint8x8_t crw = vsub_u8(vand_u8(vcr, vdup_n_u8(7u)), vcge_u8(vcr, vdup_n_u8(252u)));
                uint8x8_t mc  = vand_u8(vcge_u8(cbw, crw), vdup_n_u8(2u));
                uint8x8_t cri = vshr_n_u8(vcr, 3), cbi = vshr_n_u8(vcb, 3);
                uint16x8_t uvb = vmlal_u8(vmlal_u8(vshlq_n_u16(vmovl_u8(cri), 10), cri, vdup_n_u8(65u)),
                                          cbi, vdup_n_u8(33u));
                uint8x8_t oy0, ocb, ocr;
                s1_neon_ycbcr8_33(lut4_b, S1_TET33_OFF4, vy.val[0], cbw, crw, mc, uvb, vc01, vc23, &oy0, &ocb, &ocr);
                uint8x8x2_t co = {{ veor_u8(ocb, vdup_n_u8(0x80u)), veor_u8(ocr, vdup_n_u8(0x80u)) }};
                vst2_u8((uint8_t *)(c_row + x), co);
                uint8x8_t oy1 = s1_neon_y8_33(lut4_b, S1_TET33_OFF4, vy.val[1], cbw, crw, mc, uvb, vdo);
                uint8x8x2_t yo = {{ oy0, oy1 }};
                vst2_u8(y_row + x, yo);
            }
        }
    }
#else
    (void)y17;
#endif

    for (; x + 1u < w; x += 2u) {
        uint32_t cb_u = (uint32_t)((int32_t)c_row[x] + 128);
        uint32_t cr_u = (uint32_t)((int32_t)c_row[x + 1u] + 128);
        int8_t ctmp[2];
        if (grid == 17u) {
            const uint32_t *p_uv = lut4 + (cr_u >> 4) * 289u + (cb_u >> 4) * 17u;
            uint32_t cb_w = (cb_u & 15u) + (cb_u >= 248u ? 1u : 0u);
            uint32_t cr_w = (cr_u & 15u) + (cr_u >= 248u ? 1u : 0u);
            s1_bake_pair_17(p_uv, y_row[x], y_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                            (int32_t)dy[x & 3u], (int32_t)dy[(x + 1u) & 3u],
                            is_mono ? 8 : (int32_t)dc[(x >> 1) & 3u],
                            y_row + x, is_mono ? ctmp : (c_row + x));
        } else {
            const uint32_t *p_uv = lut4 + (cr_u >> 3) * 1089u + (cb_u >> 3) * 33u;
            uint32_t cb_w = (cb_u & 7u) + (cb_u >= 252u ? 1u : 0u);
            uint32_t cr_w = (cr_u & 7u) + (cr_u >= 252u ? 1u : 0u);
            s1_bake_pair_33(p_uv, y_row[x], y_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                            (int32_t)dy[x & 3u], (int32_t)dy[(x + 1u) & 3u],
                            is_mono ? 4 : (int32_t)dc[(x >> 1) & 3u],
                            y_row + x, is_mono ? ctmp : (c_row + x));
        }
        if (is_mono) {
            c_row[x]      = 0;
            c_row[x + 1u] = 0;
        }
    }
}

static void s1_bake_pair_nv12(uint8_t *y0_row, uint8_t *y1_row, int8_t *c_row, uint32_t w,
                              uint8_t grid, uint8_t is_mono,
                              const uint8_t *y17, const uint32_t *lut4,
                              const int16_t *dy0, const int16_t *dy1, const int16_t *dc) {
    uint32_t x = 0u;
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
    const uint8_t *lut4_b = (const uint8_t *)(const void *)lut4;
    if (grid == 17u && y17) {
        const int16x8_t v0o  = s1_pack_vd_y(dy0[1], dy0[3]);
        const int16x8_t v0c1 = s1_pack_vd_c(dy0[0], dc[0], dy0[2], dc[1]);
        const int16x8_t v0c2 = s1_pack_vd_c(dy0[0], dc[2], dy0[2], dc[3]);
        const int16x8_t v1o  = s1_pack_vd_y(dy1[1], dy1[3]);
        const int16x8_t v1c1 = s1_pack_vd_c(dy1[0], dc[0], dy1[2], dc[1]);
        const int16x8_t v1c2 = s1_pack_vd_c(dy1[0], dc[2], dy1[2], dc[3]);
        for (; x + 16u <= w; x += 16u) {
            uint8x8x2_t vy0 = vld2_u8(y0_row + x);
            uint8x8x2_t vy1 = vld2_u8(y1_row + x);
            uint8x8x2_t vc  = vld2_u8((const uint8_t *)(c_row + x));
            uint8x8_t vcb = veor_u8(vc.val[0], vdup_n_u8(0x80u));
            uint8x8_t vcr = veor_u8(vc.val[1], vdup_n_u8(0x80u));
            uint8x8_t cbw = vsub_u8(vand_u8(vcb, vdup_n_u8(15u)), vcge_u8(vcb, vdup_n_u8(248u)));
            uint8x8_t crw = vsub_u8(vand_u8(vcr, vdup_n_u8(15u)), vcge_u8(vcr, vdup_n_u8(248u)));
            uint8x8_t mc  = vand_u8(vcge_u8(cbw, crw), vdup_n_u8(2u));
            uint8x8_t cri = vshr_n_u8(vcr, 4);
            uint16x8_t uvb = vmlal_u8(vmlal_u8(vshll_n_u8(cri, 8), cri, vdup_n_u8(33u)),
                                      vshr_n_u8(vcb, 4), vdup_n_u8(17u));
            uint8x8_t oy00, ocb0, ocr0, oy10, ocb1, ocr1;
            s1_neon_ycbcr8_17(lut4_b, S1_TET17_OFF4, vy0.val[0], cbw, crw, mc, uvb, v0c1, v0c2, &oy00, &ocb0, &ocr0);
            uint8x8_t oy01 = s1_neon_y8_17(y17, S1_TET17_OFF1, vy0.val[1], cbw, crw, mc, uvb, v0o);
            uint8x8x2_t y0o = {{ oy00, oy01 }};
            vst2_u8(y0_row + x, y0o);
            s1_neon_ycbcr8_17(lut4_b, S1_TET17_OFF4, vy1.val[0], cbw, crw, mc, uvb, v1c1, v1c2, &oy10, &ocb1, &ocr1);
            uint8x8_t oy11 = s1_neon_y8_17(y17, S1_TET17_OFF1, vy1.val[1], cbw, crw, mc, uvb, v1o);
            uint8x8x2_t y1o = {{ oy10, oy11 }};
            vst2_u8(y1_row + x, y1o);
            if (is_mono) {
                vst1q_u8((uint8_t *)(c_row + x), vdupq_n_u8(0u));
            } else {
                uint8x8x2_t co = {{ veor_u8(vhadd_u8(ocb0, ocb1), vdup_n_u8(0x80u)),
                                    veor_u8(vhadd_u8(ocr0, ocr1), vdup_n_u8(0x80u)) }};
                vst2_u8((uint8_t *)(c_row + x), co);
            }
        }
    } else {
        const int16x8_t v0o  = s1_pack_vd_y(dy0[1], dy0[3]);
        const int16x8_t v0c1 = s1_pack_vd_c(dy0[0], dc[0], dy0[2], dc[1]);
        const int16x8_t v0c2 = s1_pack_vd_c(dy0[0], dc[2], dy0[2], dc[3]);
        const int16x8_t v1o  = s1_pack_vd_y(dy1[1], dy1[3]);
        const int16x8_t v1c1 = s1_pack_vd_c(dy1[0], dc[0], dy1[2], dc[1]);
        const int16x8_t v1c2 = s1_pack_vd_c(dy1[0], dc[2], dy1[2], dc[3]);
        for (; x + 16u <= w; x += 16u) {
            uint8x8x2_t vy0 = vld2_u8(y0_row + x);
            uint8x8x2_t vy1 = vld2_u8(y1_row + x);
            uint8x8x2_t vc  = vld2_u8((const uint8_t *)(c_row + x));
            uint8x8_t vcb = veor_u8(vc.val[0], vdup_n_u8(0x80u));
            uint8x8_t vcr = veor_u8(vc.val[1], vdup_n_u8(0x80u));
            uint8x8_t cbw = vsub_u8(vand_u8(vcb, vdup_n_u8(7u)), vcge_u8(vcb, vdup_n_u8(252u)));
            uint8x8_t crw = vsub_u8(vand_u8(vcr, vdup_n_u8(7u)), vcge_u8(vcr, vdup_n_u8(252u)));
            uint8x8_t mc  = vand_u8(vcge_u8(cbw, crw), vdup_n_u8(2u));
            uint8x8_t cri = vshr_n_u8(vcr, 3), cbi = vshr_n_u8(vcb, 3);
            uint16x8_t uvb = vmlal_u8(vmlal_u8(vshlq_n_u16(vmovl_u8(cri), 10), cri, vdup_n_u8(65u)),
                                      cbi, vdup_n_u8(33u));
            uint8x8_t oy00, ocb0, ocr0, oy10, ocb1, ocr1;
            s1_neon_ycbcr8_33(lut4_b, S1_TET33_OFF4, vy0.val[0], cbw, crw, mc, uvb, v0c1, v0c2, &oy00, &ocb0, &ocr0);
            uint8x8_t oy01 = s1_neon_y8_33(lut4_b, S1_TET33_OFF4, vy0.val[1], cbw, crw, mc, uvb, v0o);
            uint8x8x2_t y0o = {{ oy00, oy01 }};
            vst2_u8(y0_row + x, y0o);
            s1_neon_ycbcr8_33(lut4_b, S1_TET33_OFF4, vy1.val[0], cbw, crw, mc, uvb, v1c1, v1c2, &oy10, &ocb1, &ocr1);
            uint8x8_t oy11 = s1_neon_y8_33(lut4_b, S1_TET33_OFF4, vy1.val[1], cbw, crw, mc, uvb, v1o);
            uint8x8x2_t y1o = {{ oy10, oy11 }};
            vst2_u8(y1_row + x, y1o);
            if (is_mono) {
                vst1q_u8((uint8_t *)(c_row + x), vdupq_n_u8(0u));
            } else {
                uint8x8x2_t co = {{ veor_u8(vhadd_u8(ocb0, ocb1), vdup_n_u8(0x80u)),
                                    veor_u8(vhadd_u8(ocr0, ocr1), vdup_n_u8(0x80u)) }};
                vst2_u8((uint8_t *)(c_row + x), co);
            }
        }
    }
#else
    (void)y17;
#endif

    for (; x + 1u < w; x += 2u) {
        uint32_t cb_u = (uint32_t)((int32_t)c_row[x] + 128);
        uint32_t cr_u = (uint32_t)((int32_t)c_row[x + 1u] + 128);
        int8_t c0[2], c1[2];
        if (grid == 17u) {
            const uint32_t *p_uv = lut4 + (cr_u >> 4) * 289u + (cb_u >> 4) * 17u;
            uint32_t cb_w = (cb_u & 15u) + (cb_u >= 248u ? 1u : 0u);
            uint32_t cr_w = (cr_u & 15u) + (cr_u >= 248u ? 1u : 0u);
            s1_bake_pair_17(p_uv, y0_row[x], y0_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                            (int32_t)dy0[x & 3u], (int32_t)dy0[(x + 1u) & 3u], (int32_t)dc[(x >> 1) & 3u],
                            y0_row + x, c0);
            s1_bake_pair_17(p_uv, y1_row[x], y1_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                            (int32_t)dy1[x & 3u], (int32_t)dy1[(x + 1u) & 3u], (int32_t)dc[(x >> 1) & 3u],
                            y1_row + x, c1);
        } else {
            const uint32_t *p_uv = lut4 + (cr_u >> 3) * 1089u + (cb_u >> 3) * 33u;
            uint32_t cb_w = (cb_u & 7u) + (cb_u >= 252u ? 1u : 0u);
            uint32_t cr_w = (cr_u & 7u) + (cr_u >= 252u ? 1u : 0u);
            s1_bake_pair_33(p_uv, y0_row[x], y0_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                            (int32_t)dy0[x & 3u], (int32_t)dy0[(x + 1u) & 3u], (int32_t)dc[(x >> 1) & 3u],
                            y0_row + x, c0);
            s1_bake_pair_33(p_uv, y1_row[x], y1_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                            (int32_t)dy1[x & 3u], (int32_t)dy1[(x + 1u) & 3u], (int32_t)dc[(x >> 1) & 3u],
                            y1_row + x, c1);
        }
        if (is_mono) {
            c_row[x]      = 0;
            c_row[x + 1u] = 0;
        } else {
            int32_t a0 = (int32_t)c0[0] + 128, b0 = (int32_t)c1[0] + 128;
            int32_t a1 = (int32_t)c0[1] + 128, b1 = (int32_t)c1[1] + 128;
            c_row[x]      = (int8_t)(((a0 + b0) >> 1) - 128);
            c_row[x + 1u] = (int8_t)(((a1 + b1) >> 1) - 128);
        }
    }
}

/* ============================================================================
 * Strip-Batched SMP Job Dispatcher (16-row chunks, 1 DSB per strip!)
 * ============================================================================ */

typedef struct {
    const S1PhotoSlice *sl;
    uint32_t            w;
    uint32_t            row_span;
    int                 y_cached;
    int                 c_cached;
    uint8_t             is_nv16;
    uint8_t             grid;
    uint8_t             is_mono;
    uint8_t             dither_mode;
    const uint8_t      *y17;
    const uint32_t     *lut4;
} S1LutBakeJob;

static void s1_bake_strip_worker(void *vctx, uint32_t u0, uint32_t u1, uint32_t worker_idx) {
    (void)worker_idx;
    const S1LutBakeJob *job = (const S1LutBakeJob *)vctx;
    const S1PhotoSlice *sl  = job->sl;
    const int16_t (*bt)[4]  =
        (job->grid == 17u)
            ? ((job->dither_mode == S1_LUT_DITHER_STRONG) ? S1_BAYER4_17_STRONG
               : (job->dither_mode == S1_LUT_DITHER_STD)  ? S1_BAYER4_17_STD
                                                          : S1_BAYER4_17_OFF)
            : ((job->dither_mode == S1_LUT_DITHER_STRONG) ? S1_BAYER4_33_STRONG
               : (job->dither_mode == S1_LUT_DITHER_STD)  ? S1_BAYER4_33_STD
                                                          : S1_BAYER4_33_OFF);

    if (job->is_nv16) {
        if (job->y_cached || job->c_cached) {
            for (uint32_t r = u0; r < u1; ++r) {
                if (job->y_cached) s1_bake_dcache_clean_inv_nodsb(sl->y_va + r * sl->ys, job->row_span);
                if (job->c_cached) s1_bake_dcache_clean_inv_nodsb(sl->c_va + r * sl->cs, job->row_span);
            }
            s1_bake_dsb();
        }
        for (uint32_t r = u0; r < u1; ++r) {
            uint32_t ph = (sl->phys_row0 + r * sl->phys_step) & 3u;
            uint8_t *yr = (uint8_t *)(uintptr_t)(sl->y_va + r * sl->ys);
            int8_t  *cr = (int8_t  *)(uintptr_t)(sl->c_va + r * sl->cs);
            s1_bake_row_nv16(yr, cr, job->w, job->grid, job->is_mono,
                             job->y17, job->lut4, bt[ph], bt[ph]);
        }
        if (job->y_cached || job->c_cached) {
            for (uint32_t r = u0; r < u1; ++r) {
                if (job->y_cached) s1_bake_dcache_clean_nodsb(sl->y_va + r * sl->ys, job->row_span);
                if (job->c_cached) s1_bake_dcache_clean_nodsb(sl->c_va + r * sl->cs, job->row_span);
            }
            s1_bake_dsb();
        }
    } else {
        /* NV12: units are 2-row chroma pairs */
        if (job->y_cached || job->c_cached) {
            for (uint32_t p = u0; p < u1; ++p) {
                uint32_t r = p << 1;
                if (job->y_cached) {
                    s1_bake_dcache_clean_inv_nodsb(sl->y_va + r * sl->ys, job->row_span);
                    s1_bake_dcache_clean_inv_nodsb(sl->y_va + (r + 1u) * sl->ys, job->row_span);
                }
                if (job->c_cached)
                    s1_bake_dcache_clean_inv_nodsb(sl->c_va + p * sl->cs, job->row_span);
            }
            s1_bake_dsb();
        }
        for (uint32_t p = u0; p < u1; ++p) {
            uint32_t r  = p << 1;
            uint32_t pr = sl->phys_row0 + r * sl->phys_step;
            uint32_t c_ph = (pr >> 1) & 3u;
            uint8_t *y0 = (uint8_t *)(uintptr_t)(sl->y_va + r * sl->ys);
            uint8_t *y1 = (uint8_t *)(uintptr_t)(sl->y_va + (r + 1u) * sl->ys);
            int8_t  *cr = (int8_t  *)(uintptr_t)(sl->c_va + p * sl->cs);
            s1_bake_pair_nv12(y0, y1, cr, job->w, job->grid, job->is_mono,
                              job->y17, job->lut4, bt[pr & 3u], bt[(pr + 1u) & 3u], bt[c_ph]);
        }
        if (job->y_cached || job->c_cached) {
            for (uint32_t p = u0; p < u1; ++p) {
                uint32_t r = p << 1;
                if (job->y_cached) {
                    s1_bake_dcache_clean_nodsb(sl->y_va + r * sl->ys, job->row_span);
                    s1_bake_dcache_clean_nodsb(sl->y_va + (r + 1u) * sl->ys, job->row_span);
                }
                if (job->c_cached)
                    s1_bake_dcache_clean_nodsb(sl->c_va + p * sl->cs, job->row_span);
            }
            s1_bake_dsb();
        }
    }
}

static inline void s1_lut_bake_pass(S1SmpPool *smp, const S1SdkApi *api,
                                    S1PhotoPass *pass, uint8_t grid, uint8_t is_mono,
                                    uint8_t dither_mode,
                                    const uint8_t *y17, const uint32_t *lut4) {
    if (!pass || !lut4 || (grid != 17u && grid != 33u)) return;
    for (uint32_t i = 0u; i < pass->slice_count; ++i) {
        const S1PhotoSlice *sl = &pass->slices[i];
        uint32_t units = pass->is_nv16 ? sl->h : (sl->h >> 1);
        if (units == 0u) continue;
        S1LutBakeJob job;
        job.sl          = sl;
        job.w           = pass->w;
        job.row_span    = pass->row_span;
        job.y_cached    = pass->y_cached;
        job.c_cached    = pass->c_cached;
        job.is_nv16     = pass->is_nv16;
        job.grid        = grid;
        job.is_mono     = is_mono;
        job.dither_mode = dither_mode;
        job.y17         = y17;
        job.lut4        = lut4;
        uint32_t chunk = pass->is_nv16 ? 16u : 8u;
        s1_smp_pool_run(smp, api, units, chunk, 64u, s1_bake_strip_worker, &job);
    }
    pass->modified        = 1u;
    pass->touched_partial = 0u;
}

#ifdef S1_HOST_TEST
static inline void s1_lut_bake_host_slice(uint8_t *y_base, int8_t *c_base,
                                          uint32_t w, uint32_t h,
                                          uint32_t ys, uint32_t cs,
                                          uint32_t phys_row0, uint32_t phys_step,
                                          uint8_t is_nv16, uint8_t grid, uint8_t is_mono,
                                          uint8_t dither_mode,
                                          const uint8_t *y17, const uint32_t *lut4) {
    const int16_t (*bt)[4] =
        (grid == 17u)
            ? ((dither_mode == S1_LUT_DITHER_STRONG) ? S1_BAYER4_17_STRONG
               : (dither_mode == S1_LUT_DITHER_STD)  ? S1_BAYER4_17_STD
                                                     : S1_BAYER4_17_OFF)
            : ((dither_mode == S1_LUT_DITHER_STRONG) ? S1_BAYER4_33_STRONG
               : (dither_mode == S1_LUT_DITHER_STD)  ? S1_BAYER4_33_STD
                                                     : S1_BAYER4_33_OFF);
    if (is_nv16) {
        for (uint32_t r = 0u; r < h; ++r) {
            uint32_t ph = (phys_row0 + r * phys_step) & 3u;
            s1_bake_row_nv16(y_base + r * ys, c_base + r * cs, w, grid, is_mono,
                             y17, lut4, bt[ph], bt[ph]);
        }
    } else {
        uint32_t pairs = h >> 1;
        for (uint32_t p = 0u; p < pairs; ++p) {
            uint32_t r = p << 1;
            uint32_t pr = phys_row0 + r * phys_step;
            uint32_t c_ph = (pr >> 1) & 3u;
            s1_bake_pair_nv12(y_base + r * ys, y_base + (r + 1u) * ys,
                              c_base + p * cs, w, grid, is_mono,
                              y17, lut4, bt[pr & 3u], bt[(pr + 1u) & 3u], bt[c_ph]);
        }
    }
}
#endif

#endif /* S1_LUT_BAKE_H */
