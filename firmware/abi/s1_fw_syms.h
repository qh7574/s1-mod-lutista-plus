/* DC-S1 V2.40 (MC892) Verified Stock Firmware Symbol SSOT.
 *
 * Every address below was statically extracted from decrypted DC-S1 V2.40
 * 03_program.bin (base 0x00130000) and 05_postboot1.bin (base 0x00F50000),
 * and cross-verified via disassembly / eglGetProcAddress / libOpenVG.a offsets.
 */
#ifndef S1_FW_SYMS_H
#define S1_FW_SYMS_H

#include <stdint.h>

/* --- Domain bases --- */
#define S1_DOMAIN_PROG_BASE        0x00130000u
#define S1_DOMAIN_PB1_BASE         0x00F50000u
#define S1_DOMAIN_PB1_MAGIC        0x44414F4Cu /* "LOAD" at 0x00F50000 once DMA completes */
#define S1_DOMAIN_PB3_BASE         0x013F0000u /* 07_postboot3.bin (7.875 MiB, tail free 3.21 MiB) */
#define S1_DOMAIN_PB3_MAGIC        0x44414F4Cu /* "LOAD" at 0x013F0000 once DMA completes */
#define S1_PB3_DATA_VMA_CHECK      0x049E200Cu /* 4th word of 07_postboot3 .data after 0x002F19BC copy */
#define S1_PB3_DATA_VMA_MAGIC      0x80801000u /* Non-zero sentinel proving .data LMA->VMA finished */
#define S1_PB3_CODE_END            0x01890300u /* Strictly before 0x01890304 .text/.rodata end */
#define S1_PB3_HEAP_BASE           0x018B0000u /* Strictly after 0x01890304 .text/.rodata (reclaimed LMA) */
#define S1_PB3_HEAP_SIZE           0x00310000u /* 3.06 MiB contiguous RW RAM */

/* --- Still Photo CDU JPEG Encoder & Still DAG (03_program.bin 100% verified) --- */
#define S1_FW_CDU_JPEG_ENC         0x005E00E0u /* %4==0 4B stmdb: covers all 4 CH0/CH1 callers */
#define S1_SITE_DAG_BUILD_NORMAL   0x0025B18Cu /* %4==0: BL 0x0025A0DC (primary still DAG) */
#define S1_SITE_DAG_BUILD_ALT1     0x0025B158u /* %4==0: BL 0x0025AE40 (alt still DAG 1) */
#define S1_SITE_DAG_BUILD_ALT2     0x0025B178u /* %4==0: BL 0x0025A8FE (alt still DAG 2) */
#define S1_FW_DAG_BUILD_ALT3       0x0025AB40u /* %4==0 4B stmdb: alt still DAG 3 (called at %4==2 0x25B166) */
#define S1_FW_DAG_BUILD_ALT4       0x0025A69Cu /* %4==0 4B stmdb: alt still DAG 4 (called at %4==2 0x25B17E) */
#define S1_DAG_STAGE_STRIDE        0x00000110u /* 272 B per stage on DC-S1 V2.40 (vs 0xE0 on S5) */
#define S1_DAG_OFF_DEP             0x0000000Cu /* stage + 0x0C: dep_mask */
#define S1_DAG_OFF_KIND            0x00000010u /* stage + 0x10: kind (1=Resizer, 4/5=CDU) */
#define S1_DAG_OFF_SRC_DESC        0x000000FCu /* stage + 0xFC: src_desc pointer (desc+0x08=y_addr) */
#define S1_DAG_CFG_IDX_LO          0x000001D8u /* ctx->cfg stage-index slots 0x1D8..0x1F0 (0x1F4=flags!) */
#define S1_DAG_CFG_IDX_HI          0x000001F0u

/* --- Power-Off / dram_sleep LPDDR4 Self-Refresh Teardown (03_program.bin verified) --- */
#define S1_FW_POWER_OFF_DRAM_SLEEP 0x00384BAAu /* Universal power-off / dram_sleep entry (never returns) */
#define S1_SITE_DRAM_SLEEP_PRE     0x00384BC4u /* %4==0 unconditional BL 0x0038730C before core park/SRAM copy */
#define S1_FW_GET_CORE_ID          0x0038730Cu /* Pure 3-insn leaf: mrc MPIDR; and #3; bx lr */

/* --- ThreadX SMP / uITRON Kernel Primitives (03_program.bin 100% verified) --- */
#define S1_VA_TX_CUR_PTR           0x00020040u /* _tx_thread_current_ptr[0..2] */
#define S1_VA_TX_EXEC_PTR          0x0002004Cu /* _tx_thread_execute_ptr[0..2] */
#define S1_VA_RTOS_TICK_MS         0x026E9E58u /* ThreadX _tx_timer_system_clock (1ms, inc @ 0x6C5C9C) */
#define S1_VA_RTOS_MAX_TID         0x026D708Cu /* uITRON max task ID (0 in single-core QEMU) */
#define S1_VA_RTOS_TCB_TBL         0x02A5FBE4u /* void *tcb_tbl[max_tid] indexed [tid - 1] */
#define S1_FW_RTOS_CRE_TSK         0x0021F5B0u /* ER cre_tsk(ID tid, const T_CTSK *pk_ctsk) */
#define S1_FW_RTOS_STA_TSK         0x00299C80u /* ER sta_tsk(ID tid, VP_INT stacd) */
#define S1_FW_RTOS_SET_AFF         0x0032FEB6u /* ER set_tsk_affinity(ID tid, UINT core_mask) */
#define S1_FW_RTOS_DLY_TSK         0x004CBAB4u /* ER dly_tsk(RELTIM ms) */

/* --- VFS 64-bit File I/O & Directory Listing (03_program.bin verified) --- */
#define S1_FW_VFS_OPEN64           0x00554058u
#define S1_FW_VFS_CLOSE64          0x0055420Au
#define S1_FW_VFS_READ64           0x00554218u
#define S1_FW_VFS_WRITE64          0x00554248u
#define S1_FW_VFS_SEEK64           0x00554278u
#define S1_FW_VFS_SIZE64           0x005542FCu
#define S1_FW_FS_PARSE_PATH        0x00558F22u /* int32_t(path, uint32_t *drv, const char **rel) */
#define S1_FW_FS_FILE_EXISTS       0x00558F88u /* int32_t(const char *path) */
#define S1_FW_FS_UNLINK            0x00558FF2u /* int32_t(const char *path) */
#define S1_FW_FS_MKDIR             0x0055901Cu /* int32_t(const char *path) */
#define S1_FW_FS_DIR_EXISTS        0x00559066u /* int32_t(const char *path) */
#define S1_FW_FS_FIND_FIRST        0x0048F460u /* uint32_t(drv, spec20, &hnd, out, &cnt, 0, &extra) -> Linux dfs IPC cmd 26 */
#define S1_FW_FS_FIND_CLOSE        0x0048F54Eu /* uint32_t(hnd, extra) -> Linux dfs IPC cmd 28 */

