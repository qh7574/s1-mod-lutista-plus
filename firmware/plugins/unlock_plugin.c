/* Lutista+ (DC-S1 V2.40 / MC892) Hardware & Feature Unlock Plugin (UNLOCK.S1P, Slot 1).
 *
 * Phase 1 Modules (100% binary-verified across 03_program.bin, 07_postboot3.bin & 30_rootfs1 dfs/sdd.ko):
 *   Module A — Slot 2 (B:) SD Bus-Mode Fix & Live Linux-dfs Diagnostics:
 *     Architecture note (DC-S1 vs DC-S5):
 *       On DC-S1 V2.40, *(0x026D176C) == 0 routes BOTH A: (CFexpress nvmd.ko) and B: (SD sdd.ko)
 *       over IPC channel 0x12000 (0x0048EBD0) to Linux CPU3 (usr/pvc/bin/dfs + sdd.ko); the RTOS
 *       03_program.bin SDD copy (0x026E09CC) is unused fallback code!
 *     1. Live Slot 2 (B:) SD Card Diagnostics (strictly on uiTSK, zero EGL-thread blocking!):
 *          Queries Linux dfs via 0x0048F662(1, &drv_b) + 0x0048FF2A(drv_b, &bus_mode, &card_type)
 *          (dfs IPC cmd 0x21 + cmd 0x4D -> sdd.ko Sdd_IocGetCardMode + Sdd_IocGetCardType).
 *          Lazy-polled ONLY at boot (+400 ms), on manual Refresh, or every 1.5 s while the
 *          UNLOCK tab is actively visible (ZERO IPC overhead during Live View / shooting / REC!).
 *     2. Playback UHS-I False-Positive UHS-II Remount Fix (~600 ms LV->PB hitch):
 *          Linux sdd.ko Sdd_IocGetCardType (0x26A0) clears bit 12 only, leaving bit 14 (0x4000,
 *          SD_SPEC4) set on UHS-I SD v4+ cards, causing dfs cmd 0x4E mode==2 to power-cycle &
 *          remount! Inline hook on %4==0 S1_FW_SLOT_SET_BUS_MODE (0x002B3004 — sole funnel of
 *          all 9 callers -> 0x0048FF68 dfs IPC cmd 0x4E), strictly isolated to Slot 2 (B: SD)
 *          via drv_handle == drv_b (never touches Slot 1 A: CFexpress).
 *          Tracks whether a real UHS-II card was downgraded by Wi-Fi (req_mode==1) so real UHS-II
 *          cards still recover cleanly on req_mode==2 while UHS-I v4+ cards skip false remount!
 *     3. Opt-in Experimental Wi-Fi/BT Keep UHS-II (default OFF):
 *          Skips req_mode==1 (dfs cmd 0x4E mode=1) downgrade on Slot 2 (B:) SD when enabled.
 *
 *   Module B — Video Recording Time-Limit Unlock (07_postboot3.bin):
 *     - Removes 15-min (6K/5.9K/5.4K & C in {2,4}) and 29m59s (4K 50/60p & outer region gate)
 *       duration caps via 3 verified %4==0 32-bit atomic words:
 *         0x013F9B48 (main clamp), 0x013F78B0 (outer region gate), 0x013F9A08 (C in {2,4}).
 *     - Strictly preserves stock thermal / low-battery / card-full stops.
 *     - Enforces PB3 readiness ("LOAD" + .data VMA sentinel), strict stock/patch fingerprints,
 *       and 3-word dual-sample pure RTOS movie-REC idle guard (0x026D96BC, 0x026D96C0, 0x026DC700)
 *       — valid in Stock Menu, Live View, Playback, Photo Mode, and Coldboot!
 *     - Registers Core v2.3 deinit callback to restore all stock words cleanly on dram_sleep.
 *
 * Zero-FPU (-mfloat-abi=soft), zero-libc, stack <= 512 B, .bss < 1 KiB.
 */
#include <stdint.h>
#include <stddef.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"

/* --- Verified DC-S1 V2.40 dfs cmd 0x4D (Sdd_IocGetCardMode + ctx[0x3F4] io_err) --- */
#define SD_BUS_DS_HS           0u      /* Standard / High-Speed (non-UHS) */
#define SD_BUS_UHS1            1u      /* UHS-I */
#define SD_BUS_UHS2            2u      /* UHS-II */

#define SD_POLL_TICK_MS        250u
#define SD_POLL_MIN_PERIOD_MS  1500u

#define VID_SITE_COUNT         3u
#define VID_BOOT_RETRY_MAX     15u
#define VID_BOOT_RETRY_MS      400u

typedef enum {
    VID_ST_STOCK       = 0,
    VID_ST_UNLIMITED   = 1,
    VID_ST_LOCKED_REC  = 2,
    VID_ST_WAIT_PB3    = 3,
    VID_ST_FW_MISMATCH = 4,
} VidStatus;

typedef enum {
    VID_RC_OK          = 0,
    VID_RC_WAIT_PB3    = -1,
    VID_RC_BUSY        = -2,
    VID_RC_MISMATCH    = -3,
} VidRc;

typedef struct {
    uint32_t va;
    uint32_t stock_word;
    uint32_t patch_word;
} VidPatchSite;

static const VidPatchSite k_vid_sites[VID_SITE_COUNT] = {
    { S1_VID_CAP_MAIN_VA,   S1_VID_CAP_MAIN_STOCK,   S1_VID_CAP_MAIN_PATCH   },
    { S1_VID_CAP_REGION_VA, S1_VID_CAP_REGION_STOCK, S1_VID_CAP_REGION_PATCH },
    { S1_VID_CAP_C24_VA,    S1_VID_CAP_C24_STOCK,    S1_VID_CAP_C24_PATCH    },
};

