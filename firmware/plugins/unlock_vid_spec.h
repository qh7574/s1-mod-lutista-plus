/* Lutista+ (DC-S1 V2.40 / MC892) Video Spec Unlock Engine (UNLOCK.S1P Submodule).
 *
 * 100% binary-verified & real-hardware-validated on DC-S1 V2.40 (03_program + 05_postboot1 + 07_postboot3):
 *   Subset 1 — ALL-I 10-bit Pack (MOV):
 *     - Clean, 100% UI-complete 10-bit 4:2:2 ALL-I MOV modes (all 7 verified in 03_program 0x00DD80F0,
 *       ENC_TBL, and 05_postboot1 Blocks 1/2/3/5/6/8 + Icon Table T2):
 *         * C4K 4096x2160 29.97p (30p) 400M ALL-I (0x84)
 *         * C4K 4096x2160 23.98p (24p) 400M ALL-I (0x8A)
 *         * 4K  3840x2160 29.97p (30p) 400M ALL-I (0x8F)
 *         * 4K  3840x2160 23.98p (24p) 400M ALL-I (0x93)
 *         * FHD 1920x1080 59.94p (60p) 200M ALL-I (0xA2)
 *         * FHD 1920x1080 29.97p (30p) 200M ALL-I (0xA5)
 *         * FHD 1920x1080 23.98p (24p) 200M ALL-I (0xA8)
 *       * Permanently excluded: 4K-A 400M ALL-I (0x9B, 0x9E — missing PB1 Block 5/6 & T2 icon)
 *         and 0xA9 (FHD 23.98p 100M LongGOP — not ALL-I).
 *     - PB1 Region UI Sync (05_postboot1 Blocks 1/2/3/5/6/8 + 0x01015480 on uiTSK):
 *       Because 0x0058EB44 patches all 7 QIDs to MOV (6), 0x004C1B50 runs hardware recording at
 *       native 30p/60p/24p on ALL bodies. On CN/EU/APAC PAL-region bodies (0x002781A8() == 1),
 *       stock PB1 0x01015480 reads column f2 (PAL), which mislabeled 0x84/0x8F/0xA2/0xA5 as
 *       25p/50p and rendered 0x8A/0x93/0xA8 as blank icons + garbled 0x3045 ("Ш□□□").
 *       Syncing f2 -> f1 for ONLY these 7 ALL-I QIDs + calling 0x01015480 restores 100% clean
 *       30p/60p/24p icons & detail strings matching true hardware FPS, with full stock restore on OFF/sleep!
 *     - HARD SAFETY GATE #1: requires 07_postboot3 @ 0x013F36C4 BL hook (232 MiB pool_id=7
 *       OOM fix converting 400M -> 200M inside allocator 0x013F36B8) BEFORE exposing any ALL-I QID!
 *     - HARD SAFETY GATE #2: patches writable DRAM 0x0058EB44 QID->rec_file_fmt jump table
 *       from stock 0x372 (AVCHD) -> 0x378 (MOV) for all 7 QIDs, zero AVCHD pollution!
 *   Subset 2 — Zero-Hook HEVC Bitrate Cap (200M Stock / 250M Stable / 265M Max Safe):
 *     - Updates 10 verified DDR-safe S1 HEVC 200M modes across writable DRAM tables:
 *       ENC_TBL (0x007A5F50), RC12 (0x00794590), STRUCT_74C+0x654 VBV2 (0x00779F0C).
 *     - Respects 91.00 MiB fixed HEVC pool redline: 25p modes cap at 210M; 23.98p/24p/6K
 *       modes (w[0]=91 MiB) stay 100% untouched stock!
 *
 * Strictly Zero-FPU, zero-libc, stack <= 512 B, fail-closed on active REC (3-word dual-sample
 * guard) or firmware fingerprint mismatch, and 100% atomic stock restore on dram_sleep!
 * Does NOT touch DMW-SFU2 license / DRM checks.
 */
#ifndef UNLOCK_VID_SPEC_H
#define UNLOCK_VID_SPEC_H

#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"
#include "unlock_og3k.h"

#define VSPEC_TPL_MAX          160u /* Max halfwords per expanded QID whitelist (< 255 stock cap) */
#define VSPEC_HEVC_MODE_COUNT  10u
#define VSPEC_STOCK_BPS        200000000u
#define VSPEC_STOCK_BPS_W18    192000000u
#define VSPEC_STOCK_RC12_0     206249u
#define VSPEC_STOCK_RC12_1     185624u
#define VSPEC_STOCK_VBV2       182400u
#define VSPEC_VBV2_MAX         300000u
#define VSPEC_ALLI_BPS_400M    400000000u
#define VSPEC_ALLI_BPS_200M    200000000u

typedef enum {
    VSPEC_BR_200 = 0,
    VSPEC_BR_250 = 1,
    VSPEC_BR_265 = 2,
} VspecHevcBrMode;

typedef enum {
    VSPEC_TPL_NTSC  = 0,
    VSPEC_TPL_MIXED = 1,
    VSPEC_TPL_C24   = 2,
    VSPEC_TPL_PAL   = 3,
} VspecTplSlot;

typedef struct {
    uint32_t enc_va;
    uint32_t rc12_va;
    uint32_t vbv2_va;
    uint16_t max_mbps;
    uint16_t mode_id;
} VspecHevcMode;

/* 10 DDR-safe S1 200M HEVC modes strictly below the 91.00 MiB fixed HEVC pool redline.
 * 23.98p / 24.00p / 6K modes (w[0] == 91.00 MiB) are intentionally omitted (100% stock!). */
static const VspecHevcMode k_vspec_hevc_modes[VSPEC_HEVC_MODE_COUNT] = {
    { 0x007AC45Cu, 0x00794590u, 0x0078962Cu, 265u, 0x1054u }, /* 5.4K 29.97p (83 MiB) */
    { 0x007AC4D0u, 0x0079459Cu, 0x00789D78u, 210u, 0x1055u }, /* 5.4K 25.00p (89 MiB) */
    { 0x007AC544u, 0x007945A8u, 0x0078A4C4u, 265u, 0x1056u }, /* 5.9K 29.97p (83 MiB) */
    { 0x007AC5B8u, 0x007945B4u, 0x0078AC10u, 210u, 0x1057u }, /* 5.9K 25.00p (89 MiB) */
    { 0x007AC714u, 0x007945D8u, 0x0078C1F4u, 265u, 0x105Eu }, /* C4K  48.00p (71 MiB) */
    { 0x007AC788u, 0x007945E4u, 0x0078C940u, 265u, 0x105Fu }, /* C4K  47.95p (71 MiB) */
    { 0x007AC7FCu, 0x007945F0u, 0x0078D08Cu, 265u, 0x1060u }, /* UHD  48.00p (71 MiB) */
    { 0x007AC870u, 0x007945FCu, 0x0078D7D8u, 265u, 0x1061u }, /* UHD  47.95p (71 MiB) */
    { 0x007AC9CCu, 0x00794620u, 0x0078EDBCu, 265u, 0x1064u }, /* 4K-A 48.00p (71 MiB) */
    { 0x007ACA40u, 0x0079462Cu, 0x0078F508u, 265u, 0x1065u }, /* 4K-A 47.95p (71 MiB) */
};

/* 7 pure, 100% hardware-verified 10-bit 4:2:2 ALL-I MOV QIDs (30p/60p/24p via 0x004C1B50).
 * 0x9B/0x9E (4K-A 400M) and 0xA9 (FHD 100M LongGOP) permanently excluded.
 * Fallback safe-4 list {0x84, 0x8F, 0xA2, 0xA5} avoids 0x3045 ("Ш□□□") if PB1 UI sync fails closed. */
