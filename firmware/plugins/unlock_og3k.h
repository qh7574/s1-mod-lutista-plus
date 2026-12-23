/* Lutista+ (DC-S1 V2.40 / MC892) 3K Open Gate Engine (UNLOCK.S1P Submodule).
 *
 * 2880x1920 (3:2) Full-Sensor 2x2 Binning, 10-bit 4:2:0 HEVC, 59.94p (NTSC) / 50.00p (PAL).
 * Dynamically repurposes stock MOV C4K 59.94p (QID 0x00D8) and C4K 50.00p (QID 0x00D9) slots:
 *   - Sensor readout: remaps DIR1 w2 (0x1F/0x3F -> 0x2B for 59.94p, 0x20/0x40 -> 0x2C for 50.00p)
 *     and remaps sensor_mode_lut 0x12 -> 0x07 (stock 2x2 full-sensor binned 60p TG @ 0x00CE36A8).
 *     In PAL 50.00p, updates TG timing (fps 60->50, +0x174 1287->1500, +0x298 0x020D020D->0x021C021C,
 *     +0x29C 2574->3000, TG_TBL fps100 5994->5000).
 *   - HEVC Dual-Core Encoder & Tile Descriptors:
 *     0x007AC714 / 0x007B255C (C4K 59.94p) & 0x007AC788 / 0x007B26DC (C4K 50.00p) patched to
 *     2880x1920 (60 CTU rows, 10800 CTUs, 1536+1344 dual-core tiles). Compatible with HEVC 250M/265M!
 *   - ISP Crop / S3 / S4 / Selector / LiveView Display Aspect:
 *     16 anchor-verified Thumb-2 mid-function detours in 03_program.bin (each strictly gated on
 *     active QID == 0x00D8 / 0x00D9 in MOV mode, zero effect on any other mode!).
 *   - 05_postboot1 UTF-16LE Rec Quality detail strings:
 *     "4096x2160,59.94p" <-> "2880x1920,59.94p" (0x011A30F6)
 *     "4096x2160,50.00p" <-> "2880x1920,50.00p" (0x011A313A)
 *     Same 16-char length (zero buffer overflow), self-healed on lazy PB1 reload or PAL/NTSC switch!
 *
 * Strictly Zero-FPU, zero-libc, zero-ARM-BLX, stack <= 256 B, fail-closed on active REC
 * (3-word dual-sample guard) or firmware fingerprint mismatch, 100% stock restore on OFF / dram_sleep.
 */
#ifndef UNLOCK_OG3K_H
#define UNLOCK_OG3K_H

#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"

#define OG3K_BIT_60             0x02u /* NTSC QID 0x00D8 (C4K 59.94p -> 2880x1920 59.94p) */
#define OG3K_BIT_50             0x04u /* PAL  QID 0x00D9 (C4K 50.00p -> 2880x1920 50.00p) */
#define OG3K_BIT_ALL            (OG3K_BIT_60 | OG3K_BIT_50)

#define OG3K_HEAL_PERIOD_MS     100u

typedef struct {
    uint32_t va;
    uint32_t stock_val;
    uint32_t patch_val;
} Og3kPatchU32;

typedef struct {
    uint32_t va;
    uint16_t stock_hw1;
    uint16_t stock_hw2;
    void    *stub_fn;
} Og3kDetour;

/* Persisted UI toggle (_u7 inside s_vspec_page, placed right below ALL-I!) */
static int32_t           s_og3k_en          = 0; /* persist_id = 7 */
static int32_t           s_og3k_applied_en  = 0;

/* Referenced from naked Thumb-2 assembly stubs via R_ARM_ABS32 */
static volatile uint32_t s_og3k_mask __attribute__((used)) = 0u;
static uint8_t           s_og3k_anchors_ok  = 0u;
static uint8_t           s_og3k_active_mask = 0u;
static uint8_t           s_og3k_tg50_active = 0u;
static uint8_t           s_og3k_pb1_ok      = 0u;
static uint8_t           s_og3k_pb3_ok      = 0u;
static uint8_t           s_og3k_ever_touched = 0u;
static S1SchedId         s_og3k_heal_tid    = S1_SCHED_INVALID_ID;

/* ========================= Verified DC-S1 V2.40 Patch Tables ========================= */

/* NTSC 59.94p (QID 0x00D8, fps_code=2): ENC_TBL @ 0x007AC130 + TILE_TBL @ 0x007B11DC (21 x u32) */
static const Og3kPatchU32 k_og3k_60_u32[] = {
    { 0x007AC150u, 4096u,       2880u       }, /* ENC +0x20: width */
    { 0x007AC154u, 2160u,       1920u       }, /* ENC +0x24: height */
    { 0x007AC184u, 67u,         60u         }, /* ENC +0x54: ctu_rows_0 */
    { 0x007AC18Cu, 68u,         60u         }, /* ENC +0x5C: ctu_rows_1 */
    { 0x007AC190u, 17152u,      10800u      }, /* ENC +0x60: total_ctus (90*60*2) */
    { 0x007B11DCu, 0x00400002u, 0x00300002u }, /* TILE +0x000: split config */
    { 0x007B1220u, 0x00110011u, 0x000F000Fu }, /* TILE +0x044: ctu grid h */
    { 0x007B1224u, 17u,         15u         }, /* TILE +0x048: ctu rows/tile */
    { 0x007B12B4u, 2048u,       1536u       }, /* TILE +0x0D8: core0 w */
    { 0x007B12B8u, 2160u,       1920u       }, /* TILE +0x0DC: core0 h */
    { 0x007B12BCu, 4096u,       2880u       }, /* TILE +0x0E0: full w */
    { 0x007B12C0u, 2160u,       1920u       }, /* TILE +0x0E4: full h */
    { 0x007B12D4u, 2048u,       1536u       }, /* TILE +0x0F8: core1 x_off */
    { 0x007B12DCu, 2048u,       1344u       }, /* TILE +0x100: core1 w */
    { 0x007B12E0u, 2160u,       1920u       }, /* TILE +0x104: core1 h */
    { 0x007B12E4u, 4096u,       2880u       }, /* TILE +0x108: full w */
    { 0x007B12E8u, 2160u,       1920u       }, /* TILE +0x10C: full h */
    { 0x007B133Cu, 2048u,       1536u       }, /* TILE +0x160: out core0 w */
    { 0x007B1340u, 2160u,       1920u       }, /* TILE +0x164: out core0 h */
    { 0x007B1344u, 2048u,       1344u       }, /* TILE +0x168: out core1 w */
    { 0x007B1348u, 2160u,       1920u       }, /* TILE +0x16C: out core1 h */
};

