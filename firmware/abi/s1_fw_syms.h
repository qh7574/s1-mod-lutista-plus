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

/* --- VFS 64-bit File I/O (real-hardware verified via BACKUP.S1P!) --- */
#define S1_FW_VFS_OPEN64           0x00554058u
#define S1_FW_VFS_CLOSE64          0x0055420Au
#define S1_FW_VFS_READ64           0x00554218u
#define S1_FW_VFS_WRITE64          0x00554248u

#define S1_VFS_DISP_CREATE_ALWAYS  1u /* Create or truncate/overwrite */
#define S1_VFS_DISP_OPEN_EXISTING  2u
#define S1_VFS_MODE_READ_ONLY      0u
#define S1_VFS_MODE_WRITE_ONLY     1u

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

/* --- Live Stock UI State RAM (QEMU & real-HW verified) --- */
#define S1_RAM_UI_TICK             0x026D6E2Cu
#define S1_RAM_UI_ROUTE            0x026C6ABCu
#define S1_RAM_UI_SELECTOR         0x026C6A8Cu
#define S1_RAM_UI_MODAL            0x026C6A94u

/* --- Native Menu Entry & OSD Redraw Commit (%4 == 0 BL!) --- */
#define S1_SITE_ONLINE_MANUAL_CALL 0x005CAFD4u /* %4 == 0: BL 0x006550C6 (mode=0, flag=1) */
#define S1_FW_ONLINE_MANUAL_OPEN   0x006550C6u
#define S1_FW_COMMIT_UI            0x0058421Cu /* void(void) OSD dirty/repaint commit (called at 0x5CB43A) */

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

/* --- Native Official Panasonic Display Viewport Table (05_postboot1.bin @ 0x00F6E700/0x00F6EBCC) --- */
#define S1_PB1_DISP_MODE_VA        0x04795E14u /* Active display mode: 0=LCD (1024x682), 1=EVF (1600x1200) */
#define S1_PB1_DISP_TBL_VA         0x04960CB0u /* disp_tbl[2], 20B/entry: +0=id, +4=vp_w, +8=vp_h, +12=scale_f32 */
#define S1_FW_GET_DISP_RECT        0x00F6EBCCu /* void(uint32_t out[3]) -> {vp_w, vp_h, scale_f32} */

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

#endif /* S1_FW_SYMS_H */
