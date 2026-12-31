/* Lutista+ (DC-S1 V2.40) High-Speed Direct-YCbCr 17^3 & 33^3 JPEG Photo Baker.
 *
 * Features:
 *   - Supports NV16 (4:2:2) & NV12 (4:2:0) in-place baking across 17^3 and 33^3 LUTs
 *   - Exact L1-hot Monochrome fast path (0-LSB identical when all nodes Cb==Cr==128)
 *   - Zero-DC-Bias 32x32 Ulichney Void-and-Cluster Blue Noise Dithering (PB3 heap, 0 .rodata):
 *       * OFF    : constant +4 (33^3) / +8 (17^3), 100% 0-LSB exact identity
 *       * STD    : [-1..+8] (33^3, mean 3.5) / [-2..+17] (17^3, mean 7.5), +/-0.625 LSB
 *       * STRONG : [-8..+15] (33^3, mean 3.5) / [-16..+31] (17^3, mean 7.5), +/-1.5 LSB
 *       * DEBAND : Pre-LUT 4-tap Adaptive Spatial Debanding (10-bit Q2 Y/Cb/Cr) feeding
 *                  direct Q2 tetrahedral 33^3 (>>5) / 17^3 (>>6) + Blue Noise output dither!
 *                  Eliminates 3-6 LSB 8-bit V-Log banding cliffs while keeping edges 0-LSB crisp.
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
    S1_LUT_DITHER_DEBAND = 3,
};

/* ============================================================================
 * Zero-DC-Bias 32x32 Void-and-Cluster Blue Noise Tile (PB3 Heap-Resident)
 *   Every value 0..255 appears EXACTLY 4 times -> exact mean 127.5.
 *   Symmetric pair mapping guarantees exact zero DC bias for every shift:
 *     >>3: pair sum =  7 (mean  3.5)   >>4: pair sum = 15 (mean  7.5)
 *     >>5: pair sum = 31 (mean 15.5)   >>6: pair sum = 63 (mean 31.5)
 * ============================================================================ */

/* Pre-packed 64B-aligned NEON int16x8_t dither vectors per row (320 B/row = 5 cache lines,
 * 100% L1-hot, ZERO stack spills / store-forwarding stalls in 16-pixel ARMv7 NEON loops!) */
typedef struct S1BnRowPack {
    int16_t cpack[16 * 8]; /* 4 x 16px blocks x 4 even-pairs x 8 lanes (Y0,Cb0,Cr0,0,Y2,Cb1,Cr1,0) */
    int16_t opack[2 * 8];  /* 2 x 16px halves x 8 odd-Y lanes */
    int16_t epack[2 * 8];  /* 2 x 16px halves x 8 even-Y lanes (mono fast path) */
} S1BnRowPack;

typedef struct S1BlueNoise32 {
    uint8_t     u8[32][32]         __attribute__((aligned(64))); /* 0..255, exact count 4 each */
    int8_t      q3_off[32]         __attribute__((aligned(64))); /* constant +4 */
    int8_t      q4_off[32]         __attribute__((aligned(64))); /* constant +8 */
    int8_t      q3_std[32][32]     __attribute__((aligned(64))); /* [-1..+8],   mean  3.5 */
    int8_t      q3_strong[32][32]  __attribute__((aligned(64))); /* [-8..+15],  mean  3.5 */
    int8_t      q4_std[32][32]     __attribute__((aligned(64))); /* [-2..+17],  mean  7.5 */
    int8_t      q4_strong[32][32]  __attribute__((aligned(64))); /* [-16..+31], mean  7.5 */
    int8_t      q5_deband[32][32]  __attribute__((aligned(64))); /* [-8..+39],  mean 15.5 */
    int8_t      q6_deband[32][32]  __attribute__((aligned(64))); /* [-16..+79], mean 31.5 */
    S1BnRowPack p_q3_off           __attribute__((aligned(64)));
    S1BnRowPack p_q4_off           __attribute__((aligned(64)));
    S1BnRowPack p_q3_std[32]       __attribute__((aligned(64)));
    S1BnRowPack p_q3_strong[32]    __attribute__((aligned(64)));
    S1BnRowPack p_q4_std[32]       __attribute__((aligned(64)));
    S1BnRowPack p_q4_strong[32]    __attribute__((aligned(64)));
    S1BnRowPack p_q5_deband[32]    __attribute__((aligned(64)));
    S1BnRowPack p_q6_deband[32]    __attribute__((aligned(64)));
    uint8_t     ready;
} S1BlueNoise32;

static void s1_bn32_pack_row(S1BnRowPack *dst, const int8_t *dy, const int8_t *dc) {
    for (uint32_t b = 0u; b < 4u; ++b) {
        uint32_t x0  = (b & 1u) << 4;
        uint32_t cx0 = b << 3;
        int16_t *cp  = dst->cpack + (b << 5);
        for (uint32_t k = 0u; k < 4u; ++k) {
            uint32_t lx  = x0 + (k << 2);
            uint32_t cx  = cx0 + (k << 1);
            int16_t *v   = cp + (k << 3);
            v[0] = dy[lx];      v[1] = dc[cx & 31u];        v[2] = dc[(cx + 16u) & 31u]; v[3] = 0;
            v[4] = dy[lx + 2u]; v[5] = dc[(cx + 1u) & 31u]; v[6] = dc[(cx + 17u) & 31u]; v[7] = 0;
        }
    }
    for (uint32_t h = 0u; h < 2u; ++h) {
        uint32_t x0 = h << 4;
        for (uint32_t k = 0u; k < 8u; ++k) {
            dst->epack[(h << 3) + k] = dy[x0 + (k << 1)];
            dst->opack[(h << 3) + k] = dy[x0 + (k << 1) + 1u];
        }
    }
}

static void s1_bn32_pack_table(S1BnRowPack dst[32], const int8_t tbl[32][32]) {
    for (uint32_t r = 0u; r < 32u; ++r)
        s1_bn32_pack_row(&dst[r], tbl[r], tbl[(r + 11u) & 31u]);
}

static inline int8_t s1_bn_sym(uint8_t b, int32_t base_lo, int32_t amp) {
    if (b < 128u)
        return (int8_t)(base_lo - (((int32_t)(127u - b) * amp) >> 7));
    return (int8_t)((base_lo + 1) + (((int32_t)(b - 128u) * amp) >> 7));
}

static void s1_bn32_add_energy(int32_t *eng, uint32_t idx, int32_t sign) {
    static const uint8_t k_g1d[4] = { 16u, 13u, 7u, 2u }; /* separable 7x7 Gaussian sigma=1.5 */
    uint32_t y = idx >> 5, x = idx & 31u;
    for (int32_t dy = -3; dy <= 3; ++dy) {
        uint32_t ry = ((uint32_t)(y + (uint32_t)dy) & 31u) << 5;
        int32_t  ky = sign * (int32_t)k_g1d[dy < 0 ? -dy : dy];
        for (int32_t dx = -3; dx <= 3; ++dx) {
            uint32_t rx = (uint32_t)(x + (uint32_t)dx) & 31u;
            eng[ry | rx] += ky * (int32_t)k_g1d[dx < 0 ? -dx : dx];
        }
    }
}

/* Generates a genuine 32x32 Void-and-Cluster Blue Noise rank matrix in ~2-3 ms (once at init).
 * Requires scratch_12k >= 12,288 bytes (4-byte aligned, e.g. s_mem->optics.glow_a). */
static __attribute__((noinline)) void s1_bn32_init(S1BlueNoise32 *bn, void *scratch_12k) {
    if (!bn || !scratch_12k) return;
    uint8_t  *pat  = (uint8_t  *)scratch_12k;
    uint8_t  *pat0 = pat + 1024u;
    uint16_t *rank = (uint16_t *)(pat0 + 1024u);
    int32_t  *eng  = (int32_t  *)((uint8_t *)scratch_12k + 4096u);
    int32_t  *eng0 = eng + 1024u;

    for (uint32_t i = 0u; i < 1024u; ++i) {
        pat[i] = 0u;
        eng[i] = 0;
        rank[i] = 0u;
    }

    uint32_t st = 0x2468ACE1u;
    uint32_t cnt = 0u;
    while (cnt < 100u) {
        st ^= st << 13; st ^= st >> 17; st ^= st << 5;
        uint32_t idx = st & 1023u;
        if (!pat[idx]) {
            pat[idx] = 1u;
            s1_bn32_add_energy(eng, idx, 1);
            cnt++;
        }
    }

    /* Relax initial binary pattern by swapping tightest cluster with largest void */
    for (uint32_t it = 0u; it < 80u; ++it) {
        uint32_t bc = 0u, bv = 0u;
        int32_t  bce = -1, bve = 0x7FFFFFFF;
        for (uint32_t i = 0u; i < 1024u; ++i) {
            if (pat[i] && eng[i] > bce) { bce = eng[i]; bc = i; }
        }
        pat[bc] = 0u;
        s1_bn32_add_energy(eng, bc, -1);
        for (uint32_t i = 0u; i < 1024u; ++i) {
            if (!pat[i] && eng[i] < bve) { bve = eng[i]; bv = i; }
        }
        pat[bv] = 1u;
        s1_bn32_add_energy(eng, bv, 1);
        if (bv == bc) break;
    }

    for (uint32_t i = 0u; i < 1024u; ++i) { pat0[i] = pat[i]; eng0[i] = eng[i]; }

    /* Phase 1: rank 99..0 by removing tightest cluster */
    for (int32_t r = (int32_t)cnt - 1; r >= 0; --r) {
        uint32_t bc = 0u;
        int32_t  bce = -1;
        for (uint32_t i = 0u; i < 1024u; ++i) {
            if (pat[i] && eng[i] > bce) { bce = eng[i]; bc = i; }
        }
        pat[bc] = 0u;
        s1_bn32_add_energy(eng, bc, -1);
        rank[bc] = (uint16_t)r;
    }

    /* Phase 2: rank 100..511 by filling largest void */
    for (uint32_t i = 0u; i < 1024u; ++i) { pat[i] = pat0[i]; eng[i] = eng0[i]; }
    for (uint32_t r = cnt; r < 512u; ++r) {
        uint32_t bv = 0u;
        int32_t  bve = 0x7FFFFFFF;
        for (uint32_t i = 0u; i < 1024u; ++i) {
            if (!pat[i] && eng[i] < bve) { bve = eng[i]; bv = i; }
        }
        pat[bv] = 1u;
        s1_bn32_add_energy(eng, bv, 1);
        rank[bv] = (uint16_t)r;
    }

    /* Phase 3: invert remaining 512 zeros and remove tightest clusters -> ranks 512..1023 */
    for (uint32_t i = 0u; i < 1024u; ++i) { pat[i] = (uint8_t)(1u - pat[i]); eng[i] = 0; }
    for (uint32_t i = 0u; i < 1024u; ++i) {
        if (pat[i]) s1_bn32_add_energy(eng, i, 1);
    }
    for (uint32_t r = 512u; r < 1024u; ++r) {
        uint32_t bc = 0u;
        int32_t  bce = -1;
        for (uint32_t i = 0u; i < 1024u; ++i) {
            if (pat[i] && eng[i] > bce) { bce = eng[i]; bc = i; }
        }
        pat[bc] = 0u;
        s1_bn32_add_energy(eng, bc, -1);
        rank[bc] = (uint16_t)r;
    }

    for (uint32_t x = 0u; x < 32u; ++x) {
        bn->q3_off[x] = 4;
        bn->q4_off[x] = 8;
    }
    for (uint32_t y = 0u; y < 32u; ++y) {
        for (uint32_t x = 0u; x < 32u; ++x) {
            uint8_t b = (uint8_t)(rank[(y << 5) | x] >> 2);
            bn->u8[y][x]        = b;
            bn->q3_std[y][x]    = s1_bn_sym(b,  3,  5);
            bn->q3_strong[y][x] = s1_bn_sym(b,  3, 12);
            bn->q4_std[y][x]    = s1_bn_sym(b,  7, 10);
            bn->q4_strong[y][x] = s1_bn_sym(b,  7, 24);
            bn->q5_deband[y][x] = s1_bn_sym(b, 15, 24);
            bn->q6_deband[y][x] = s1_bn_sym(b, 31, 48);
        }
    }
    s1_bn32_pack_row(&bn->p_q3_off, bn->q3_off, bn->q3_off);
    s1_bn32_pack_row(&bn->p_q4_off, bn->q4_off, bn->q4_off);
    s1_bn32_pack_table(bn->p_q3_std,    bn->q3_std);
    s1_bn32_pack_table(bn->p_q3_strong, bn->q3_strong);
    s1_bn32_pack_table(bn->p_q4_std,    bn->q4_std);
    s1_bn32_pack_table(bn->p_q4_strong, bn->q4_strong);
    s1_bn32_pack_table(bn->p_q5_deband, bn->q5_deband);
    s1_bn32_pack_table(bn->p_q6_deband, bn->q6_deband);
    bn->ready = 1u;
}

#ifdef S1_HOST_TEST
static const S1BlueNoise32 *s1_bn32_host_default(void) {
    static S1BlueNoise32 s_host_bn;
    static uint32_t s_host_bn_scr[4096];
    if (!s_host_bn.ready)
        s1_bn32_init(&s_host_bn, s_host_bn_scr);
    return &s_host_bn;
}
#endif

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
 * Portable Scalar Bit-Exact Tetrahedral Pair Evaluators (17^3 & 33^3, 8b & Q2)
 * Used directly on host tests and as the <16 px tail on ARMv7 NEON.
 * ============================================================================ */