static const uint8_t k_qid_alli_mov[]   = { 0x84u, 0x8Au, 0x8Fu, 0x93u, 0xA2u, 0xA5u, 0xA8u };
static const uint8_t k_qid_alli_safe4[] = { 0x84u, 0x8Fu, 0xA2u, 0xA5u };

typedef struct {
    uint32_t va;       /* 4-byte aligned PB1 8-byte table entry: [0]=qid, [2]=f1, [4]=f2, [6]=flags */
    uint16_t qid;
    uint16_t stock_f1;
    uint16_t stock_f2;
    uint16_t patch_f2; /* NTSC 30p/60p/24p icon/string ID matching true MOV hardware FPS */
} VspecPb1UiPatch;

#define VSPEC_PB1_ALLI_COUNT 42u

/* Exact 42 entries across PB1 Blocks 1, 2, 3, 5, 6, 8 for the 7 ALL-I MOV QIDs.
 * Every entry verified against DC-S1 V2.40 05_postboot1.bin (all flags == 0x0000).
 * For QID 0x8A Block 8, uses 0x173C ("4096x2160,24p,422/10bit") instead of stock 0x1747 ("DUMMY") / 0x3045. */
static const VspecPb1UiPatch k_vspec_pb1_alli[VSPEC_PB1_ALLI_COUNT] = {
    /* Block 1 (0x0112DC64): Menu list icon glyph */
    { 0x0112E06Cu, 0x00A2u, 0x1825u, 0x1824u, 0x1825u },
    { 0x0112E07Cu, 0x00A5u, 0x1823u, 0x1822u, 0x1823u },
    { 0x0112E08Cu, 0x00A8u, 0x1821u, 0x3045u, 0x1821u },
    { 0x0112E0A4u, 0x008Fu, 0x2926u, 0x2925u, 0x2926u },
    { 0x0112E0B4u, 0x0093u, 0x2924u, 0x3045u, 0x2924u },
    { 0x0112E0ECu, 0x008Au, 0x292Bu, 0x3045u, 0x292Bu },
    { 0x0112E0FCu, 0x0084u, 0x2BB6u, 0x2BB7u, 0x2BB6u },
    /* Block 2 (0x0112E204): Sub-icon / Live View badge glyph */
    { 0x0112E5FCu, 0x00A2u, 0x17D7u, 0x17D8u, 0x17D7u },
    { 0x0112E60Cu, 0x00A5u, 0x17D9u, 0x17DAu, 0x17D9u },
    { 0x0112E61Cu, 0x00A8u, 0x17DBu, 0x3045u, 0x17DBu },
    { 0x0112E634u, 0x008Fu, 0x17EAu, 0x17EBu, 0x17EAu },
    { 0x0112E644u, 0x0093u, 0x17E9u, 0x3045u, 0x17E9u },
    { 0x0112E67Cu, 0x008Au, 0x17FAu, 0x3045u, 0x17FAu },
    { 0x0112E68Cu, 0x0084u, 0x1814u, 0x1818u, 0x1814u },
    /* Block 3 (0x0112E794): Menu title / row icon glyph */
    { 0x0112EB8Cu, 0x00A2u, 0x2944u, 0x2945u, 0x2944u },
    { 0x0112EB9Cu, 0x00A5u, 0x2946u, 0x2947u, 0x2946u },
    { 0x0112EBACu, 0x00A8u, 0x2948u, 0x3045u, 0x2948u },
    { 0x0112EBC4u, 0x008Fu, 0x2949u, 0x2925u, 0x2949u },
    { 0x0112EBD4u, 0x0093u, 0x294Bu, 0x3045u, 0x294Bu },
    { 0x0112EC0Cu, 0x008Au, 0x293Cu, 0x3045u, 0x293Cu },
    { 0x0112EC1Cu, 0x0084u, 0x2BB6u, 0x2BB7u, 0x2BB6u },
    /* Block 5 (0x0112F40C): Detail resolution & FPS text */
    { 0x0112F794u, 0x00A2u, 0x11DEu, 0x11DFu, 0x11DEu },
    { 0x0112F7A4u, 0x00A5u, 0x11E2u, 0x11E3u, 0x11E2u },
    { 0x0112F7B4u, 0x00A8u, 0x11E4u, 0x3045u, 0x11E4u },
    { 0x0112F7CCu, 0x008Fu, 0x1260u, 0x1261u, 0x1260u },
    { 0x0112F7DCu, 0x0093u, 0x1263u, 0x3045u, 0x1263u },
    { 0x0112F814u, 0x008Au, 0x12C4u, 0x3045u, 0x12C4u },
    { 0x0112F824u, 0x0084u, 0x1531u, 0x1533u, 0x1531u },
    /* Block 6 (0x0112F9BC): Sensor output FPS text */
    { 0x0112FD44u, 0x00A2u, 0x11EBu, 0x11ECu, 0x11EBu },
    { 0x0112FD54u, 0x00A5u, 0x11EDu, 0x11EEu, 0x11EDu },
    { 0x0112FD64u, 0x00A8u, 0x11EFu, 0x3045u, 0x11EFu },
    { 0x0112FD7Cu, 0x008Fu, 0x11EDu, 0x11EEu, 0x11EDu },
    { 0x0112FD8Cu, 0x0093u, 0x11EFu, 0x3045u, 0x11EFu },
    { 0x0112FDC4u, 0x008Au, 0x11EFu, 0x3045u, 0x11EFu },
    { 0x0112FDD4u, 0x0084u, 0x11EDu, 0x11EEu, 0x11EDu },
    /* Block 8 (0x01130454): Short info / Q-menu label */
    { 0x0113084Cu, 0x00A2u, 0x11D4u, 0x11D5u, 0x11D4u },
    { 0x0113085Cu, 0x00A5u, 0x11D6u, 0x11D7u, 0x11D6u },
    { 0x0113086Cu, 0x00A8u, 0x11D8u, 0x3045u, 0x11D8u },
    { 0x01130884u, 0x008Fu, 0x1249u, 0x124Au, 0x1249u },
    { 0x01130894u, 0x0093u, 0x124Du, 0x3045u, 0x124Du },
    { 0x011308CCu, 0x008Au, 0x1747u, 0x3045u, 0x173Cu },
    { 0x011308DCu, 0x0084u, 0x1539u, 0x153Bu, 0x1539u },
};

/* Persisted UI settings (_u6, _u8 inside nested S1_UI_SUBPAGE; IDs preserved for KV compat!) */
static int32_t s_vspec_alli_en = 0;                     /* persist_id = 6 */
static int32_t s_vspec_hevc_br = (int32_t)VSPEC_BR_200; /* persist_id = 8 */

/* Hook handles & next-in-chain trampolines */
typedef void     (*rec_menu_build_fn)(void);
typedef uint32_t (*pb3_get_bps_fn)(uint32_t prof);

static S1HookId          s_hid_rec_menu  = S1_HOOK_INVALID_ID;
static rec_menu_build_fn s_next_rec_menu = 0;
static S1HookId          s_hid_pb3_alli  = S1_HOOK_INVALID_ID;
static pb3_get_bps_fn    s_next_pb3_alli = 0;

/* Runtime state */
static uint8_t  s_vspec_menu_hooked    = 0u;
static uint8_t  s_vspec_pb3_hooked     = 0u;
static uint8_t  s_vspec_lit_ok         = 0u;
static uint8_t  s_vspec_fmt_jt_ok      = 0u;
static uint8_t  s_vspec_hevc_ok        = 0u;
static uint8_t  s_vspec_tpl_active     = 0u;
static uint8_t  s_vspec_jt_active      = 0u;
static uint8_t  s_vspec_pb1_synced     = 0u;
static uint16_t s_vspec_hevc_applied   = 200u;
static uint8_t  s_vspec_last_injected  = 0u;
static uint8_t  s_vspec_pb3_retry_left = 0u;
static uint8_t  s_vspec_pb3_mismatch   = 0u;
static uint8_t  s_vspec_heal_pending   = 0u;