/* --- Plugin Persistent & Runtime State --- */
static const S1SdkApi *s_api = 0;

/* Persisted via S1_UI_FLAG_PERSIST (_u2.._u4; IDs preserved for KV compatibility!) */
static int32_t  s_sd_pb_en     = 1; /* persist_id=2: Default ON: fix ~600 ms LV->PB UHS-I false remount */
static int32_t  s_sd_wifi_en   = 0; /* persist_id=3: Default OFF: experimental Wi-Fi keep UHS-II */
static int32_t  s_vid_unlim_en = 0; /* persist_id=4: Default OFF: opt-in video rec time-limit unlock */

/* Hook ID & next-in-chain pointer for 0x002B3004 */
typedef uint32_t (*slot_set_bus_mode_fn)(void *slot_obj, uint32_t req_mode);
typedef uint32_t (*fs_get_drv_handle_fn)(uint32_t drv_idx, uint32_t *out_drv);
typedef uint32_t (*fs_get_card_mode_fn)(uint32_t drv, uint8_t *out_mode, uint32_t *out_type);
typedef uint32_t (*slot_validate_fn)(void *slot_obj, uint32_t kind);

static S1HookId             s_hid_bus_mode  = S1_HOOK_INVALID_ID;
static slot_set_bus_mode_fn s_next_bus_mode = 0;
static uint8_t              s_bus_hooked    = 0u;

/* Live Slot 2 (B:) cached diagnostics (written on uiTSK/media worker, read on EGL thread!) */
static volatile uint32_t s_sd_drv_b        = 0u;
static volatile uint8_t  s_sd_mounted      = 0u;
static volatile uint8_t  s_sd_bus_mode     = 0u; /* 0=DS/HS, 1=UHS-I, 2=UHS-II */
static volatile uint32_t s_sd_io_err       = 0u; /* ctx[0x3F4] SDD I/O retry/err count */
static volatile uint8_t  s_sd_was_uhs2     = 0u; /* 1 = real UHS-II card downgraded by Wi-Fi */
static volatile uint8_t  s_sd_want_refresh = 0u; /* Set by fmt_sd_status; consumed on uiTSK */
static uint8_t           s_sd_polled_once  = 0u;
static uint32_t          s_sd_last_poll_ms = 0u;
static S1SchedId         s_sd_poll_tid     = S1_SCHED_INVALID_ID;

/* Live diagnostic counters */
static volatile uint32_t s_cnt_pb_skip     = 0u; /* Playback false remounts skipped */
static volatile uint32_t s_cnt_wifi_skip   = 0u; /* Wi-Fi UHS-II downgrades skipped */

/* Video unlimit state */
static uint8_t  s_vid_applied    = 0u; /* 1 = all 3 sites currently hold patch_word */
static uint8_t  s_vid_status     = (uint8_t)VID_ST_STOCK;
static uint8_t  s_vid_retry_left = 0u;

/* --- Hardware Abstraction Layer (100% testable on x86 host!) --- */
#ifdef S1_HOST_TEST
typedef struct {
    uint32_t (*get_drv_handle)(uint32_t drv_idx, uint32_t *out_drv);
    uint32_t (*get_card_mode)(uint32_t drv, uint8_t *out_mode, uint32_t *out_type);
    uint32_t (*slot_obj_to_drv)(void *slot_obj);
    uint8_t  (*rd_u8)(uint32_t va);
    uint16_t (*rd_u16)(uint32_t va);
    void     (*wr_u16)(uint32_t va, uint16_t val);
    uint32_t (*rd_u32)(uint32_t va);
    void     (*wr_u32)(uint32_t va, uint32_t val);
    uint32_t (*get_rec_file_fmt)(void);
    uint16_t (*get_cur_qid)(void);
    void     (*set_rec_quality)(uint16_t qid);
    int      (*is_special_vid_mode)(void);
    int      (*is_live_cropping)(uint32_t rec_dial);
    int      (*qid_validator_1)(uint32_t qid);
    void     (*trigger_rec_menu_build)(void);
    void     (*pb1_sync_rec_ui)(void);
    uint32_t (*now_ms)(void);
} UnlockHostHal;

static UnlockHostHal s_host_hal;