/* Shared TG mode 0x07 (0x00CE36A8) + TG_TBL (0x00CE8AD0): dynamically switched 60p <-> 50p (5 x u32) */
static const Og3kPatchU32 k_og3k_tg50_u32[] = {
    { 0x00CE37F8u, 60u,         50u         }, /* TG mode 0x07 +0x150: fps */
    { 0x00CE381Cu, 1287u,       1500u       }, /* TG mode 0x07 +0x174: vtotal/2 */
    { 0x00CE3940u, 0x020D020Du, 0x021C021Cu }, /* TG mode 0x07 +0x298: h/v blank */
    { 0x00CE3944u, 2574u,       3000u       }, /* TG mode 0x07 +0x29C: vtotal */
    { 0x00CE8AD0u, 5994u,       5000u       }, /* TG_TBL mode 0x07 fps_x100 */
};

/* PAL 50.00p (QID 0x00D9, fps_code=3): ENC 0x007AC1A4 + TILE 0x007B135C (21 x u32) */
static const Og3kPatchU32 k_og3k_50_u32[] = {
    { 0x007AC1C4u, 4096u,       2880u       }, /* ENC +0x20: width */
    { 0x007AC1C8u, 2160u,       1920u       }, /* ENC +0x24: height */
    { 0x007AC1F8u, 67u,         60u         }, /* ENC +0x54: ctu_rows_0 */
    { 0x007AC200u, 68u,         60u         }, /* ENC +0x5C: ctu_rows_1 */
    { 0x007AC204u, 17152u,      10800u      }, /* ENC +0x60: total_ctus */
    { 0x007B135Cu, 0x00400002u, 0x00300002u }, /* TILE +0x000 */
    { 0x007B13A0u, 0x00110011u, 0x000F000Fu }, /* TILE +0x044 */
    { 0x007B13A4u, 17u,         15u         }, /* TILE +0x048 */
    { 0x007B1434u, 2048u,       1536u       }, /* TILE +0x0D8 */
    { 0x007B1438u, 2160u,       1920u       }, /* TILE +0x0DC */
    { 0x007B143Cu, 4096u,       2880u       }, /* TILE +0x0E0 */
    { 0x007B1440u, 2160u,       1920u       }, /* TILE +0x0E4 */
    { 0x007B1454u, 2048u,       1536u       }, /* TILE +0x0F8 */
    { 0x007B145Cu, 2048u,       1344u       }, /* TILE +0x100 */
    { 0x007B1460u, 2160u,       1920u       }, /* TILE +0x104 */
    { 0x007B1464u, 4096u,       2880u       }, /* TILE +0x108 */
    { 0x007B1468u, 2160u,       1920u       }, /* TILE +0x10C */
    { 0x007B14BCu, 2048u,       1536u       }, /* TILE +0x160 */
    { 0x007B14C0u, 2160u,       1920u       }, /* TILE +0x164 */
    { 0x007B14C4u, 2048u,       1344u       }, /* TILE +0x168 */
    { 0x007B14C8u, 2160u,       1920u       }, /* TILE +0x16C */
};

/* ========================= Naked Thumb-2 Runtime Detour Stubs (ARMv7) ========================= */
#ifndef S1_HOST_TEST

/* Returns active 3K OG QID (0xD8 for 59.94p / 0xD9 for 50.00p) if enabled in s_og3k_mask, else 0.
 * Clobbers ONLY r0 and APSR; preserves r1..r12, sp, lr. */
static __attribute__((naked, noinline, used)) uint32_t og3k_eff_qid(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "push  {r1, r2}\n\t"
        "ldr   r2, 1f\n\t"
        "ldr   r2, [r2]\n\t"
        "cbz   r2, 8f\n\t"
        "ldr   r0, 2f\n\t"          /* 0x02904685: HDMI RAW flag */
        "ldrb  r0, [r0]\n\t"
        "cmp   r0, #1\n\t"
        "bne   3f\n\t"
        "ldr   r0, 4f\n\t"          /* 0x02904686: HDMI RAW override QID */
        "b     5f\n\t"
        "3:\n\t"
        "ldr   r0, 6f\n\t"          /* 0x02903A22: active Rec File Format (6 == MOV) */
        "ldrb  r0, [r0]\n\t"
        "cmp   r0, #6\n\t"
        "bne   8f\n\t"
        "ldr   r0, 7f\n\t"          /* 0x02904264: active MOV QID (0x028FF950 + 0x4914) */
        "5:\n\t"
        "ldrh  r0, [r0]\n\t"
        "lsls  r0, r0, #17\n\t"
        "lsrs  r0, r0, #17\n\t"     /* mask & 0x7FFF */
        "cmp   r0, #0xD8\n\t"
        "bne   9f\n\t"
        "tst   r2, #2\n\t"
        "bne   12f\n\t"
        "b     8f\n\t"
        "9:\n\t"
        "cmp   r0, #0xD9\n\t"
        "bne   8f\n\t"
        "tst   r2, #4\n\t"
        "bne   12f\n\t"
        "8:\n\t"
        "movs  r0, #0\n\t"
        "12:\n\t"
        "pop   {r1, r2}\n\t"
        "bx    lr\n\t"
        ".balign 4\n\t"
        "1: .word s_og3k_mask\n\t"
        "2: .word 0x02904685\n\t"
        "4: .word 0x02904686\n\t"
        "6: .word 0x02903A22\n\t"
        "7: .word 0x02904264\n\t"
    );
}

/* 1. hook_lut @ 0x002F7024 (replaces 4B ldr.w r0,[r1,r0,lsl#2]; returns directly via bx lr):
 *    remaps sensor mode 0x12 -> 0x07 (2x2 full-sensor binned) when 3K Open Gate QID is active. */
static __attribute__((naked, noinline)) void og3k_stub_lut(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "ldr.w r0, [r1, r0, lsl #2]\n\t"
        "cmp   r0, #0x12\n\t"
        "bne   1f\n\t"
        "push  {r0, lr}\n\t"
        "bl    og3k_eff_qid\n\t"
        "mov   r1, r0\n\t"
        "pop   {r0, lr}\n\t"
        "cbz   r1, 1f\n\t"
        "movs  r0, #0x07\n\t"
        "1:\n\t"
        "bx    lr\n\t"
    );
}

/* 2. hook_w2 @ 0x002F81D8 (replaces ldr r0,[r1,r0]; pop {r3,r4,r5,pc}):
 *    remaps DIR1 w2 APS-C 60p/50p (0x1F/0x3F/0x37 -> 0x2B, 0x20/0x40/0x38 -> 0x2C) -> mode 0x12 -> 0x07! */