/* Applied UI shadows (used to revert cleanly when REC-idle or fingerprint guard refuses) */
static int32_t  s_vspec_applied_alli    = 0;
static int32_t  s_vspec_applied_hevc_br = (int32_t)VSPEC_BR_200;

/* 4 expanded QID whitelist buffers in Slot 1 .bss (1280 B total) */
static uint16_t s_vspec_tpl[4][VSPEC_TPL_MAX];

static uint32_t vspec_tpl_va(uint32_t slot) {
    return hal_tpl_buf_va(s_vspec_tpl[slot], slot);
}

static uint32_t vspec_jt_entry_va(uint8_t qid) {
    return S1_JT_QID_TO_FMT_BASE + ((uint32_t)qid - 2u) * 4u;
}

static uint32_t vspec_hevc_target_mbps(int32_t br_mode) {
    if (br_mode == (int32_t)VSPEC_BR_250) return 250u;
    if (br_mode == (int32_t)VSPEC_BR_265) return 265u;
    return 200u;
}

/* 32-bit exact integer scaling (base <= 206249, mbps <= 265 -> product <= 54.66M, zero libgcc!) */
static uint32_t vspec_scale_200m(uint32_t base, uint32_t mbps) {
    return ((base * mbps) + 100u) / 200u;
}

/* --- Anchor & Table Verification --- */
static int vspec_verify_lit_pools(void) {
    const uint32_t lits[6] = {
        S1_LIT_TPL_NTSC_VA, S1_LIT_TPL_MIXED_VA, S1_LIT_TPL_C24_VA,
        S1_LIT_TPL_PAL_VA,  S1_LIT_TPL_NTSC2_VA, S1_LIT_TPL_PAL2_VA
    };
    const uint32_t stocks[6] = {
        S1_STOCK_TPL_NTSC,  S1_STOCK_TPL_MIXED,  S1_STOCK_TPL_C24,
        S1_STOCK_TPL_PAL,   S1_STOCK_TPL_NTSC,   S1_STOCK_TPL_PAL
    };
    const uint32_t slots[6] = {
        VSPEC_TPL_NTSC, VSPEC_TPL_MIXED, VSPEC_TPL_C24,
        VSPEC_TPL_PAL,  VSPEC_TPL_NTSC,  VSPEC_TPL_PAL
    };
    for (uint32_t i = 0u; i < 6u; ++i) {
        uint32_t w = hal_rd_u32(lits[i]);
        if (w != stocks[i] && w != vspec_tpl_va(slots[i]))
            return 0;
    }
    return 1;
}

static int vspec_verify_fmt_jt(void) {
    /* Sanity-check stock MOV anchor (0x85 -> 0x378) + all 7 clean ALL-I slots */
    if (hal_rd_u32(vspec_jt_entry_va(0x85u)) != S1_JT_QID_FMT_MOV)
        return 0;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(k_qid_alli_mov); ++i) {
        uint32_t w = hal_rd_u32(vspec_jt_entry_va(k_qid_alli_mov[i]));
        if (w != S1_JT_QID_FMT_STOCK_AVCHD && w != S1_JT_QID_FMT_MOV)
            return 0;
    }
    return 1;
}

static int vspec_verify_hevc_tables(void) {
    for (uint32_t i = 0u; i < VSPEC_HEVC_MODE_COUNT; ++i) {
        const VspecHevcMode *m = &k_vspec_hevc_modes[i];
        uint32_t w6   = hal_rd_u32(m->enc_va + 0x18u);
        uint32_t w7   = hal_rd_u32(m->enc_va + 0x1Cu);
        uint32_t w17  = hal_rd_u32(m->enc_va + 0x44u);
        uint32_t w18  = hal_rd_u32(m->enc_va + 0x48u);
        uint32_t rc0  = hal_rd_u32(m->rc12_va + 0x00u);
        uint32_t rc1  = hal_rd_u32(m->rc12_va + 0x04u);
        uint32_t rc2  = hal_rd_u32(m->rc12_va + 0x08u);
        uint32_t vbv2 = hal_rd_u32(m->vbv2_va);

        if (w6 != w7) return 0;
        if (w6 != VSPEC_STOCK_BPS && w6 != 210000000u && w6 != 250000000u && w6 != 265000000u)
            return 0;
        if (w17 > 1u) return 0;
        if (w18 != VSPEC_STOCK_BPS_W18 && w18 != w6) return 0;
        if (rc2 != 0u) return 0;
        if (rc0 < 200000u || rc0 > 280000u) return 0;
        if (rc1 < 180000u || rc1 > 260000u) return 0;
        if (vbv2 < 180000u || vbv2 > VSPEC_VBV2_MAX) return 0;
    }
    return 1;
}

/* --- Zero-Hook 0x0058EB44 QID -> rec_file_fmt Jump-Table Sync & Restore --- */
static void vspec_write_fmt_jt(uint32_t val) {
    for (uint32_t i = 0u; i < (uint32_t)sizeof(k_qid_alli_mov); ++i) {
        uint32_t va = vspec_jt_entry_va(k_qid_alli_mov[i]);
        if (hal_rd_u32(va) != val)
            hal_wr_u32_atomic(va, val);
    }
}

/* --- PB1 Region UI Sync (05_postboot1 Blocks 1/2/3/5/6/8 f2 -> f1 + 0x01015480) ---
 * Ensures CN/EU/APAC PAL-region bodies (0x002781A8()==1) display clean 30p/60p/24p icons &
 * detail text matching true MOV hardware FPS (zero 0x3045 "Ш□□□" & zero 25p/50p mislabeling).
 * MUST ONLY call 0x01015480 (call_refresh=1) from uiTSK (never KeyTask or power-off!). */
static int vspec_pb1_ready_and_verified(void) {
    if (hal_rd_u32(S1_DOMAIN_PB1_BASE) != S1_DOMAIN_PB1_MAGIC)
        return 0;
    if (hal_rd_u32(S1_FW_PB1_SYNC_REC_UI) != S1_FP_PB1_SYNC_REC_UI_W0)
        return 0;
    for (uint32_t i = 0u; i < VSPEC_PB1_ALLI_COUNT; ++i) {
        const VspecPb1UiPatch *e = &k_vspec_pb1_alli[i];
        uint16_t q  = hal_rd_u16(e->va + 0u);
        uint16_t f1 = hal_rd_u16(e->va + 2u);
        uint16_t f2 = hal_rd_u16(e->va + 4u);
        if (q != e->qid || f1 != e->stock_f1)
            return 0;
        if (f2 != e->stock_f2 && f2 != e->patch_f2)
            return 0;
    }
    return 1;
}

static int vspec_sync_pb1_alli_ui(int want_patch, int call_refresh) {
    if (!vspec_pb1_ready_and_verified()) {
        if (!want_patch) s_vspec_pb1_synced = 0u;
        return 0;
    }
    int changed = 0;
    for (uint32_t i = 0u; i < VSPEC_PB1_ALLI_COUNT; ++i) {
        const VspecPb1UiPatch *e = &k_vspec_pb1_alli[i];
        uint16_t want = want_patch ? e->patch_f2 : e->stock_f2;
        if (hal_rd_u16(e->va + 4u) != want) {
            hal_wr_u16(e->va + 4u, want);
            if (s_api && s_api->dcache_clean_inv)
                s_api->dcache_clean_inv(e->va, 8u);
            changed = 1;
        }
    }
    if (call_refresh && (changed || (want_patch && !s_vspec_pb1_synced)))
        hal_pb1_sync_rec_ui();
    s_vspec_pb1_synced = want_patch ? 1u : 0u;
    return 1;
}

