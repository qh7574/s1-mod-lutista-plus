/* Lutista+ Core Unified AVIO 9^3 (0xBEEF) Live View Hardware 3D-LUT Arbiter ABI.
 *
 * Centralizes all 4 verified %4 == 0 AVIO Live View hooks in S1_DK.BIN so multiple
 * plugins (LUT.S1P, TOOLS.S1P EI/False Color, future Astro/Film plugins) can share
 * the single hardware 3D-LUT scanout slot cleanly by priority without hook conflicts
 * or cross-plugin dependencies.
 *
 * Higher priority overrides lower priority; disabling or unloading a layer cleanly
 * falls back to the next-highest active layer (or pure stock).
 */
#ifndef S1_AVIO_ABI_H
#define S1_AVIO_ABI_H

#include <stdint.h>

#define S1_AVIO_BEEF9_WORDS    1472u /* 2-word hdr (0xBEEF, 1) + 729*2 words + 12 pad = 2944 B */
#define S1_AVIO_BEEF9_BYTES    (S1_AVIO_BEEF9_WORDS * 2u)
#define S1_AVIO_MAX_LAYERS     8u
#define S1_AVIO_INVALID_HANDLE (-1)

typedef int32_t S1AvioHandle;

/* Standard plugin priority tiers (0..255; higher overrides lower) */
#define S1_AVIO_PRI_LUT        50u  /* Creative 3D-LUT / Film preview */
#define S1_AVIO_PRI_MONITOR    100u /* Exposure Monitor (EI / False Color / Clipping) */
#define S1_AVIO_PRI_OVERRIDE   200u /* Special overrides (Astro Night Vision, Negative Invert) */

typedef void (*s1_avio_lower_cb_fn)(void *ctx);

typedef struct S1AvioLayerSpec {
    uint8_t             priority;        /* 0..255; higher overrides lower */
    uint8_t             reserved[3];
    s1_avio_lower_cb_fn on_lower_change; /* Optional: invoked when a lower-priority layer updates */
    void               *ctx;
} S1AvioLayerSpec;

/* LCD queue receipt for Core-rendered overlays. The receipt only
 * describes transport acceptance. Physical panel timing is external. */
enum { S1_AVIO_LCD_IDLE, S1_AVIO_LCD_WAIT, S1_AVIO_LCD_STALLED };
typedef struct S1AvioLcdStats {
    uint32_t requests;
    uint32_t unconfirmed;
    uint32_t retries;
    uint32_t recovered;
    uint32_t last_error;
} S1AvioLcdStats;
int             s1_avio_lcd_status(void);
void            s1_avio_lcd_stats(S1AvioLcdStats *out);

/* Core lifecycle & public API */
int             s1_avio_init(void);
void            s1_avio_shutdown(void);
void            s1_avio_set_loading_owner(int32_t owner_slot);
void            s1_avio_remove_owner(int32_t owner_slot);

S1AvioHandle    s1_avio_register(const S1AvioLayerSpec *spec);
int             s1_avio_unregister(S1AvioHandle h);
int             s1_avio_set_layer(S1AvioHandle h, int active, const uint16_t *beef_buf);
const uint16_t *s1_avio_get_lower_table(S1AvioHandle h);

/* Exact AVIO 0xBEEF v1 8-octant slot index for (ri, gi, bi) in 0..8.
 * Verified 729/729 bit-exact against DC-S1 V2.40 03_program.bin @ 0x00166000 / 0x00186000
 * and octant-size table @ 0x00B74548 ({125, 100, 100, 80, 100, 80, 80, 64}).
 *
 * Layout inside each octant (oct = (go << 2) | (bo << 1) | ro):
 *   1. Core 4x4x4 (rx<4, gx<4, bx<4): gx*16 + bx*4 + rx  (slots 0..63)
 *   2. Boundary faces (gx==4, bx==4, rx==4) when corresponding parity is even (0)
 *   3. Boundary edges (gb, gr, br) when both parities are even
 *   4. Corner (8,8,8) at slot 124 of octant 0 */
static inline uint32_t s1_avio_beef9_slot_off(uint32_t ri, uint32_t gi, uint32_t bi) {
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

#endif /* S1_AVIO_ABI_H */