/* --- RTOS Unified DRAM Allocator (verified from 0x0048F4A2/B4/B8/C0/540) --- */
#define S1_FW_DRAM_ALLOC           0x005E96E0u
#define S1_FW_DRAM_FREE            0x005E979Au
#define S1_FW_DRAM_GET_ADDR        0x005E991Au
#define S1_FW_DRAM_GET_SIZE        0x005E995Au
#define S1_FW_DMA_TO_CPU_VA        0x004CB980u /* uint32_t(uint32_t dma_addr) via 0x00D18358 */

/* --- AVIO 9^3 Hardware Live View 3D-LUT & Photo Style Pipeline (verified) --- */
#define S1_SITE_LV_STYLE_GATE      0x004A4B24u /* %4 == 0: BL 0x004A552E (is_vlog_style) */
#define S1_SITE_LV_LUT_APPLY       0x004A4C00u /* %4 == 0: BL 0x004A4AD2 (lv_lut_apply) */
#define S1_SITE_AVIO_HW_LUT_PUSH   0x0056C558u /* %4 == 0: BL 0x002BEBC0 (sole HW 3D-LUT push in 0x0056C3AE) */
#define S1_SITE_PLAYBACK_ENTER     0x004BC3A4u /* %4 == 0: BL 0x0056596C right before set_disp_mode(2) @ 0x4BC3AA */
#define S1_FW_LV_LUT_APPLY         0x004A4AD2u /* void(slot, lcd_en, hdmi_en) */
#define S1_FW_LV_LUT_UPDATE_ALL    0x004A4B02u /* void(void) */
#define S1_FW_LV_SUPPRESS_FN       0x004C1FC8u /* uint32_t(void): !=0 suppresses AVIO update */
#define S1_FW_AVIO_VA_SET          0x0056C8D8u /* void(output, type, id) */
#define S1_FW_AVIO_HW_LUT_PUSH     0x002BEBC0u /* u32(output, layer, const void *cfg68) */
#define S1_RAM_LV_SLOT_PTRS        0x026CE0FCu /* uint32_t[8]: Slot 1..4 0xBEEF pointers */
#define S1_RAM_LV_FORCE_REPUSH     0x026CE110u /* uint32_t[3]: force_repush[0..2] read by 0x0056C3AE */
#define S1_RAM_LV_DISP_MODE        0x026D1C64u /* uint8_t: 2=Playback/Auto Review */
#define S1_RAM_LV_LCD_TYPE         0x026D1C67u /* uint8_t: [0x026D1C58+15] cached LCD type (0=OFF,1=VLog,2=HLG) */
#define S1_RAM_LV_HDMI_TYPE        0x026D1C69u /* uint8_t: [0x026D1C58+17] cached HDMI type (0=OFF,1=VLog,2=HLG) */
#define S1_RAM_LV_LCD_FORCE        0x026D1CC4u /* uint32_t: 1 forces LCD AVIO push */
#define S1_RAM_LV_HDMI_FORCE       0x026D1CC8u /* uint32_t: 1 forces HDMI AVIO push */
#define S1_RAM_LV_CACHED_TYPE      0x02823474u /* uint32_t[3]: cached_type[0..2] in 0x0056C3AE (0x0282348C-24) */

#define S1_RAM_PHOTO_STYLE         0x029003CEu /* Live camera Photo Style enum byte */
#define S1_FW_SET_PHOTO_STYLE      0x004A5E10u /* void(uint32_t style, uint32_t a1, uint32_t a2) */
#define S1_FW_STYLE_MARK_DIRTY     0x004A728Eu /* void(void): mark Photo Style dirty (paired @ 0x0037030A) */
#define S1_FW_STYLE_ISP_COMMIT     0x004E815Au /* void(void) -> b.w 0x004DF846: commit Gamma/Matrix/ISO to LV ISP */
#define S1_FW_CFG_MARK_DIRTY       0x004BB87Eu /* void(void): set *(0x028E797C+0x4E0)=1 -> 0x4BB7B8/0x57697E pushes 0x29003CE Photo Style to ISP mailbox 0x026FCF40 */
#define S1_FW_IS_STYLE_ALLOWED     0x004A553Eu /* int(uint32_t style) */
#define S1_FW_IS_VLOG_STYLE        0x004A552Eu /* int(uint32_t style) */
#define S1_FW_IS_HLG_STYLE         0x004A59ACu /* int(uint32_t style) */

#define S1_VFS_DISP_CREATE_ALWAYS  1u /* Create or truncate/overwrite */
#define S1_VFS_DISP_OPEN_EXISTING  2u
#define S1_VFS_MODE_READ_ONLY      0u
#define S1_VFS_MODE_WRITE_ONLY     1u
#define S1_VFS_MODE_READ_WRITE     2u /* Verified @ 0x00554058: r8=2 (RDWR), non-truncating with OPEN_EXISTING */

/* --- Crypto (real-hardware verified via BACKUP.S1P!) --- */
#define S1_FW_SHA256_INIT          0x00614CACu
#define S1_FW_SHA256_UPDATE        0x00614D42u
#define S1_FW_SHA256_FINAL         0x00614D96u
#define S1_FW_SHA256_ONESHOT       0x00614DCCu

/* --- RTOS Sync Primitives (verified from PB1 FDL init 0x00F6962E/666) --- */
#define S1_FW_RTOS_WAI_SEM         0x004CBC64u
#define S1_FW_RTOS_SIG_SEM         0x004CBC24u

/* --- Physical Key Pipeline (03_program.bin, %4 == 0 SMP-atomic BL callsites!) --- */
#define S1_SITE_KEY_FILTER_A       0x00403C8Cu /* %4 == 0: BL 0x00403B6E (r0 = key_pkt) */
#define S1_SITE_KEY_FILTER_B       0x004044F4u /* %4 == 0: BL 0x00403B6E (r0 = key_pkt, pre-all-dispatchers!) */
#define S1_SITE_KEY_AUX_A          0x00403D74u /* %4 == 0: BL 0x00400E8A (r0 = key_pkt) */
#define S1_SITE_KEY_POST_B         0x0040450Cu /* %4 == 0: BL 0x00400F02 (r0 = key_pkt) */
#define S1_FW_KEY_FILTER_FN        0x00403B6Eu /* Stock packet filter called at 0x403C8C & 0x4044F4 */
#define S1_FW_KEY_EVENT_TBL        0x00C3AB10u /* Stock key name table */