static void vspec_restore_fmt_jt_stock(void) {
    if (!s_vspec_fmt_jt_ok) return;
    vspec_write_fmt_jt(S1_JT_QID_FMT_STOCK_AVCHD);
    s_vspec_jt_active = 0u;
}

static void vspec_sync_fmt_jt(void) {
    if (!s_vspec_fmt_jt_ok) return;
    int alli_ready = (s_vspec_alli_en && s_vspec_pb3_hooked) ? 1 : 0;
    vspec_write_fmt_jt(alli_ready ? S1_JT_QID_FMT_MOV : S1_JT_QID_FMT_STOCK_AVCHD);
    s_vspec_jt_active = alli_ready ? 1u : 0u;
}

/* --- PB3 400M ALL-I 232 MiB pool_id=7 OOM Fix Hook --- */
static uint32_t hook_pb3_alli_bps(uint32_t prof) {
    uint32_t bps = s_next_pb3_alli ? s_next_pb3_alli(prof) : 0u;
    if (s_vspec_alli_en && bps == VSPEC_ALLI_BPS_400M)
        return VSPEC_ALLI_BPS_200M;
    return bps;
}

static int vspec_ensure_pb3_hook(void) {
    if (s_vspec_pb3_hooked) return VID_RC_OK;
    if (!vid_pb3_ready())   return VID_RC_WAIT_PB3;

    if (hal_rd_u32(S1_SITE_PB3_ALLI_BPS) != S1_FP_PB3_ALLI_BPS_W0 ||
        hal_rd_u32(S1_VA_PB3_ALLI_THRESH) != VSPEC_ALLI_BPS_400M) {
        s_vspec_pb3_mismatch = 1u;
        return VID_RC_MISMATCH;
    }
    if (!vid_recorder_strictly_idle())
        return VID_RC_BUSY;

    if (!s_api || !s_api->hook_bl)
        return VID_RC_MISMATCH;
    if (s_api->hook_bl(S1_SITE_PB3_ALLI_BPS, (void *)hook_pb3_alli_bps,
                       &s_hid_pb3_alli, (void **)&s_next_pb3_alli) != S1_HOOK_OK) {
        s_vspec_pb3_mismatch = 1u;
        return VID_RC_MISMATCH;
    }
    s_vspec_pb3_hooked   = 1u;
    s_vspec_pb3_mismatch = 0u;
    return VID_RC_OK;
}

/* --- QID Whitelist Template Builder & 6-Literal-Pool Atomic Swap --- */
static void vspec_tpl_append_pair(uint16_t *dst, uint32_t *io_len, uint8_t q) {
    uint16_t vals[2] = { (uint16_t)q, (uint16_t)((uint16_t)q | 0x8000u) };
    for (uint32_t v = 0u; v < 2u; ++v) {
        int dup = 0;
        for (uint32_t i = 0u; i < *io_len; ++i) {
            if (dst[i] == vals[v]) { dup = 1; break; }
        }
        if (!dup && (*io_len + 1u) < VSPEC_TPL_MAX)
            dst[(*io_len)++] = vals[v];
    }
}

static void vspec_tpl_append_list(uint16_t *dst, uint32_t *io_len, const uint8_t *list, uint32_t n) {
    for (uint32_t i = 0u; i < n; ++i)
        vspec_tpl_append_pair(dst, io_len, list[i]);
}

static uint32_t vspec_tpl_copy_stock(uint32_t stock_va, uint16_t *dst) {
    uint32_t n = 0u;
    while (n + 1u < VSPEC_TPL_MAX) {
        uint16_t v = hal_rd_u16(stock_va + n * 2u);
        if (v == 0xFFFFu) break;
        dst[n++] = v;
    }
    dst[n] = 0xFFFFu;
    return n;
}

static void vspec_restore_lit_pools_stock(void) {
    if (!s_vspec_lit_ok) return;
    hal_wr_u32_atomic(S1_LIT_TPL_NTSC_VA,  S1_STOCK_TPL_NTSC);
    hal_wr_u32_atomic(S1_LIT_TPL_MIXED_VA, S1_STOCK_TPL_MIXED);
    hal_wr_u32_atomic(S1_LIT_TPL_C24_VA,   S1_STOCK_TPL_C24);
    hal_wr_u32_atomic(S1_LIT_TPL_PAL_VA,   S1_STOCK_TPL_PAL);
    hal_wr_u32_atomic(S1_LIT_TPL_NTSC2_VA, S1_STOCK_TPL_NTSC);
    hal_wr_u32_atomic(S1_LIT_TPL_PAL2_VA,  S1_STOCK_TPL_PAL);
    s_vspec_tpl_active = 0u;
}

static void vspec_sync_templates(void) {
    if (!s_vspec_lit_ok || !s_vspec_fmt_jt_ok) return;

    int alli_ready = (s_vspec_alli_en && s_vspec_pb3_hooked) ? 1 : 0;
    vspec_sync_fmt_jt();

    if (!alli_ready) {
        if (s_vspec_tpl_active)
            vspec_restore_lit_pools_stock();
        return;
    }

    uint32_t len_ntsc  = vspec_tpl_copy_stock(S1_STOCK_TPL_NTSC,  s_vspec_tpl[VSPEC_TPL_NTSC]);
    uint32_t len_mixed = vspec_tpl_copy_stock(S1_STOCK_TPL_MIXED, s_vspec_tpl[VSPEC_TPL_MIXED]);
    uint32_t len_c24   = vspec_tpl_copy_stock(S1_STOCK_TPL_C24,   s_vspec_tpl[VSPEC_TPL_C24]);
    uint32_t len_pal   = vspec_tpl_copy_stock(S1_STOCK_TPL_PAL,   s_vspec_tpl[VSPEC_TPL_PAL]);

    vspec_tpl_append_list(s_vspec_tpl[VSPEC_TPL_NTSC],  &len_ntsc,  k_qid_alli_mov, (uint32_t)sizeof(k_qid_alli_mov));
    vspec_tpl_append_list(s_vspec_tpl[VSPEC_TPL_MIXED], &len_mixed, k_qid_alli_mov, (uint32_t)sizeof(k_qid_alli_mov));
    vspec_tpl_append_list(s_vspec_tpl[VSPEC_TPL_PAL],   &len_pal,   k_qid_alli_mov, (uint32_t)sizeof(k_qid_alli_mov));

    s_vspec_tpl[VSPEC_TPL_NTSC][len_ntsc]   = 0xFFFFu;
    s_vspec_tpl[VSPEC_TPL_MIXED][len_mixed] = 0xFFFFu;
    s_vspec_tpl[VSPEC_TPL_C24][len_c24]     = 0xFFFFu;
    s_vspec_tpl[VSPEC_TPL_PAL][len_pal]     = 0xFFFFu;

    if (s_api && s_api->dcache_clean_inv) {
        for (uint32_t i = 0u; i < 4u; ++i)
            s_api->dcache_clean_inv(vspec_tpl_va(i), (uint32_t)sizeof(s_vspec_tpl[0]));
    }

    hal_wr_u32_atomic(S1_LIT_TPL_NTSC_VA,  vspec_tpl_va(VSPEC_TPL_NTSC));
    hal_wr_u32_atomic(S1_LIT_TPL_MIXED_VA, vspec_tpl_va(VSPEC_TPL_MIXED));
    hal_wr_u32_atomic(S1_LIT_TPL_C24_VA,   vspec_tpl_va(VSPEC_TPL_C24));
    hal_wr_u32_atomic(S1_LIT_TPL_PAL_VA,   vspec_tpl_va(VSPEC_TPL_PAL));
    hal_wr_u32_atomic(S1_LIT_TPL_NTSC2_VA, vspec_tpl_va(VSPEC_TPL_NTSC));
    hal_wr_u32_atomic(S1_LIT_TPL_PAL2_VA,  vspec_tpl_va(VSPEC_TPL_PAL));
    s_vspec_tpl_active = 1u;
}