static uint32_t hal_get_drv_handle(uint32_t drv_idx, uint32_t *out_drv) {
    return s_host_hal.get_drv_handle ? s_host_hal.get_drv_handle(drv_idx, out_drv) : 1u;
}
static uint32_t hal_get_card_mode(uint32_t drv, uint8_t *out_mode, uint32_t *out_type) {
    return s_host_hal.get_card_mode ? s_host_hal.get_card_mode(drv, out_mode, out_type) : 1u;
}
static uint32_t hal_slot_obj_to_drv(void *slot_obj) {
    return s_host_hal.slot_obj_to_drv ? s_host_hal.slot_obj_to_drv(slot_obj) : 0u;
}
static uint8_t hal_rd_u8(uint32_t va) {
    return s_host_hal.rd_u8 ? s_host_hal.rd_u8(va) : 0u;
}
static uint16_t hal_rd_u16(uint32_t va) {
    return s_host_hal.rd_u16 ? s_host_hal.rd_u16(va) : 0xFFFFu;
}
static void hal_wr_u16(uint32_t va, uint16_t val) {
    if (s_host_hal.wr_u16) s_host_hal.wr_u16(va, val);
}
static uint32_t hal_rd_u32(uint32_t va) {
    return s_host_hal.rd_u32 ? s_host_hal.rd_u32(va) : 0u;
}
static void hal_wr_u32_data(uint32_t va, uint32_t val) {
    if (s_host_hal.wr_u32) s_host_hal.wr_u32(va, val);
    if (s_api && s_api->dcache_clean_inv) s_api->dcache_clean_inv(va, 4u);
}
static void hal_wr_u32_atomic(uint32_t va, uint32_t val) {
    if (s_host_hal.wr_u32) s_host_hal.wr_u32(va, val);
    if (s_api && s_api->dcache_clean_inv) s_api->dcache_clean_inv(va, 4u);
    if (s_api && s_api->icache_sync_smp)  s_api->icache_sync_smp(va, 4u);
}
static uint32_t hal_get_rec_file_fmt(void) {
    return s_host_hal.get_rec_file_fmt ? s_host_hal.get_rec_file_fmt() : 6u;
}
static uint16_t hal_get_cur_qid(void) {
    return s_host_hal.get_cur_qid ? s_host_hal.get_cur_qid() : 0x008Eu;
}
static void hal_set_rec_quality(uint16_t qid) {
    if (hal_rd_u32(S1_FW_SET_REC_QUALITY) != S1_FP_SET_REC_QUALITY_W0) return;
    if (s_host_hal.set_rec_quality) s_host_hal.set_rec_quality(qid);
}
static int hal_is_special_vid_mode(void) {
    return s_host_hal.is_special_vid_mode ? s_host_hal.is_special_vid_mode() : 0;
}
static int hal_is_live_cropping(uint32_t rec_dial) {
    return s_host_hal.is_live_cropping ? s_host_hal.is_live_cropping(rec_dial) : 0;
}
static int hal_qid_validator_1(uint32_t qid) {
    return s_host_hal.qid_validator_1 ? s_host_hal.qid_validator_1(qid) : 1;
}
static void hal_trigger_rec_menu_build(void) {
    if (s_host_hal.trigger_rec_menu_build) s_host_hal.trigger_rec_menu_build();
}
static void hal_pb1_sync_rec_ui(void) {
    if (hal_rd_u32(S1_DOMAIN_PB1_BASE) != S1_DOMAIN_PB1_MAGIC) return;
    if (hal_rd_u32(S1_FW_PB1_SYNC_REC_UI) != S1_FP_PB1_SYNC_REC_UI_W0) return;
    if (s_host_hal.pb1_sync_rec_ui) s_host_hal.pb1_sync_rec_ui();
}
static uint32_t hal_tpl_buf_va(const uint16_t *buf, uint32_t slot_idx) {
    (void)buf;
    return 0x00E68000u + (slot_idx * 0x0200u);
}
static uint32_t hal_now_ms(void) {
    return s_host_hal.now_ms ? s_host_hal.now_ms() : 0u;
}
static void hal_dmb(void) {}
#else
typedef uint32_t (*fw_get_rec_file_fmt_fn)(uint32_t arg0);
typedef uint16_t (*fw_get_cur_qid_fn)(uint32_t arg0);
typedef void     (*fw_set_rec_quality_fn)(uint16_t qid);
typedef int      (*fw_is_special_vid_fn)(void);
typedef int      (*fw_is_live_crop_fn)(uint32_t rec_dial);
typedef int      (*fw_qid_validator_1_fn)(uint32_t qid);
typedef void     (*fw_rec_menu_build_fn)(void);
typedef void     (*fw_pb1_sync_rec_ui_fn)(void);