static __attribute__((noinline)) void s1_bake_pair_17(const uint32_t *p_uv, uint8_t y0, uint8_t y1,
                                   uint32_t cb_w, uint32_t cr_w, int cb_ge_cr,
                                   int32_t dy0, int32_t dy1, int32_t dcb, int32_t dcr,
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
    int32_t ocb = (int32_t)(((c0>>8)&0xFFu)*k0 + ((c1>>8)&0xFFu)*k1 + ((c2>>8)&0xFFu)*k2 + ((c3>>8)&0xFFu)*k3) + dcb;
    int32_t ocr = (int32_t)(((c0>>16)&0xFFu)*k0 + ((c1>>16)&0xFFu)*k1 + ((c2>>16)&0xFFu)*k2 + ((c3>>16)&0xFFu)*k3) + dcr;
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

static __attribute__((noinline)) void s1_bake_pair_33(const uint32_t *p_uv, uint8_t y0, uint8_t y1,
                                   uint32_t cb_w, uint32_t cr_w, int cb_ge_cr,
                                   int32_t dy0, int32_t dy1, int32_t dcb, int32_t dcr,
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
    int32_t ocb = (int32_t)(((c0>>8)&0xFFu)*k0 + ((c1>>8)&0xFFu)*k1 + ((c2>>8)&0xFFu)*k2 + ((c3>>8)&0xFFu)*k3) + dcb;
    int32_t ocr = (int32_t)(((c0>>16)&0xFFu)*k0 + ((c1>>16)&0xFFu)*k1 + ((c2>>16)&0xFFu)*k2 + ((c3>>16)&0xFFu)*k3) + dcr;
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

/* 10-bit Q2 (0..1020) Tetrahedral Pair Evaluator (supports both 33^3 >>5 and 17^3 >>6) */
static inline uint32_t s1_q2_w33(uint32_t v) {
    return (v & 31u) + ((v > 1004u) ? ((v - 1004u) >> 2) : 0u);
}
static inline uint32_t s1_q2_w17(uint32_t v) {
    return (v & 63u) + ((v > 988u) ? ((v - 988u) >> 3) : 0u);
}

static __attribute__((noinline)) void s1_bake_pair_q2(const uint32_t *lut4, uint8_t grid,
                                   uint16_t y0, uint16_t y1, uint16_t cb_q2, uint16_t cr_q2,
                                   int32_t dy0, int32_t dy1, int32_t dcb, int32_t dcr,
                                   uint8_t *yp, int8_t *cp) {
    uint32_t scb, scr, s_diag, sh, scale;
    uint32_t yi0, yi1, yw0, yw1, cbi, cri, cb_w, cr_w;
    if (grid == 17u) {
        scb = 17u; scr = 289u; s_diag = 307u; sh = 6u; scale = 64u;
        yi0 = y0 >> 6; yw0 = s1_q2_w17(y0);
        yi1 = y1 >> 6; yw1 = s1_q2_w17(y1);
        cbi = cb_q2 >> 6; cb_w = s1_q2_w17(cb_q2);
        cri = cr_q2 >> 6; cr_w = s1_q2_w17(cr_q2);
    } else {
        scb = 33u; scr = 1089u; s_diag = 1123u; sh = 5u; scale = 32u;
        yi0 = y0 >> 5; yw0 = s1_q2_w33(y0);
        yi1 = y1 >> 5; yw1 = s1_q2_w33(y1);
        cbi = cb_q2 >> 5; cb_w = s1_q2_w33(cb_q2);
        cri = cr_q2 >> 5; cr_w = s1_q2_w33(cr_q2);
    }
    const uint32_t *p_uv = lut4 + cri * scr + cbi * scb;
    int cb_ge_cr = (cb_w >= cr_w);

    const uint32_t *p0 = p_uv + yi0;
    uint32_t c0 = p0[0], c3 = p0[s_diag], c1, c2, w1, w2, w3;
    if (cb_ge_cr) {
        if (yw0 >= cb_w)      { c1 = p0[1];   c2 = p0[scb + 1u]; w1 = yw0;  w2 = cb_w; w3 = cr_w; }
        else if (yw0 >= cr_w) { c1 = p0[scb]; c2 = p0[scb + 1u]; w1 = cb_w; w2 = yw0;  w3 = cr_w; }
        else                  { c1 = p0[scb]; c2 = p0[scr + scb];w1 = cb_w; w2 = cr_w; w3 = yw0;  }
    } else {
        if (yw0 >= cr_w)      { c1 = p0[1];   c2 = p0[scr + 1u]; w1 = yw0;  w2 = cr_w; w3 = cb_w; }
        else if (yw0 >= cb_w) { c1 = p0[scr]; c2 = p0[scr + 1u]; w1 = cr_w; w2 = yw0;  w3 = cb_w; }
        else                  { c1 = p0[scr]; c2 = p0[scr + scb];w1 = cr_w; w2 = cb_w; w3 = yw0;  }
    }
    uint32_t k0 = scale - w1, k1 = w1 - w2, k2 = w2 - w3, k3 = w3;
    int32_t oy0 = (int32_t)((c0 & 0xFFu)*k0 + (c1 & 0xFFu)*k1 + (c2 & 0xFFu)*k2 + (c3 & 0xFFu)*k3) + dy0;
    yp[0] = s1_bake_shr_clamp_u8(oy0, sh);
    if (cp) {
        int32_t ocb = (int32_t)(((c0>>8)&0xFFu)*k0 + ((c1>>8)&0xFFu)*k1 + ((c2>>8)&0xFFu)*k2 + ((c3>>8)&0xFFu)*k3) + dcb;
        int32_t ocr = (int32_t)(((c0>>16)&0xFFu)*k0 + ((c1>>16)&0xFFu)*k1 + ((c2>>16)&0xFFu)*k2 + ((c3>>16)&0xFFu)*k3) + dcr;
        cp[0] = (int8_t)((int32_t)s1_bake_shr_clamp_u8(ocb, sh) - 128);
        cp[1] = (int8_t)((int32_t)s1_bake_shr_clamp_u8(ocr, sh) - 128);
    }

    const uint8_t *p1b = (const uint8_t *)(p_uv + yi1);
    uint32_t q0 = p1b[0], q3 = p1b[s_diag << 2], q1, q2, u1, u2, u3;
    if (cb_ge_cr) {
        if (yw1 >= cb_w)      { q1 = p1b[4];        q2 = p1b[(scb + 1u) << 2]; u1 = yw1;  u2 = cb_w; u3 = cr_w; }
        else if (yw1 >= cr_w) { q1 = p1b[scb << 2]; q2 = p1b[(scb + 1u) << 2]; u1 = cb_w; u2 = yw1;  u3 = cr_w; }
        else                  { q1 = p1b[scb << 2]; q2 = p1b[(scr + scb) << 2];u1 = cb_w; u2 = cr_w; u3 = yw1;  }
    } else {
        if (yw1 >= cr_w)      { q1 = p1b[4];        q2 = p1b[(scr + 1u) << 2]; u1 = yw1;  u2 = cr_w; u3 = cb_w; }
        else if (yw1 >= cb_w) { q1 = p1b[scr << 2]; q2 = p1b[(scr + 1u) << 2]; u1 = cr_w; u2 = yw1;  u3 = cb_w; }
        else                  { q1 = p1b[scr << 2]; q2 = p1b[(scr + scb) << 2];u1 = cr_w; u2 = cb_w; u3 = yw1;  }
    }
    int32_t oy1 = (int32_t)(q0*(scale - u1) + q1*(u1 - u2) + q2*(u2 - u3) + q3*u3) + dy1;
    yp[1] = s1_bake_shr_clamp_u8(oy1, sh);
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
                                     const int16_t *cp,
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
    S1_EVEN2_INTERP(S1_GATHER_C17_PAIR, lut4_b, tet4, gb, 0, 1, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp),      td0, td1, td2, td3, 4, r01);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C17_PAIR, lut4_b, tet4, gb, 2, 3, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp + 8),  td0, td1, td2, td3, 4, r23);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C17_PAIR, lut4_b, tet4, gb, 4, 5, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp + 16), td0, td1, td2, td3, 4, r45);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C17_PAIR, lut4_b, tet4, gb, 6, 7, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp + 24), td0, td1, td2, td3, 4, r67);
    uint8x16x2_t u0  = vuzpq_u8(vcombine_u8(r01, r23), vcombine_u8(r45, r67));
    uint8x8x2_t  ycr = vuzp_u8(vget_low_u8(u0.val[0]), vget_high_u8(u0.val[0]));
    uint8x8x2_t  cbz = vuzp_u8(vget_low_u8(u0.val[1]), vget_high_u8(u0.val[1]));
    *oy = ycr.val[0]; *ocb = cbz.val[0]; *ocr = ycr.val[1];
}

__attribute__((optimize("O3"), always_inline))
static inline void s1_neon_ycbcr8_33(const uint8_t *lut4_b, const uint32_t *tet4,
                                     uint8x8_t vy, uint8x8_t cbw, uint8x8_t crw,
                                     uint8x8_t m_cb_cr, uint16x8_t uv_base,
                                     const int16_t *cp,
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
    S1_EVEN2_INTERP(S1_GATHER_C33_PAIR, lut4_b, tet4, gb, 0, 1, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp),      td0, td1, td2, td3, 3, r01);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C33_PAIR, lut4_b, tet4, gb, 2, 3, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp + 8),  td0, td1, td2, td3, 3, r23);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C33_PAIR, lut4_b, tet4, gb, 4, 5, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp + 16), td0, td1, td2, td3, 3, r45);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C33_PAIR, lut4_b, tet4, gb, 6, 7, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp + 24), td0, td1, td2, td3, 3, r67);
    uint8x16x2_t u0  = vuzpq_u8(vcombine_u8(r01, r23), vcombine_u8(r45, r67));
    uint8x8x2_t  ycr = vuzp_u8(vget_low_u8(u0.val[0]), vget_high_u8(u0.val[0]));
    uint8x8x2_t  cbz = vuzp_u8(vget_low_u8(u0.val[1]), vget_high_u8(u0.val[1]));
    *oy = ycr.val[0]; *ocb = cbz.val[0]; *ocr = ycr.val[1];
}

/* 10-bit Q2 (0..1020) 17^3 & 33^3 NEON kernels (>>6 / >>5, 0-LSB bit-exact vs s1_bake_pair_q2) */
__attribute__((optimize("O3"), always_inline))
static inline uint8x8_t s1_neon_y8_17_q2(const uint8_t *y17, const uint32_t *tet1,
                                         uint16x8_t vy, uint8x8_t cbw, uint8x8_t crw,
                                         uint8x8_t m_cb_cr, uint16x8_t uv_base, int16x8_t vd) {
    S1GatherBuf gb;
    vst1q_u16(gb.idx, vaddq_u16(uv_base, vshrq_n_u16(vy, 6)));
    uint8x8_t yw = vadd_u8(vmovn_u16(vandq_u16(vy, vdupq_n_u16(63u))),
                           vshrn_n_u16(vqsubq_u16(vy, vdupq_n_u16(988u)), 3));
    vst1_u8(gb.cd, vorr_u8(vorr_u8(vand_u8(vcge_u8(yw, cbw), vdup_n_u8(4u)), m_cb_cr),
                           vand_u8(vcge_u8(yw, crw), vdup_n_u8(1u))));
    uint8x8_t mx = vmax_u8(yw, cbw), mn = vmin_u8(yw, cbw);
    uint8x8_t w1 = vmax_u8(mx, crw), t  = vmin_u8(mx, crw);
    uint8x8_t w2 = vmax_u8(mn, t),   w3 = vmin_u8(mn, t);
    uint8x8_t k0 = vsub_u8(vdup_n_u8(64u), w1), k1 = vsub_u8(w1, w2), k2 = vsub_u8(w2, w3);
    uint8x8_t q0 = vdup_n_u8(0u), q1 = vdup_n_u8(0u), q2 = vdup_n_u8(0u), q3 = vdup_n_u8(0u);
    S1_GATHER_Y17_PAIR(y17, tet1, gb, 0, 1, q0, q1, q2, q3);
    S1_GATHER_Y17_PAIR(y17, tet1, gb, 2, 3, q0, q1, q2, q3);
    S1_GATHER_Y17_PAIR(y17, tet1, gb, 4, 5, q0, q1, q2, q3);
    S1_GATHER_Y17_PAIR(y17, tet1, gb, 6, 7, q0, q1, q2, q3);
    uint16x8_t acc = vmull_u8(q0, k0);
    acc = vmlal_u8(acc, q1, k1);
    acc = vmlal_u8(acc, q2, k2);
    acc = vmlal_u8(acc, q3, w3);
    return vqshrun_n_s16(vaddq_s16(vreinterpretq_s16_u16(acc), vd), 6);
}

__attribute__((optimize("O3"), always_inline))
static inline void s1_neon_ycbcr8_17_q2(const uint8_t *lut4_b, const uint32_t *tet4,
                                        uint16x8_t vy, uint8x8_t cbw, uint8x8_t crw,
                                        uint8x8_t m_cb_cr, uint16x8_t uv_base,
                                        const int16_t *cp,
                                        uint8x8_t *oy, uint8x8_t *ocb, uint8x8_t *ocr) {
    static const uint8_t BCAST_01[8] __attribute__((aligned(8))) = { 0,0,0,0, 1,1,1,1 };
    S1GatherBuf gb;
    vst1q_u16(gb.idx, vaddq_u16(uv_base, vshrq_n_u16(vy, 6)));
    uint8x8_t yw = vadd_u8(vmovn_u16(vandq_u16(vy, vdupq_n_u16(63u))),
                           vshrn_n_u16(vqsubq_u16(vy, vdupq_n_u16(988u)), 3));
    vst1_u8(gb.cd, vorr_u8(vorr_u8(vand_u8(vcge_u8(yw, cbw), vdup_n_u8(4u)), m_cb_cr),
                           vand_u8(vcge_u8(yw, crw), vdup_n_u8(1u))));
    uint8x8_t mx = vmax_u8(yw, cbw), mn = vmin_u8(yw, cbw);
    uint8x8_t w1 = vmax_u8(mx, crw), t  = vmin_u8(mx, crw);
    uint8x8_t w2 = vmax_u8(mn, t),   w3 = vmin_u8(mn, t);
    uint8x8_t ek0 = vsub_u8(vdup_n_u8(64u), w1), ek1 = vsub_u8(w1, w2), ek2 = vsub_u8(w2, w3);
    uint8x8_t tbl = vld1_u8(BCAST_01), v2 = vdup_n_u8(2u);
    uint32x2_t td0 = vdup_n_u32(0u), td1 = vdup_n_u32(0u), td2 = vdup_n_u32(0u), td3 = vdup_n_u32(0u);
    uint8x8_t r01, r23, r45, r67;
    S1_EVEN2_INTERP(S1_GATHER_C17_PAIR, lut4_b, tet4, gb, 0, 1, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp),      td0, td1, td2, td3, 6, r01);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C17_PAIR, lut4_b, tet4, gb, 2, 3, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp + 8),  td0, td1, td2, td3, 6, r23);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C17_PAIR, lut4_b, tet4, gb, 4, 5, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp + 16), td0, td1, td2, td3, 6, r45);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C17_PAIR, lut4_b, tet4, gb, 6, 7, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp + 24), td0, td1, td2, td3, 6, r67);
    uint8x16x2_t u0  = vuzpq_u8(vcombine_u8(r01, r23), vcombine_u8(r45, r67));
    uint8x8x2_t  ycr = vuzp_u8(vget_low_u8(u0.val[0]), vget_high_u8(u0.val[0]));
    uint8x8x2_t  cbz = vuzp_u8(vget_low_u8(u0.val[1]), vget_high_u8(u0.val[1]));
    *oy = ycr.val[0]; *ocb = cbz.val[0]; *ocr = ycr.val[1];
}