/* --- Hardware LCD Touch Panel Pipeline (03_program.bin @ 0x005F1642, uiTSK thread!) --- */
#define S1_SITE_TOUCH_MSG_FREE     0x005F1654u /* %4 == 0: BL 0x005D5EA8 (runs right after memcpy -> 0x0291C6E0) */
#define S1_FW_TOUCH_MSG_FREE       0x005D5EA8u /* void(void *msg_buf) RTOS touch msg buffer release */
#define S1_RAM_TOUCH_PKT           0x0291C6E0u /* Active 22-byte S1TouchPkt: x1(0..639), y1(0..479), state1(0/1/2/3) */
#define S1_RAM_TOUCH_STATE         0x026D5A88u /* Stock touch state: +0x0C=down, +0x14=dragging */

/* --- Live Stock UI State RAM (QEMU & real-HW verified) --- */
#define S1_RAM_UI_TICK             0x026D6E2Cu
#define S1_RAM_UI_ROUTE            0x026C6ABCu
#define S1_RAM_UI_SELECTOR         0x026C6A8Cu
#define S1_RAM_UI_MODAL            0x026C6A94u

/* --- Native Menu Entry, OSD Redraw Commit & uiTSK Heartbeat (%4 == 0 BL!) --- */
#define S1_SITE_ONLINE_MANUAL_CALL 0x005CAFD4u /* %4 == 0: BL 0x006550C6 (mode=0, flag=1) */
#define S1_FW_ONLINE_MANUAL_OPEN   0x006550C6u
#define S1_FW_COMMIT_UI            0x0058421Cu /* void(void) OSD dirty/repaint commit (called at 0x5CB43A) */
#define S1_SITE_UI_HEARTBEAT       0x002BD8ACu /* %4 == 0: BL 0x00584530 (UI_DisplayUpdate in uiTSK main loop) */
#define S1_FW_UI_DISPLAY_UPDATE    0x00584530u

/* --- Official EGL 1.4 / DMP API (from eglGetProcAddress table @ 0x00DEF010) --- */
#define S1_FW_EGL_GET_ERROR        0x0038C67Cu
#define S1_FW_EGL_TERMINATE        0x0038CA24u /* %4 == 0! */
#define S1_FW_EGL_QUERY_SURFACE    0x0038DA88u
#define S1_FW_EGL_QUERY_API        0x0038DC8Eu
#define S1_FW_EGL_DESTROY_CONTEXT  0x0038ECF6u
#define S1_FW_EGL_GET_CURRENT_CTX  0x0038F1FEu
#define S1_FW_EGL_GET_CURRENT_SURF 0x0038F25Au
#define S1_FW_EGL_GET_CURRENT_DPY  0x0038F2E4u
#define S1_FW_EGL_SWAP_BUFFERS     0x0038F5E2u

/* Verified %4 == 0 EGL callsites in 05_postboot1.bin */
#define S1_SITE_PB1_EGL_SWAP_MAIN  0x00F6B2DCu /* %4 == 0: BL 0x0038F5E2 */
#define S1_SITE_PB1_EGL_SWAP_ALT   0x00F72698u /* %4 == 0: BL 0x0038F5E2 */
#define S1_SITE_PB1_EGL_DCTX_0     0x00F72504u /* %4 == 0: BL 0x0038ECF6 */
#define S1_SITE_PB1_EGL_DCTX_1     0x00F72548u /* %4 == 0: BL 0x0038ECF6 */

/* --- Official DMP OpenVG 1.1 API (0-byte offset match vs libOpenVG.a!) --- */
#define S1_FW_VG_GET_ERROR         0x0042B7A4u
#define S1_FW_VG_FLUSH             0x0042B7C6u
#define S1_FW_VG_FINISH            0x0042B7EEu
#define S1_FW_VG_LOAD_IDENTITY     0x0042B816u
#define S1_FW_VG_LOAD_MATRIX       0x0042B82Au
#define S1_FW_VG_GET_MATRIX        0x0042B842u
#define S1_FW_VG_TRANSLATE         0x0042B872u
#define S1_FW_VG_SCALE             0x0042B88Eu
#define S1_FW_VG_SETF              0x0042B8DEu
#define S1_FW_VG_SETI              0x0042B8FAu
#define S1_FW_VG_SETFV             0x0042B916u
#define S1_FW_VG_GETF              0x0042B956u
#define S1_FW_VG_GETI              0x0042B974u
#define S1_FW_VG_GETFV             0x0042B9B0u
#define S1_FW_VG_SET_PARAM_I       0x0042BA96u
#define S1_FW_VG_SET_PARAM_FV      0x0042BB40u
#define S1_FW_VG_CLEAR             0x0042C030u
#define S1_FW_VG_DRAW_PATH         0x0042C272u
#define S1_FW_VG_CREATE_PAINT      0x0042C2C8u
#define S1_FW_VG_DESTROY_PAINT     0x0042C2E2u
#define S1_FW_VG_SET_PAINT         0x0042C30Cu
#define S1_FW_VG_GET_PAINT         0x0042C328u
#define S1_FW_VG_DESTROY_IMAGE     0x0042C3C4u
#define S1_FW_VG_DRAW_SUBIMG_DMP   0x0042CC92u
#define S1_FW_VG_DRAW_PATH_DMP     0x0042CDA8u
#define S1_FW_VG_CREATE_STD_IMG    0x0042CEB6u

/* --- Native Official Panasonic Display Viewport Table (05_postboot1.bin) --- */
#define S1_PB1_DISP_MODE_VA        0x04795E14u /* Secondary PB1 display table mode (legacy) */
#define S1_PB1_DISP_TBL_VA         0x04960CB0u /* Secondary disp_tbl[2] (legacy) */
#define S1_FW_GET_DISP_RECT        0x00F6EBCCu /* void(uint32_t out[3]) -> {vp_w, vp_h, scale_f32} */
/* Primary GUI OSD descriptors (0x00F65A10 / 0x00F65D48 / 0x00F66380 / 0x00F6AEAC verified!):
 *   mode 0  (Rear LCD)   : 1600x1200 surf, win 1024x682,  phys_scale_y = 1.0f
 *   mode 1  (EVF 60fps)  : 1600x1200 surf, win 1600x1200, phys_scale_y = 1.0f
 *   mode 12 (EVF 120fps) : 1600x1200 surf, win 1600x600,  phys_scale_y = 0.5f (2x HW vertical stretch!)
 *   mode 6/7..10 (HDMI)  : 1280x720 / 1920x1080 / 2048x1080, phys_scale_y = 1.0f */