static uint32_t hal_get_drv_handle(uint32_t drv_idx, uint32_t *out_drv) {
    fs_get_drv_handle_fn fn = (fs_get_drv_handle_fn)(uintptr_t)(S1_FW_FS_GET_DRV_HANDLE | 1u);
    return fn(drv_idx, out_drv);
}
static uint32_t hal_get_card_mode(uint32_t drv, uint8_t *out_mode, uint32_t *out_type) {
    fs_get_card_mode_fn fn = (fs_get_card_mode_fn)(uintptr_t)(S1_FW_FS_GET_CARD_MODE | 1u);
    return fn(drv, out_mode, out_type);
}
/* Validate slot_obj with stock 0x002B18CE(slot_obj, 0) and read slot_obj->[4]->[4] (drv_handle). */
static uint32_t hal_slot_obj_to_drv(void *slot_obj) {
    if (!slot_obj) return 0u;
    slot_validate_fn val_fn = (slot_validate_fn)(uintptr_t)(S1_FW_SLOT_VALIDATE | 1u);
    if (val_fn(slot_obj, 0u) == 0u) return 0u;
    uint32_t p1 = ((const volatile uint32_t *)slot_obj)[1];
    if ((p1 & 3u) != 0u || p1 < 0x02000000u || p1 >= 0x16000000u) return 0u;
    return ((const volatile uint32_t *)(uintptr_t)p1)[1];
}
static uint8_t hal_rd_u8(uint32_t va) {
    return *(const volatile uint8_t *)(uintptr_t)va;
}
static uint16_t hal_rd_u16(uint32_t va) {
    return *(const volatile uint16_t *)(uintptr_t)va;
}
static void hal_wr_u16(uint32_t va, uint16_t val) {
    *(volatile uint16_t *)(uintptr_t)va = val;
}
static uint32_t hal_rd_u32(uint32_t va) {
    return *(const volatile uint32_t *)(uintptr_t)va;
}
static void hal_wr_u32_data(uint32_t va, uint32_t val) {
    *(volatile uint32_t *)(uintptr_t)va = val;
    if (s_api && s_api->dcache_clean_inv) s_api->dcache_clean_inv(va, 4u);
}
static void hal_wr_u32_atomic(uint32_t va, uint32_t val) {
    uint32_t cpsr = 0u;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    *(volatile uint32_t *)(uintptr_t)va = val;
    __asm__ volatile("dsb sy" ::: "memory");
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
    if (s_api && s_api->dcache_clean_inv) s_api->dcache_clean_inv(va, 4u);
    if (s_api && s_api->icache_sync_smp)  s_api->icache_sync_smp(va, 4u);
}
static uint32_t hal_get_rec_file_fmt(void) {
    fw_get_rec_file_fmt_fn fn = (fw_get_rec_file_fmt_fn)(uintptr_t)(S1_FW_GET_REC_FILE_FMT | 1u);
    return fn(0u);
}
static uint16_t hal_get_cur_qid(void) {
    fw_get_cur_qid_fn fn = (fw_get_cur_qid_fn)(uintptr_t)(S1_FW_GET_CUR_QID | 1u);
    return fn(0u);
}
static void hal_set_rec_quality(uint16_t qid) {
    if (hal_rd_u32(S1_FW_SET_REC_QUALITY) != S1_FP_SET_REC_QUALITY_W0) return;
    fw_set_rec_quality_fn fn = (fw_set_rec_quality_fn)(uintptr_t)(S1_FW_SET_REC_QUALITY | 1u);
    fn(qid);
}
static int hal_is_special_vid_mode(void) {
    fw_is_special_vid_fn fn = (fw_is_special_vid_fn)(uintptr_t)(S1_FW_IS_SPECIAL_VID_MODE | 1u);
    return fn();
}
static int hal_is_live_cropping(uint32_t rec_dial) {
    fw_is_live_crop_fn fn = (fw_is_live_crop_fn)(uintptr_t)(S1_FW_IS_LIVE_CROPPING | 1u);
    return fn(rec_dial);
}
static int hal_qid_validator_1(uint32_t qid) {
    fw_qid_validator_1_fn fn = (fw_qid_validator_1_fn)(uintptr_t)(S1_FW_QID_VALIDATOR_1 | 1u);
    return fn(qid);
}
static void hal_trigger_rec_menu_build(void) {
    fw_rec_menu_build_fn fn = (fw_rec_menu_build_fn)(uintptr_t)(S1_FW_REC_MENU_BUILD | 1u);
    fn();
}
static void hal_pb1_sync_rec_ui(void) {
    if (hal_rd_u32(S1_DOMAIN_PB1_BASE) != S1_DOMAIN_PB1_MAGIC) return;
    if (hal_rd_u32(S1_FW_PB1_SYNC_REC_UI) != S1_FP_PB1_SYNC_REC_UI_W0) return;
    fw_pb1_sync_rec_ui_fn fn = (fw_pb1_sync_rec_ui_fn)(uintptr_t)(S1_FW_PB1_SYNC_REC_UI | 1u);
    fn();
}
static uint32_t hal_tpl_buf_va(const uint16_t *buf, uint32_t slot_idx) {
    (void)slot_idx;
    return (uint32_t)(uintptr_t)buf;
}
static uint32_t hal_now_ms(void) {
    return *(const volatile uint32_t *)(uintptr_t)S1_VA_RTOS_TICK_MS;
}
static void hal_dmb(void) {
    __asm__ volatile("dmb sy" ::: "memory");
}
#endif

/* --- Tiny Zero-Libc String Helpers --- */
static uint32_t str_append(char *dst, uint32_t pos, uint32_t cap, const char *s) {
    if (!dst || !s || cap == 0u) return pos;
    while (*s && pos + 1u < cap) dst[pos++] = *s++;
    dst[pos] = '\0';
    return pos;
}

static uint32_t str_append_u32(char *dst, uint32_t pos, uint32_t cap, uint32_t v) {
    char tmp[12];
    uint32_t n = 0u;
    if (v == 0u) tmp[n++] = '0';
    else { while (v > 0u && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; } }
    while (n > 0u && pos + 1u < cap) dst[pos++] = tmp[--n];
    if (cap > 0u) dst[pos] = '\0';
    return pos;
}

/* =========================================================================
 * MODULE A: Slot 2 (B:) SD Bus-Mode Fix & Live Linux-dfs Diagnostics
 * ========================================================================= */

/* Query Linux CPU3 dfs + sdd.ko for Slot 2 (B:) mounted state, bus mode & I/O err count.
 * dfs cmd 0x4D (0x0048FF2A) calls Sdd_IocGetCardMode (0x1020 -> 0/1/2) & ctx[0x3F4] (0x1030):
 * returns 0 strictly when Slot 2 (B:) has a mounted SD card, non-zero (0xB001/0xA401) if empty!
 * MUST ONLY be called from uiTSK or media worker thread (NEVER EGL render or KeyTask!). */
static int sd_refresh_slot2_status(void) {
    uint32_t drv_b = 0u;
    if (hal_get_drv_handle(1u, &drv_b) != 0u || drv_b == 0u) {
        s_sd_drv_b    = 0u;
        s_sd_mounted  = 0u;
        s_sd_bus_mode = 0u;
        s_sd_io_err   = 0u;
        s_sd_was_uhs2 = 0u;
        return 0;
    }
    s_sd_drv_b = drv_b;

    uint8_t  bus_mode = 0u;
    uint32_t io_err   = 0u;
    if (hal_get_card_mode(drv_b, &bus_mode, &io_err) != 0u) {
        s_sd_mounted  = 0u;
        s_sd_bus_mode = 0u;
        s_sd_io_err   = 0u;
        s_sd_was_uhs2 = 0u;
        return 0;
    }

    s_sd_bus_mode = bus_mode;
    s_sd_io_err   = io_err;
    s_sd_mounted  = 1u;
    if (bus_mode == SD_BUS_UHS2)
        s_sd_was_uhs2 = 0u; /* Running native UHS-II, no pending downgrade recovery */
    return 1;
}