__attribute__((optimize("O3"), always_inline))
static inline uint8x8_t s1_neon_y8_33_q2(const uint8_t *lut4_b, const uint32_t *tet4,
                                         uint16x8_t vy, uint8x8_t cbw, uint8x8_t crw,
                                         uint8x8_t m_cb_cr, uint16x8_t uv_base, int16x8_t vd) {
    S1GatherBuf gb;
    vst1q_u16(gb.idx, vaddq_u16(uv_base, vshrq_n_u16(vy, 5)));
    uint8x8_t yw = vadd_u8(vmovn_u16(vandq_u16(vy, vdupq_n_u16(31u))),
                           vshrn_n_u16(vqsubq_u16(vy, vdupq_n_u16(1004u)), 2));
    vst1_u8(gb.cd, vorr_u8(vorr_u8(vand_u8(vcge_u8(yw, cbw), vdup_n_u8(4u)), m_cb_cr),
                           vand_u8(vcge_u8(yw, crw), vdup_n_u8(1u))));
    uint8x8_t mx = vmax_u8(yw, cbw), mn = vmin_u8(yw, cbw);
    uint8x8_t w1 = vmax_u8(mx, crw), t  = vmin_u8(mx, crw);
    uint8x8_t w2 = vmax_u8(mn, t),   w3 = vmin_u8(mn, t);
    uint8x8_t k0 = vsub_u8(vdup_n_u8(32u), w1), k1 = vsub_u8(w1, w2), k2 = vsub_u8(w2, w3);
    uint8x8_t q0 = vdup_n_u8(0u), q1 = vdup_n_u8(0u), q2 = vdup_n_u8(0u), q3 = vdup_n_u8(0u);
    S1_GATHER_Y33_PAIR(lut4_b, tet4, gb, 0, 1, q0, q1, q2, q3);
    S1_GATHER_Y33_PAIR(lut4_b, tet4, gb, 2, 3, q0, q1, q2, q3);
    S1_GATHER_Y33_PAIR(lut4_b, tet4, gb, 4, 5, q0, q1, q2, q3);
    S1_GATHER_Y33_PAIR(lut4_b, tet4, gb, 6, 7, q0, q1, q2, q3);
    uint16x8_t acc = vmull_u8(q0, k0);
    acc = vmlal_u8(acc, q1, k1);
    acc = vmlal_u8(acc, q2, k2);
    acc = vmlal_u8(acc, q3, w3);
    return vqshrun_n_s16(vaddq_s16(vreinterpretq_s16_u16(acc), vd), 5);
}

__attribute__((optimize("O3"), always_inline))
static inline void s1_neon_ycbcr8_33_q2(const uint8_t *lut4_b, const uint32_t *tet4,
                                        uint16x8_t vy, uint8x8_t cbw, uint8x8_t crw,
                                        uint8x8_t m_cb_cr, uint16x8_t uv_base,
                                        const int16_t *cp,
                                        uint8x8_t *oy, uint8x8_t *ocb, uint8x8_t *ocr) {
    static const uint8_t BCAST_01[8] __attribute__((aligned(8))) = { 0,0,0,0, 1,1,1,1 };
    S1GatherBuf gb;
    vst1q_u16(gb.idx, vaddq_u16(uv_base, vshrq_n_u16(vy, 5)));
    uint8x8_t yw = vadd_u8(vmovn_u16(vandq_u16(vy, vdupq_n_u16(31u))),
                           vshrn_n_u16(vqsubq_u16(vy, vdupq_n_u16(1004u)), 2));
    vst1_u8(gb.cd, vorr_u8(vorr_u8(vand_u8(vcge_u8(yw, cbw), vdup_n_u8(4u)), m_cb_cr),
                           vand_u8(vcge_u8(yw, crw), vdup_n_u8(1u))));
    uint8x8_t mx = vmax_u8(yw, cbw), mn = vmin_u8(yw, cbw);
    uint8x8_t w1 = vmax_u8(mx, crw), t  = vmin_u8(mx, crw);
    uint8x8_t w2 = vmax_u8(mn, t),   w3 = vmin_u8(mn, t);
    uint8x8_t ek0 = vsub_u8(vdup_n_u8(32u), w1), ek1 = vsub_u8(w1, w2), ek2 = vsub_u8(w2, w3);
    uint8x8_t tbl = vld1_u8(BCAST_01), v2 = vdup_n_u8(2u);
    uint32x2_t td0 = vdup_n_u32(0u), td1 = vdup_n_u32(0u), td2 = vdup_n_u32(0u), td3 = vdup_n_u32(0u);
    uint8x8_t r01, r23, r45, r67;
    S1_EVEN2_INTERP(S1_GATHER_C33_PAIR, lut4_b, tet4, gb, 0, 1, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp),      td0, td1, td2, td3, 5, r01);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C33_PAIR, lut4_b, tet4, gb, 2, 3, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp + 8),  td0, td1, td2, td3, 5, r23);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C33_PAIR, lut4_b, tet4, gb, 4, 5, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp + 16), td0, td1, td2, td3, 5, r45);
    tbl = vadd_u8(tbl, v2);
    S1_EVEN2_INTERP(S1_GATHER_C33_PAIR, lut4_b, tet4, gb, 6, 7, ek0, ek1, ek2, w3, tbl, vld1q_s16(cp + 24), td0, td1, td2, td3, 5, r67);
    uint8x16x2_t u0  = vuzpq_u8(vcombine_u8(r01, r23), vcombine_u8(r45, r67));
    uint8x8x2_t  ycr = vuzp_u8(vget_low_u8(u0.val[0]), vget_high_u8(u0.val[0]));
    uint8x8x2_t  cbz = vuzp_u8(vget_low_u8(u0.val[1]), vget_high_u8(u0.val[1]));
    *oy = ycr.val[0]; *ocb = cbz.val[0]; *ocr = ycr.val[1];
}

#endif /* __ARM_NEON */

/* ============================================================================
 * Per-Core L1-Hot 1024-px Tile Bounce Buffers & 64B NEON AXI Burst Copy
 *   Tile width 1024 is a multiple of 64 (and 32), preserving 0-LSB bit-exact
 *   32x32 Blue Noise luma & chroma phases across every tile boundary!
 * ============================================================================ */
#define S1_BAKE_BOUNCE_TILE_W  1024u
#define S1_BAKE_STRIP_ROWS     8u   /* 8 luma rows/strip -> ~4-6ms yield granularity & fine 3C balance */

typedef struct S1BakeBounce {
    uint8_t y0[S1_BAKE_BOUNCE_TILE_W] __attribute__((aligned(64)));
    uint8_t y1[S1_BAKE_BOUNCE_TILE_W] __attribute__((aligned(64)));
    int8_t  c[S1_BAKE_BOUNCE_TILE_W]  __attribute__((aligned(64)));
} S1BakeBounce;

/* ============================================================================
 * Fast Zero-Seam GradFun2DB Pre-LUT Debanding Grid (~536 KiB in PB3 Heap)
 *   - Stage 2A (~10ms, 3C SMP w/ 12ms yields): downsamples Y/Cb/Cr to <=65,536 cells
 *     in Q4 (exact 16-sample sum, zero div) + 2-pass [1,2,1]>>2 binomial Gaussian blur.
 *   - Stage 2B (inside existing 8-row strip worker, 12ms cooperative yield!):
 *     bilinearly upsamples Q4 grid -> Blue-Noise-dithered Q2 + soft-knee edge guard,
 *     feeding directly into 10-bit Q2 33^3 NEON (>>5). Zero inter-core seams, zero
 *     UI freezes, and 0-LSB untouched sharp edges!
 * ============================================================================ */
#define S1_DEBAND_MAX_CELLS    65536u /* 300x200 @ ds=20 on 24MP, 240x160 @ ds=8 on 1920x1280 */
#define S1_DEBAND_TILE_CELLS   144u   /* >= ceil(1024/8) + 2 = 130 cells per 1024-px tile */

typedef struct S1DebandCore {
    uint16_t y0_q2[S1_BAKE_BOUNCE_TILE_W]      __attribute__((aligned(64)));
    uint16_t y1_q2[S1_BAKE_BOUNCE_TILE_W]      __attribute__((aligned(64)));
    uint16_t cb_q2[S1_BAKE_BOUNCE_TILE_W >> 1] __attribute__((aligned(64)));
    uint16_t cr_q2[S1_BAKE_BOUNCE_TILE_W >> 1] __attribute__((aligned(64)));
    int8_t   c_tmp[S1_BAKE_BOUNCE_TILE_W]      __attribute__((aligned(64)));
    uint16_t row_y[S1_DEBAND_TILE_CELLS]       __attribute__((aligned(64)));
    uint16_t row_cb[S1_DEBAND_TILE_CELLS]      __attribute__((aligned(64)));
    uint16_t row_cr[S1_DEBAND_TILE_CELLS]      __attribute__((aligned(64)));
} S1DebandCore;

typedef struct S1DebandScratch {
    uint16_t     y_q4[S1_DEBAND_MAX_CELLS]  __attribute__((aligned(64))); /* 128 KiB */
    uint16_t     cb_q4[S1_DEBAND_MAX_CELLS] __attribute__((aligned(64))); /* 128 KiB */
    uint16_t     cr_q4[S1_DEBAND_MAX_CELLS] __attribute__((aligned(64))); /* 128 KiB */
    uint16_t     tmp[S1_DEBAND_MAX_CELLS]   __attribute__((aligned(64))); /* 128 KiB */
    S1DebandCore core[3]                    __attribute__((aligned(64))); /* ~24 KiB */
    uint32_t     gw;
    uint32_t     gh;
    uint32_t     ds;
    uint32_t     inv_ds_q16;
} S1DebandScratch;

#ifdef S1_HOST_TEST
static uintptr_t s_s1_bake_host_hi = 0u;
static inline uintptr_t s1_bake_va(uint32_t lo) {
    return s_s1_bake_host_hi | (uintptr_t)lo;
}
#else
static inline uintptr_t s1_bake_va(uint32_t lo) {
    return (uintptr_t)lo;
}
#endif

#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
__attribute__((optimize("O3", "no-tree-loop-distribute-patterns", "no-tree-vectorize"), noinline))
#endif
static void s1_burst_copy(uint8_t *dst, const uint8_t *src, uint32_t n) {
    uint32_t i = 0u;
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
    if (n >= 64u) {
        const uint8_t *sp = src;
        uint8_t       *dp = dst;
        uint32_t      cnt = n >> 6;
        __asm__ volatile(
            "1:\n\t"
            "vld1.8 {d0-d3}, [%0]!\n\t"
            "vld1.8 {d4-d7}, [%0]!\n\t"
            "vst1.8 {d0-d3}, [%1]!\n\t"
            "vst1.8 {d4-d7}, [%1]!\n\t"
            "subs %2, %2, #1\n\t"
            "bne 1b\n\t"
            : "+r"(sp), "+r"(dp), "+r"(cnt)
            :
            : "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7", "cc", "memory");
        i = n & ~63u;
    }
    for (; i + 16u <= n; i += 16u)
        vst1q_u8(dst + i, vld1q_u8(src + i));
#endif
    for (; i < n; ++i)
        dst[i] = src[i];
}

#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
__attribute__((optimize("O3", "no-tree-loop-distribute-patterns", "no-tree-vectorize"), noinline))
#endif
static void s1_burst_zero(uint8_t *dst, uint32_t n) {
    uint32_t i = 0u;
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
    if (n >= 64u) {
        uint8_t *dp  = dst;
        uint32_t cnt = n >> 6;
        __asm__ volatile(
            "veor q0, q0, q0\n\t"
            "veor q1, q1, q1\n\t"
            "veor q2, q2, q2\n\t"
            "veor q3, q3, q3\n\t"
            "1:\n\t"
            "vst1.8 {d0-d3}, [%0]!\n\t"
            "vst1.8 {d4-d7}, [%0]!\n\t"
            "subs %1, %1, #1\n\t"
            "bne 1b\n\t"
            : "+r"(dp), "+r"(cnt)
            :
            : "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7", "cc", "memory");
        i = n & ~63u;
    }
    for (; i + 16u <= n; i += 16u)
        vst1q_u8(dst + i, vdupq_n_u8(0u));
#endif
    for (; i < n; ++i)
        dst[i] = 0u;
}

/* ============================================================================
 * Dedicated -O3 Hot Row & Pair Bakers (Zero -Os Register Spilling!)
 * ============================================================================ */

#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)

__attribute__((optimize("O3", "no-tree-loop-distribute-patterns", "no-unswitch-loops"), hot, noinline))
static void s1_bake_row_nv16_17_neon(uint8_t *y_row, int8_t *c_row, uint32_t w,
                                     const uint8_t *y17, const uint32_t *lut4,
                                     const S1BnRowPack *rp, const int8_t *dy, const int8_t *dc) {
    const uint8_t *lut4_b = (const uint8_t *)(const void *)lut4;
    uint32_t x = 0u;
    for (; x + 16u <= w; x += 16u) {
        __builtin_prefetch(y_row + x + 128u, 1, 0);
        __builtin_prefetch(c_row + x + 128u, 1, 0);
        const int16_t *cp = rp->cpack + ((x & 48u) << 1);
        int16x8_t vdo     = vld1q_s16(rp->opack + ((x & 16u) >> 1));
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
        uint8x8_t oy1 = s1_neon_y8_17(y17, S1_TET17_OFF1, vy.val[1], cbw, crw, mc, uvb, vdo);
        uint8x8_t oy0, ocb, ocr;
        s1_neon_ycbcr8_17(lut4_b, S1_TET17_OFF4, vy.val[0], cbw, crw, mc, uvb, cp, &oy0, &ocb, &ocr);
        uint8x8x2_t yo = {{ oy0, oy1 }};
        uint8x8x2_t co = {{ veor_u8(ocb, vdup_n_u8(0x80u)), veor_u8(ocr, vdup_n_u8(0x80u)) }};
        vst2_u8(y_row + x, yo);
        vst2_u8((uint8_t *)(c_row + x), co);
    }
    for (; x + 1u < w; x += 2u) {
        uint32_t cb_u = (uint32_t)((int32_t)c_row[x] + 128);
        uint32_t cr_u = (uint32_t)((int32_t)c_row[x + 1u] + 128);
        const uint32_t *p_uv = lut4 + (cr_u >> 4) * 289u + (cb_u >> 4) * 17u;
        uint32_t cb_w = (cb_u & 15u) + (cb_u >= 248u ? 1u : 0u);
        uint32_t cr_w = (cr_u & 15u) + (cr_u >= 248u ? 1u : 0u);
        s1_bake_pair_17(p_uv, y_row[x], y_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                        (int32_t)dy[x & 31u], (int32_t)dy[(x + 1u) & 31u],
                        (int32_t)dc[(x >> 1) & 31u], (int32_t)dc[((x >> 1) + 16u) & 31u],
                        y_row + x, c_row + x);
    }
}