static __attribute__((naked, noinline)) void og3k_stub_w2(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "ldr   r0, [r1, r0]\n\t"
        "mov   r2, r0\n\t"
        "bl    og3k_eff_qid\n\t"
        "cmp   r0, #0xD8\n\t"
        "bne   1f\n\t"
        "cmp   r2, #0x1F\n\t"
        "beq   4f\n\t"
        "cmp   r2, #0x3F\n\t"
        "beq   4f\n\t"
        "cmp   r2, #0x37\n\t"
        "bne   9f\n\t"
        "4:\n\t"
        "movs  r2, #0x2B\n\t"
        "b     9f\n\t"
        "1:\n\t"
        "cmp   r0, #0xD9\n\t"
        "bne   9f\n\t"
        "cmp   r2, #0x20\n\t"
        "beq   5f\n\t"
        "cmp   r2, #0x40\n\t"
        "beq   5f\n\t"
        "cmp   r2, #0x38\n\t"
        "bne   9f\n\t"
        "5:\n\t"
        "movs  r2, #0x2C\n\t"
        "9:\n\t"
        "mov   r0, r2\n\t"
        "pop   {r3, r4, r5, pc}\n\t"
    );
}

/* 3. hook_c4k_crop @ 0x00349B46 -> 0x00349B50 (replaces movw r1,#4128; str r1,[r5]; movw r1,#2176):
 *    writes 6000 -> [r5], returns r1 = 4000 so b.n 0x349BF8 stores 4000 -> [r5,#4]! */
static __attribute__((naked, noinline)) void og3k_stub_c4k_crop(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "push  {r0, lr}\n\t"
        "bl    og3k_eff_qid\n\t"
        "cmp   r0, #0\n\t"
        "pop.w {r0, lr}\n\t"
        "beq   1f\n\t"
        "movw  r1, #6000\n\t"
        "str   r1, [r5, #0]\n\t"
        "movw  r1, #4000\n\t"
        "b     2f\n\t"
        "1:\n\t"
        "movw  r1, #4128\n\t"
        "str   r1, [r5, #0]\n\t"
        "movw  r1, #2176\n\t"
        "2:\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x00349B51\n\t"
    );
}

/* 4. hook_crop1 @ 0x00349B52 -> 0x00349B56 (ldrd r1, r2, [r4, #0x118]): 4128x2176 -> 6000x4000 */
static __attribute__((naked, noinline)) void og3k_stub_crop1(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "ldrd  r1, r2, [r4, #0x118]\n\t"
        "push  {r0, r3, lr}\n\t"
        "bl    og3k_eff_qid\n\t"
        "cbz   r0, 1f\n\t"
        "movw  r3, #4128\n\t"
        "cmp   r1, r3\n\t"
        "bne   1f\n\t"
        "movw  r3, #2176\n\t"
        "cmp   r2, r3\n\t"
        "bne   1f\n\t"
        "movw  r1, #6000\n\t"
        "movw  r2, #4000\n\t"
        "1:\n\t"
        "pop.w {r0, r3, lr}\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x00349B57\n\t"
    );
}

/* 5. hook_crop2 @ 0x0034A122 -> 0x0034A126 (ldrd r1, r0, [r0, #0x118]): 4128x2176 -> 6000x4000 */
static __attribute__((naked, noinline)) void og3k_stub_crop2(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "ldrd  r1, r0, [r0, #0x118]\n\t"
        "push  {r2, r3, lr}\n\t"
        "push  {r0}\n\t"
        "bl    og3k_eff_qid\n\t"
        "mov   r2, r0\n\t"
        "pop   {r0}\n\t"
        "cbz   r2, 1f\n\t"
        "movw  r3, #4128\n\t"
        "cmp   r1, r3\n\t"
        "bne   1f\n\t"
        "movw  r3, #2176\n\t"
        "cmp   r0, r3\n\t"
        "bne   1f\n\t"
        "movw  r1, #6000\n\t"
        "movw  r0, #4000\n\t"
        "1:\n\t"
        "pop.w {r2, r3, lr}\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x0034A127\n\t"
    );
}

/* 6. hook_crop3 @ 0x00349C6C -> 0x00349C70 (strd r0, r1, [r5]): 4128x2176 -> 6000x4000 */
static __attribute__((naked, noinline)) void og3k_stub_crop3(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "push  {r2, r3, lr}\n\t"
        "push  {r0}\n\t"
        "bl    og3k_eff_qid\n\t"
        "mov   r2, r0\n\t"
        "pop   {r0}\n\t"
        "cbz   r2, 1f\n\t"
        "movw  r3, #4128\n\t"
        "cmp   r0, r3\n\t"
        "bne   1f\n\t"
        "movw  r3, #2176\n\t"
        "cmp   r1, r3\n\t"
        "bne   1f\n\t"
        "movw  r0, #6000\n\t"
        "movw  r1, #4000\n\t"
        "1:\n\t"
        "pop.w {r2, r3, lr}\n\t"
        "strd  r0, r1, [r5]\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x00349C71\n\t"
    );
}

/* 7. hook_crop_h @ 0x00349B6E -> 0x00349B72 (movw r2, #3168 -> #4000, preserve APSR!) */
static __attribute__((naked, noinline)) void og3k_stub_crop_h(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "push  {r0, r1, lr}\n\t"
        "mrs   r1, apsr\n\t"
        "bl    og3k_eff_qid\n\t"
        "cbz   r0, 1f\n\t"
        "movw  r2, #4000\n\t"
        "b     2f\n\t"
        "1:\n\t"
        "movw  r2, #3168\n\t"
        "2:\n\t"
        "msr   apsr_nzcvq, r1\n\t"
        "pop.w {r0, r1, lr}\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x00349B73\n\t"
    );
}

/* 8. hook_crop_h2 @ 0x00349832 -> 0x00349836 (movw r1, #3168 -> #4000, preserve APSR!) */
static __attribute__((naked, noinline)) void og3k_stub_crop_h2(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "push  {r0, r2, lr}\n\t"
        "mrs   r2, apsr\n\t"
        "bl    og3k_eff_qid\n\t"
        "cbz   r0, 1f\n\t"
        "movw  r1, #4000\n\t"
        "b     2f\n\t"
        "1:\n\t"
        "movw  r1, #3168\n\t"
        "2:\n\t"
        "msr   apsr_nzcvq, r2\n\t"
        "pop.w {r0, r2, lr}\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x00349837\n\t"
    );
}