/* --- Zero-Hook HEVC 200M -> 250M / 265M Bitrate Table Updater --- */
static int vspec_apply_hevc_br(uint32_t target_mbps, int bypass_idle_for_poweroff) {
    if (!s_vspec_hevc_ok) return VID_RC_MISMATCH;
    if (!bypass_idle_for_poweroff && !vid_recorder_strictly_idle())
        return VID_RC_BUSY;

    for (uint32_t i = 0u; i < VSPEC_HEVC_MODE_COUNT; ++i) {
        const VspecHevcMode *m = &k_vspec_hevc_modes[i];
        uint32_t eff = target_mbps;
        if (eff > m->max_mbps) eff = m->max_mbps;

        if (eff > 200u) {
            uint32_t bps  = eff * 1000000u;
            uint32_t rc0  = vspec_scale_200m(VSPEC_STOCK_RC12_0, eff);
            uint32_t rc1  = vspec_scale_200m(VSPEC_STOCK_RC12_1, eff);
            uint32_t vbv2 = eff * 977u;
            if (vbv2 > VSPEC_VBV2_MAX) vbv2 = VSPEC_VBV2_MAX;

            hal_wr_u32_data(m->enc_va + 0x18u, bps);
            hal_wr_u32_data(m->enc_va + 0x1Cu, bps);
            hal_wr_u32_data(m->enc_va + 0x44u, 0u);
            hal_wr_u32_data(m->enc_va + 0x48u, bps);
            hal_wr_u32_data(m->rc12_va + 0x00u, rc0);
            hal_wr_u32_data(m->rc12_va + 0x04u, rc1);
            hal_wr_u32_data(m->vbv2_va, vbv2);
        } else {
            hal_wr_u32_data(m->enc_va + 0x18u, VSPEC_STOCK_BPS);
            hal_wr_u32_data(m->enc_va + 0x1Cu, VSPEC_STOCK_BPS);
            hal_wr_u32_data(m->enc_va + 0x44u, 1u);
            hal_wr_u32_data(m->enc_va + 0x48u, VSPEC_STOCK_BPS_W18);
            hal_wr_u32_data(m->rc12_va + 0x00u, VSPEC_STOCK_RC12_0);
            hal_wr_u32_data(m->rc12_va + 0x04u, VSPEC_STOCK_RC12_1);
            hal_wr_u32_data(m->vbv2_va, VSPEC_STOCK_VBV2);
        }
    }
    s_vspec_hevc_applied = (uint16_t)target_mbps;
    return VID_RC_OK;
}

static void vspec_schedule_menu_rebuild(void);

/* Check if q_base (cur_qid & 0x7FFF) is an injected/removed ALL-I QID that is NOT valid in the
 * current active Rec Quality menu (e.g. after toggling ALL-I OFF, switching NTSC->PAL, or booting
 * with an old NVRAM selection). Leaving an orphaned QID in 0x02904260 causes Panasonic's 0x003FCD3C
 * cursor finder to render an empty black box in the Rec Quality menu! */
static int vspec_is_any_alli_qid(uint16_t q_base) {
    if (q_base == 0x9Bu || q_base == 0x9Eu || q_base == 0xA9u) return 1;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(k_qid_alli_mov); ++i) {
        if (q_base == (uint16_t)k_qid_alli_mov[i]) return 1;
    }
    return 0;
}

static int vspec_is_orphaned_alli_qid(uint16_t q_base) {
    if (!vspec_is_any_alli_qid(q_base)) return 0;
    if (q_base == 0x9Bu || q_base == 0x9Eu || q_base == 0xA9u) return 1; /* Permanently excluded */
    if (!(s_vspec_alli_en && s_vspec_pb3_hooked && s_vspec_fmt_jt_ok))
        return 1; /* ALL-I disabled -> none of the 7 injected QIDs are in stock menu! */
    if (!s_vspec_pb1_synced && (q_base == 0x8Au || q_base == 0x93u || q_base == 0xA8u))
        return 1; /* Fail-closed: 23.98p modes require PB1 f2->f1 UI sync */
    return 0;
}

static uint16_t vspec_pick_stock_mov_fallback(uint16_t crop_mask) {
    uint16_t first_any = 0u;
    for (uint32_t i = 0u; i < S1_LIVE_REC_MENU_MAX; ++i) {
        uint32_t base = S1_RAM_LIVE_REC_MENU + i * 8u;
        uint16_t qid  = hal_rd_u16(base + 0u);
        if (qid == 0xFFFFu) break;
        uint16_t vis = hal_rd_u16(base + 2u);
        if ((uint8_t)(vis & 0xFFu) != 4u) continue;
        if (vspec_is_any_alli_qid((uint16_t)(qid & 0x7FFFu))) continue;
        if ((qid & 0x8000u) == crop_mask) return qid;
        if (first_any == 0u) first_any = qid;
    }
    if (first_any != 0u) return first_any;
    uint16_t def_base = (hal_rd_u8(S1_RAM_PAL_FLAG) == 1u) ? 0x00C9u : 0x008Eu;
    return (uint16_t)(def_base | crop_mask);
}

/* Top-level uiTSK healer: resets an orphaned ALL-I cur_qid back to a valid stock MOV QID via
 * Panasonic's official 0x0058EEC4 setter (updates RAM 0x02904260, NVRAM 0x0015F934, DSP & UI). */
static int vspec_heal_orphaned_qid(void) {
    if (!vid_recorder_strictly_idle()) return 0;
    if (hal_rd_u8(S1_RAM_HDMI_RAW_FLAG) == 1u) return 0;
    if (hal_is_special_vid_mode() != 0) return 0;
    if (hal_is_live_cropping((uint32_t)hal_rd_u8(S1_RAM_REC_DIAL_MODE)) != 0) return 0;
    if (hal_get_rec_file_fmt() != 6u) return 0;

    uint16_t cur = hal_get_cur_qid();
    if (!vspec_is_orphaned_alli_qid((uint16_t)(cur & 0x7FFFu)))
        return 0;

    uint16_t fb = vspec_pick_stock_mov_fallback((uint16_t)(cur & 0x8000u));
    hal_set_rec_quality(fb);
    return 1;
}