__attribute__((optimize("O3", "no-tree-loop-distribute-patterns", "no-unswitch-loops"), hot, noinline))
static void s1_bake_row_nv16_33_neon(uint8_t *y_row, int8_t *c_row, uint32_t w,
                                     const uint32_t *lut4,
                                     const S1BnRowPack *rp, const int8_t *dy, const int8_t *dc) {
    const uint8_t *lut4_b = (const uint8_t *)(const void *)lut4;
    uint32_t x = 0u;
    for (; x + 16u <= w; x += 16u) {
        __builtin_prefetch(y_row + x + 128u, 1, 0);
        __builtin_prefetch(c_row + x + 128u, 1, 0);
        const int16_t *cp = rp->cpack + ((x & 48u) << 1);
        int16x8_t vdo     = vld1q_s16(rp->opack + ((x & 16u) >> 1));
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
        s1_neon_ycbcr8_33(lut4_b, S1_TET33_OFF4, vy.val[0], cbw, crw, mc, uvb, cp, &oy0, &ocb, &ocr);
        uint8x8x2_t co = {{ veor_u8(ocb, vdup_n_u8(0x80u)), veor_u8(ocr, vdup_n_u8(0x80u)) }};
        vst2_u8((uint8_t *)(c_row + x), co);
        uint8x8_t oy1 = s1_neon_y8_33(lut4_b, S1_TET33_OFF4, vy.val[1], cbw, crw, mc, uvb, vdo);
        uint8x8x2_t yo = {{ oy0, oy1 }};
        vst2_u8(y_row + x, yo);
    }
    for (; x + 1u < w; x += 2u) {
        uint32_t cb_u = (uint32_t)((int32_t)c_row[x] + 128);
        uint32_t cr_u = (uint32_t)((int32_t)c_row[x + 1u] + 128);
        const uint32_t *p_uv = lut4 + (cr_u >> 3) * 1089u + (cb_u >> 3) * 33u;
        uint32_t cb_w = (cb_u & 7u) + (cb_u >= 252u ? 1u : 0u);
        uint32_t cr_w = (cr_u & 7u) + (cr_u >= 252u ? 1u : 0u);
        s1_bake_pair_33(p_uv, y_row[x], y_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                        (int32_t)dy[x & 31u], (int32_t)dy[(x + 1u) & 31u],
                        (int32_t)dc[(x >> 1) & 31u], (int32_t)dc[((x >> 1) + 16u) & 31u],
                        y_row + x, c_row + x);
    }
}

/* 10-bit Q2 17^3 NEON Row Baker (L1-hot y17_hot + zero-spill pre-packed Blue Noise!) */
__attribute__((optimize("O3", "no-tree-loop-distribute-patterns", "no-unswitch-loops"), hot, noinline))
static void s1_bake_row_q2_17_neon(const uint16_t *y_q2, const uint16_t *cb_q2, const uint16_t *cr_q2,
                                   uint8_t *y_out, int8_t *c_out, uint32_t w,
                                   const uint8_t *y17, const uint32_t *lut4,
                                   const S1BnRowPack *rp, const int8_t *dy, const int8_t *dc) {
    const uint8_t *lut4_b = (const uint8_t *)(const void *)lut4;
    uint32_t x = 0u;
    for (; x + 16u <= w; x += 16u) {
        const int16_t *cp = rp->cpack + ((x & 48u) << 1);
        int16x8_t vdo     = vld1q_s16(rp->opack + ((x & 16u) >> 1));
        uint16x8x2_t vy  = vld2q_u16(y_q2 + x);
        uint16x8_t   vcb = vld1q_u16(cb_q2 + (x >> 1));
        uint16x8_t   vcr = vld1q_u16(cr_q2 + (x >> 1));
        uint8x8_t    cbi = vshrn_n_u16(vcb, 6);
        uint8x8_t    cri = vshrn_n_u16(vcr, 6);
        uint8x8_t    cbw = vadd_u8(vmovn_u16(vandq_u16(vcb, vdupq_n_u16(63u))),
                                   vshrn_n_u16(vqsubq_u16(vcb, vdupq_n_u16(988u)), 3));
        uint8x8_t    crw = vadd_u8(vmovn_u16(vandq_u16(vcr, vdupq_n_u16(63u))),
                                   vshrn_n_u16(vqsubq_u16(vcr, vdupq_n_u16(988u)), 3));
        uint8x8_t    mc  = vand_u8(vcge_u8(cbw, crw), vdup_n_u8(2u));
        uint16x8_t   uvb = vmlal_u8(vmlal_u8(vshll_n_u8(cri, 8), cri, vdup_n_u8(33u)),
                                    cbi, vdup_n_u8(17u));
        uint8x8_t oy1 = s1_neon_y8_17_q2(y17, S1_TET17_OFF1, vy.val[1], cbw, crw, mc, uvb, vdo);
        uint8x8_t oy0, ocb, ocr;
        s1_neon_ycbcr8_17_q2(lut4_b, S1_TET17_OFF4, vy.val[0], cbw, crw, mc, uvb, cp, &oy0, &ocb, &ocr);
        uint8x8x2_t yo = {{ oy0, oy1 }};
        uint8x8x2_t co = {{ veor_u8(ocb, vdup_n_u8(0x80u)), veor_u8(ocr, vdup_n_u8(0x80u)) }};
        vst2_u8(y_out + x, yo);
        vst2_u8((uint8_t *)(c_out + x), co);
    }
    for (; x + 1u < w; x += 2u) {
        s1_bake_pair_q2(lut4, 17u, y_q2[x], y_q2[x + 1u], cb_q2[x >> 1], cr_q2[x >> 1],
                        (int32_t)dy[x & 31u], (int32_t)dy[(x + 1u) & 31u],
                        (int32_t)dc[(x >> 1) & 31u], (int32_t)dc[((x >> 1) + 16u) & 31u],
                        y_out + x, c_out + x);
    }
}

/* 10-bit Q2 33^3 NEON Row Baker (zero-spill pre-packed Blue Noise!) */
__attribute__((optimize("O3", "no-tree-loop-distribute-patterns", "no-unswitch-loops"), hot, noinline))
static void s1_bake_row_q2_33_neon(const uint16_t *y_q2, const uint16_t *cb_q2, const uint16_t *cr_q2,
                                   uint8_t *y_out, int8_t *c_out, uint32_t w,
                                   const uint32_t *lut4,
                                   const S1BnRowPack *rp, const int8_t *dy, const int8_t *dc) {
    const uint8_t *lut4_b = (const uint8_t *)(const void *)lut4;
    uint32_t x = 0u;
    for (; x + 16u <= w; x += 16u) {
        const int16_t *cp = rp->cpack + ((x & 48u) << 1);
        int16x8_t vdo     = vld1q_s16(rp->opack + ((x & 16u) >> 1));
        uint16x8x2_t vy  = vld2q_u16(y_q2 + x);
        uint16x8_t   vcb = vld1q_u16(cb_q2 + (x >> 1));
        uint16x8_t   vcr = vld1q_u16(cr_q2 + (x >> 1));
        uint8x8_t    cbi = vshrn_n_u16(vcb, 5);
        uint8x8_t    cri = vshrn_n_u16(vcr, 5);
        uint8x8_t    cbw = vadd_u8(vmovn_u16(vandq_u16(vcb, vdupq_n_u16(31u))),
                                   vshrn_n_u16(vqsubq_u16(vcb, vdupq_n_u16(1004u)), 2));
        uint8x8_t    crw = vadd_u8(vmovn_u16(vandq_u16(vcr, vdupq_n_u16(31u))),
                                   vshrn_n_u16(vqsubq_u16(vcr, vdupq_n_u16(1004u)), 2));
        uint8x8_t    mc  = vand_u8(vcge_u8(cbw, crw), vdup_n_u8(2u));
        uint16x8_t   uvb = vmlal_u8(vmlal_u8(vshlq_n_u16(vmovl_u8(cri), 10), cri, vdup_n_u8(65u)),
                                    cbi, vdup_n_u8(33u));
        uint8x8_t oy0, ocb, ocr;
        s1_neon_ycbcr8_33_q2(lut4_b, S1_TET33_OFF4, vy.val[0], cbw, crw, mc, uvb, cp, &oy0, &ocb, &ocr);
        uint8x8x2_t co = {{ veor_u8(ocb, vdup_n_u8(0x80u)), veor_u8(ocr, vdup_n_u8(0x80u)) }};
        vst2_u8((uint8_t *)(c_out + x), co);
        uint8x8_t oy1 = s1_neon_y8_33_q2(lut4_b, S1_TET33_OFF4, vy.val[1], cbw, crw, mc, uvb, vdo);
        uint8x8x2_t yo = {{ oy0, oy1 }};
        vst2_u8(y_out + x, yo);
    }
    for (; x + 1u < w; x += 2u) {
        s1_bake_pair_q2(lut4, 33u, y_q2[x], y_q2[x + 1u], cb_q2[x >> 1], cr_q2[x >> 1],
                        (int32_t)dy[x & 31u], (int32_t)dy[(x + 1u) & 31u],
                        (int32_t)dc[(x >> 1) & 31u], (int32_t)dc[((x >> 1) + 16u) & 31u],
                        y_out + x, c_out + x);
    }
}

/* Compact NV12 8-bit NEON chroma averager (keeps Slot-0 tiny under -Os) */
static __attribute__((noinline)) void s1_avg_chroma_row_neon(int8_t *dst, const int8_t *a, const int8_t *b, uint32_t w) {
    uint32_t x = 0u;
    uint8x16_t v80 = vdupq_n_u8(0x80u);
    for (; x + 16u <= w; x += 16u) {
        uint8x16_t va = veorq_u8(vld1q_u8((const uint8_t *)(a + x)), v80);
        uint8x16_t vb = veorq_u8(vld1q_u8((const uint8_t *)(b + x)), v80);
        vst1q_u8((uint8_t *)(dst + x), veorq_u8(vhaddq_u8(va, vb), v80));
    }
    for (; x < w; ++x) {
        int32_t a0 = (int32_t)a[x] + 128, b0 = (int32_t)b[x] + 128;
        dst[x] = (int8_t)(((a0 + b0) >> 1) - 128);
    }
}

#endif /* __ARM_NEON && !S1_HOST_TEST */

static inline void s1_bake_row_nv16(uint8_t *y_row, int8_t *c_row, uint32_t w,
                                    uint8_t grid, uint8_t is_mono,
                                    const uint8_t *y17, const uint32_t *lut4,
                                    const S1BnRowPack *rp, const int8_t *dy, const int8_t *dc, int zero_c) {
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
    if (grid == 17u && y17)
        s1_bake_row_nv16_17_neon(y_row, c_row, w, y17, lut4, rp, dy, dc);
    else
        s1_bake_row_nv16_33_neon(y_row, c_row, w, lut4, rp, dy, dc);
    if (is_mono && zero_c)
        s1_burst_zero((uint8_t *)c_row, w);
#else
    (void)y17; (void)rp;
    for (uint32_t x = 0u; x + 1u < w; x += 2u) {
        uint32_t cb_u = (uint32_t)((int32_t)c_row[x] + 128);
        uint32_t cr_u = (uint32_t)((int32_t)c_row[x + 1u] + 128);
        int8_t ctmp[2];
        if (grid == 17u) {
            const uint32_t *p_uv = lut4 + (cr_u >> 4) * 289u + (cb_u >> 4) * 17u;
            uint32_t cb_w = (cb_u & 15u) + (cb_u >= 248u ? 1u : 0u);
            uint32_t cr_w = (cr_u & 15u) + (cr_u >= 248u ? 1u : 0u);
            s1_bake_pair_17(p_uv, y_row[x], y_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                            (int32_t)dy[x & 31u], (int32_t)dy[(x + 1u) & 31u],
                            is_mono ? 8 : (int32_t)dc[(x >> 1) & 31u],
                            is_mono ? 8 : (int32_t)dc[((x >> 1) + 16u) & 31u],
                            y_row + x, is_mono ? ctmp : (c_row + x));
        } else {
            const uint32_t *p_uv = lut4 + (cr_u >> 3) * 1089u + (cb_u >> 3) * 33u;
            uint32_t cb_w = (cb_u & 7u) + (cb_u >= 252u ? 1u : 0u);
            uint32_t cr_w = (cr_u & 7u) + (cr_u >= 252u ? 1u : 0u);
            s1_bake_pair_33(p_uv, y_row[x], y_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                            (int32_t)dy[x & 31u], (int32_t)dy[(x + 1u) & 31u],
                            is_mono ? 4 : (int32_t)dc[(x >> 1) & 31u],
                            is_mono ? 4 : (int32_t)dc[((x >> 1) + 16u) & 31u],
                            y_row + x, is_mono ? ctmp : (c_row + x));
        }
        if (is_mono && zero_c) {
            c_row[x]      = 0;
            c_row[x + 1u] = 0;
        }
    }
#endif
}