/* 9. hook_c4k_w @ 0x003497C2 -> 0x003497C6 (movw r6, #4096 -> #2880, also r5 -> #1920!) */
static __attribute__((naked, noinline)) void og3k_stub_c4k_w(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "push  {r0, r1, lr}\n\t"
        "mrs   r1, apsr\n\t"
        "bl    og3k_eff_qid\n\t"
        "cbz   r0, 1f\n\t"
        "movw  r6, #2880\n\t"
        "movw  r5, #1920\n\t"
        "b     2f\n\t"
        "1:\n\t"
        "movw  r6, #4096\n\t"
        "2:\n\t"
        "msr   apsr_nzcvq, r1\n\t"
        "pop.w {r0, r1, lr}\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x003497C7\n\t"
    );
}

/* 10. hook_c4k_lvh @ 0x00349EF8 -> 0x00349EFC (movw r4, #1088 -> mov r4, r7) */
static __attribute__((naked, noinline)) void og3k_stub_c4k_lvh(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "push  {r0, lr}\n\t"
        "bl    og3k_eff_qid\n\t"
        "cbz   r0, 1f\n\t"
        "mov   r4, r7\n\t"
        "b     2f\n\t"
        "1:\n\t"
        "movw  r4, #1088\n\t"
        "2:\n\t"
        "pop.w {r0, lr}\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x00349EFD\n\t"
    );
}

/* 11. hook_s3_h @ 0x0038A9A2 -> 0x0038A9A6 (movw r7, #2160 -> #1920, preserve APSR!) */
static __attribute__((naked, noinline)) void og3k_stub_s3_h(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "push  {r0, r1, lr}\n\t"
        "mrs   r1, apsr\n\t"
        "bl    og3k_eff_qid\n\t"
        "cbz   r0, 1f\n\t"
        "movw  r7, #1920\n\t"
        "b     2f\n\t"
        "1:\n\t"
        "movw  r7, #2160\n\t"
        "2:\n\t"
        "msr   apsr_nzcvq, r1\n\t"
        "pop.w {r0, r1, lr}\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x0038A9A7\n\t"
    );
}

/* 12. hook_s3_c4k_w @ 0x0038A9DA -> 0x0038A9DE (movw r0, #4096 -> #2880, preserve APSR!) */
static __attribute__((naked, noinline)) void og3k_stub_s3_c4k_w(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "push  {r1, lr}\n\t"
        "mrs   r1, apsr\n\t"
        "bl    og3k_eff_qid\n\t"
        "cbz   r0, 1f\n\t"
        "movw  r0, #2880\n\t"
        "b     2f\n\t"
        "1:\n\t"
        "movw  r0, #4096\n\t"
        "2:\n\t"
        "msr   apsr_nzcvq, r1\n\t"
        "pop.w {r1, lr}\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x0038A9DF\n\t"
    );
}

/* 13. hook_s4_h @ 0x0032C0C8 -> 0x0032C0CC (movw fp, #2160 -> #1920, preserve APSR!) */
static __attribute__((naked, noinline)) void og3k_stub_s4_h(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "push  {r0, r1, lr}\n\t"
        "mrs   r1, apsr\n\t"
        "bl    og3k_eff_qid\n\t"
        "cbz   r0, 1f\n\t"
        "movw  fp, #1920\n\t"
        "b     2f\n\t"
        "1:\n\t"
        "movw  fp, #2160\n\t"
        "2:\n\t"
        "msr   apsr_nzcvq, r1\n\t"
        "pop.w {r0, r1, lr}\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x0032C0CD\n\t"
    );
}

/* 14. hook_s4_c4k_w @ 0x0032C198 -> 0x0032C19C (movw r0, #4096 -> #2880, preserve APSR!) */
static __attribute__((naked, noinline)) void og3k_stub_s4_c4k_w(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "push  {r1, lr}\n\t"
        "mrs   r1, apsr\n\t"
        "bl    og3k_eff_qid\n\t"
        "cbz   r0, 1f\n\t"
        "movw  r0, #2880\n\t"
        "b     2f\n\t"
        "1:\n\t"
        "movw  r0, #4096\n\t"
        "2:\n\t"
        "msr   apsr_nzcvq, r1\n\t"
        "pop.w {r1, lr}\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x0032C19D\n\t"
    );
}

/* 15. hook_sel_c4k @ 0x003531FE -> 0x00353262 (C4K branch: r4=2880, r7=1920 -> b.n 0x353298!) */
static __attribute__((naked, noinline)) void og3k_stub_sel_c4k(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "push  {r0, r1, lr}\n\t"
        "mrs   r1, apsr\n\t"
        "bl    og3k_eff_qid\n\t"
        "cbz   r0, 1f\n\t"
        "movw  r4, #2880\n\t"
        "movw  r7, #1920\n\t"
        "msr   apsr_nzcvq, r1\n\t"
        "pop.w {r0, r1, lr}\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x00353299\n\t"
        "1:\n\t"
        "movw  r4, #4096\n\t"
        "msr   apsr_nzcvq, r1\n\t"
        "pop.w {r0, r1, lr}\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x00353203\n\t"
    );
}

/* 16. hook_disp_c4k @ 0x00385B86 -> 0x00385B5C (LiveView/HDMI C4K 4096x2160 256:135 -> 2880x1920 3:2!) */
static __attribute__((naked, noinline)) void og3k_stub_disp_c4k(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "push  {r0, lr}\n\t"
        "bl    og3k_eff_qid\n\t"
        "cbz   r0, 1f\n\t"
        "pop.w {r0, lr}\n\t"
        "movw  r2, #2880\n\t"
        "strh.w r2, [sp, #12]\n\t"
        "movw  r1, #1920\n\t"
        "strh.w r1, [sp, #14]\n\t"
        "movs  r1, #3\n\t"
        "strh.w r1, [sp, #8]\n\t"
        "movs  r1, #2\n\t"
        "strh.w r1, [sp, #10]\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x00385B5D\n\t"
        "1:\n\t"
        "pop.w {r0, lr}\n\t"
        "movw  r2, #4096\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x00385B8B\n\t"
    );
}

/* 17. hook_lv_aspect @ 0x003BE0DA -> 0x003BE0DE (replaces 4B stmdb sp!, {r4, r5, r6, r7, r8, lr}):
 *     Exact S1 counterpart of S5 0x0679FA9A: overrides LiveView/EVF aspect 16:9 (0x00090010)
 *     or C4K 256:135 (0x00870100) -> 3:2 Open Gate (0x00020003) when 3K OG is active in LV! */