/* --- Rec Quality Live Menu Post-Hook @ 0x004170B8 (%4==0) --- */
static void hook_rec_menu_build(void) {
    if (s_next_rec_menu)
        s_next_rec_menu();

    if (!(s_vspec_alli_en && s_vspec_pb3_hooked && s_vspec_fmt_jt_ok)) {
        s_vspec_last_injected = 0u;
        /* If user switched File Format MP4->MOV while an orphaned ALL-I QID remained in 0x02904260,
         * schedule a clean top-level uiTSK heal so the Rec Quality menu never renders a black box! */
        if (!s_vspec_heal_pending && hal_rd_u8(S1_RAM_HDMI_RAW_FLAG) == 0u &&
            hal_get_rec_file_fmt() == 6u &&
            vspec_is_orphaned_alli_qid((uint16_t)(hal_get_cur_qid() & 0x7FFFu))) {
            s_vspec_heal_pending = 1u;
            vspec_schedule_menu_rebuild();
        }
        return;
    }

    /* Strictly bail in HDMI RAW, Special Video Mode, or Live Cropping! */
    if (hal_rd_u8(S1_RAM_HDMI_RAW_FLAG) == 1u) return;
    if (hal_is_special_vid_mode() != 0)        return;
    if (hal_is_live_cropping((uint32_t)hal_rd_u8(S1_RAM_REC_DIAL_MODE)) != 0) return;

    /* Inject strictly into MOV (fmt == 6); never touch AVCHD (0) or MP4 (5)! */
    if (hal_get_rec_file_fmt() != 6u) {
        s_vspec_last_injected = 0u;
        return;
    }

    /* Self-heal PB1 f2->f1 UI sync if PB1 was lazily reloaded (e.g. Playback -> Live View) */
    if (!s_vspec_pb1_synced ||
        hal_rd_u16(k_vspec_pb1_alli[0].va + 4u) != k_vspec_pb1_alli[0].patch_f2) {
        (void)vspec_sync_pb1_alli_ui(1, 1);
    }

    /* Once PB1 f2->f1 sync is active, all 7 ALL-I MOV modes (30p/60p/24p) have 100% clean
     * icons & detail text on ALL regions (CN/EU/APAC/US/JP)! If PB1 failed to sync (fail-closed),
     * expose only the 4 modes whose stock f2 is non-0x3045 so garbled "Ш□□□" can NEVER appear! */
    const uint8_t *cand   = s_vspec_pb1_synced ? k_qid_alli_mov   : k_qid_alli_safe4;
    uint32_t       cand_n = s_vspec_pb1_synced ? (uint32_t)sizeof(k_qid_alli_mov)
                                               : (uint32_t)sizeof(k_qid_alli_safe4);

    /* Step 1: Compact 0x026B1390 in place (drop dead vis_byte == 1 rows to free slots <= 96) */
    uint32_t old_cnt = 0u;
    uint32_t w_cnt   = 0u;
    while (old_cnt < S1_LIVE_REC_MENU_MAX) {
        uint32_t base = S1_RAM_LIVE_REC_MENU + old_cnt * 8u;
        uint16_t qid  = hal_rd_u16(base + 0u);
        if (qid == 0xFFFFu) break;
        uint16_t vis  = hal_rd_u16(base + 2u);
        uint32_t sub  = hal_rd_u32(base + 4u);
        old_cnt++;

        if ((uint8_t)(vis & 0xFFu) == 1u) continue;

        if (w_cnt != old_cnt - 1u) {
            uint32_t dst = S1_RAM_LIVE_REC_MENU + w_cnt * 8u;
            hal_wr_u16(dst + 0u, qid);
            hal_wr_u16(dst + 2u, vis);
            hal_wr_u32_data(dst + 4u, sub);
        }
        w_cnt++;
    }

    /* Step 2: Append deduplicated clean ALL-I QIDs with live crop flag & stock validator visibility */
    uint16_t crop_mask = (hal_rd_u8(S1_RAM_CROP_MENU_FLAG) == 1u) ? 0x8000u : 0x0000u;
    uint8_t  inj_cnt   = 0u;
    for (uint32_t i = 0u; i < cand_n && w_cnt < S1_LIVE_REC_MENU_MAX; ++i) {
        uint8_t  q       = cand[i];
        uint16_t q_entry = (uint16_t)((uint16_t)q | crop_mask);

        int dup = 0;
        for (uint32_t j = 0u; j < w_cnt; ++j) {
            uint16_t ex = hal_rd_u16(S1_RAM_LIVE_REC_MENU + j * 8u);
            if (ex == q_entry || (ex & 0x7FFFu) == (uint16_t)q) {
                dup = 1;
                break;
            }
        }
        if (dup) continue;

        int      valid = hal_qid_validator_1((uint32_t)q);
        uint16_t vis   = (uint16_t)(0x0100u | (valid ? 4u : 2u));
        uint32_t dst   = S1_RAM_LIVE_REC_MENU + w_cnt * 8u;
        hal_wr_u16(dst + 0u, q_entry);
        hal_wr_u16(dst + 2u, vis);
        hal_wr_u32_data(dst + 4u, 0u);
        w_cnt++;
        inj_cnt++;
    }

    /* Step 3: Write 0xFFFF terminator, zero shrunk tail slots, flush D-cache */
    uint32_t term = S1_RAM_LIVE_REC_MENU + w_cnt * 8u;
    hal_wr_u16(term + 0u, 0xFFFFu);
    hal_wr_u16(term + 2u, 0x0000u);
    hal_wr_u32_data(term + 4u, 0u);

    for (uint32_t k = w_cnt + 1u; k <= old_cnt && k <= S1_LIVE_REC_MENU_MAX; ++k) {
        uint32_t z = S1_RAM_LIVE_REC_MENU + k * 8u;
        hal_wr_u32_data(z + 0u, 0u);
        hal_wr_u32_data(z + 4u, 0u);
    }

    if (s_api && s_api->dcache_clean_inv)
        s_api->dcache_clean_inv(S1_RAM_LIVE_REC_MENU, (S1_LIVE_REC_MENU_MAX + 1u) * 8u);

    s_vspec_last_injected = inj_cnt;

    /* Also heal if user switched NTSC->PAL while a 23.98p-only ALL-I QID (0x8A/93/A8/A9) was active */
    if (!s_vspec_heal_pending &&
        vspec_is_orphaned_alli_qid((uint16_t)(hal_get_cur_qid() & 0x7FFFu))) {
        s_vspec_heal_pending = 1u;
        vspec_schedule_menu_rebuild();
    }
}

/* Safe top-level uiTSK deferred rebuild + PB1 UI sync + orphaned ALL-I QID healer (never on KeyTask!) */
static void vspec_rebuild_menu_cb(void *ctx) {
    (void)ctx;
    s_vspec_heal_pending = 0u;
    if (!s_vspec_menu_hooked) return;
    if (!vid_recorder_strictly_idle()) return;
    if (s_vspec_alli_en && s_vspec_pb3_hooked && s_vspec_fmt_jt_ok) {
        (void)vspec_sync_pb1_alli_ui(1, 1);
    } else if (s_vspec_pb1_synced) {
        (void)vspec_sync_pb1_alli_ui(0, 1);
    }
    hal_trigger_rec_menu_build();
    if (vspec_heal_orphaned_qid())
        hal_trigger_rec_menu_build();
    if (s_api && s_api->ui_invalidate) s_api->ui_invalidate();
}

static void vspec_schedule_menu_rebuild(void) {
    if (!s_vspec_menu_hooked) return;
    if (s_api && s_api->sched_post_deferred)
        (void)s_api->sched_post_deferred(0u, vspec_rebuild_menu_cb, 0);
    else
        vspec_rebuild_menu_cb(0);
}

/* Deferred boot retry for PB3 400M ALL-I hook & persisted settings */
static void vspec_boot_deferred_cb(void *ctx) {
    (void)ctx;
    int need_retry = 0;

    if (s_vspec_alli_en && !s_vspec_pb3_hooked) {
        if (!s_vspec_menu_hooked || !s_vspec_lit_ok || !s_vspec_fmt_jt_ok) {
            s_vspec_alli_en      = 0;
            s_vspec_applied_alli = 0;
        } else {
            int rc = vspec_ensure_pb3_hook();
            if (rc == VID_RC_OK) {
                s_vspec_applied_alli = 1;
            } else if (rc == VID_RC_WAIT_PB3 || rc == VID_RC_BUSY) {
                need_retry = 1;
            } else {
                s_vspec_alli_en      = 0;
                s_vspec_applied_alli = 0;
            }
        }
    }

    if (vid_recorder_strictly_idle()) {
        if (s_vspec_menu_hooked && s_vspec_lit_ok && s_vspec_fmt_jt_ok) {
            vspec_sync_templates();
        } else {
            s_vspec_alli_en      = 0;
            s_vspec_applied_alli = 0;
        }

        uint32_t target = vspec_hevc_target_mbps(s_vspec_hevc_br);
        if (target > 200u) {
            if (vspec_apply_hevc_br(target, 0) == VID_RC_OK) {
                s_vspec_applied_hevc_br = s_vspec_hevc_br;
            } else if (!s_vspec_hevc_ok) {
                s_vspec_hevc_br         = (int32_t)VSPEC_BR_200;
                s_vspec_applied_hevc_br = (int32_t)VSPEC_BR_200;
            }
        }
        og3k_boot_apply();
        if (s_vspec_menu_hooked && s_vspec_lit_ok && s_vspec_fmt_jt_ok &&
            s_vspec_alli_en && s_vspec_pb3_hooked) {
            if (!vspec_sync_pb1_alli_ui(1, 1))
                need_retry = 1;
            hal_trigger_rec_menu_build();
        }
        /* Self-heal any orphaned ALL-I QID persisted in NVRAM (e.g. ALL-I OFF or removed 0x9B/0x9E) */
        if (!need_retry && vspec_heal_orphaned_qid() && s_vspec_menu_hooked) {
            hal_trigger_rec_menu_build();
        }
    } else if (s_vspec_hevc_br != (int32_t)VSPEC_BR_200 || s_og3k_en) {
        need_retry = 1;
    }

    if (need_retry && s_vspec_pb3_retry_left > 0u) {
        s_vspec_pb3_retry_left--;
        if (s_api && s_api->sched_post_deferred)
            (void)s_api->sched_post_deferred(VID_BOOT_RETRY_MS, vspec_boot_deferred_cb, 0);
    }
    if (s_api && s_api->ui_invalidate) s_api->ui_invalidate();
}