static inline void s1_bake_pair_nv12(uint8_t *y0_row, uint8_t *y1_row, int8_t *c_row, uint32_t w,
                                     uint8_t grid, uint8_t is_mono,
                                     const uint8_t *y17, const uint32_t *lut4,
                                     const S1BnRowPack *rp0, const S1BnRowPack *rp1,
                                     const int8_t *dy0, const int8_t *dy1,
                                     const int8_t *dc0, const int8_t *dc1,
                                     int zero_c) {
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
    int8_t c_dup[256] __attribute__((aligned(16)));
    for (uint32_t x = 0u; x < w; x += 256u) {
        uint32_t cw = w - x;
        if (cw > 256u) cw = 256u;
        s1_burst_copy((uint8_t *)c_dup, (const uint8_t *)(c_row + x), cw);
        s1_bake_row_nv16(y0_row + x, c_row + x, cw, grid, 0u, y17, lut4, rp0, dy0, dc0, 0);
        s1_bake_row_nv16(y1_row + x, c_dup,     cw, grid, 0u, y17, lut4, rp1, dy1, dc1, 0);
        if (is_mono) {
            if (zero_c) s1_burst_zero((uint8_t *)(c_row + x), cw);
        } else {
            s1_avg_chroma_row_neon(c_row + x, c_row + x, c_dup, cw);
        }
    }
#else
    (void)y17; (void)rp0; (void)rp1;
    for (uint32_t x = 0u; x + 1u < w; x += 2u) {
        uint32_t cb_u = (uint32_t)((int32_t)c_row[x] + 128);
        uint32_t cr_u = (uint32_t)((int32_t)c_row[x + 1u] + 128);
        int8_t c0[2], c1[2];
        int32_t dcb0 = (int32_t)dc0[(x >> 1) & 31u], dcr0 = (int32_t)dc0[((x >> 1) + 16u) & 31u];
        int32_t dcb1 = (int32_t)dc1[(x >> 1) & 31u], dcr1 = (int32_t)dc1[((x >> 1) + 16u) & 31u];
        if (grid == 17u) {
            const uint32_t *p_uv = lut4 + (cr_u >> 4) * 289u + (cb_u >> 4) * 17u;
            uint32_t cb_w = (cb_u & 15u) + (cb_u >= 248u ? 1u : 0u);
            uint32_t cr_w = (cr_u & 15u) + (cr_u >= 248u ? 1u : 0u);
            s1_bake_pair_17(p_uv, y0_row[x], y0_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                            (int32_t)dy0[x & 31u], (int32_t)dy0[(x + 1u) & 31u], dcb0, dcr0,
                            y0_row + x, c0);
            s1_bake_pair_17(p_uv, y1_row[x], y1_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                            (int32_t)dy1[x & 31u], (int32_t)dy1[(x + 1u) & 31u], dcb1, dcr1,
                            y1_row + x, c1);
        } else {
            const uint32_t *p_uv = lut4 + (cr_u >> 3) * 1089u + (cb_u >> 3) * 33u;
            uint32_t cb_w = (cb_u & 7u) + (cb_u >= 252u ? 1u : 0u);
            uint32_t cr_w = (cr_u & 7u) + (cr_u >= 252u ? 1u : 0u);
            s1_bake_pair_33(p_uv, y0_row[x], y0_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                            (int32_t)dy0[x & 31u], (int32_t)dy0[(x + 1u) & 31u], dcb0, dcr0,
                            y0_row + x, c0);
            s1_bake_pair_33(p_uv, y1_row[x], y1_row[x + 1u], cb_w, cr_w, cb_w >= cr_w,
                            (int32_t)dy1[x & 31u], (int32_t)dy1[(x + 1u) & 31u], dcb1, dcr1,
                            y1_row + x, c1);
        }
        if (is_mono) {
            if (zero_c) { c_row[x] = 0; c_row[x + 1u] = 0; }
        } else {
            int32_t a0 = (int32_t)c0[0] + 128, b0 = (int32_t)c1[0] + 128;
            int32_t a1 = (int32_t)c0[1] + 128, b1 = (int32_t)c1[1] + 128;
            c_row[x]      = (int8_t)(((a0 + b0) >> 1) - 128);
            c_row[x + 1u] = (int8_t)(((a1 + b1) >> 1) - 128);
        }
    }
#endif
}

static inline void s1_bake_row_q2(const uint16_t *y_q2, const uint16_t *cb_q2, const uint16_t *cr_q2,
                                  uint8_t *y_out, int8_t *c_out, uint32_t w,
                                  uint8_t grid, uint8_t is_mono, const uint8_t *y17, const uint32_t *lut4,
                                  const S1BnRowPack *rp, const int8_t *dy, const int8_t *dc) {
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
    if (c_out) {
        (void)is_mono;
        if (grid == 17u && y17) {
            s1_bake_row_q2_17_neon(y_q2, cb_q2, cr_q2, y_out, c_out, w, y17, lut4, rp, dy, dc);
            return;
        }
        if (grid == 33u) {
            s1_bake_row_q2_33_neon(y_q2, cb_q2, cr_q2, y_out, c_out, w, lut4, rp, dy, dc);
            return;
        }
    }
#else
    (void)y17; (void)rp;
#endif
    for (uint32_t x = 0u; x + 1u < w; x += 2u) {
        s1_bake_pair_q2(lut4, grid, y_q2[x], y_q2[x + 1u], cb_q2[x >> 1], cr_q2[x >> 1],
                        (int32_t)dy[x & 31u], (int32_t)dy[(x + 1u) & 31u],
                        (int32_t)dc[(x >> 1) & 31u], (int32_t)dc[((x >> 1) + 16u) & 31u],
                        y_out + x, (is_mono || !c_out) ? 0 : (c_out + x));
    }
}

/* ============================================================================
 * Fast Zero-Seam GradFun2DB Pre-LUT Debanding (Q4 Blur Grid -> Q2 Soft-Knee)
 *   - Runs Stage 2A (~10ms total, 3C SMP with 12ms yields) to build smoothed
 *     Q4 (0..4080) local-mean grids for Y, Cb, Cr (<= 65,536 cells).
 *   - Runs Stage 2B directly inside the existing 8-row strip worker (12ms yield!):
 *     bilinearly upsamples the read-only Q4 grid, dithers to Q2 with 32x32 Blue
 *     Noise, and blends via a soft-knee LUT (100% smooth ramp for |delta|<=1 LSB,
 *     0% untouched crisp edge for |delta|>=2.25 LSB) -> 10-bit Q2 33^3 NEON!
 * ============================================================================ */

typedef struct {
    const S1PhotoSlice *sl;
    S1DebandScratch    *dg;
    S1BakeBounce       *bounce;
    uint32_t            w;
    uint32_t            row_span;
    int                 y_cached;
    int                 c_cached;
    uint8_t             is_nv16;
} S1DebandDownJob;

static void s1_deband_down_chunk(void *vctx, uint32_t gy0, uint32_t gy1, uint32_t worker_idx) {
    const S1DebandDownJob *j = (const S1DebandDownJob *)vctx;
    const S1PhotoSlice *sl = j->sl;
    S1DebandScratch *dg = j->dg;
    uint32_t wi = (worker_idx < 3u) ? worker_idx : 0u;
    S1BakeBounce *bb = j->bounce ? &j->bounce[wi] : 0;
    const int bounce_y = (bb && !j->y_cached);
    const int bounce_c = (bb && !j->c_cached);
    const uint32_t w   = j->w;
    const uint32_t h   = sl->h;
    const uint32_t gw  = dg->gw;
    const uint32_t ds  = dg->ds;
    /* Exact cell-center symmetric 2x2 offsets (e.g. ds=12 -> {3,8}, ds=8 -> {2,5}):
     * halves Uncached DDR bandwidth vs 4x4 while 2-pass blur still averages 25x4=100 samples! */
    const uint32_t off0 = ds >> 2;
    const uint32_t off1 = ds - 1u - off0;

    for (uint32_t gy = gy0; gy < gy1; ++gy) {
        uint16_t *oy  = dg->y_q4  + gy * gw;
        uint16_t *ob  = dg->cb_q4 + gy * gw;
        uint16_t *or_ = dg->cr_q4 + gy * gw;
        for (uint32_t gx = 0u; gx < gw; ++gx) { oy[gx] = 0u; ob[gx] = 0u; or_[gx] = 0u; }

        for (uint32_t ky = 0u; ky < 2u; ++ky) {
            uint32_t sy = gy * ds + (ky ? off1 : off0);
            if (sy >= h) sy = h - 1u;
            uint32_t cy = j->is_nv16 ? sy : (sy >> 1);

            if (j->y_cached) s1_bake_dcache_clean_inv_nodsb(sl->y_va + sy * sl->ys, j->row_span);
            if (j->c_cached) s1_bake_dcache_clean_inv_nodsb(sl->c_va + cy * sl->cs, j->row_span);
            if (j->y_cached || j->c_cached) s1_bake_dsb();

            const uint8_t *yr = (const uint8_t *)s1_bake_va(sl->y_va + sy * sl->ys);
            const int8_t  *cr = (const int8_t  *)s1_bake_va(sl->c_va + cy * sl->cs);

            uint32_t gx_cur = 0u;
            for (uint32_t tx = 0u; tx < w; tx += S1_BAKE_BOUNCE_TILE_W) {
                uint32_t tw = w - tx;
                if (tw > S1_BAKE_BOUNCE_TILE_W) tw = S1_BAKE_BOUNCE_TILE_W;
                uint32_t tx_end = tx + tw;
                const uint8_t *py = yr + tx;
                const int8_t  *pc = cr + tx;
                if (bounce_y) { s1_burst_copy(bb->y0, py, tw); py = bb->y0; }
                if (bounce_c) { s1_burst_copy((uint8_t *)bb->c, (const uint8_t *)pc, tw); pc = bb->c; }

                /* Step back 1 cell in case previous cell straddled tile boundary */
                uint32_t gx = (gx_cur > 0u) ? (gx_cur - 1u) : 0u;
                for (; gx < gw; ++gx) {
                    uint32_t bx = gx * ds;
                    uint32_t s0 = bx + off0; if (s0 >= w) s0 = w - 1u;
                    uint32_t s1 = bx + off1; if (s1 >= w) s1 = w - 1u;
                    if (s0 >= tx_end) break;
                    uint32_t ay = 0u, ab = 0u, ar = 0u;
                    if (s0 >= tx) {
                        uint32_t lx = s0 - tx, cx = lx & ~1u;
                        ay += (uint32_t)py[lx];
                        ab += (uint32_t)((int32_t)pc[cx] + 128);
                        ar += (uint32_t)((int32_t)pc[cx + 1u] + 128);
                    }
                    if (s1 >= tx && s1 < tx_end) {
                        uint32_t lx = s1 - tx, cx = lx & ~1u;
                        ay += (uint32_t)py[lx];
                        ab += (uint32_t)((int32_t)pc[cx] + 128);
                        ar += (uint32_t)((int32_t)pc[cx + 1u] + 128);
                    }
                    oy[gx]  = (uint16_t)(oy[gx]  + ay);
                    ob[gx]  = (uint16_t)(ob[gx]  + ab);
                    or_[gx] = (uint16_t)(or_[gx] + ar);
                }
                gx_cur = gx;
            }
        }
        /* Scale 2x2 sum (4 samples) -> exact Q4 (0..4080) */
        for (uint32_t gx = 0u; gx < gw; ++gx) {
            oy[gx]  = (uint16_t)(oy[gx]  << 2);
            ob[gx]  = (uint16_t)(ob[gx]  << 2);
            or_[gx] = (uint16_t)(or_[gx] << 2);
        }
    }
}

/* Separable 2-pass [1, 2, 1] >> 2 binomial Gaussian blur (zero divisions, exact DC!) */
static void s1_deband_blur_plane(uint16_t *buf, uint16_t *tmp, uint32_t gw, uint32_t gh) {
    for (uint32_t pass = 0u; pass < 2u; ++pass) {
        for (uint32_t y = 0u; y < gh; ++y) {
            const uint16_t *sr = buf + y * gw;
            uint16_t       *dr = tmp + y * gw;
            dr[0] = (uint16_t)((sr[0] * 3u + sr[gw > 1u ? 1u : 0u] + 2u) >> 2);
            for (uint32_t x = 1u; x + 1u < gw; ++x)
                dr[x] = (uint16_t)((sr[x - 1u] + (sr[x] << 1) + sr[x + 1u] + 2u) >> 2);
            if (gw > 1u)
                dr[gw - 1u] = (uint16_t)((sr[gw - 2u] + sr[gw - 1u] * 3u + 2u) >> 2);
        }
        for (uint32_t y = 0u; y < gh; ++y) {
            const uint16_t *rt = tmp + (y > 0u ? (y - 1u) : 0u) * gw;
            const uint16_t *rm = tmp + y * gw;
            const uint16_t *rb = tmp + (y + 1u < gh ? (y + 1u) : (gh - 1u)) * gw;
            uint16_t       *dr = buf + y * gw;
            for (uint32_t x = 0u; x < gw; ++x)
                dr[x] = (uint16_t)((rt[x] + (rm[x] << 1) + rb[x] + 2u) >> 2);
        }
    }
}

static S1DebandDownJob s_lut_deband_down_job;

static __attribute__((noinline)) int s1_deband_build_grid(S1SmpPool *smp, const S1SdkApi *api,
                                                          const S1PhotoPass *pass,
                                                          S1DebandScratch *dg,
                                                          S1BakeBounce *bounce) {
    if (!pass || !dg || pass->slice_count != 1u || pass->decimated)
        return 0;
    const S1PhotoSlice *sl = &pass->slices[0];
    uint32_t w = pass->w, h = sl->h;
    if (w < 64u || h < 32u || (w & 1u) != 0u)
        return 0;

    uint32_t ds = 8u;
    while ((((w + ds - 1u) / ds) * ((h + ds - 1u) / ds)) > S1_DEBAND_MAX_CELLS)
        ds += 4u;
    uint32_t gw = (w + ds - 1u) / ds;
    uint32_t gh = (h + ds - 1u) / ds;
    if (gw < 2u || gh < 2u) return 0;

    dg->gw         = gw;
    dg->gh         = gh;
    dg->ds         = ds;
    dg->inv_ds_q16 = (65536u + (ds >> 1)) / ds;

    S1DebandDownJob *dj = &s_lut_deband_down_job;
    dj->sl       = sl;
    dj->dg       = dg;
    dj->bounce   = bounce;
    dj->w        = w;
    dj->row_span = pass->row_span;
    dj->y_cached = pass->y_cached;
    dj->c_cached = pass->c_cached;
    dj->is_nv16  = pass->is_nv16;

    s1_smp_pool_run(smp, api, gh, 8u, 32u, s1_deband_down_chunk, dj);

    s1_deband_blur_plane(dg->y_q4,  dg->tmp, gw, gh);
    if (api && api->yield_ms) api->yield_ms(1u);
    s1_deband_blur_plane(dg->cb_q4, dg->tmp, gw, gh);
    if (api && api->yield_ms) api->yield_ms(1u);
    s1_deband_blur_plane(dg->cr_q4, dg->tmp, gw, gh);
    return 1;
}

/* Per-row bilinear upsample + NEON vtbl3_s8 / vtbl2_s8 GradFun2DB -> 10-bit Q2 (zero branches!) */
static const int8_t S1_GF_ADJ_Y[24] __attribute__((aligned(8))) = {
     0, -1, -1, -2, -3, -4, -3, -2,
    -1,  0,  1,  2,  3,  4,  3,  2,
     1,  1,  0,  0,  0,  0,  0,  0
};
static const int8_t S1_GF_ADJ_C[16] __attribute__((aligned(8))) = {
     0, -1, -2, -2, -2, -2, -1,  0,
     1,  2,  2,  2,  2,  1,  0,  0
};