#define S1_PB1_GUI_OUT_MODE_VA     0x047952D4u /* Primary GUI active output mode enum (0=LCD, 1=EVF60, 12=EVF120) */
#define S1_PB1_OSD_DESC_VA         0x049363A0u /* Primary OSD desc[2], stride 0x38: +0x0C=psy, +0x18=w, +0x1C=h, +0x2C=surf_rec* */
#define S1_PB1_OSD_DESC_STRIDE     0x00000038u
#define S1_PB1_VG_SCALE_Y_VA       0x04795AD8u /* Live VG phys_scale_y float32 written by 0x00F6AEAC (0x3F000000 = 0.5f) */

/* Live View Display Window Objects (0x003BE0DA / 0x003BE376 / 0x0043B7D4 / 0x0043B7F4 verified!):
 *   - 0x026E0BBC[0] != 0 -> Main (LCD/EVF) DispObj @ 0x02BCB82C
 *   - 0x026E0BBC[1] != 0 -> Secondary (HDMI) DispObj @ 0x02BCB798
 *   - Inside each DispObj: +0x0F u8 valid, +0x10 s16[4] full_rect {x,y,w,h}, +0x18 s16[4] active_rect {x,y,w,h} */
#define S1_VA_DISP_ACTIVE_FLAGS    0x026E0BBCu
#define S1_VA_DISP_OBJ_MAIN        0x02BCB82Cu
#define S1_VA_DISP_OBJ_HDMI        0x02BCB798u
#define S1_DISP_OBJ_OFF_VALID      0x0Fu
#define S1_DISP_OBJ_OFF_FULL       0x10u
#define S1_DISP_OBJ_OFF_ACTIVE     0x18u

/* --- Slot 2 (B:) SD Control via Linux CPU3 dfs IPC (03_program.bin + 30_rootfs1 sdd.ko/dfs) ---
 * On DC-S1 V2.40, *(0x026D176C) == 0 routes BOTH A: (CFexpress nvmd.ko) and B: (SD sdd.ko)
 * through Linux CPU3 dfs over IPC channel 0x12000 (0x0048EBD0); RTOS SDD (0x026E09CC) is unused! */
#define S1_FW_FS_GET_DRV_HANDLE    0x0048F662u /* u32(u32 drv_idx, u32 *out_drv): 0=A:(CFex), 1=B:(SD) */
#define S1_FW_FS_GET_CARD_MODE     0x0048FF2Au /* u32(u32 drv, u8 *out_bus, u32 *out_err) -> dfs cmd 0x4D (0=DS/HS,1=UHS-I,2=UHS-II; err=ctx[0x3F4]) */
#define S1_FW_SLOT_VALIDATE        0x002B18CEu /* u32(void *slot_obj, u32 kind): 1 if mounted slot_obj */
#define S1_FW_SLOT_SET_BUS_MODE    0x002B3004u /* %4==0: u32(void *slot_obj, u32 req_mode) -> dfs cmd 0x4E */
#define S1_FP_SLOT_SET_BUS_W0      0x460CB570u /* push {r4, r5, r6, lr}; mov r4, r1 (2x16-bit reloc-safe) */

/* --- Video Recording Time-Limit Caps (07_postboot3.bin %4==0 32-bit atomic words!) --- */
#define S1_VID_CAP_MAIN_VA         0x013F9B48u /* Inner 600s/900s/1799s clamp in 0x013F9972 */
#define S1_VID_CAP_MAIN_STOCK      0x462CD900u /* bls #0x13f9b4c; mov r4, r5 */
#define S1_VID_CAP_MAIN_PATCH      0xBF00D900u /* bls #0x13f9b4c; nop */
#define S1_VID_CAP_REGION_VA       0x013F78B0u /* Outer region 1799s gate in 0x013F7888 */
#define S1_VID_CAP_REGION_STOCK    0xD1042801u /* cmp r0, #1; bne #0x13f78be */
#define S1_VID_CAP_REGION_PATCH    0xE0042801u /* cmp r0, #1; b   #0x13f78be */
#define S1_VID_CAP_C24_VA          0x013F9A08u /* Inner C in {2,4} 900s clamp in 0x013F9972 */
#define S1_VID_CAP_C24_STOCK       0x4644D900u /* bls #0x13f9a0c; mov r4, r8 */
#define S1_VID_CAP_C24_PATCH       0xBF00D900u /* bls #0x13f9a0c; nop */

/* 3-Word Pure Dual-Sample Movie-Recorder Idle Guard (03_program.bin 100% verified!).
 * Unlike Live-View-only 0x029045B0 / 0x026D1894, all 3 words are strictly 0 in Stock Menu,
 * Live View, Playback, Photo Mode, and Coldboot, and non-zero ONLY during video REC! */
#define S1_RAM_REC_FLAG_A          0x026D96BCu /* 0x003568E6(1,val): 1 @ 0x34875A start, 0 @ 0x348954 stop */
#define S1_RAM_REC_FLAG_B          0x026D96C0u /* 0x003568E6(0,val): 1 @ 0x356910 active, 0 @ stop/abort */
#define S1_RAM_REC_STATE           0x026DC700u /* Movie REC state machine: 0=idle, 1..5=start/rec/stop */

/* --- Video Spec Unlock Pipeline (03_program.bin + 07_postboot3.bin, 100% binary-verified!) --- */
#define S1_FW_REC_MENU_BUILD       0x004170B8u /* %4==0: void(void) Rec Quality menu builder -> 0x026B1390 */
#define S1_FP_REC_MENU_BUILD_W0    0x4FF1E92Du /* stmdb sp!, {r0, r4..fp, lr} (4B reloc-safe) */
#define S1_FW_IS_MIXED_REGION      0x002781A8u /* %4==0: int(void) EEPROM PAL-region check (1=CN/EU/APAC, 0=US/JP) */
#define S1_FP_IS_MIXED_REGION_W0   0x2400B510u /* push {r4, lr}; movs r4, #0 (2x16b reloc-safe) */
#define S1_FW_PB1_SYNC_REC_UI      0x01015480u /* void(void) PB1 Block 1..8 -> 0x0480xxxx Rec UI table sync (uiTSK!) */
#define S1_FP_PB1_SYNC_REC_UI_W0   0x41F0E92Du /* stmdb sp!, {r4, r5, r6, r7, r8, lr} */
#define S1_FW_QID_VALIDATOR_1      0x004E4566u /* int(uint32_t qid): stock QID validator (80 callers) */
#define S1_FW_GET_REC_FILE_FMT     0x004AB0CEu /* uint32_t(uint32_t arg0): 0=AVCHD, 5=MP4, 6=MOV, 8=MP4_HEVC */
#define S1_FW_GET_CUR_QID          0x004ACE76u /* uint16_t(uint32_t arg0): current selected Rec Quality QID */
#define S1_FW_SET_REC_QUALITY      0x0058EEC4u /* void(uint16_t qid): stock Rec Quality setter (top-level uiTSK!) */
#define S1_FP_SET_REC_QUALITY_W0   0x41F0E92Du /* stmdb sp!, {r4, r5, r6, r7, r8, lr} */
#define S1_FW_IS_SPECIAL_VID_MODE  0x004AD4BEu /* int(void): special video mode guard */
#define S1_FW_IS_LIVE_CROPPING     0x004AD112u /* int(uint32_t rec_dial): Live Cropping guard */