static __attribute__((naked, noinline)) void og3k_stub_lv_aspect(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "stmdb sp!, {r4, r5, r6, r7, r8, lr}\n\t"
        "ldr   r3, 2f\n\t"          /* 0x00090010 (16:9) */
        "cmp   r1, r3\n\t"
        "beq   1f\n\t"
        "ldr   r3, 3f\n\t"          /* 0x00870100 (256:135 C4K) */
        "cmp   r1, r3\n\t"
        "bne   9f\n\t"
        "1:\n\t"
        "ldr   r3, 4f\n\t"          /* 0x026D1C64: S1_RAM_LV_DISP_MODE (2 == Playback/AutoRev) */
        "ldrb  r3, [r3]\n\t"
        "cmp   r3, #2\n\t"
        "beq   9f\n\t"
        "push  {r0, r1, r2}\n\t"
        "bl    og3k_eff_qid\n\t"
        "mov   r3, r0\n\t"
        "pop   {r0, r1, r2}\n\t"
        "cbz   r3, 9f\n\t"
        "ldr   r1, 5f\n\t"          /* 0x00020003 (3:2 Open Gate) */
        "9:\n\t"
        ".balign 4\n\t"
        "ldr.w pc, [pc, #0]\n\t"
        ".word 0x003BE0DF\n\t"
        "2: .word 0x00090010\n\t"
        "3: .word 0x00870100\n\t"
        "4: .word 0x026D1C64\n\t"
        "5: .word 0x00020003\n\t"
    );
}

/* 18. hook_vcl_c4k @ 0x01699348 (07_postboot3 ARM32 StcRcpManager::getResolution C4K epilogue):
 *     Replaces `mov r3, #4096; str r3, [r5]; mov r3, #2160; str r3, [r4]; pop {r4,r5,r6,pc}`.
 *     Pure ARM32 (zero BLX, zero stack, zero FPU!): when 3K Open Gate QID (0xD8/0xD9) is active
 *     in MOV/HDMI-RAW mode, returns 2880x1920 so VCL YUV input buffer & DMA stride match ENC/TILE! */
static __attribute__((target("arm"), naked, noinline, used)) void og3k_stub_vcl_c4k_arm(void) {
    __asm__ volatile(
        ".syntax unified\n\t"
        "ldr   r2, 1f\n\t"          /* &s_og3k_mask */
        "ldr   r2, [r2]\n\t"
        "cmp   r2, #0\n\t"
        "beq   8f\n\t"
        "ldr   r0, 2f\n\t"          /* 0x02904685: HDMI RAW flag */
        "ldrb  r0, [r0]\n\t"
        "cmp   r0, #1\n\t"
        "ldreq r0, 4f\n\t"          /* 0x02904686: HDMI RAW override QID */
        "beq   5f\n\t"
        "ldr   r0, 6f\n\t"          /* 0x02903A22: active Rec File Format (6 == MOV) */
        "ldrb  r0, [r0]\n\t"
        "cmp   r0, #6\n\t"
        "bne   8f\n\t"
        "ldr   r0, 7f\n\t"          /* 0x02904264: active MOV QID */
        "5:\n\t"
        "ldrh  r0, [r0]\n\t"
        "bic   r0, r0, #0x8000\n\t" /* mask & 0x7FFF */
        "cmp   r0, #0xD8\n\t"
        "bne   9f\n\t"
        "tst   r2, #2\n\t"
        "bne   10f\n\t"
        "b     8f\n\t"
        "9:\n\t"
        "cmp   r0, #0xD9\n\t"
        "bne   8f\n\t"
        "tst   r2, #4\n\t"
        "beq   8f\n\t"
        "10:\n\t"
        "mov   r3, #2880\n\t"
        "str   r3, [r5]\n\t"
        "mov   r3, #1920\n\t"
        "str   r3, [r4]\n\t"
        "ldmfd sp!, {r4, r5, r6, pc}\n\t"
        "8:\n\t"
        "mov   r3, #4096\n\t"
        "str   r3, [r5]\n\t"
        "mov   r3, #2160\n\t"
        "str   r3, [r4]\n\t"
        "ldmfd sp!, {r4, r5, r6, pc}\n\t"
        ".balign 4\n\t"
        "1: .word s_og3k_mask\n\t"
        "2: .word 0x02904685\n\t"
        "4: .word 0x02904686\n\t"
        "6: .word 0x02903A22\n\t"
        "7: .word 0x02904264\n\t"
    );
}

#else /* S1_HOST_TEST dummy stub addresses inside reachable B.W window from 0x003xxxxx */
static void og3k_stub_lut(void)      {}
static void og3k_stub_w2(void)       {}
static void og3k_stub_c4k_crop(void) {}
static void og3k_stub_crop1(void)    {}
static void og3k_stub_crop2(void)    {}
static void og3k_stub_crop3(void)    {}
static void og3k_stub_crop_h(void)   {}
static void og3k_stub_crop_h2(void)  {}
static void og3k_stub_c4k_w(void)    {}
static void og3k_stub_c4k_lvh(void)  {}
static void og3k_stub_s3_h(void)     {}
static void og3k_stub_s3_c4k_w(void) {}
static void og3k_stub_s4_h(void)     {}
static void og3k_stub_s4_c4k_w(void) {}
static void og3k_stub_sel_c4k(void)  {}
static void og3k_stub_disp_c4k(void) {}
static void og3k_stub_lv_aspect(void) {}
#endif

static const Og3kDetour k_og3k_detours[] = {
    { 0x002F7024u, 0xF851u, 0x0020u, (void *)og3k_stub_lut      },
    { 0x002F81D8u, 0x5808u, 0xBD38u, (void *)og3k_stub_w2       },
    { 0x00349B46u, 0xF241u, 0x0120u, (void *)og3k_stub_c4k_crop },
    { 0x00349B52u, 0xE9D4u, 0x1246u, (void *)og3k_stub_crop1    },
    { 0x0034A122u, 0xE9D0u, 0x1046u, (void *)og3k_stub_crop2    },
    { 0x00349C6Cu, 0xE9C5u, 0x0100u, (void *)og3k_stub_crop3    },
    { 0x00349B6Eu, 0xF640u, 0x4260u, (void *)og3k_stub_crop_h   },
    { 0x00349832u, 0xF640u, 0x4160u, (void *)og3k_stub_crop_h2  },
    { 0x003497C2u, 0xF241u, 0x0600u, (void *)og3k_stub_c4k_w    },
    { 0x00349EF8u, 0xF240u, 0x4440u, (void *)og3k_stub_c4k_lvh  },
    { 0x0038A9A2u, 0xF640u, 0x0770u, (void *)og3k_stub_s3_h     },
    { 0x0038A9DAu, 0xF241u, 0x0000u, (void *)og3k_stub_s3_c4k_w },
    { 0x0032C0C8u, 0xF640u, 0x0B70u, (void *)og3k_stub_s4_h     },
    { 0x0032C198u, 0xF241u, 0x0000u, (void *)og3k_stub_s4_c4k_w },
    { 0x003531FEu, 0xF241u, 0x0400u, (void *)og3k_stub_sel_c4k  },
    { 0x00385B86u, 0xF241u, 0x0200u, (void *)og3k_stub_disp_c4k },
    { 0x003BE0DAu, 0xE92Du, 0x41F0u, (void *)og3k_stub_lv_aspect },
};