/* --- UI Callbacks (All strictly REC-idle guarded & fail-closed!) --- */
static void on_vspec_alli_chg(int32_t v) {
    int want = v ? 1 : 0;
    s_vspec_pb3_retry_left = 0u;

    if (!vid_recorder_strictly_idle()) {
        s_vspec_alli_en = s_vspec_applied_alli;
        if (s_api && s_api->ui_show_toast)
            s_api->ui_show_toast("录像中禁止修改视频规格|Locked While Recording", S1_UI_TOAST_WARN);
        return;
    }
    if (!s_vspec_menu_hooked || !s_vspec_lit_ok || !s_vspec_fmt_jt_ok) {
        s_vspec_alli_en = s_vspec_applied_alli;
        if (s_api && s_api->ui_show_toast)
            s_api->ui_show_toast("固件指纹不匹配，已安全拒绝|FW Mismatch - Refused", S1_UI_TOAST_WARN);
        return;
    }

    if (want) {
        int rc = vspec_ensure_pb3_hook();
        if (rc != VID_RC_OK) {
            s_vspec_alli_en = s_vspec_applied_alli;
            if (s_api && s_api->ui_show_toast) {
                if (rc == VID_RC_WAIT_PB3)
                    s_api->ui_show_toast("视频模块尚未就绪，请稍后再试|Video Module Not Ready", S1_UI_TOAST_WARN);
                else if (rc == VID_RC_BUSY)
                    s_api->ui_show_toast("录像中禁止修改视频规格|Locked While Recording", S1_UI_TOAST_WARN);
                else
                    s_api->ui_show_toast("PB3 400M 保护指纹不匹配，已拒绝|PB3 400M Guard Mismatch", S1_UI_TOAST_WARN);
            }
            return;
        }
    }

    int was_orphaned = (!want && hal_get_rec_file_fmt() == 6u &&
                        vspec_is_any_alli_qid((uint16_t)(hal_get_cur_qid() & 0x7FFFu)));
    s_vspec_alli_en      = want;
    s_vspec_applied_alli = want;
    vspec_sync_templates();
    vspec_schedule_menu_rebuild();
    if (s_api && s_api->ui_show_toast) {
        if (want)
            s_api->ui_show_toast("ALL-I 10-bit MOV 已解锁 (400M 内存保护已开启)|ALL-I 10-bit MOV ON (400M OOM Fix)", S1_UI_TOAST_OK);
        else if (was_orphaned)
            s_api->ui_show_toast("ALL-I 已关闭，已自动切回原厂规格|ALL-I OFF (Reset to Stock Quality)", S1_UI_TOAST_INFO);
        else
            s_api->ui_show_toast("ALL-I 10-bit 已关闭|ALL-I 10-bit OFF", S1_UI_TOAST_INFO);
    }
}

static void on_vspec_hevc_br_chg(int32_t v) {
    if (v < (int32_t)VSPEC_BR_200 || v > (int32_t)VSPEC_BR_265)
        v = (int32_t)VSPEC_BR_200;

    uint32_t target = vspec_hevc_target_mbps(v);
    int rc = vspec_apply_hevc_br(target, 0);
    if (rc != VID_RC_OK) {
        s_vspec_hevc_br = s_vspec_applied_hevc_br;
        if (s_api && s_api->ui_show_toast) {
            if (rc == VID_RC_BUSY)
                s_api->ui_show_toast("录像中禁止修改视频规格|Locked While Recording", S1_UI_TOAST_WARN);
            else
                s_api->ui_show_toast("HEVC 码率表指纹不匹配，已拒绝|HEVC Table Mismatch", S1_UI_TOAST_WARN);
        }
        return;
    }

    s_vspec_hevc_br         = v;
    s_vspec_applied_hevc_br = v;
    if (s_api && s_api->ui_show_toast) {
        if (v == (int32_t)VSPEC_BR_265)
            s_api->ui_show_toast("HEVC 码率上限: 265M (25p限210M / 6K保原厂)|HEVC Cap: 265M (25p 210M)", S1_UI_TOAST_OK);
        else if (v == (int32_t)VSPEC_BR_250)
            s_api->ui_show_toast("HEVC 码率上限: 250M 稳态 (25p限210M)|HEVC Cap: 250M Stable", S1_UI_TOAST_OK);
        else
            s_api->ui_show_toast("HEVC 码率已恢复原厂 200M|HEVC Cap: 200M Stock", S1_UI_TOAST_INFO);
    }
}

/* --- Status & Parent Summary Formatters --- */
static void fmt_vspec_summary(char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    buf[0] = '\0';

    int any = (s_vspec_alli_en || s_og3k_en || s_vspec_hevc_br != (int32_t)VSPEC_BR_200);
    if (!any) {
        (void)str_append(buf, 0u, cap, "原厂|Stock");
        return;
    }

    uint32_t p = 0u;
    if (s_vspec_alli_en)
        p = str_append(buf, p, cap, s_vspec_pb3_hooked ? "ALL-I" : "ALL-I?");
    if (s_og3k_en) {
        if (p > 0u) p = str_append(buf, p, cap, " ");
        p = str_append(buf, p, cap, s_og3k_active_mask ? "3K" : "3K?");
    }
    if (s_vspec_hevc_br == (int32_t)VSPEC_BR_250) {
        if (p > 0u) p = str_append(buf, p, cap, " ");
        p = str_append(buf, p, cap, "250M");
    } else if (s_vspec_hevc_br == (int32_t)VSPEC_BR_265) {
        if (p > 0u) p = str_append(buf, p, cap, " ");
        p = str_append(buf, p, cap, "265M");
    }
    (void)p;
}