#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
__attribute__((optimize("O2"), hot, noinline))
#endif
static void s1_deband_upsample_y_q2(const uint8_t *py, uint32_t tx, uint32_t tw,
                                    uint32_t y, uint32_t phys_r,
                                    const S1DebandScratch *dg, const S1BlueNoise32 *bn,
                                    S1DebandCore *dc, uint16_t *dst_y_q2) {
    const uint32_t gw = dg->gw, gh = dg->gh, inv = dg->inv_ds_q16;
    const int32_t  max_fx16 = (int32_t)((gw - 1u) << 16);
    int32_t fy_q8 = (int32_t)(((y * 2u + 1u) * inv) >> 9) - 128;
    if (fy_q8 < 0) fy_q8 = 0;
    uint32_t gy0 = (uint32_t)fy_q8 >> 8;
    uint32_t wy1 = (uint32_t)fy_q8 & 255u;
    if (gy0 + 1u >= gh) { gy0 = gh - 1u; wy1 = 0u; }
    uint32_t gy1 = (gy0 + 1u < gh) ? (gy0 + 1u) : gy0;
    uint32_t wy0 = 256u - wy1;

    int32_t  fx      = (int32_t)(tx * inv) + (int32_t)(inv >> 1) - 32768;
    int32_t  fx_end  = fx + (int32_t)((tw > 0u ? tw - 1u : 0u) * inv);
    uint32_t gx_s    = (fx > 0) ? ((uint32_t)fx >> 16) : 0u;
    uint32_t gx_e    = (fx_end > 0) ? (((uint32_t)fx_end >> 16) + 1u) : 1u;
    if (gx_s >= gw) gx_s = gw - 1u;
    if (gx_e >= gw) gx_e = gw - 1u;
    uint32_t n_c = gx_e - gx_s + 1u;
    if (n_c > S1_DEBAND_TILE_CELLS) n_c = S1_DEBAND_TILE_CELLS;

    const uint16_t *g0 = dg->y_q4 + gy0 * gw + gx_s;
    const uint16_t *g1 = dg->y_q4 + gy1 * gw + gx_s;
    uint16_t *ry = dc->row_y;
    for (uint32_t k = 0u; k < n_c; ++k)
        ry[k] = (uint16_t)((g0[k] * wy0 + g1[k] * wy1 + 128u) >> 8);

    /* Pass 1: piecewise-linear cell-span DDA into dst_y_q2 (Q8: 0..65280, zero per-px mul/clamp) */
    uint32_t lx = 0u;
    if (fx <= 0) {
        uint16_t v0 = (uint16_t)(ry[0] << 4);
        while (lx < tw && fx <= 0) { dst_y_q2[lx++] = v0; fx += (int32_t)inv; }
    }
    while (lx < tw && fx < max_fx16) {
        uint32_t gx  = (uint32_t)fx >> 16;
        uint32_t lgx = gx - gx_s;
        if (lgx + 1u >= n_c) break;
        int32_t cell_end = (int32_t)((gx + 1u) << 16);
        int32_t v0   = (int32_t)ry[lgx];
        int32_t dv   = (int32_t)ry[lgx + 1u] - v0;
        int32_t cur  = (v0 << 16) + dv * (fx & 65535);
        int32_t step = dv * (int32_t)inv;
        while (lx < tw && fx < cell_end) {
            dst_y_q2[lx++] = (uint16_t)((uint32_t)cur >> 12);
            cur += step;
            fx  += (int32_t)inv;
        }
    }
    if (lx < tw) {
        uint16_t ve = (uint16_t)(ry[n_c - 1u] << 4);
        while (lx < tw) dst_y_q2[lx++] = ve;
    }

    /* Pass 2: 8-pixel branchless NEON Blue-Noise dither + vtbl3_s8 soft-knee edge guard */
    const uint8_t *bn_row = bn->u8[(phys_r + 3u) & 31u];
    lx = 0u;
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
    int8x8x3_t tbl_y = {{ vld1_s8(S1_GF_ADJ_Y), vld1_s8(S1_GF_ADJ_Y + 8), vld1_s8(S1_GF_ADJ_Y + 16) }};
    int16x8_t  v9    = vdupq_n_s16(9);
    for (; lx + 8u <= tw; lx += 8u) {
        uint16x8_t bq8   = vld1q_u16(dst_y_q2 + lx);
        uint8x8_t  bn6   = vshr_n_u8(vld1_u8(bn_row + (lx & 24u)), 2);
        int16x8_t  bl_q2 = vreinterpretq_s16_u16(vshrq_n_u16(vaddw_u8(bq8, bn6), 6));
        int16x8_t  p_q2  = vreinterpretq_s16_u16(vshll_n_u8(vld1_u8(py + lx), 2));
        uint8x8_t  idx   = vqmovun_s16(vaddq_s16(vsubq_s16(bl_q2, p_q2), v9));
        int8x8_t   adj8  = vtbl3_s8(tbl_y, vreinterpret_s8_u8(idx));
        vst1q_u16(dst_y_q2 + lx, vreinterpretq_u16_s16(vaddw_s8(p_q2, adj8)));
    }
#endif
    for (; lx < tw; ++lx) {
        int32_t bl_q2 = (int32_t)(((uint32_t)dst_y_q2[lx] + ((uint32_t)bn_row[lx & 31u] >> 2)) >> 6);
        int32_t p_q2  = (int32_t)py[lx] << 2;
        int32_t idx   = (bl_q2 - p_q2) + 9;
        int32_t adj   = (idx >= 0 && idx < 24) ? (int32_t)S1_GF_ADJ_Y[idx] : 0;
        dst_y_q2[lx]  = (uint16_t)(p_q2 + adj);
    }
}

#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
__attribute__((optimize("O2"), hot, noinline))
#endif
static void s1_deband_upsample_c_q2(const int8_t *pc, uint32_t tx, uint32_t tw,
                                    uint32_t y_luma, uint32_t phys_cr,
                                    const S1DebandScratch *dg, const S1BlueNoise32 *bn,
                                    S1DebandCore *dc) {
    const uint32_t gw = dg->gw, gh = dg->gh, inv = dg->inv_ds_q16;
    const int32_t  max_fx16 = (int32_t)((gw - 1u) << 16);
    int32_t fy_q8 = (int32_t)(((y_luma * 2u + 1u) * inv) >> 9) - 128;
    if (fy_q8 < 0) fy_q8 = 0;
    uint32_t gy0 = (uint32_t)fy_q8 >> 8;
    uint32_t wy1 = (uint32_t)fy_q8 & 255u;
    if (gy0 + 1u >= gh) { gy0 = gh - 1u; wy1 = 0u; }
    uint32_t gy1 = (gy0 + 1u < gh) ? (gy0 + 1u) : gy0;
    uint32_t wy0 = 256u - wy1;

    const uint32_t pairs = tw >> 1;
    const int32_t  step2 = (int32_t)(inv << 1);
    int32_t  fx      = (int32_t)(tx * inv) + (int32_t)inv - 32768;
    int32_t  fx_end  = fx + (int32_t)((pairs > 0u ? pairs - 1u : 0u) * (uint32_t)step2);
    uint32_t gx_s    = (fx > 0) ? ((uint32_t)fx >> 16) : 0u;
    uint32_t gx_e    = (fx_end > 0) ? (((uint32_t)fx_end >> 16) + 1u) : 1u;
    if (gx_s >= gw) gx_s = gw - 1u;
    if (gx_e >= gw) gx_e = gw - 1u;
    uint32_t n_c = gx_e - gx_s + 1u;
    if (n_c > S1_DEBAND_TILE_CELLS) n_c = S1_DEBAND_TILE_CELLS;

    const uint16_t *b0 = dg->cb_q4 + gy0 * gw + gx_s;
    const uint16_t *b1 = dg->cb_q4 + gy1 * gw + gx_s;
    const uint16_t *r0 = dg->cr_q4 + gy0 * gw + gx_s;
    const uint16_t *r1 = dg->cr_q4 + gy1 * gw + gx_s;
    uint16_t *rcb = dc->row_cb, *rcr = dc->row_cr;
    for (uint32_t k = 0u; k < n_c; ++k) {
        rcb[k] = (uint16_t)((b0[k] * wy0 + b1[k] * wy1 + 128u) >> 8);
        rcr[k] = (uint16_t)((r0[k] * wy0 + r1[k] * wy1 + 128u) >> 8);
    }

    uint16_t *cb_q2 = dc->cb_q2, *cr_q2 = dc->cr_q2;
    uint32_t cx = 0u;
    if (fx <= 0) {
        uint16_t b_v0 = (uint16_t)(rcb[0] << 4), r_v0 = (uint16_t)(rcr[0] << 4);
        while (cx < pairs && fx <= 0) { cb_q2[cx] = b_v0; cr_q2[cx] = r_v0; ++cx; fx += step2; }
    }
    while (cx < pairs && fx < max_fx16) {
        uint32_t gx  = (uint32_t)fx >> 16;
        uint32_t lgx = gx - gx_s;
        if (lgx + 1u >= n_c) break;
        int32_t cell_end = (int32_t)((gx + 1u) << 16);
        int32_t bv0 = (int32_t)rcb[lgx], dbv = (int32_t)rcb[lgx + 1u] - bv0;
        int32_t rv0 = (int32_t)rcr[lgx], drv = (int32_t)rcr[lgx + 1u] - rv0;
        int32_t frac = fx & 65535;
        int32_t cb_c = (bv0 << 16) + dbv * frac, cb_s = dbv * step2;
        int32_t cr_c = (rv0 << 16) + drv * frac, cr_s = drv * step2;
        while (cx < pairs && fx < cell_end) {
            cb_q2[cx] = (uint16_t)((uint32_t)cb_c >> 12);
            cr_q2[cx] = (uint16_t)((uint32_t)cr_c >> 12);
            cb_c += cb_s;
            cr_c += cr_s;
            ++cx;
            fx += step2;
        }
    }
    if (cx < pairs) {
        uint16_t b_ve = (uint16_t)(rcb[n_c - 1u] << 4), r_ve = (uint16_t)(rcr[n_c - 1u] << 4);
        while (cx < pairs) { cb_q2[cx] = b_ve; cr_q2[cx] = r_ve; ++cx; }
    }

    const uint8_t *bn_b = bn->u8[(phys_cr + 13u) & 31u];
    const uint8_t *bn_r = bn->u8[(phys_cr + 21u) & 31u];
    cx = 0u;
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
    int8x8x2_t tbl_c = {{ vld1_s8(S1_GF_ADJ_C), vld1_s8(S1_GF_ADJ_C + 8) }};
    int16x8_t  v7    = vdupq_n_s16(7);
    uint8x8_t  v80   = vdup_n_u8(0x80u);
    for (; cx + 8u <= pairs; cx += 8u) {
        uint8x8x2_t vc   = vld2_u8((const uint8_t *)(pc + (cx << 1)));
        int16x8_t   pb   = vreinterpretq_s16_u16(vshll_n_u8(veor_u8(vc.val[0], v80), 2));
        int16x8_t   pr   = vreinterpretq_s16_u16(vshll_n_u8(veor_u8(vc.val[1], v80), 2));
        uint8x8_t   bnb  = vshr_n_u8(vld1_u8(bn_b + (cx & 24u)), 2);
        uint8x8_t   bnr  = vshr_n_u8(vld1_u8(bn_r + (cx & 24u)), 2);
        int16x8_t   blb  = vreinterpretq_s16_u16(vshrq_n_u16(vaddw_u8(vld1q_u16(cb_q2 + cx), bnb), 6));
        int16x8_t   blr  = vreinterpretq_s16_u16(vshrq_n_u16(vaddw_u8(vld1q_u16(cr_q2 + cx), bnr), 6));
        int16x8_t   db   = vsubq_s16(blb, pb);
        int16x8_t   dr   = vsubq_s16(blr, pr);
        /* Joint chromatic edge guard: zero both adjustments if either |db|>=7 or |dr|>=7 */
        int16x8_t   ok   = vreinterpretq_s16_u16(vandq_u16(vcltq_s16(vabsq_s16(db), v7),
                                                           vcltq_s16(vabsq_s16(dr), v7)));
        int8x8_t    ab8  = vtbl2_s8(tbl_c, vreinterpret_s8_u8(vqmovun_s16(vaddq_s16(db, v7))));
        int8x8_t    ar8  = vtbl2_s8(tbl_c, vreinterpret_s8_u8(vqmovun_s16(vaddq_s16(dr, v7))));
        vst1q_u16(cb_q2 + cx, vreinterpretq_u16_s16(vaddq_s16(pb, vandq_s16(vmovl_s8(ab8), ok))));
        vst1q_u16(cr_q2 + cx, vreinterpretq_u16_s16(vaddq_s16(pr, vandq_s16(vmovl_s8(ar8), ok))));
    }
#endif
    for (; cx < pairs; ++cx) {
        int32_t bl_b = (int32_t)(((uint32_t)cb_q2[cx] + ((uint32_t)bn_b[cx & 31u] >> 2)) >> 6);
        int32_t bl_r = (int32_t)(((uint32_t)cr_q2[cx] + ((uint32_t)bn_r[cx & 31u] >> 2)) >> 6);
        uint32_t bx = cx << 1;
        int32_t pb = ((int32_t)pc[bx]      + 128) << 2;
        int32_t pr = ((int32_t)pc[bx + 1u] + 128) << 2;
        int32_t db = bl_b - pb, dr = bl_r - pr;
        int32_t adb = (db < 0) ? -db : db;
        int32_t adr = (dr < 0) ? -dr : dr;
        if (adb < 7 && adr < 7) {
            cb_q2[cx] = (uint16_t)(pb + (int32_t)S1_GF_ADJ_C[db + 7]);
            cr_q2[cx] = (uint16_t)(pr + (int32_t)S1_GF_ADJ_C[dr + 7]);
        } else {
            cb_q2[cx] = (uint16_t)pb;
            cr_q2[cx] = (uint16_t)pr;
        }
    }
}

/* ============================================================================
 * Unified Multi-Slice SMP Job Dispatcher (8-row strips, 12ms cooperative yield!)
 * ============================================================================ */

/* Optional pre-LUT L1-tile glow fusion hooks (decouples lut_bake.h from lut_optics.h):
 * runs directly on hot L1 bounce tiles (8-bit u8 or 10-bit Q2 after Deband), saving 20-96 MB DDR! */
typedef void (*s1_glow_tile_u8_fn)(const void *ctx, uint8_t *py, int8_t *pc,
                                   uint32_t tx, uint32_t tw, uint32_t y,
                                   uint32_t worker_idx, int do_c);