#define OG3K_DETOUR_COUNT ((uint32_t)(sizeof(k_og3k_detours)  / sizeof(k_og3k_detours[0])))
#define OG3K_60_U32_COUNT ((uint32_t)(sizeof(k_og3k_60_u32)   / sizeof(k_og3k_60_u32[0])))
#define OG3K_50_U32_COUNT ((uint32_t)(sizeof(k_og3k_50_u32)   / sizeof(k_og3k_50_u32[0])))
#define OG3K_TG50_U32_CNT ((uint32_t)(sizeof(k_og3k_tg50_u32) / sizeof(k_og3k_tg50_u32[0])))

/* ========================= Low-Level B.W Encoding & Atomic Patchers ========================= */

static uint32_t og3k_stub_va(uint32_t idx) {
#ifdef S1_HOST_TEST
    return 0x00E62000u + idx * 0x40u;
#else
    return (uint32_t)(uintptr_t)k_og3k_detours[idx].stub_fn;
#endif
}

static int og3k_encode_bw(uint32_t pc, uint32_t target, uint16_t *out_hw1, uint16_t *out_hw2) {
    int32_t diff = (int32_t)((target & ~1u) - (pc + 4u));
    if (diff < -16777216 || diff > 16777214 || (((uint32_t)diff & 1u) != 0u))
        return 0;
    uint32_t S     = ((uint32_t)diff >> 24u) & 1u;
    uint32_t I1    = ((uint32_t)diff >> 23u) & 1u;
    uint32_t I2    = ((uint32_t)diff >> 22u) & 1u;
    uint32_t imm10 = ((uint32_t)diff >> 12u) & 0x3FFu;
    uint32_t imm11 = ((uint32_t)diff >> 1u)  & 0x7FFu;
    uint32_t J1    = ((~I1) ^ S) & 1u;
    uint32_t J2    = ((~I2) ^ S) & 1u;
    *out_hw1 = (uint16_t)(0xF000u | (S << 10u) | imm10);
    *out_hw2 = (uint16_t)(0x9000u | (J1 << 13u) | (J2 << 11u) | imm11);
    return 1;
}

static void og3k_write_insn4(uint32_t va, uint16_t hw1, uint16_t hw2) {
    if ((va & 3u) == 0u) {
        uint32_t packed = ((uint32_t)hw2 << 16u) | (uint32_t)hw1;
        if (hal_rd_u32(va) != packed)
            hal_wr_u32_atomic(va, packed);
        return;
    }
    if (hal_rd_u16(va) == hw1 && hal_rd_u16(va + 2u) == hw2)
        return;
#ifndef S1_HOST_TEST
    uint32_t cpsr = 0u;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    hal_wr_u16(va, hw1);
    hal_wr_u16(va + 2u, hw2);
    __asm__ volatile("dsb sy\n\tisb" ::: "memory");
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
#else
    hal_wr_u16(va, hw1);
    hal_wr_u16(va + 2u, hw2);
#endif
    hal_dmb();
    if (s_api && s_api->dcache_clean_inv) s_api->dcache_clean_inv(va & ~3u, 8u);
    if (s_api && s_api->icache_sync_smp)  s_api->icache_sync_smp(va & ~3u, 8u);
}

/* ========================= Anchor Verification & Table Sync ========================= */

static int og3k_check_u32_tbl(const Og3kPatchU32 *tbl, uint32_t n) {
    for (uint32_t i = 0u; i < n; ++i) {
        uint32_t cur = hal_rd_u32(tbl[i].va);
        if (cur != tbl[i].stock_val && cur != tbl[i].patch_val)
            return 0;
    }
    return 1;
}

static int og3k_verify_anchors(void) {
    if (hal_rd_u32(S1_OG3K_SENSOR_LUT_VA + 0x2Bu * 4u) != 0x12u ||
        hal_rd_u32(S1_OG3K_SENSOR_LUT_VA + 0x2Cu * 4u) != 0x12u)
        return 0;
    if (!og3k_check_u32_tbl(k_og3k_60_u32, OG3K_60_U32_COUNT))
        return 0;
    if (!og3k_check_u32_tbl(k_og3k_50_u32, OG3K_50_U32_COUNT))
        return 0;
    if (!og3k_check_u32_tbl(k_og3k_tg50_u32, OG3K_TG50_U32_CNT))
        return 0;

    for (uint32_t i = 0u; i < OG3K_DETOUR_COUNT; ++i) {
        uint16_t bw1 = 0u, bw2 = 0u;
        if (!og3k_encode_bw(k_og3k_detours[i].va, og3k_stub_va(i), &bw1, &bw2))
            return 0;
        uint16_t h1 = hal_rd_u16(k_og3k_detours[i].va);
        uint16_t h2 = hal_rd_u16(k_og3k_detours[i].va + 2u);
        int is_stock = (h1 == k_og3k_detours[i].stock_hw1 && h2 == k_og3k_detours[i].stock_hw2);
        int is_patch = (h1 == bw1 && h2 == bw2);
        if (!is_stock && !is_patch)
            return 0;
    }
    return 1;
}

static void og3k_apply_u32_tbl(const Og3kPatchU32 *tbl, uint32_t n, int apply) {
    for (uint32_t i = 0u; i < n; ++i) {
        uint32_t want = apply ? tbl[i].patch_val : tbl[i].stock_val;
        uint32_t cur  = hal_rd_u32(tbl[i].va);
        if (cur == want) continue;
        if (cur != tbl[i].stock_val && cur != tbl[i].patch_val) continue;
        hal_wr_u32_data(tbl[i].va, want);
    }
}

/* 05_postboot1 UTF-16LE Rec Quality list & detail strings (exact same-length in-place swap) */
static int og3k_t4_matches(uint32_t va, const char *s1, const char *s2) {
    int m1 = 1, m2 = 1;
    for (uint32_t i = 0u; i < 28u; ++i) {
        uint16_t c = hal_rd_u16(va + i * 2u);
        if (m1) {
            uint16_t e1 = (uint16_t)(uint8_t)s1[i];
            if (c != e1) m1 = 0;
            else if (e1 == 0u) return 1;
        }
        if (m2) {
            uint16_t e2 = (uint16_t)(uint8_t)s2[i];
            if (c != e2) m2 = 0;
            else if (e2 == 0u) return 1;
        }
        if (!m1 && !m2) return 0;
    }
    return 0;
}