static void fmt_vspec_status(char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    buf[0] = '\0';

    if (!s_vspec_menu_hooked || !s_vspec_lit_ok || !s_vspec_fmt_jt_ok) {
        (void)str_append(buf, 0u, cap, "固件指纹不匹配|FW Mismatch");
        return;
    }
    if (s_vspec_alli_en && !s_vspec_pb3_hooked) {
        (void)str_append(buf, 0u, cap,
            s_vspec_pb3_mismatch ? "PB3指纹不匹配|PB3 Mismatch" : "等待PB3就绪|Wait PB3");
        return;
    }
    int any = ((s_vspec_alli_en && s_vspec_pb3_hooked) || s_og3k_active_mask != 0u || s_vspec_hevc_applied > 200u);
    if (!any) {
        (void)str_append(buf, 0u, cap, "原厂规格|Stock");
        return;
    }

    uint32_t p = 0u;
    if (s_vspec_alli_en && s_vspec_pb3_hooked) {
        p = str_append(buf, p, cap, "ALL-I+");
        p = str_append_u32(buf, p, cap, s_vspec_last_injected);
    }
    if (s_og3k_active_mask != 0u) {
        if (p > 0u) p = str_append(buf, p, cap, " ");
        p = str_append(buf, p, cap, (s_og3k_active_mask & OG3K_BIT_50) ? "3K50p" : "3K60p");
    }
    if (s_vspec_hevc_applied > 200u) {
        if (p > 0u) p = str_append(buf, p, cap, " ");
        p = str_append_u32(buf, p, cap, s_vspec_hevc_applied);
        p = str_append(buf, p, cap, "M");
    }
    p = str_append(buf, p, cap, "|");
    uint32_t p_en = p;
    if (s_vspec_alli_en && s_vspec_pb3_hooked) {
        p = str_append(buf, p, cap, "ALL-I+");
        p = str_append_u32(buf, p, cap, s_vspec_last_injected);
    }
    if (s_og3k_active_mask != 0u) {
        if (p > p_en) p = str_append(buf, p, cap, " ");
        p = str_append(buf, p, cap, (s_og3k_active_mask & OG3K_BIT_50) ? "3K50p" : "3K60p");
    }
    if (s_vspec_hevc_applied > 200u) {
        if (p > p_en) p = str_append(buf, p, cap, " ");
        p = str_append_u32(buf, p, cap, s_vspec_hevc_applied);
        p = str_append(buf, p, cap, "M");
    }
    (void)p;
}

/* --- Subpage Layout (ALL-I Toggle + Nested HEVC Bitrate Picker + Live Status) --- */
static const char *const k_vspec_br_opts[3] = {
    "200M (原厂)|200M (Stock)",
    "250M (稳态)|250M (Stable)",
    "265M (满血)|265M (Max Safe)",
};

enum {
    VSPEC_UI_ALLI = 0,
    VSPEC_UI_OG3K,
    VSPEC_UI_HEVC_BR,
    VSPEC_UI_STAT,
    VSPEC_UI_COUNT
};

static S1UiItem s_vspec_items[VSPEC_UI_COUNT] = {
    [VSPEC_UI_ALLI] = {
        .type = S1_UI_TOGGLE, .flags = S1_UI_FLAG_PERSIST, .persist_id = 6u,
        .label = "ALL-I 10-bit 全家桶|ALL-I 10-bit Pack",
        .u.toggle = { &s_vspec_alli_en, on_vspec_alli_chg }
    },
    [VSPEC_UI_OG3K] = {
        .type = S1_UI_TOGGLE, .flags = S1_UI_FLAG_PERSIST, .persist_id = 7u,
        .label = "3K Open Gate (60p/50p)|3K Open Gate (60p/50p)",
        .u.toggle = { &s_og3k_en, on_vspec_og3k_chg }
    },
    [VSPEC_UI_HEVC_BR] = {
        .type = S1_UI_PICKER, .flags = S1_UI_FLAG_PERSIST, .persist_id = 8u,
        .label = "HEVC 码率上限|HEVC Bitrate Cap",
        .u.picker = { &s_vspec_hevc_br, k_vspec_br_opts, 3u, 0, 0, 0, on_vspec_hevc_br_chg }
    },
    [VSPEC_UI_STAT] = {
        .type = S1_UI_INFO, .flags = 0u, .persist_id = 0u,
        .label = "规格注入状态|Spec Unlock Status",
        .u.info = { 500u, fmt_vspec_status }
    },
};

static const S1UiPage s_vspec_page = {
    .title = "视频规格解锁|Video Spec Unlock",
    .items = s_vspec_items,
    .count = (uint16_t)VSPEC_UI_COUNT,
};

/* --- Lifecycle Init & dram_sleep Deinit --- */
static void vspec_reset_defaults(void) {
    s_hid_rec_menu          = S1_HOOK_INVALID_ID;
    s_next_rec_menu         = 0;
    s_hid_pb3_alli          = S1_HOOK_INVALID_ID;
    s_next_pb3_alli         = 0;
    s_vspec_menu_hooked     = 0u;
    s_vspec_pb3_hooked      = 0u;
    s_vspec_lit_ok          = 0u;
    s_vspec_fmt_jt_ok       = 0u;
    s_vspec_hevc_ok         = 0u;
    s_vspec_tpl_active      = 0u;
    s_vspec_jt_active       = 0u;
    s_vspec_pb1_synced      = 0u;
    s_vspec_hevc_applied    = 200u;
    s_vspec_last_injected   = 0u;
    s_vspec_pb3_retry_left  = 0u;
    s_vspec_pb3_mismatch    = 0u;
    s_vspec_heal_pending    = 0u;

    s_vspec_alli_en         = 0;
    s_vspec_hevc_br         = (int32_t)VSPEC_BR_200;
    s_vspec_applied_alli    = 0;
    s_vspec_applied_hevc_br = (int32_t)VSPEC_BR_200;
    og3k_reset_defaults();
}

static void vspec_init_hooks_and_schedule(const S1SdkApi *api) {
    s_vspec_lit_ok    = (uint8_t)vspec_verify_lit_pools();
    s_vspec_fmt_jt_ok = (uint8_t)vspec_verify_fmt_jt();
    s_vspec_hevc_ok   = (uint8_t)vspec_verify_hevc_tables();
    og3k_init();

    /* Install verified %4==0 inline hook on 0x004170B8 (Rec Quality menu builder) */
    if (api->hook_inline && hal_rd_u32(S1_FW_REC_MENU_BUILD) == S1_FP_REC_MENU_BUILD_W0) {
        if (api->hook_inline(S1_FW_REC_MENU_BUILD, (void *)hook_rec_menu_build,
                             &s_hid_rec_menu, (void **)&s_next_rec_menu) == S1_HOOK_OK)
            s_vspec_menu_hooked = 1u;
    }

    /* Always schedule one lightweight +180 ms uiTSK boot pass:
     *   - Restores persisted ALL-I / 3K Open Gate / HEVC settings (with PB3 retry if needed)
     *   - Zero-op when stock, or self-heals any orphaned ALL-I QID left in NVRAM! */
    if (api->sched_post_deferred) {
        int any_persisted = (s_vspec_alli_en || s_og3k_en || s_vspec_hevc_br != (int32_t)VSPEC_BR_200);
        s_vspec_pb3_retry_left = any_persisted ? VID_BOOT_RETRY_MAX : 0u;
        (void)api->sched_post_deferred(180u, vspec_boot_deferred_cb, 0);
    }
}

static void vspec_on_deinit(uint32_t reason) {
    s_vspec_pb3_retry_left = 0u;
    int power_off = (reason == S1_DEINIT_POWER_OFF) ? 1 : 0;

    /* 0. Restore 3K Open Gate detours, ENC/TILE/TG tables, and PB1 UTF-16LE strings */
    og3k_on_deinit(reason);

    /* 0b. Restore all 42 PB1 ALL-I f2 UI entries back to exact stock (no PB1 call during power-off) */
    if (s_vspec_pb1_synced)
        (void)vspec_sync_pb1_alli_ui(0, 0);

    /* 1. Restore 0x0058EB44 QID->rec_file_fmt jump table back to stock */
    if (s_vspec_jt_active)
        vspec_restore_fmt_jt_stock();

    /* 2. Restore all 6 literal-pool whitelist pointers back to stock ROM tables */
    if (s_vspec_tpl_active)
        vspec_restore_lit_pools_stock();

    /* 3. Restore all 10 HEVC bitrate modes back to exact stock 200M */
    if (s_vspec_hevc_applied > 200u)
        (void)vspec_apply_hevc_br(200u, power_off);

    s_vspec_applied_alli    = 0;
    s_vspec_applied_hevc_br = (int32_t)VSPEC_BR_200;
    s_vspec_pb3_hooked      = 0u;
}

#endif /* UNLOCK_VID_SPEC_H */