typedef void (*s1_glow_tile_q2_fn)(const void *ctx, uint16_t *y_q2,
                                   uint16_t *cb_q2, uint16_t *cr_q2,
                                   uint32_t tx, uint32_t tw, uint32_t y,
                                   uint32_t worker_idx, int do_c);

/* Optional post-LUT L1-tile grain fusion hook (decouples lut_bake.h from lut_optics.h):
 * runs directly on hot L1 bounce tiles before Uncached DRAM writeback, saving 96 MB DDR! */
typedef void (*s1_grain_tile_fn)(const void *ctx, uint8_t *py, int8_t *pc,
                                 uint32_t tx, uint32_t tw, uint32_t phys_y,
                                 uint32_t seed, int do_c);

typedef struct {
    const S1PhotoSlice  *slices;
    uint32_t             slice_count;
    uint32_t             strip_end[S1_PHOTO_MAX_SLICES];
    uint32_t             w;
    uint32_t             row_span;
    int                  y_cached;
    int                  c_cached;
    uint8_t              is_nv16;
    uint8_t              grid;
    uint8_t              is_mono;
    uint8_t              dither_mode;
    const uint8_t       *y17;
    const uint32_t      *lut4;
    const S1BlueNoise32 *bn;
    S1DebandScratch     *deband; /* Non-NULL only when dither_mode == S1_LUT_DITHER_DEBAND */
    S1BakeBounce        *bounce; /* Optional array of 3 per-core Cached L1 bounce tiles */
    s1_glow_tile_u8_fn   glow_u8_fn;
    s1_glow_tile_q2_fn   glow_q2_fn;
    const void          *glow_ctx;
    s1_grain_tile_fn     grain_fn;
    const void          *grain_ctx;
    uint32_t             grain_seed;
    uint8_t              grain_chroma;
} S1LutBakeJob;

static inline const int8_t *s1_bake_dither_row(const S1BlueNoise32 *bn, uint8_t grid,
                                               uint8_t dmode, uint32_t row_idx) {
    if (dmode == S1_LUT_DITHER_OFF)
        return (grid == 17u) ? bn->q4_off : bn->q3_off;
    uint32_t r = row_idx & 31u;
    if (dmode == S1_LUT_DITHER_DEBAND)
        return (grid == 17u) ? bn->q6_deband[r] : bn->q5_deband[r];
    if (grid == 17u)
        return (dmode >= S1_LUT_DITHER_STRONG) ? bn->q4_strong[r] : bn->q4_std[r];
    return (dmode >= S1_LUT_DITHER_STRONG) ? bn->q3_strong[r] : bn->q3_std[r];
}

static inline const S1BnRowPack *s1_bake_dither_pack(const S1BlueNoise32 *bn, uint8_t grid,
                                                     uint8_t dmode, uint32_t row_idx) {
    if (dmode == S1_LUT_DITHER_OFF)
        return (grid == 17u) ? &bn->p_q4_off : &bn->p_q3_off;
    uint32_t r = row_idx & 31u;
    if (dmode == S1_LUT_DITHER_DEBAND)
        return (grid == 17u) ? &bn->p_q6_deband[r] : &bn->p_q5_deband[r];
    if (grid == 17u)
        return (dmode >= S1_LUT_DITHER_STRONG) ? &bn->p_q4_strong[r] : &bn->p_q4_std[r];
    return (dmode >= S1_LUT_DITHER_STRONG) ? &bn->p_q3_strong[r] : &bn->p_q3_std[r];
}