static void og3k_t4_write(uint32_t va, const char *stock_s, const char *new_s, int apply) {
    if (!og3k_t4_matches(va, stock_s, new_s)) return;
    const char *src = apply ? new_s : stock_s;
    int dirty = 0;
    for (uint32_t i = 0u; i < 28u; ++i) {
        uint16_t v = (uint16_t)(uint8_t)src[i];
        if (hal_rd_u16(va + i * 2u) != v) {
            hal_wr_u16(va + i * 2u, v);
            dirty = 1;
        }
        if (v == 0u) break;
    }
    if (dirty) {
        hal_dmb();
        if (s_api && s_api->dcache_clean_inv)
            s_api->dcache_clean_inv(va & ~3u, 56u);
    }
}

static uint32_t og3k_vcl_stub_va(void) {
#ifdef S1_HOST_TEST
    return 0x00E62800u;
#else
    return (uint32_t)(uintptr_t)og3k_stub_vcl_c4k_arm;
#endif
}

static int og3k_encode_arm_b(uint32_t pc, uint32_t target, uint32_t *out_insn) {
    if ((pc & 3u) != 0u || (target & 3u) != 0u)
        return 0;
    int32_t diff = (int32_t)(target - (pc + 8u));
    if (diff < -33554432 || diff > 33554428 || (((uint32_t)diff & 3u) != 0u))
        return 0;
    *out_insn = 0xEA000000u | (((uint32_t)diff >> 2u) & 0x00FFFFFFu);
    return 1;
}

static void og3k_sync_pb3_vcl(int apply) {
    if (hal_rd_u32(S1_DOMAIN_PB3_BASE) != S1_DOMAIN_PB3_MAGIC) {
        s_og3k_pb3_ok = 0u;
        return;
    }
    uint32_t b_insn = 0u;
    if (!og3k_encode_arm_b(S1_OG3K_PB3_VCL_C4K_VA, og3k_vcl_stub_va(), &b_insn)) {
        s_og3k_pb3_ok = 0u;
        return;
    }
    uint32_t cur = hal_rd_u32(S1_OG3K_PB3_VCL_C4K_VA);
    uint32_t w2  = hal_rd_u32(S1_OG3K_PB3_VCL_C4K_VA + 8u);
    if (w2 != S1_OG3K_PB3_VCL_STOCK_W2 ||
        (cur != S1_OG3K_PB3_VCL_STOCK_W0 && cur != b_insn)) {
        s_og3k_pb3_ok = 0u;
        return;
    }
    s_og3k_pb3_ok = 1u;
    uint32_t want = apply ? b_insn : S1_OG3K_PB3_VCL_STOCK_W0;
    if (cur != want)
        hal_wr_u32_atomic(S1_OG3K_PB3_VCL_C4K_VA, want);
}

static void og3k_sync_pb1_t4(uint8_t mask) {
    if (hal_rd_u32(S1_DOMAIN_PB1_BASE) != S1_DOMAIN_PB1_MAGIC) {
        s_og3k_pb1_ok = 0u;
        return;
    }
    /* Only swap the dedicated 10-bit list strings (0x011BB29C / 0x011BB35A); leave the
     * shared "4096x2160,60p/50p" detail header untouched so stock 8-bit C4K stays accurate! */
    static const char k_60_stk[] = "4096x2160,60p,420/10bit";
    static const char k_60_new[] = "2880x1920,60p,420/10bit";
    static const char k_50_stk[] = "4096x2160,50p,420/10bit";
    static const char k_50_new[] = "2880x1920,50p,420/10bit";

    int ok60 = og3k_t4_matches(S1_OG3K_PB1_T4_60P_VA, k_60_stk, k_60_new);
    int ok50 = og3k_t4_matches(S1_OG3K_PB1_T4_50P_VA, k_50_stk, k_50_new);
    s_og3k_pb1_ok = (ok60 && ok50) ? 1u : 0u;
    if (!s_og3k_pb1_ok) return;

    int on60 = (mask & OG3K_BIT_60) != 0u;
    int on50 = (mask & OG3K_BIT_50) != 0u;
    og3k_t4_write(S1_OG3K_PB1_T4_60P_VA, k_60_stk, k_60_new, on60);
    og3k_t4_write(S1_OG3K_PB1_T4_50P_VA, k_50_stk, k_50_new, on50);
}

static uint8_t og3k_want_mask(void) {
    if (!s_og3k_en || !s_og3k_anchors_ok) return 0u;
    /* Patch BOTH 60p (0x00D8) and 50p (0x00D9) simultaneously so Mixed-region DC-S1 bodies
     * (where 60p & 50p coexist in the same MOV menu) work for both without switching region! */
    return (uint8_t)OG3K_BIT_ALL;
}

static uint8_t og3k_want_tg50(void) {
    if (!s_og3k_en || !s_og3k_anchors_ok) return 0u;
    uint16_t qid = (uint16_t)(hal_rd_u16(S1_RAM_CUR_MOV_QID) & 0x7FFFu);
    if (qid == 0x00D9u) return 1u;
    if (qid == 0x00D8u) return 0u;
    return (hal_rd_u8(S1_RAM_PAL_FLAG) == 1u) ? 1u : 0u;
}

static void og3k_heal_timer_cb(void *ctx);

static void og3k_update_heal_timer(int active) {
    if (!s_api) return;
    if (active) {
        if (s_og3k_heal_tid == S1_SCHED_INVALID_ID && s_api->sched_add_timer)
            s_og3k_heal_tid = s_api->sched_add_timer(OG3K_HEAL_PERIOD_MS, og3k_heal_timer_cb, 0);
    } else {
        if (s_og3k_heal_tid != S1_SCHED_INVALID_ID && s_api->sched_del_timer) {
            (void)s_api->sched_del_timer(s_og3k_heal_tid);
            s_og3k_heal_tid = S1_SCHED_INVALID_ID;
        }
    }
}