/* Inline hook @ S1_FW_SLOT_SET_BUS_MODE (0x002B3004, %4==0, 2x16-bit Thumb prologue):
 * Sole funnel of all 9 callers -> 0x0048FF68 (dfs IPC cmd 0x4E -> Linux sdd.ko).
 * Strictly isolated to Slot 2 (B: SD) via drv == drv_b; Slot 1 (A: CFexpress) passes untouched! */
static uint32_t hook_slot_set_bus_mode(void *slot_obj, uint32_t req_mode) {
    uint32_t drv = hal_slot_obj_to_drv(slot_obj);
    if (drv != 0u) {
        uint32_t drv_b = s_sd_drv_b;
        if (drv_b == 0u) {
            (void)hal_get_drv_handle(1u, &drv_b);
            if (drv_b != 0u) s_sd_drv_b = drv_b;
        }
        if (drv_b != 0u && drv == drv_b) {
            if (req_mode == 1u) {
                /* Wi-Fi / BT UHS-II -> UHS-I downgrade request */
                if (s_sd_wifi_en) {
                    s_cnt_wifi_skip++;
                    return 0u;
                }
                /* Passing through to stock downgrade: remember if this is a real UHS-II card
                 * so subsequent Playback recovery (req_mode == 2) restores UHS-II properly! */
                uint8_t bm = 0u;
                uint32_t err = 0u;
                if (hal_get_card_mode(drv_b, &bm, &err) == 0u) {
                    s_sd_bus_mode = bm;
                    s_sd_io_err   = err;
                    s_sd_mounted  = 1u;
                    if (bm == SD_BUS_UHS2) s_sd_was_uhs2 = 1u;
                }
            } else if (req_mode == 2u && s_sd_pb_en) {
                /* Playback UHS-II recovery request:
                 * Bug #5 in Linux sdd.ko Sdd_IocGetCardType leaves bit 14 (SD_SPEC4) set on
                 * UHS-I SD v4+ cards, triggering dfs 0x24B20 ~600 ms power-cycle & remount! */
                if (!s_sd_was_uhs2) {
                    uint8_t bm = 0u;
                    uint32_t err = 0u;
                    if (hal_get_card_mode(drv_b, &bm, &err) == 0u) {
                        s_sd_bus_mode = bm;
                        s_sd_io_err   = err;
                        s_sd_mounted  = 1u;
                        if (bm != SD_BUS_UHS2) {
                            s_cnt_pb_skip++;
                            return 0u;
                        }
                    }
                } else {
                    /* Real UHS-II card recovering from Wi-Fi downgrade -> pass through! */
                    s_sd_was_uhs2 = 0u;
                }
            }
        }
    }
    return s_next_bus_mode ? s_next_bus_mode(slot_obj, req_mode) : 0u;
}

static void fmt_sd_status(char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    buf[0] = '\0';
    /* Request lazy uiTSK refresh ONLY while this INFO row is actually rendered! */
    s_sd_want_refresh = 1u;

    if (!s_sd_mounted) {
        (void)str_append(buf, 0u, cap, "无卡|No Card");
        return;
    }

    uint8_t  bm  = s_sd_bus_mode;
    uint32_t err = s_sd_io_err;
    uint32_t p   = 0u;

    if (bm == SD_BUS_UHS2)      p = str_append(buf, p, cap, "UHS-II SD");
    else if (bm == SD_BUS_UHS1) p = str_append(buf, p, cap, "UHS-I SD");
    else if (bm == SD_BUS_DS_HS) p = str_append(buf, p, cap, "DS/HS SD");
    else                        p = str_append(buf, p, cap, "已挂载|Mounted");

    if (err != 0u) {
        p = str_append(buf, p, cap, " E");
        (void)str_append_u32(buf, p, cap, err);
    }
}

static void fmt_sd_counters(char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    uint32_t p = 0u;
    p = str_append(buf, p, cap, "PB:");
    p = str_append_u32(buf, p, cap, s_cnt_pb_skip);
    p = str_append(buf, p, cap, " WF:");
    p = str_append_u32(buf, p, cap, s_cnt_wifi_skip);
    if (!s_bus_hooked)
        (void)str_append(buf, p, cap, " [NO-HOOK]");
}

static void sd_boot_refresh_cb(void *ctx) {
    (void)ctx;
    (void)sd_refresh_slot2_status();
    s_sd_polled_once  = 1u;
    s_sd_last_poll_ms = hal_now_ms();
    s_sd_want_refresh = 0u;
    if (s_api && s_api->ui_invalidate) s_api->ui_invalidate();
}

static void sd_poll_timer_cb(void *ctx) {
    (void)ctx;
    if (!s_sd_want_refresh) return;
    uint32_t now = hal_now_ms();
    if (s_sd_polled_once && (uint32_t)(now - s_sd_last_poll_ms) < SD_POLL_MIN_PERIOD_MS)
        return;
    s_sd_want_refresh = 0u;
    s_sd_polled_once  = 1u;
    s_sd_last_poll_ms = now;
    (void)sd_refresh_slot2_status();
    if (s_api && s_api->ui_invalidate) s_api->ui_invalidate();
}