/* Writable DRAM QID -> rec_file_fmt jump table inside 0x0058EB28 (index = qid - 2, range 2..221) */
#define S1_JT_QID_TO_FMT_BASE      0x0058EB44u
#define S1_JT_QID_FMT_STOCK_AVCHD  0x00000372u /* -> 0x0058EEB6: return 0 (AVCHD / unmapped default) */
#define S1_JT_QID_FMT_MP4          0x00000374u /* -> 0x0058EEB8: return 5 (MP4) */
#define S1_JT_QID_FMT_MOV          0x00000378u /* -> 0x0058EEBC: return 6 (MOV) */

#define S1_RAM_SYS_FREQ_MODE       0x026D934Cu /* u32: 0=Single(NTSC/PAL), 1=Mixed(47), 2=Cinema 24.00Hz */
#define S1_RAM_PAL_FLAG            0x02904609u /* u8: 1=PAL, 0=NTSC */
#define S1_RAM_HDMI_RAW_FLAG       0x02904685u /* u8: 1=HDMI RAW output active (0x02904609 + 0x7C) */
#define S1_RAM_CROP_MENU_FLAG      0x029041D4u /* u8: 1=APS-C / Pixel-to-Pixel crop menu view */
#define S1_RAM_REC_DIAL_MODE       0x02900380u /* u8: rec dial mode (0x028FF950 + 0xA30) */
#define S1_RAM_LIVE_REC_MENU       0x026B1390u /* Live Rec Quality menu table (96 entries + 0xFFFF before 0x026B1698) */
#define S1_LIVE_REC_MENU_MAX       96u

/* 6 aligned literal-pool QID whitelist pointers (used by 0x4E4566, 0x4E471E, 0x4E47B0, 0x4AD744) */
#define S1_LIT_TPL_NTSC_VA         0x004E4A0Cu /* stock -> 0x00C405F8 (29 QIDs, 58 u16) */
#define S1_LIT_TPL_MIXED_VA        0x004E4A10u /* stock -> 0x00C4066E (47 QIDs, 94 u16) */
#define S1_LIT_TPL_C24_VA          0x004E4A14u /* stock -> 0x00C4072C (9 QIDs,  18 u16) */
#define S1_LIT_TPL_PAL_VA          0x004E4A18u /* stock -> 0x00C40964 (18 QIDs, 36 u16) */
#define S1_LIT_TPL_NTSC2_VA        0x004ADB48u /* stock -> 0x00C405F8 (0x4AD744 single-region guard) */
#define S1_LIT_TPL_PAL2_VA         0x004ADB4Cu /* stock -> 0x00C40964 (0x4AD744 single-region guard) */
#define S1_STOCK_TPL_NTSC          0x00C405F8u
#define S1_STOCK_TPL_MIXED         0x00C4066Eu
#define S1_STOCK_TPL_C24           0x00C4072Cu
#define S1_STOCK_TPL_PAL           0x00C40964u

/* 07_postboot3.bin 400M ALL-I 232 MiB pool_id=7 OOM fix (prevents 424 MiB -> 42.6 MiB pool_id=49 OOM!) */
#define S1_SITE_PB3_ALLI_BPS       0x013F36C4u /* %4==0: BL 0x013F7EF6 inside 0x013F36B8 allocator */
#define S1_FP_PB3_ALLI_BPS_W0      0xFC17F004u /* bl 0x013f7ef6 */
#define S1_VA_PB3_ALLI_THRESH      0x013F3960u /* Literal 400000000u compared at 0x013F36CC */

/* --- 3K Open Gate (2880x1920 3:2 59.94p / 50.00p 10-bit HEVC, repurposes C4K 60p/50p 0x00D8/0x00D9) --- */
#define S1_RAM_CUR_REC_FMT         0x02903A22u /* u8: active Rec File Format (6=MOV) read by 0x004AB0CE */
#define S1_RAM_CUR_MOV_QID         0x02904264u /* u16: active MOV QID read by 0x004ACE76 (0x028FF950+0x4914) */
#define S1_RAM_HDMI_RAW_QID        0x02904686u /* u16: HDMI RAW override QID read by 0x004ACE76 */
#define S1_OG3K_SENSOR_LUT_VA      0x00CDB180u /* u32[w2] -> sensor mode (0x2B/0x2C -> 0x12 -> 0x07) */
#define S1_OG3K_TG_MODE07_BASE     0x00CE36A8u /* Stock 2x2 binned full-sensor mode 0x07 TG struct */
#define S1_OG3K_TG_TBL_FPS_VA      0x00CE8AD0u /* u32: mode 0x07 TG_TBL fps_x100 (5994 <-> 5000) */
#define S1_OG3K_PB1_T4_60P_VA      0x011BB29Cu /* UTF-16LE: "4096x2160,60p,420/10bit" <-> "2880x1920,60p,420/10bit" */
#define S1_OG3K_PB1_T4_50P_VA      0x011BB35Au /* UTF-16LE: "4096x2160,50p,420/10bit" <-> "2880x1920,50p,420/10bit" */
#define S1_OG3K_PB1_DTL_60P_VA     0x011BAFF0u /* UTF-16LE: "4096x2160,60p" <-> "2880x1920,60p" */
#define S1_OG3K_PB1_DTL_50P_VA     0x011BB044u /* UTF-16LE: "4096x2160,50p" <-> "2880x1920,50p" */
/* 07_postboot3.bin ARM32 StcRcpManager::getResolution(UW&, UW&) const C4K branch (4096x2160 -> 2880x1920) */
#define S1_OG3K_PB3_VCL_C4K_VA     0x01699348u /* %4==0 ARM32: mov r3, #4096; str r3, [r5]; mov r3, #2160; str r3, [r4]; pop {r4..r6,pc} */
#define S1_OG3K_PB3_VCL_STOCK_W0   0xE3A03A01u /* mov r3, #4096 */
#define S1_OG3K_PB3_VCL_STOCK_W2   0xE3A03E87u /* mov r3, #2160 @ 0x01699350 */