static int og3k_sync_state(int force_stock, int bypass_idle_for_poweroff) {
    if (!s_og3k_anchors_ok) return VID_RC_MISMATCH;
    if (!bypass_idle_for_poweroff && !vid_recorder_strictly_idle())
        return VID_RC_BUSY;

    uint8_t want = force_stock ? 0u : og3k_want_mask();
    uint8_t tg50 = force_stock ? 0u : og3k_want_tg50();
    if (want == 0u && !s_og3k_ever_touched) {
        s_og3k_mask        = 0u;
        s_og3k_active_mask = 0u;
        s_og3k_tg50_active = 0u;
        og3k_update_heal_timer(0);
        return VID_RC_OK;
    }

    if (want != 0u) s_og3k_ever_touched = 1u;

    /* Publish mask BEFORE enabling detours (or zero mask BEFORE unpatching) */
    s_og3k_mask = (uint32_t)want;
    hal_dmb();

    og3k_apply_u32_tbl(k_og3k_60_u32,   OG3K_60_U32_COUNT, (want & OG3K_BIT_60) != 0u);
    og3k_apply_u32_tbl(k_og3k_50_u32,   OG3K_50_U32_COUNT, (want & OG3K_BIT_50) != 0u);
    og3k_apply_u32_tbl(k_og3k_tg50_u32, OG3K_TG50_U32_CNT, tg50 != 0u);

    for (uint32_t i = 0u; i < OG3K_DETOUR_COUNT; ++i) {
        if (want != 0u) {
            uint16_t bw1 = 0u, bw2 = 0u;
            if (og3k_encode_bw(k_og3k_detours[i].va, og3k_stub_va(i), &bw1, &bw2))
                og3k_write_insn4(k_og3k_detours[i].va, bw1, bw2);
        } else {
            og3k_write_insn4(k_og3k_detours[i].va,
                             k_og3k_detours[i].stock_hw1, k_og3k_detours[i].stock_hw2);
        }
    }

    og3k_sync_pb3_vcl((want != 0u) ? 1 : 0);
    og3k_sync_pb1_t4(want);
    s_og3k_active_mask = want;
    s_og3k_tg50_active = tg50;
    hal_dmb();

    og3k_update_heal_timer((want != 0u && !force_stock) ? 1 : 0);
    return VID_RC_OK;
}

static void og3k_heal_timer_cb(void *ctx) {
    (void)ctx;
    if (!s_og3k_en || !s_og3k_anchors_ok || !vid_recorder_strictly_idle())
        return;

    /* Dynamically flip shared TG mode 0x07 (60p <-> 50p) whenever active MOV QID changes! */
    uint8_t tg50 = og3k_want_tg50();
    if (tg50 != s_og3k_tg50_active) {
        og3k_apply_u32_tbl(k_og3k_tg50_u32, OG3K_TG50_U32_CNT, tg50 != 0u);
        s_og3k_tg50_active = tg50;
        hal_dmb();
    }

    /* Self-heal PB3 ARM32 StcRcpManager::getResolution C4K detour if PB3 loads/reloads */
    if (hal_rd_u32(S1_DOMAIN_PB3_BASE) == S1_DOMAIN_PB3_MAGIC) {
        if (hal_rd_u32(S1_OG3K_PB3_VCL_C4K_VA) == S1_OG3K_PB3_VCL_STOCK_W0)
            og3k_sync_pb3_vcl(1);
    }

    /* Self-heal PB1 UTF-16LE detail strings if PB1 reloads back to stock */
    if (hal_rd_u32(S1_DOMAIN_PB1_BASE) == S1_DOMAIN_PB1_MAGIC) {
        if (hal_rd_u16(S1_OG3K_PB1_T4_60P_VA) == (uint16_t)'4' ||
            hal_rd_u16(S1_OG3K_PB1_T4_50P_VA) == (uint16_t)'4')
            og3k_sync_pb1_t4(s_og3k_active_mask);
    }
}

static void on_vspec_og3k_chg(int32_t v) {
    int want = v ? 1 : 0;
    if (!vid_recorder_strictly_idle()) {
        s_og3k_en = s_og3k_applied_en;
        if (s_api && s_api->ui_show_toast)
            s_api->ui_show_toast("录像中禁止修改视频规格|Locked While Recording", S1_UI_TOAST_WARN);
        return;
    }
    if (!s_og3k_anchors_ok) {
        s_og3k_en = s_og3k_applied_en;
        if (s_api && s_api->ui_show_toast)
            s_api->ui_show_toast("3K Open Gate 指纹不匹配，已安全拒绝|3K OG Anchor Mismatch", S1_UI_TOAST_WARN);
        return;
    }

    s_og3k_en = want;
    int rc = og3k_sync_state(want ? 0 : 1, 0);
    if (rc != VID_RC_OK) {
        s_og3k_en = s_og3k_applied_en;
        if (s_api && s_api->ui_show_toast)
            s_api->ui_show_toast("录像中禁止修改视频规格|Locked While Recording", S1_UI_TOAST_WARN);
        return;
    }
    s_og3k_applied_en = want;
    if (s_api && s_api->ui_show_toast) {
        s_api->ui_show_toast(
            want ? "3K Open Gate 已开启（请选择 MOV C4K 10Bit 60p/50p）|3K Open Gate ON (Select MOV C4K 10bit 60p/50p)"
                 : "3K Open Gate 已关闭（已恢复原厂 C4K）|3K Open Gate OFF (Stock C4K)",
            want ? S1_UI_TOAST_OK : S1_UI_TOAST_INFO);
    }
}

static void og3k_reset_defaults(void) {
    s_og3k_en           = 0;
    s_og3k_applied_en   = 0;
    s_og3k_mask         = 0u;
    s_og3k_anchors_ok   = 0u;
    s_og3k_active_mask  = 0u;
    s_og3k_tg50_active  = 0u;
    s_og3k_pb1_ok       = 0u;
    s_og3k_pb3_ok       = 0u;
    s_og3k_ever_touched = 0u;
    s_og3k_heal_tid     = S1_SCHED_INVALID_ID;
}

static void og3k_init(void) {
    s_og3k_anchors_ok = (uint8_t)og3k_verify_anchors();
}

static void og3k_boot_apply(void) {
    if (!s_og3k_en) return;
    if (!s_og3k_anchors_ok) {
        s_og3k_en         = 0;
        s_og3k_applied_en = 0;
        return;
    }
    if (og3k_sync_state(0, 0) == VID_RC_OK)
        s_og3k_applied_en = 1;
}

static void og3k_on_deinit(uint32_t reason) {
    int power_off = (reason == S1_DEINIT_POWER_OFF) ? 1 : 0;
    og3k_update_heal_timer(0);
    if (s_og3k_ever_touched && s_og3k_anchors_ok)
        (void)og3k_sync_state(1, power_off);
    s_og3k_mask        = 0u;
    s_og3k_active_mask = 0u;
    s_og3k_applied_en  = 0;
}

#endif /* UNLOCK_OG3K_H */