static void sd_manual_refresh_cb(void *ctx) {
    (void)ctx;
    int mounted = sd_refresh_slot2_status();
    s_sd_polled_once  = 1u;
    s_sd_last_poll_ms = hal_now_ms();
    s_sd_want_refresh = 0u;
    if (s_api && s_api->ui_invalidate) s_api->ui_invalidate();
    if (s_api && s_api->ui_show_toast) {
        if (!mounted) {
            s_api->ui_show_toast("SD B: 无卡|SD B: No Card", S1_UI_TOAST_INFO);
        } else {
            char msg[64];
            char st[40];
            fmt_sd_status(st, sizeof(st));
            s_sd_want_refresh = 0u;
            uint32_t p = 0u;
            p = str_append(msg, p, sizeof(msg), "SD B: ");
            (void)str_append(msg, p, sizeof(msg), st);
            s_api->ui_show_toast(msg, S1_UI_TOAST_OK);
        }
    }
}

/* =========================================================================
 * MODULE B: Video Recording Time-Limit Unlock (07_postboot3.bin)
 * ========================================================================= */

static int vid_pb3_ready(void) {
    return (hal_rd_u32(S1_DOMAIN_PB3_BASE) == S1_DOMAIN_PB3_MAGIC &&
            hal_rd_u32(S1_PB3_DATA_VMA_CHECK) == S1_PB3_DATA_VMA_MAGIC) ? 1 : 0;
}

/* Pure 3-word dual-sample RTOS movie-recorder idle guard (03_program.bin 100% verified!).
 * Works identically in Stock Menu, Live View, Playback, Photo Mode, and Coldboot, while
 * refusing any .text mutation during movie REC start / active / stop or transient race! */
static int vid_recorder_strictly_idle(void) {
    uint32_t a0 = hal_rd_u32(S1_RAM_REC_FLAG_A);
    uint32_t a1 = hal_rd_u32(S1_RAM_REC_FLAG_B);
    uint32_t a2 = hal_rd_u32(S1_RAM_REC_STATE);
    hal_dmb();
    uint32_t b0 = hal_rd_u32(S1_RAM_REC_FLAG_A);
    uint32_t b1 = hal_rd_u32(S1_RAM_REC_FLAG_B);
    uint32_t b2 = hal_rd_u32(S1_RAM_REC_STATE);

    if (a0 != b0 || a1 != b1 || a2 != b2) return 0;
    return (a0 == 0u && a1 == 0u && a2 == 0u) ? 1 : 0;
}

/* Verify ALL 3 sites hold exact stock or patch fingerprints before mutating any byte. */
static int vid_verify_fingerprints(uint32_t *out_patched_cnt) {
    uint32_t patched = 0u;
    for (uint32_t i = 0u; i < VID_SITE_COUNT; ++i) {
        uint32_t w = hal_rd_u32(k_vid_sites[i].va);
        if (w == k_vid_sites[i].patch_word) {
            patched++;
        } else if (w != k_vid_sites[i].stock_word) {
            return 0;
        }
    }
    if (out_patched_cnt) *out_patched_cnt = patched;
    return 1;
}

static int vid_apply_internal(int want_unlim, int bypass_idle_for_poweroff) {
    if (!vid_pb3_ready()) {
        s_vid_status = (uint8_t)VID_ST_WAIT_PB3;
        return VID_RC_WAIT_PB3;
    }
    uint32_t patched_now = 0u;
    if (!vid_verify_fingerprints(&patched_now)) {
        s_vid_status = (uint8_t)VID_ST_FW_MISMATCH;
        return VID_RC_MISMATCH;
    }
    /* Already in desired state -> zero writes! */
    if ((want_unlim && patched_now == VID_SITE_COUNT) ||
        (!want_unlim && patched_now == 0u)) {
        s_vid_applied = want_unlim ? 1u : 0u;
        s_vid_status  = want_unlim ? (uint8_t)VID_ST_UNLIMITED : (uint8_t)VID_ST_STOCK;
        return VID_RC_OK;
    }
    if (!bypass_idle_for_poweroff && !vid_recorder_strictly_idle()) {
        s_vid_status = (uint8_t)VID_ST_LOCKED_REC;
        return VID_RC_BUSY;
    }
    for (uint32_t i = 0u; i < VID_SITE_COUNT; ++i) {
        uint32_t want = want_unlim ? k_vid_sites[i].patch_word : k_vid_sites[i].stock_word;
        if (hal_rd_u32(k_vid_sites[i].va) != want)
            hal_wr_u32_atomic(k_vid_sites[i].va, want);
    }
    /* Readback verify */
    uint32_t patched_after = 0u;
    if (!vid_verify_fingerprints(&patched_after) ||
        (want_unlim && patched_after != VID_SITE_COUNT) ||
        (!want_unlim && patched_after != 0u)) {
        s_vid_status = (uint8_t)VID_ST_FW_MISMATCH;
        return VID_RC_MISMATCH;
    }
    s_vid_applied = want_unlim ? 1u : 0u;
    s_vid_status  = want_unlim ? (uint8_t)VID_ST_UNLIMITED : (uint8_t)VID_ST_STOCK;
    return VID_RC_OK;
}

static void vid_boot_deferred_cb(void *ctx) {
    (void)ctx;
    if (!s_vid_unlim_en) return;
    int rc = vid_apply_internal(1, 0);
    if ((rc == VID_RC_WAIT_PB3 || rc == VID_RC_BUSY) && s_vid_retry_left > 0u) {
        s_vid_retry_left--;
        if (s_api && s_api->sched_post_deferred)
            (void)s_api->sched_post_deferred(VID_BOOT_RETRY_MS, vid_boot_deferred_cb, 0);
    }
    if (s_api && s_api->ui_invalidate) s_api->ui_invalidate();
}