/* 07_postboot3.bin Still EXIF/TIFF Dynamic IFD0 Table Engine (JPEG + RW2):
 *   - 0x01428770 (%4==0 BL 0x01428638): JPEG APP1/EXIF IFD0 serializer (plan+0x1C=0x049E56B8, +0x20=19)
 *   - 0x01428924 (%4==0 BL 0x0142856A): RW2 TIFF/EXIF IFD0 serializer  (plan+0x1C=0x049E5C28, +0x20=16)
 *   - Both dynamically compute IFD0 entry count, data offsets, ExifIFD/MakerNote/XMP/JpgFromRaw offsets,
 *     and RW2 512-byte sector padding directly from the 16-byte tag descriptor table! */
#define S1_SITE_PB3_EXIF_JPG_BL    0x01428770u /* %4==0: BL 0x01428638 inside 0x0142874E */
#define S1_FP_PB3_EXIF_JPG_W0      0xFF62F7FFu /* f7ff ff62 = bl 0x01428638 */
#define S1_SITE_PB3_EXIF_RW2_BL    0x01428924u /* %4==0: BL 0x0142856A inside 0x01428918 */
#define S1_FP_PB3_EXIF_RW2_W0      0xFE21F7FFu /* f7ff fe21 = bl 0x0142856a */
#define S1_VA_PB3_JPG_IFD0_TBL     0x049E56B8u /* 19 x 16B IFD0 tag table in PB3 .data (starts 0x010F) */
#define S1_VA_PB3_RW2_IFD0_TBL     0x049E5C28u /* 16 x 16B IFD0 tag table in PB3 .data (starts 0x0103) */
#define S1_PB3_JPG_IFD0_COUNT      19u
#define S1_PB3_RW2_IFD0_COUNT      16u

/* --- Power-Off Mechanical Shutter Curtain Protection (TOOLS.S1P, 03_program.bin 100% verified!) --- */
#define S1_SITE_POFF_S4_BL         0x004BCB20u /* %4==0: State 4 normal power-off BL 0x0055B24C (pre-EEPROM/dram_sleep) */
#define S1_SITE_POFF_S6_BL         0x004BCF50u /* %4==0: State 6 fast power-off BL 0x0056517E */
#define S1_VA_POFF_STATE_BASE      0x026D21FCu /* Power-Off FSM state struct */
#define S1_VA_POFF_REASON_U32      0x026D2238u /* +0x3C: 0x01=Switch, 0x02=AutoOff, 0x04=LowBatt, 0x08=OH, 0x10=Emerg, 0x40=ForcedS6 */
#define S1_VA_LOW_BATT_FLAG_U32    0x026CE720u /* Returned by 0x002ED34E: !=0 means low-voltage shutdown active */
#define S1_VA_BATT_ADC_U16         0x00159200u /* 10-bit SAR ADC (0..1023) body battery */
#define S1_VA_AC_DC_ADC_U16        0x00159218u /* 10-bit SAR ADC (>963 => AC/DC coupler present) */
#define S1_VA_GRIP_BATT_ADC_U16    0x0015922Cu /* 10-bit SAR ADC (0..1023) grip battery */

/* --- Stock Camera ISO Getter / Setter (03_program.bin 100% verified!) ---
 * ISO code table (0x00308828 TBB & 0x00C403xx):
 *   0=AUTO, 1=i.ISO, 5=100, 8=200, 11=400, 13=640, 14=800, 17=1600, 20=3200, 21=4000 */
#define S1_RAM_ISO_CODE            0x02903A16u /* u8: active camera ISO code (0x02903950 + 0xC6) */
#define S1_RAM_ISO_DB_MODE         0x0290092Eu /* u8: 0=ISO mode, 1=Movie dB Gain mode (0x028FF950 + 0xFDE) */
#define S1_FW_IS_DB_MODE           0x004B092Cu /* int(void): returns 1 if dB Gain mode, 0 if ISO mode */
#define S1_FW_SET_ISO              0x004F5588u /* void(uint32_t iso_code): stock ISO setter (16 callers) */
#define S1_FP_SET_ISO_HW0          0x2100u     /* movs r1, #0 @ 0x004F5588 */
#define S1_FP_SET_ISO_HW1          0xE7B2u     /* b.n 0x4f54f2 @ 0x004F558A */

#define S1_VA_EEP_MSHUT_T1_U16     0x001BAE64u /* eep_fix t1_us (stock = 512 us) */
#define S1_VA_EEP_MSHUT_DT_U16     0x001BAE66u /* eep_fix dt_us (stock = 768 us) */
#define S1_VA_EEP_MSHUT_SIM_U16    0x001BAE78u /* eep_fix dummy/sim flag (0 = real HW active) */
#define S1_VA_EEP_MSHUT_FLAGS_U16  0x001BAE7Cu /* eep_fix HW polarity flags (bits 0&1 must be 1) */
#define S1_VA_EEP_MSHUT_T2_OFF_S16 0x0019A002u /* eep_live signed int16_t curtain timing offset (verified @ 0x002D6044) */

#define S1_VA_MSHUT_STATE_BASE     0x026E0E38u /* MSHUT high-level state (+0x04 invalid, +0x18 err, +0x38 ctx, +0x3C disabled) */
#define S1_VA_MSHUT_INVALID_U32    0x026E0E3Cu
#define S1_VA_MSHUT_ERR_U32        0x026E0E50u
#define S1_VA_MSHUT_CTX_U32        0x026E0E70u
#define S1_VA_MSHUT_DISABLED_U32   0x026E0E74u
#define S1_VA_MSHUT_DRV_BASE       0x026E0F30u /* MSHUT HW driver state (+0x0C u32 fault_lockout) */
#define S1_VA_MSHUT_LOCKOUT_U32    0x026E0F3Cu
#define S1_VA_MSHUT_EV_TYPE_U32    0x02BF516Cu /* Shared event buffer (+0x00 type, +0x08 u16 err) */
#define S1_VA_MSHUT_EV_ERR_U16     0x02BF5174u
#define S1_VA_MSHUT_SLOTS_BASE     0x02BF5184u /* 8 x 16B worker queue slots { fn, active, arg, ctx } */