static void s1_bake_strip_worker(void *vctx, uint32_t u0, uint32_t u1, uint32_t worker_idx) {
    const S1LutBakeJob *job = (const S1LutBakeJob *)vctx;
    uint32_t wi = (worker_idx < 3u) ? worker_idx : 0u;
    S1BakeBounce *bb = job->bounce ? &job->bounce[wi] : 0;
    int bounce_y = (bb && !job->y_cached);
    int bounce_c = (bb && !job->c_cached);
    const S1BlueNoise32 *bn = job->bn;
    S1DebandScratch *dg = (job->dither_mode == S1_LUT_DITHER_DEBAND) ? job->deband : 0;
    S1DebandCore *dc_buf = dg ? &dg->core[wi] : 0;
    const s1_glow_tile_u8_fn glow_u8_fn = job->glow_u8_fn;
    const s1_glow_tile_q2_fn glow_q2_fn = job->glow_q2_fn;
    const void              *glow_ctx   = job->glow_ctx;
    const s1_grain_tile_fn   grain_fn   = job->grain_fn;
    const void              *grain_ctx  = job->grain_ctx;
    const int                grain_c    = (grain_fn && job->grain_chroma) ? 1 : 0;
    const int                mono_zero  = (job->is_mono && !grain_c) ? 1 : 0;

    for (uint32_t s = u0; s < u1; ++s) {
        uint32_t si = 0u;
        while (si + 1u < job->slice_count && s >= job->strip_end[si])
            si++;
        const S1PhotoSlice *sl = &job->slices[si];
        uint32_t base_s = (si > 0u) ? job->strip_end[si - 1u] : 0u;
        uint32_t gseed  = job->grain_seed ^ (si * 0x9E3779B9u);

        if (job->is_nv16) {
            uint32_t r0 = (s - base_s) * S1_BAKE_STRIP_ROWS;
            if (r0 >= sl->h) continue;
            uint32_t r1 = r0 + S1_BAKE_STRIP_ROWS;
            if (r1 > sl->h) r1 = sl->h;

            if (job->y_cached || job->c_cached) {
                for (uint32_t r = r0; r < r1; ++r) {
                    if (job->y_cached) s1_bake_dcache_clean_inv_nodsb(sl->y_va + r * sl->ys, job->row_span);
                    if (job->c_cached) s1_bake_dcache_clean_inv_nodsb(sl->c_va + r * sl->cs, job->row_span);
                }
                s1_bake_dsb();
            }

            if (dg || bounce_y || bounce_c || glow_u8_fn || glow_q2_fn) {
                for (uint32_t r = r0; r < r1; ++r) {
                    uint32_t ph = sl->phys_row0 + r * sl->phys_step;
                    const S1BnRowPack *rp = s1_bake_dither_pack(bn, job->grid, job->dither_mode, ph);
                    const int8_t *dy = s1_bake_dither_row(bn, job->grid, job->dither_mode, ph);
                    const int8_t *dc = s1_bake_dither_row(bn, job->grid, job->dither_mode, ph + 11u);
                    uint8_t *yr = (uint8_t *)s1_bake_va(sl->y_va + r * sl->ys);
                    int8_t  *cr = (int8_t  *)s1_bake_va(sl->c_va + r * sl->cs);
                    for (uint32_t tx = 0u; tx < job->w; tx += S1_BAKE_BOUNCE_TILE_W) {
                        uint32_t tw = job->w - tx;
                        if (tw > S1_BAKE_BOUNCE_TILE_W) tw = S1_BAKE_BOUNCE_TILE_W;
                        uint8_t *py = yr + tx;
                        int8_t  *pc = cr + tx;
                        if (bounce_y) { s1_burst_copy(bb->y0, py, tw); py = bb->y0; }
                        if (bounce_c) { s1_burst_copy((uint8_t *)bb->c, (const uint8_t *)pc, tw); pc = bb->c; }
                        if (dg) {
                            s1_deband_upsample_y_q2(py, tx, tw, r, ph, dg, bn, dc_buf, dc_buf->y0_q2);
                            s1_deband_upsample_c_q2(pc, tx, tw, r, ph, dg, bn, dc_buf);
                            if (glow_q2_fn)
                                glow_q2_fn(glow_ctx, dc_buf->y0_q2, dc_buf->cb_q2, dc_buf->cr_q2, tx, tw, r, wi, 1);
                            s1_bake_row_q2(dc_buf->y0_q2, dc_buf->cb_q2, dc_buf->cr_q2,
                                           py, job->is_mono ? dc_buf->c_tmp : pc, tw,
                                           job->grid, job->is_mono, job->y17, job->lut4, rp, dy, dc);
                            if (job->is_mono && (!bounce_c || grain_c)) s1_burst_zero((uint8_t *)pc, tw);
                        } else {
                            if (glow_u8_fn)
                                glow_u8_fn(glow_ctx, py, pc, tx, tw, r, wi, 1);
                            s1_bake_row_nv16(py, pc, tw, job->grid, job->is_mono,
                                             job->y17, job->lut4, rp, dy, dc,
                                             (bounce_c && !grain_c) ? 0 : 1);
                        }
                        if (grain_fn)
                            grain_fn(grain_ctx, py, pc, tx, tw, ph, gseed, grain_c);
                        if (bounce_y) s1_burst_copy(yr + tx, bb->y0, tw);
                        if (bounce_c) {
                            if (mono_zero) s1_burst_zero((uint8_t *)(cr + tx), tw);
                            else           s1_burst_copy((uint8_t *)(cr + tx), (const uint8_t *)bb->c, tw);
                        }
                    }
                }
            } else {
                for (uint32_t r = r0; r < r1; ++r) {
                    uint32_t ph = sl->phys_row0 + r * sl->phys_step;
                    const S1BnRowPack *rp = s1_bake_dither_pack(bn, job->grid, job->dither_mode, ph);
                    const int8_t *dy = s1_bake_dither_row(bn, job->grid, job->dither_mode, ph);
                    const int8_t *dc = s1_bake_dither_row(bn, job->grid, job->dither_mode, ph + 11u);
                    uint8_t *yr = (uint8_t *)s1_bake_va(sl->y_va + r * sl->ys);
                    int8_t  *cr = (int8_t  *)s1_bake_va(sl->c_va + r * sl->cs);
                    s1_bake_row_nv16(yr, cr, job->w, job->grid, job->is_mono,
                                     job->y17, job->lut4, rp, dy, dc, 1);
                    if (grain_fn)
                        grain_fn(grain_ctx, yr, cr, 0u, job->w, ph, gseed, grain_c);
                }
            }

            if (job->y_cached || job->c_cached) {
                for (uint32_t r = r0; r < r1; ++r) {
                    if (job->y_cached) s1_bake_dcache_clean_nodsb(sl->y_va + r * sl->ys, job->row_span);
                    if (job->c_cached) s1_bake_dcache_clean_nodsb(sl->c_va + r * sl->cs, job->row_span);
                }
                s1_bake_dsb();
            }
        } else {
            /* NV12: 4 chroma pairs (8 luma rows) per strip */
            uint32_t pairs = sl->h >> 1;
            uint32_t p0 = (s - base_s) * (S1_BAKE_STRIP_ROWS >> 1);
            if (p0 >= pairs) continue;
            uint32_t p1 = p0 + (S1_BAKE_STRIP_ROWS >> 1);
            if (p1 > pairs) p1 = pairs;

            if (job->y_cached || job->c_cached) {
                for (uint32_t p = p0; p < p1; ++p) {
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

            if (dg || bounce_y || bounce_c || glow_u8_fn || glow_q2_fn) {
                for (uint32_t p = p0; p < p1; ++p) {
                    uint32_t r    = p << 1;
                    uint32_t pr   = sl->phys_row0 + r * sl->phys_step;
                    const S1BnRowPack *rp0 = s1_bake_dither_pack(bn, job->grid, job->dither_mode, pr);
                    const S1BnRowPack *rp1 = s1_bake_dither_pack(bn, job->grid, job->dither_mode, pr + 1u);
                    const int8_t *dy0 = s1_bake_dither_row(bn, job->grid, job->dither_mode, pr);
                    const int8_t *dy1 = s1_bake_dither_row(bn, job->grid, job->dither_mode, pr + 1u);
                    const int8_t *dc0 = s1_bake_dither_row(bn, job->grid, job->dither_mode, pr + 11u);
                    const int8_t *dc1 = s1_bake_dither_row(bn, job->grid, job->dither_mode, pr + 12u);
                    uint8_t *y0 = (uint8_t *)s1_bake_va(sl->y_va + r * sl->ys);
                    uint8_t *y1 = (uint8_t *)s1_bake_va(sl->y_va + (r + 1u) * sl->ys);
                    int8_t  *cr = (int8_t  *)s1_bake_va(sl->c_va + p * sl->cs);
                    for (uint32_t tx = 0u; tx < job->w; tx += S1_BAKE_BOUNCE_TILE_W) {
                        uint32_t tw = job->w - tx;
                        if (tw > S1_BAKE_BOUNCE_TILE_W) tw = S1_BAKE_BOUNCE_TILE_W;
                        uint8_t *py0 = y0 + tx, *py1 = y1 + tx;
                        int8_t  *pc  = cr + tx;
                        if (bounce_y) {
                            s1_burst_copy(bb->y0, py0, tw); py0 = bb->y0;
                            s1_burst_copy(bb->y1, py1, tw); py1 = bb->y1;
                        }
                        if (bounce_c) {
                            s1_burst_copy((uint8_t *)bb->c, (const uint8_t *)pc, tw); pc = bb->c;
                        }
                        if (dg) {
                            s1_deband_upsample_y_q2(py0, tx, tw, r,      pr,      dg, bn, dc_buf, dc_buf->y0_q2);
                            s1_deband_upsample_y_q2(py1, tx, tw, r + 1u, pr + 1u, dg, bn, dc_buf, dc_buf->y1_q2);
                            s1_deband_upsample_c_q2(pc,  tx, tw, r,      pr >> 1, dg, bn, dc_buf);
                            if (glow_q2_fn) {
                                glow_q2_fn(glow_ctx, dc_buf->y0_q2, dc_buf->cb_q2, dc_buf->cr_q2, tx, tw, r,      wi, 1);
                                glow_q2_fn(glow_ctx, dc_buf->y1_q2, 0,             0,             tx, tw, r + 1u, wi, 0);
                            }
                            s1_bake_row_q2(dc_buf->y0_q2, dc_buf->cb_q2, dc_buf->cr_q2,
                                           py0, job->is_mono ? dc_buf->c_tmp : pc, tw,
                                           job->grid, job->is_mono, job->y17, job->lut4, rp0, dy0, dc0);
                            s1_bake_row_q2(dc_buf->y1_q2, dc_buf->cb_q2, dc_buf->cr_q2,
                                           py1, dc_buf->c_tmp, tw,
                                           job->grid, job->is_mono, job->y17, job->lut4, rp1, dy1, dc1);
                            if (job->is_mono) {
                                if (!bounce_c || grain_c) s1_burst_zero((uint8_t *)pc, tw);
                            } else {
#if defined(__ARM_NEON) && !defined(S1_HOST_TEST)
                                s1_avg_chroma_row_neon(pc, pc, dc_buf->c_tmp, tw);
#else
                                for (uint32_t k = 0u; k < tw; ++k) {
                                    int32_t a0 = (int32_t)pc[k] + 128, b0 = (int32_t)dc_buf->c_tmp[k] + 128;
                                    pc[k] = (int8_t)(((a0 + b0) >> 1) - 128);
                                }
#endif
                            }
                        } else {
                            if (glow_u8_fn) {
                                glow_u8_fn(glow_ctx, py0, pc, tx, tw, r,      wi, 1);
                                glow_u8_fn(glow_ctx, py1,  0, tx, tw, r + 1u, wi, 0);
                            }
                            s1_bake_pair_nv12(py0, py1, pc, tw, job->grid, job->is_mono,
                                              job->y17, job->lut4, rp0, rp1, dy0, dy1, dc0, dc1,
                                              (bounce_c && !grain_c) ? 0 : 1);
                        }
                        if (grain_fn) {
                            grain_fn(grain_ctx, py0, pc, tx, tw, pr,                  gseed, grain_c);
                            grain_fn(grain_ctx, py1,  0, tx, tw, pr + sl->phys_step,  gseed, 0);
                        }
                        if (bounce_y) {
                            s1_burst_copy(y0 + tx, bb->y0, tw);
                            s1_burst_copy(y1 + tx, bb->y1, tw);
                        }
                        if (bounce_c) {
                            if (mono_zero) s1_burst_zero((uint8_t *)(cr + tx), tw);
                            else           s1_burst_copy((uint8_t *)(cr + tx), (const uint8_t *)bb->c, tw);
                        }
                    }
                }
            } else {
                for (uint32_t p = p0; p < p1; ++p) {
                    uint32_t r    = p << 1;
                    uint32_t pr   = sl->phys_row0 + r * sl->phys_step;
                    const S1BnRowPack *rp0 = s1_bake_dither_pack(bn, job->grid, job->dither_mode, pr);
                    const S1BnRowPack *rp1 = s1_bake_dither_pack(bn, job->grid, job->dither_mode, pr + 1u);
                    const int8_t *dy0 = s1_bake_dither_row(bn, job->grid, job->dither_mode, pr);
                    const int8_t *dy1 = s1_bake_dither_row(bn, job->grid, job->dither_mode, pr + 1u);
                    const int8_t *dc0 = s1_bake_dither_row(bn, job->grid, job->dither_mode, pr + 11u);
                    const int8_t *dc1 = s1_bake_dither_row(bn, job->grid, job->dither_mode, pr + 12u);
                    uint8_t *y0 = (uint8_t *)s1_bake_va(sl->y_va + r * sl->ys);
                    uint8_t *y1 = (uint8_t *)s1_bake_va(sl->y_va + (r + 1u) * sl->ys);
                    int8_t  *cr = (int8_t  *)s1_bake_va(sl->c_va + p * sl->cs);
                    s1_bake_pair_nv12(y0, y1, cr, job->w, job->grid, job->is_mono,
                                      job->y17, job->lut4, rp0, rp1, dy0, dy1, dc0, dc1, 1);
                    if (grain_fn) {
                        grain_fn(grain_ctx, y0, cr, 0u, job->w, pr,                 gseed, grain_c);
                        grain_fn(grain_ctx, y1,  0, 0u, job->w, pr + sl->phys_step, gseed, 0);
                    }
                }
            }

            if (job->y_cached || job->c_cached) {
                for (uint32_t p = p0; p < p1; ++p) {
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
}

/* Static job descriptors serialized under Core s_lane_main.lock & s_lane_tiny.lock so
 * workers can never dereference a popped stack frame and Lane 0 / Lane 1 never contend. */
static S1LutBakeJob s_lut_bake_job;
static S1LutBakeJob s_lut_tiny_job;

static __attribute__((noinline)) uint32_t s1_lut_bake_init_job(S1LutBakeJob *job, const S1PhotoPass *pass,
                                            uint8_t grid, uint8_t is_mono, uint8_t dither_mode,
                                            const uint8_t *y17, const uint32_t *lut4,
                                            const S1BlueNoise32 *bn, S1DebandScratch *deband,
                                            S1BakeBounce *bounce,
                                            s1_glow_tile_u8_fn glow_u8_fn,
                                            s1_glow_tile_q2_fn glow_q2_fn,
                                            const void *glow_ctx,
                                            s1_grain_tile_fn grain_fn, const void *grain_ctx,
                                            uint32_t grain_seed, uint8_t grain_chroma) {
    job->slices       = pass->slices;
    job->slice_count  = (pass->slice_count <= S1_PHOTO_MAX_SLICES) ? pass->slice_count : S1_PHOTO_MAX_SLICES;
    job->w            = pass->w;
    job->row_span     = pass->row_span;
    job->y_cached     = pass->y_cached;
    job->c_cached     = pass->c_cached;
    job->is_nv16      = pass->is_nv16;
    job->grid         = grid;
    job->is_mono      = is_mono;
    job->dither_mode  = dither_mode;
    job->y17          = y17;
    job->lut4         = lut4;
    job->bn           = bn;
    job->deband       = deband;
    job->bounce       = bounce;
    job->glow_u8_fn   = glow_u8_fn;
    job->glow_q2_fn   = glow_q2_fn;
    job->glow_ctx     = glow_ctx;
    job->grain_fn     = grain_fn;
    job->grain_ctx    = grain_ctx;
    job->grain_seed   = grain_seed;
    job->grain_chroma = grain_chroma;

    uint32_t total_strips = 0u;
    for (uint32_t si = 0u; si < job->slice_count; ++si) {
        if (pass->is_nv16) {
            total_strips += (pass->slices[si].h + (S1_BAKE_STRIP_ROWS - 1u)) / S1_BAKE_STRIP_ROWS;
        } else {
            uint32_t pairs = pass->slices[si].h >> 1;
            uint32_t p_per = S1_BAKE_STRIP_ROWS >> 1;
            total_strips += (pairs + (p_per - 1u)) / p_per;
        }
        job->strip_end[si] = total_strips;
    }
    return total_strips;
}

static inline void s1_lut_bake_pass_full_fused(S1SmpPool *smp, const S1SdkApi *api,
                                               S1PhotoPass *pass, uint8_t grid, uint8_t is_mono,
                                               uint8_t dither_mode,
                                               const uint8_t *y17, const uint32_t *lut4,
                                               const S1BlueNoise32 *bn, S1DebandScratch *deband,
                                               S1BakeBounce bounce_3x[3],
                                               s1_glow_tile_u8_fn glow_u8_fn,
                                               s1_glow_tile_q2_fn glow_q2_fn,
                                               const void *glow_ctx,
                                               s1_grain_tile_fn grain_fn, const void *grain_ctx,
                                               uint32_t grain_seed, uint8_t grain_chroma) {
    if (!pass || !lut4 || (grid != 17u && grid != 33u) || pass->slice_count == 0u)
        return;
#ifdef S1_HOST_TEST
    if (!bn) bn = s1_bn32_host_default();
#endif
    if (!bn || !bn->ready) return;

    S1DebandScratch *active_dg = 0;
    if (dither_mode == S1_LUT_DITHER_DEBAND) {
        if (deband && s1_deband_build_grid(smp, api, pass, deband, bounce_3x))
            active_dg = deband;
        else
            dither_mode = S1_LUT_DITHER_STRONG;
    }

    uint32_t total_strips = s1_lut_bake_init_job(&s_lut_bake_job, pass, grid, is_mono,
                                                 dither_mode, y17, lut4, bn, active_dg, bounce_3x,
                                                 glow_u8_fn, glow_q2_fn, glow_ctx,
                                                 grain_fn, grain_ctx, grain_seed, grain_chroma);
    if (total_strips > 0u) {
        /* ONE single fine-grained 8-row strip SMP launch with 12ms Core-0 cooperative yield! */
        s1_smp_pool_run(smp, api, total_strips, 1u, 4u, s1_bake_strip_worker, &s_lut_bake_job);
    }
    pass->modified        = 1u;
    pass->touched_partial = 0u;
}

static inline void s1_lut_bake_pass_fused(S1SmpPool *smp, const S1SdkApi *api,
                                          S1PhotoPass *pass, uint8_t grid, uint8_t is_mono,
                                          uint8_t dither_mode,
                                          const uint8_t *y17, const uint32_t *lut4,
                                          const S1BlueNoise32 *bn, S1DebandScratch *deband,
                                          S1BakeBounce bounce_3x[3],
                                          s1_grain_tile_fn grain_fn, const void *grain_ctx,
                                          uint32_t grain_seed, uint8_t grain_chroma) {
    s1_lut_bake_pass_full_fused(smp, api, pass, grid, is_mono, dither_mode,
                                y17, lut4, bn, deband, bounce_3x,
                                0, 0, 0, grain_fn, grain_ctx, grain_seed, grain_chroma);
}

static inline void s1_lut_bake_pass_ex(S1SmpPool *smp, const S1SdkApi *api,
                                       S1PhotoPass *pass, uint8_t grid, uint8_t is_mono,
                                       uint8_t dither_mode,
                                       const uint8_t *y17, const uint32_t *lut4,
                                       const S1BlueNoise32 *bn, S1DebandScratch *deband,
                                       S1BakeBounce bounce_3x[3]) {
    s1_lut_bake_pass_full_fused(smp, api, pass, grid, is_mono, dither_mode,
                                y17, lut4, bn, deband, bounce_3x,
                                0, 0, 0, 0, 0, 0u, 0u);
}

/* Back-compatible wrapper for host tests */
static inline void s1_lut_bake_pass(S1SmpPool *smp, const S1SdkApi *api,
                                    S1PhotoPass *pass, uint8_t grid, uint8_t is_mono,
                                    uint8_t dither_mode,
                                    const uint8_t *y17, const uint32_t *lut4,
                                    S1BakeBounce bounce_3x[3]) {
    s1_lut_bake_pass_ex(smp, api, pass, grid, is_mono, dither_mode, y17, lut4, 0, 0, bounce_3x);
}

/* Single-core lock-free-vs-CH0 thumbnail baker (Core s_lane_tiny): runs directly on CH1's
 * core with its own 1x bounce tile (zero s_smp, zero s_lut_bake_job, zero CH0 lock wait!). */
static inline void s1_lut_bake_pass_single_fused(S1PhotoPass *pass, uint8_t grid, uint8_t is_mono,
                                                 uint8_t dither_mode,
                                                 const uint8_t *y17, const uint32_t *lut4,
                                                 const S1BlueNoise32 *bn, S1BakeBounce *bounce_1x,
                                                 s1_grain_tile_fn grain_fn, const void *grain_ctx,
                                                 uint32_t grain_seed, uint8_t grain_chroma) {
    if (!pass || !lut4 || (grid != 17u && grid != 33u) || pass->slice_count == 0u)
        return;
#ifdef S1_HOST_TEST
    if (!bn) bn = s1_bn32_host_default();
#endif
    if (!bn || !bn->ready) return;
    if (dither_mode == S1_LUT_DITHER_DEBAND)
        dither_mode = S1_LUT_DITHER_STRONG;

    uint32_t total_strips = s1_lut_bake_init_job(&s_lut_tiny_job, pass, grid, is_mono,
                                                 dither_mode, y17, lut4, bn, 0, bounce_1x,
                                                 0, 0, 0, grain_fn, grain_ctx, grain_seed, grain_chroma);
    if (total_strips > 0u)
        s1_bake_strip_worker(&s_lut_tiny_job, 0u, total_strips, 0u);
    pass->modified        = 1u;
    pass->touched_partial = 0u;
}

static inline void s1_lut_bake_pass_single_ex(S1PhotoPass *pass, uint8_t grid, uint8_t is_mono,
                                              uint8_t dither_mode,
                                              const uint8_t *y17, const uint32_t *lut4,
                                              const S1BlueNoise32 *bn, S1BakeBounce *bounce_1x) {
    s1_lut_bake_pass_single_fused(pass, grid, is_mono, dither_mode,
                                  y17, lut4, bn, bounce_1x, 0, 0, 0u, 0u);
}

static inline void s1_lut_bake_pass_single(S1PhotoPass *pass, uint8_t grid, uint8_t is_mono,
                                           uint8_t dither_mode,
                                           const uint8_t *y17, const uint32_t *lut4,
                                           S1BakeBounce *bounce_1x) {
    s1_lut_bake_pass_single_ex(pass, grid, is_mono, dither_mode, y17, lut4, 0, bounce_1x);
}

#ifdef S1_HOST_TEST
static inline void s1_lut_bake_host_slice(uint8_t *y_base, int8_t *c_base,
                                          uint32_t w, uint32_t h,
                                          uint32_t ys, uint32_t cs,
                                          uint32_t phys_row0, uint32_t phys_step,
                                          uint8_t is_nv16, uint8_t grid, uint8_t is_mono,
                                          uint8_t dither_mode,
                                          const uint8_t *y17, const uint32_t *lut4) {
    const S1BlueNoise32 *bn = s1_bn32_host_default();
    if (is_nv16) {
        for (uint32_t r = 0u; r < h; ++r) {
            uint32_t ph = phys_row0 + r * phys_step;
            const S1BnRowPack *rp = s1_bake_dither_pack(bn, grid, dither_mode, ph);
            const int8_t *dy = s1_bake_dither_row(bn, grid, dither_mode, ph);
            const int8_t *dc = s1_bake_dither_row(bn, grid, dither_mode, ph + 11u);
            s1_bake_row_nv16(y_base + r * ys, c_base + r * cs, w, grid, is_mono,
                             y17, lut4, rp, dy, dc, 1);
        }
    } else {
        uint32_t pairs = h >> 1;
        for (uint32_t p = 0u; p < pairs; ++p) {
            uint32_t r = p << 1;
            uint32_t pr = phys_row0 + r * phys_step;
            const S1BnRowPack *rp0 = s1_bake_dither_pack(bn, grid, dither_mode, pr);
            const S1BnRowPack *rp1 = s1_bake_dither_pack(bn, grid, dither_mode, pr + 1u);
            const int8_t *dy0 = s1_bake_dither_row(bn, grid, dither_mode, pr);
            const int8_t *dy1 = s1_bake_dither_row(bn, grid, dither_mode, pr + 1u);
            const int8_t *dc0 = s1_bake_dither_row(bn, grid, dither_mode, pr + 11u);
            const int8_t *dc1 = s1_bake_dither_row(bn, grid, dither_mode, pr + 12u);
            s1_bake_pair_nv12(y_base + r * ys, y_base + (r + 1u) * ys,
                              c_base + p * cs, w, grid, is_mono,
                              y17, lut4, rp0, rp1, dy0, dy1, dc0, dc1, 1);
        }
    }
}
#endif

#endif /* S1_LUT_BAKE_H */