static void fmt_vid_status(char *buf, uint32_t cap) {
    if (!buf || cap == 0u) return;
    if (s_vid_status == (uint8_t)VID_ST_UNLIMITED) {
        (void)str_append(buf, 0u, cap, "已解除时限 (3/3)|Unlimited (3/3)");
    } else if (s_vid_status == (uint8_t)VID_ST_LOCKED_REC) {
        (void)str_append(buf, 0u, cap, "录像中锁定|Locked (REC)");
    } else if (s_vid_status == (uint8_t)VID_ST_WAIT_PB3) {
        (void)str_append(buf, 0u, cap, "等待模块就绪|Wait PB3");
    } else if (s_vid_status == (uint8_t)VID_ST_FW_MISMATCH) {
        (void)str_append(buf, 0u, cap, "固件指纹不匹配|FW Mismatch");
    } else {
        (void)str_append(buf, 0u, cap, "原厂时限|Stock Limit");
    }
}

/* =========================================================================
 * MODULE C: Video Spec Unlock Subpage (ALL-I 10-bit MOV + HEVC Bitrate Cap)
 * ========================================================================= */
#include "unlock_vid_spec.h"

/* =========================================================================
 * UI Callbacks & Lifecycle Deinit
 * ========================================================================= */

static void on_sd_pb_chg(int32_t v) {
    s_sd_pb_en = v ? 1 : 0;
    if (s_api && s_api->ui_show_toast) {
        s_api->ui_show_toast(
            s_sd_pb_en ? "回放防误重挂修复已开启|Playback Remount Fix ON"
                       : "回放防误重挂修复已关闭|Playback Remount Fix OFF",
            S1_UI_TOAST_INFO);
    }
}

static void on_sd_wifi_chg(int32_t v) {
    s_sd_wifi_en = v ? 1 : 0;
    if (s_api && s_api->ui_show_toast) {
        s_api->ui_show_toast(
            s_sd_wifi_en ? "Wi-Fi 保持 UHS-II 已开启(实验)|Wi-Fi Keep UHS-II ON (Exp)"
                         : "Wi-Fi 保持 UHS-II 已关闭|Wi-Fi Keep UHS-II OFF",
            s_sd_wifi_en ? S1_UI_TOAST_WARN : S1_UI_TOAST_INFO);
    }
}

static void on_vid_unlim_chg(int32_t v) {
    int want = v ? 1 : 0;
    s_vid_retry_left = 0u;
    int rc = vid_apply_internal(want, 0);
    if (rc == VID_RC_OK) {
        s_vid_unlim_en = want;
        if (s_api && s_api->ui_show_toast) {
            s_api->ui_show_toast(
                want ? "视频录制不限时已生效 (保留过热保护)|Rec Time Unlimited (Thermal Safe)"
                     : "已恢复原厂视频录制时长限制|Restored Stock Rec Time Limit",
                S1_UI_TOAST_OK);
        }
    } else {
        /* Fail-closed: keep UI toggle synchronized with real .text state */
        s_vid_unlim_en = s_vid_applied ? 1 : 0;
        if (s_api && s_api->ui_show_toast) {
            if (rc == VID_RC_BUSY)
                s_api->ui_show_toast("录像中禁止修改视频解锁|Locked While Recording", S1_UI_TOAST_WARN);
            else if (rc == VID_RC_WAIT_PB3)
                s_api->ui_show_toast("视频模块尚未就绪，请稍后再试|Video Module Not Ready", S1_UI_TOAST_WARN);
            else
                s_api->ui_show_toast("固件指纹不匹配，已安全拒绝|FW Mismatch - Refused", S1_UI_TOAST_WARN);
        }
    }
}

static int act_sd_refresh(void *ctx) {
    (void)ctx;
    /* Dispatch strictly to uiTSK so dfs IPC never blocks KeyTask! */
    if (s_api && s_api->sched_post_deferred) {
        (void)s_api->sched_post_deferred(0u, sd_manual_refresh_cb, 0);
        return 0;
    }
    sd_manual_refresh_cb(0);
    return 0;
}

/* Core v2.3 deinit callback: runs on dram_sleep (S1_DEINIT_POWER_OFF) or rollback.
 * Restores all 07_postboot3 video words to stock before Core removes hooks! */
static void unlock_on_deinit(void *ctx, uint32_t reason) {
    (void)ctx;
    s_vid_retry_left = 0u;
    if (s_sd_poll_tid >= 0 && s_api && s_api->sched_del_timer) {
        (void)s_api->sched_del_timer(s_sd_poll_tid);
        s_sd_poll_tid = S1_SCHED_INVALID_ID;
    }
    vspec_on_deinit(reason);
    if (s_vid_applied)
        (void)vid_apply_internal(0, (reason == S1_DEINIT_POWER_OFF) ? 1 : 0);
}

/* --- Main Menu Layout (No Live View Float) --- */
enum {
    UI_VID_UNLIM = 0,
    UI_VID_SPEC,
    UI_SD_PB,
    UI_SD_WIFI,
    UI_SD_REFRESH,
    UI_SD_STAT,
    UI_SD_CNT,
    UI_VID_STAT,
    UI_ITEM_COUNT
};