#define S1_FW_MSHUT_INVALID_GET    0x002C2036u /* u32(void): returns *(u32*)0x026E0E3C */
#define S1_FW_MSHUT_EMIT           0x002C20DAu /* void(type, cb, err): stores to 0x02BF516C, NULL-checks cb */
#define S1_FW_MSHUT_STAGE1         0x002C2108u /* void(const S1MshutStage1Arg *arg) — 20B struct! */
#define S1_FW_MSHUT_STAGE2         0x002C21CAu /* void(const S1MshutStage2Arg *arg) — 32B struct! */
#define S1_FW_MSHUT_W2_THUMB       0x002D71E1u /* Stage 1 Worker 2 (motor coast + ev=1, Thumb bit) */
#define S1_FW_MSHUT_W3_THUMB       0x002D72C1u /* Stage 1 Worker 3 (ev=3 + exit when skip_bounce=1, Thumb bit) */
#define S1_FW_MSHUT_MOTOR_V        0x002D6EB0u /* void(u32 mode): 0=OFF */
#define S1_FW_MSHUT_MG_ALL_OFF     0x002D7AD2u /* void(void): all coils OFF (lockout-checked) */
#define S1_FW_MSHUT_EMERG_STOP     0x002D7AE4u /* void(void): MG_ALL_OFF + EMERG_LEAF + lockout=1 */
#define S1_FW_MSHUT_MOTOR_OFF      0x002D7AFCu /* void(void): motor coast */
#define S1_FW_MSHUT_PI_OFF         0x002D7BE6u /* void(void): photo-interrupter OFF */
#define S1_FW_MSHUT_PI_ON          0x002D7C34u /* void(void): photo-interrupter ON */
#define S1_FW_MSHUT_IS_OPEN        0x002D8BFAu /* u32(void): 1 if SW0==0 && SW1==0 && SW2==0 (OPEN/cocked), 0 if closed */
#define S1_FW_MSHUT_MOTORV_LO_A    0x002D8C38u /* Lockout-independent MotorV GPIO A OFF */
#define S1_FW_MSHUT_MOTORV_LO_B    0x002D8C4Au /* Lockout-independent MotorV GPIO B OFF */
#define S1_FW_MSHUT_SW0            0x002D8C6Cu /* u32(void): photo-interrupter SW0 */
#define S1_FW_MSHUT_SW1            0x002D8C7Cu /* u32(void): photo-interrupter SW1 */
#define S1_FW_MSHUT_SW2            0x002D8C8Cu /* u32(void): photo-interrupter SW2 */
#define S1_FW_MSHUT_MOTOR_HW       0x002D8D04u /* void(u32 mode): lockout-independent Motor HW (2=coast) */
#define S1_FW_MSHUT_EMERG_LEAF     0x002D8DD6u /* void(void): lockout-independent timer4/motor5/IRQ/PI/rail OFF */
#define S1_FW_MSHUT_MG_HW          0x002D8E0Eu /* void(u32 ch, u32 en): lockout-independent MG HW (2,0=all OFF) */

/* --- IBIS (BIS) 3-Axis Closed-Loop Sensor Positioning (03_program.bin 100% verified!) --- */
#define S1_SITE_BIS_TICK_BL        0x002F04C4u /* %4==0: BL 0x002F303E inside periodic BIS task 0x002F0418 */
#define S1_VA_BIS_STATE_BASE       0x0283F660u /* BIS runtime state struct */
#define S1_VA_BIS_EXP_FLAGS_U16    0x0283F68Cu /* +0x2C: bit 0 == 1 while still exposure is active (0x002F1518) */
#define S1_VA_BIS_DSP_CTX_BASE     0x026CE9D0u /* BIS DSP handle (+0x58 = ptr to live DSP target RAM) */
#define S1_VA_BIS_DSP_RAM_PTR      0x026CEA28u /* *(u32*)0x026CEA28 -> dsp_ram (+0x30=mode, +0x4A/4C/4E=Hall targets) */
#define S1_FW_BIS_SET_MODE         0x004C5B82u /* void(u32 mode): 1=Hall target hold, 3=Gyro stabilization */
#define S1_FW_BIS_SET_POS_0P1UM    0x004C5B98u /* void(s32 x_0p1um, s32 y_0p1um, s32 roll_mdeg): closed-loop 3-axis target */

/* --- Trap Focus: Drive Dial, Effective MF, MF/AF Box, Bulb, MF Assist & AVIO Live View (03_program.bin verified!) --- */
#define S1_FW_INJECT_KEY_B0        0x00404470u /* void(u32 b0_mask, u32 action): native uiTSK key/shutter inject (0=PRESS, 1=REP, 2=REL) */
#define S1_VA_LAST_HW_PKT_B0       0x028E8F74u /* Last HW key pkt[0] held bitmask (0x00403DF6: 0x100=HALF, 0x200=FULL) */
#define S1_VA_SHUTTER_STATE_U32    0x026D203Cu /* [0x026D1FF4+0x48] live shutter state (0x00400F52: 0x100=HALF, 0x200=FULL) */
#define S1_VA_HW_PKT_MIRROR        0x028E8FC8u /* Last HW switch pkt (+0x30 bits 7:4 = drive dial: 2=Single, 0=Burst1, 7=Burst2) */
#define S1_VA_AF_STATUS_BASE       0x02906DC8u /* +0x05 u8 effective focus mode (0x0059B844/0x0059B998: 3=MF, 4=AFS, 5=AFC, 6=AFF); +0x09 u8 logical drive */
#define S1_AF_OFF_FOCUS_MODE_U8    0x00000005u /*   +0x05: 3=Effective MF (body lever / lens switch / manual lens), 4=AFS, 5=AFC, 6=AFF */
#define S1_AF_OFF_LOG_DRIVE_U8     0x00000009u /*   +0x09: 0=Single, 1=Burst1, 11=Burst2; 2/3/5/9/10=other */
#define S1_VA_CAM_STATE_BASE       0x028FF950u /* Core live camera state struct: */
#define S1_CAM_OFF_REC_MODE_U8     0x00000A30u /*   +0xA30: rec mode (39/52/73 = creative movie/S&Q, 0x004C028E) */
#define S1_CAM_OFF_AF_MODE_U8      0x00000A6Eu /*   +0xA6E: AF area mode */
#define S1_CAM_OFF_BULB_A_U8       0x00000A88u /*   +0xA88/+0xA89: Bulb active when +0xA89==1 && +0xA88==0 (0x004958C4) */
#define S1_CAM_OFF_BULB_B_U8       0x00000A89u
#define S1_CAM_OFF_MF_ASSIST_A_U8  0x00000B60u /*   +0xB60/+0xB7B: MF Assist / magnified zoom active != 0 (0x0049EC4A) */
#define S1_CAM_OFF_MF_ASSIST_B_U8  0x00000B7Bu
#define S1_CAM_OFF_AF_BOX_SEL_U8   0x00000DC6u /*   +0xDC6: 1=use 0x02904212 box, 0=use 1-Area/MF box (PB1 0xF51E4A) */
#define S1_CAM_OFF_MF_BOX_U16      0x00000EEAu /*   +0xEEA..+0xEF0: u16[4] MF focus box (cx, cy, w, h) in 320x240 (0x004A1B16 / 0x00576D46) */
#define S1_CAM_OFF_AF_1AREA_U16    0x00000EF8u /*   +0xEF8..+0xEFE: u16[4] AF 1-Area box (cx, cy, w, h) in 320x240 (0x004A1C84 / 0x00576D2E) */
#define S1_VA_AF_BOX_320_U16       0x02904212u /* u16[4]: active AF/OSD focus box (cx, cy, w, h) in 320x240 (0x004A1ECA / 0x00576D0E) */
#define S1_VA_MF_OFFCENTER_U8      0x02904D67u /* u8: MF focus box off-center flag (0x004B2D64: 0=centered at 160x120!) */