static S1UiItem s_unlock_items[UI_ITEM_COUNT] = {
    [UI_VID_UNLIM] = {
        .type = S1_UI_TOGGLE, .flags = S1_UI_FLAG_PERSIST, .persist_id = 4u,
        .label = "视频录制不限时|Video Rec Time Unlimit",
        .u.toggle = { &s_vid_unlim_en, on_vid_unlim_chg }
    },
    [UI_VID_SPEC] = {
        .type = S1_UI_SUBPAGE, .flags = 0u, .persist_id = 0u,
        .label = "视频规格解锁|Video Spec Unlock",
        .u.subpage = { &s_vspec_page, fmt_vspec_summary }
    },
    [UI_SD_PB] = {
        .type = S1_UI_TOGGLE, .flags = S1_UI_FLAG_PERSIST, .persist_id = 2u,
        .label = "SD 回放防误重挂修复|SD Playback Remount Fix",
        .u.toggle = { &s_sd_pb_en, on_sd_pb_chg }
    },
    [UI_SD_WIFI] = {
        .type = S1_UI_TOGGLE, .flags = S1_UI_FLAG_PERSIST, .persist_id = 3u,
        .label = "Wi-Fi 保持 UHS-II(实验)|Wi-Fi Keep UHS-II (Exp)",
        .u.toggle = { &s_sd_wifi_en, on_sd_wifi_chg }
    },
    [UI_SD_REFRESH] = {
        .type = S1_UI_ACTION, .flags = 0u, .persist_id = 0u,
        .label = "立即刷新 SD 状态|Refresh SD Status",
        .u.action = { "刷新|REFRESH", act_sd_refresh, 0 }
    },
    [UI_SD_STAT] = {
        .type = S1_UI_INFO, .flags = 0u, .persist_id = 0u,
        .label = "SD B: 卡槽状态|SD B: Slot Status",
        .u.info = { 500u, fmt_sd_status }
    },
    [UI_SD_CNT] = {
        .type = S1_UI_INFO, .flags = 0u, .persist_id = 0u,
        .label = "SD 修复统计|SD Fix Counters",
        .u.info = { 500u, fmt_sd_counters }
    },
    [UI_VID_STAT] = {
        .type = S1_UI_INFO, .flags = 0u, .persist_id = 0u,
        .label = "视频解锁状态|Video Unlimit State",
        .u.info = { 500u, fmt_vid_status }
    },
};

static const S1UiPluginDesc s_unlock_ui_desc = {
    .tab_title        = "UNLOCK",
    .main_items       = s_unlock_items,
    .main_count       = (uint16_t)UI_ITEM_COUNT,
    .float_items      = 0,
    .float_count      = 0u,
    .default_hotkey   = S1_KEY_NONE,
    .default_float_en = 0u,
};

#ifndef S1_HOST_TEST
__attribute__((section(".text.plugin_init")))
#endif
int plugin_init(const S1SdkApi *api) {
    if (!api || api->abi_major != 2u || api->abi_minor < 3u || !api->ui_register_plugin)
        return -1;

    s_api             = api;
    s_hid_bus_mode    = S1_HOOK_INVALID_ID;
    s_next_bus_mode   = 0;
    s_bus_hooked      = 0u;
    s_sd_drv_b        = 0u;
    s_sd_mounted      = 0u;
    s_sd_bus_mode     = 0u;
    s_sd_io_err       = 0u;
    s_sd_was_uhs2     = 0u;
    s_sd_want_refresh = 0u;
    s_sd_polled_once  = 0u;
    s_sd_last_poll_ms = 0u;
    s_sd_poll_tid     = S1_SCHED_INVALID_ID;
    s_cnt_pb_skip     = 0u;
    s_cnt_wifi_skip   = 0u;
    s_vid_applied     = 0u;
    s_vid_status      = (uint8_t)VID_ST_STOCK;
    s_vid_retry_left  = 0u;

    /* Reset defaults before ui_register_plugin() loads S1_UI_FLAG_PERSIST values from KV */
    s_sd_pb_en     = 1;
    s_sd_wifi_en   = 0;
    s_vid_unlim_en = 0;
    vspec_reset_defaults();

    if (api->ui_register_plugin(&s_unlock_ui_desc) < 0)
        return -2;

    /* Register dram_sleep / rollback deinit callback */
    if (api->deinit_register)
        (void)api->deinit_register(unlock_on_deinit, 0);

    /* Install verified %4==0 inline hook on S1_FW_SLOT_SET_BUS_MODE (0x002B3004 -> dfs cmd 0x4E) */
    if (api->hook_inline && hal_rd_u32(S1_FW_SLOT_SET_BUS_MODE) == S1_FP_SLOT_SET_BUS_W0) {
        if (api->hook_inline(S1_FW_SLOT_SET_BUS_MODE, (void *)hook_slot_set_bus_mode,
                             &s_hid_bus_mode, (void **)&s_next_bus_mode) == S1_HOOK_OK)
            s_bus_hooked = 1u;
    }

    /* Install Video Spec Unlock %4==0 hooks & schedule deferred boot restore */
    vspec_init_hooks_and_schedule(api);

    /* Register zero-overhead lazy uiTSK timer (only runs IPC while UNLOCK tab is open!) */
    if (api->sched_add_timer)
        s_sd_poll_tid = api->sched_add_timer(SD_POLL_TICK_MS, sd_poll_timer_cb, 0);

    /* Schedule deferred uiTSK boot jobs (non-blocking!):
     *   1. +400 ms: initial Slot 2 (B:) status query via Linux dfs IPC
     *   2. +150 ms: apply Video Recording Time-Limit Unlock if persisted ON (with retry) */
    if (api->sched_post_deferred) {
        (void)api->sched_post_deferred(400u, sd_boot_refresh_cb, 0);
        if (s_vid_unlim_en) {
            s_vid_retry_left = VID_BOOT_RETRY_MAX;
            (void)api->sched_post_deferred(150u, vid_boot_deferred_cb, 0);
        }
    }

    if (api->log_str) api->log_str("UNLOCK_PLUGIN_OK");
    return 0;
}