/* AVIO Multi-Channel Live View Planes (0x00484664 / 0x004854D8 / 0x00487E02 / 0x0048836E verified!):
 *   Channel 0 (LCD/MONL): mmio20=0x7C050C00 (V0:+0x00, V1:+0x60, P1:+0x220), mmio24=0x7C050800 (P0:+0x00)
 *   Channel 1 (EVF/MON2): mmio20=0x7C052C00, mmio24=0x7C052800
 *   Channel 2 (HDMI)    : mmio20=0x7C058C00, mmio24=0x7C058800
 *   Channel 3 (Aux)     : mmio20=0x7C054C00, mmio24=0x7C054800
 *   RAM shadow mirrors  : 0x02C30D7C + ch * 0x2190 (V0:+0x38/+0x40/+0x44, V1:+0x98/+0xA0, P0:+0x830/+0x850/+0x854, P1:+0x258/+0x278/+0x27C) */
#define S1_MMIO_AVIO_CH0_M20       0x7C050C00u
#define S1_MMIO_AVIO_CH0_M24       0x7C050800u
#define S1_MMIO_AVIO_CH1_M20       0x7C052C00u
#define S1_MMIO_AVIO_CH1_M24       0x7C052800u
#define S1_MMIO_AVIO_CH2_M20       0x7C058C00u
#define S1_MMIO_AVIO_CH2_M24       0x7C058800u
#define S1_MMIO_AVIO_CH3_M20       0x7C054C00u
#define S1_MMIO_AVIO_CH3_M24       0x7C054800u
#define S1_VA_AVIO_CH0_BASE        0x02C30D7Cu
#define S1_VA_AVIO_CH_STRIDE       0x00002190u

/* Monitor Live View Frame Master Descriptor (0x0034000E -> 0x02894B5C, copied @ 0x00645722 -> 0x03EB0FD0):
 *   +0x2C u32 yc_fmt (0=420,1=422), +0x30 u32 bit_size (8/10), +0x34 u32 is_cmp (0=NOCMP,1=CMP)
 *   +0x74..+0x84: Stream A (\M_YC_): w, h, stride(<<7 8x8-blk), y_dma, uv_dma
 *   +0xA0..+0xB0: Stream B: w, h, stride, y_dma, uv_dma
 *   +0x130..+0x144: Stream C: en, w, h, stride(<<6 linear), y_dma, uv_dma
 *   +0x188..+0x194: Stream L4 (200 KiB 12-frame ring @ 0x028953D8, 0x0056AB3A: 64px/64B = 8-bit linear 432x288, S640)
 *   +0x1A0..+0x1AC: Stream L5 (1.25 MiB 12-frame ring @ 0x028953A8, 0x0056AB14: 48px/64B = 10-bit 3px/4B 864x576, S1152) */
#define S1_VA_LV_FRAME_DESC        0x03EB0FD0u /* Live 504B copy at 0x03EB0D48 + 0x288 (0x00645722) */
#define S1_VA_LV_FRAME_SRC         0x02894B5Cu /* Producer 504B struct filled by 0x0034000E */
#define S1_VA_ISP_L5_CFG           0x02C3A120u /* ISP L5 cfg (0x0056AC00): +0 u32 en, +4 u16 w, +6 u16 h */
#define S1_VA_ISP_L4_CFG           0x02C3A134u /* ISP L4 cfg (0x0056AC24): +0 u32 en, +4 u16 w, +6 u16 h */

/* --- Native Official Panasonic FDL Vector Font Engine (05_postboot1.bin) --- */
#define S1_FDL_ENGINE_PTR_VA       0x04795260u /* FDL engine handle */
#define S1_FDL_CTX8_PTR_VA         0x04795264u /* Mode-0 / alt FDL ctx */
#define S1_FDL_CTX_PTR_VA          0x04795268u /* Active Mode-1 FDL font context */
#define S1_FDL_BANK_ID_VA          0x0479526Cu /* Active bank ID (0=EN/Base, 1=JA, 2=SC) */
#define S1_FDL_SEM_ID_VA           0x00C73E8Cu /* RTOS semaphore ID */
#define S1_FDL_BASE_FONT_VA        0x010B617Cu /* Embedded Base FDL font (0x0005AB81 B) */
#define S1_FDL_BASE_FONT_SIZE      0x0005AB81u
#define S1_FDL_SC_FONT_SIZE        0x000FDAE4u

#define S1_FW_TEXT_CREATE_LEFT     0x00F737ACu /* r2=0: Left-top aligned UTF-8 FDL path */
#define S1_FW_TEXT_CREATE_CENTER   0x00F737B0u /* r2=1: Center-aligned UTF-8 FDL path */
#define S1_FW_TEXT_RELEASE_PATH    0x00F737B4u
#define S1_FW_TEXT_DRAW_PATH       0x00F737E6u
#define S1_FW_TEXT_DRAW_AT         0x00F738D8u
#define S1_FW_FDL_CLOSE_FONT       0x00F7E36Eu

/* --- Native Stock OSD UTF-16LE String Table (05_postboot1.bin @ 0x01032B40 / 0x01032B0E) ---
 * Both GetOsdString(0x01032B40) and GetOsdChar(0x01032B0E) natively return any table entry
 * < 0x0F000000 as a direct const uint16_t * CPU pointer (8,971 stock strings use this path!). */
#define S1_OSD_CUR_LANG_VA         0x0480CD58u /* uint8_t: 0..28 (1=EN, 6=ZH-SC, 7=ZH-TC) */
#define S1_OSD_STR_READY_VA        0x0480CD5Cu /* uint32_t: non-zero once 0x05B38800 loaded */
#define S1_OSD_STR_TBL_PTRS_VA     0x01152EECu /* uint32_t[29]: all point to 0x05B38800 */
#define S1_OSD_STR_TBL_RAM_VA      0x05B38800u /* Active language 12358-entry (0x3046) ptr table */
#define S1_OSD_LANG_COUNT          29u
#define S1_OSD_LANG_ZH_SC          6u
#define S1_OSD_LANG_ZH_TC          7u
#define S1_OSD_STR_ID_MANUAL_TITLE 0x084Fu     /* "在线使用手册" / "線上手冊" / "Online Manual" */
#define S1_OSD_STR_ID_MANUAL_DESC  0x0850u     /* Setup menu description for Online Manual */

#endif /* S1_FW_SYMS_H */
