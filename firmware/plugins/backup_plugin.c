/* BACKUP.S1P (Slot 4 @ 0x00E90000): 512 KiB Factory EEPROM/Calibration Backup Plugin.
 *
 * Preserves 100% of our real-hardware verified S1_BAK.BIN (524,352 B, S1BK v2)
 * streaming snapshot & non-destructive guard, and registers a BACKUP Tab on SDK v2.1.
 */
#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"

#define S1_BAK_MAGIC      0x4B423153u /* "S1BK" */
#define S1_CAL_FULL_VA    0x00150000u
#define S1_CAL_FULL_SIZE  0x00080000u
#define S1_BAK_CHUNK_SIZE 0x00008000u

typedef int32_t (*fw_vfs_write64_fn)(void *, const void *, uint32_t);
typedef void    (*fw_sha256_init_fn)(void *);
typedef void    (*fw_sha256_upd_fn)(void *, const void *, uint32_t);
typedef int32_t (*fw_sha256_fin_fn)(void *, uint8_t[32]);

#define FW_VFS_WRITE64 ((fw_vfs_write64_fn)(uintptr_t)(S1_FW_VFS_WRITE64 | 1u))
#define FW_SHA256_INIT ((fw_sha256_init_fn)(uintptr_t)(S1_FW_SHA256_INIT | 1u))
#define FW_SHA256_UPD  ((fw_sha256_upd_fn)(uintptr_t)(S1_FW_SHA256_UPDATE | 1u))
#define FW_SHA256_FIN  ((fw_sha256_fin_fn)(uintptr_t)(S1_FW_SHA256_FINAL | 1u))

typedef struct __attribute__((packed)) S1BackupFooter {
    uint32_t magic;
    uint16_t version;
    uint16_t ecdsa_insn;
    uint16_t menu_ver_insn;
    uint16_t ver_check_insn;
    uint16_t gate_hw0;
    uint16_t gate_hw1;
    uint32_t cal_va;
    uint32_t cal_size;
    uint32_t payload_crc32;
    uint32_t boot_env_crc32;
    uint8_t  payload_sha256[32];
} S1BackupFooter;

_Static_assert(sizeof(S1BackupFooter) == 64u, "S1BackupFooter must be 64 bytes");

static uint8_t s_chunk[S1_BAK_CHUNK_SIZE] __attribute__((aligned(64)));
static const S1SdkApi *g_api = 0;
static int32_t g_bak_status = 0; /* 0=not run, 1=created, 2=exists, -1=err */

static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, uint32_t len) {
    for (uint32_t i = 0u; i < len; ++i) {
        crc ^= buf[i];
        for (uint32_t b = 0u; b < 8u; ++b)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}

static int write_exact(const S1SdkApi *api, void *handle, uint8_t *io_buf, uint8_t is_uc,
                       const uint8_t *src, uint32_t len) {
    const uint8_t *dma_buf = src;
    if (is_uc && io_buf) {
        for (uint32_t i = 0u; i < len; ++i) io_buf[i] = src[i];
        dma_buf = io_buf;
    } else {
        api->dcache_clean((uint32_t)(uintptr_t)dma_buf, len);
    }
#if defined(__arm__)
    __asm__ volatile("dsb sy" ::: "memory");
#endif
    uint32_t done = 0u;
    while (done < len) {
        int32_t w = FW_VFS_WRITE64(handle, dma_buf + done, len - done);
        if (w <= 0) return -1;
        done += (uint32_t)w;
    }
    return 0;
}

__attribute__((noinline))
static uint8_t *alloc_backup_uc_buf(uint32_t *out_hnd) {
    *out_hnd = 0xFFFFFFFFu;
    typedef uint32_t (*fw_dram_alloc_fn)(uint32_t size, uint32_t tag, uint32_t flags);
    typedef void     (*fw_dram_free_fn)(uint32_t hnd);
    typedef uint32_t (*fw_dram_get_addr_fn)(uint32_t hnd);
    typedef uint32_t (*fw_dram_get_size_fn)(uint32_t hnd);
    typedef uint32_t (*fw_dma_to_va_fn)(uint32_t dma_addr);
    fw_dram_alloc_fn    fn_alloc = (fw_dram_alloc_fn)(uintptr_t)(S1_FW_DRAM_ALLOC | 1u);
    fw_dram_free_fn     fn_free  = (fw_dram_free_fn)(uintptr_t)(S1_FW_DRAM_FREE | 1u);
    fw_dram_get_addr_fn fn_addr  = (fw_dram_get_addr_fn)(uintptr_t)(S1_FW_DRAM_GET_ADDR | 1u);
    fw_dram_get_size_fn fn_size  = (fw_dram_get_size_fn)(uintptr_t)(S1_FW_DRAM_GET_SIZE | 1u);
    fw_dma_to_va_fn     fn_tova  = (fw_dma_to_va_fn)(uintptr_t)(S1_FW_DMA_TO_CPU_VA | 1u);

    uint32_t h = fn_alloc(S1_BAK_CHUNK_SIZE, 1u, 0x0800u);
    if (h < 0xFFFF0000u) {
        uint32_t dma = fn_addr(h);
        uint32_t va  = fn_tova(dma);
        uint32_t sz  = fn_size(h);
        if (((va >= 0x16100000u && va < 0x70000000u) ||
             (va >= 0x82000000u && va < 0xF0000000u)) &&
            sz >= S1_BAK_CHUNK_SIZE && (va & 63u) == 0u) {
            *out_hnd = h;
            return (uint8_t *)(uintptr_t)va;
        }
        fn_free(h);
    }
    return 0;
}

static int run_backup(const S1SdkApi *api) {
    char path[16];
    uint8_t d = api->boot_env->drive_idx;
    path[0] = (d == 1u) ? 'B' : ((d == 2u) ? 'C' : 'A');
    path[1] = ':'; path[2] = '\\';
    const char *fn = "S1_BAK.BIN";
    uint32_t p = 3u;
    while (*fn) path[p++] = *fn++;
    path[p] = '\0';

    uint32_t handle[8];
    if (api->vfs_open64(handle, path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) == 0) {
        api->vfs_close64(handle);
        api->log_str("BAK_EXISTS");
        g_bak_status = 2;
        return 0;
    }
    if (api->vfs_open64(handle, path, S1_VFS_DISP_CREATE_ALWAYS, S1_VFS_MODE_WRITE_ONLY) != 0) {
        api->log_str("BAK_OPEN_FAIL");
        g_bak_status = -1;
        return -2;
    }

    uint32_t uc_hnd = 0xFFFFFFFFu;
    uint8_t *uc_buf = alloc_backup_uc_buf(&uc_hnd);
    uint8_t  is_uc  = uc_buf ? 1u : 0u;

    uint32_t sha_ctx[28];
    FW_SHA256_INIT(sha_ctx);
    uint32_t crc = 0xFFFFFFFFu;
    const volatile uint8_t *cal = (const volatile uint8_t *)(uintptr_t)S1_CAL_FULL_VA;
    int ok = 1;
    for (uint32_t off = 0u; off < S1_CAL_FULL_SIZE; off += S1_BAK_CHUNK_SIZE) {
        for (uint32_t i = 0u; i < S1_BAK_CHUNK_SIZE; ++i) s_chunk[i] = cal[off + i];
        crc = crc32_update(crc, s_chunk, S1_BAK_CHUNK_SIZE);
        FW_SHA256_UPD(sha_ctx, s_chunk, S1_BAK_CHUNK_SIZE);
        if (write_exact(api, handle, uc_buf, is_uc, s_chunk, S1_BAK_CHUNK_SIZE) != 0) { ok = 0; break; }
    }

    if (ok) {
        S1BackupFooter ftr;
        ftr.magic          = S1_BAK_MAGIC;
        ftr.version        = 2u;
        ftr.ecdsa_insn     = *(const volatile uint16_t *)(uintptr_t)0x005916BEu;
        ftr.menu_ver_insn  = *(const volatile uint16_t *)(uintptr_t)0x0021D2F4u;
        ftr.ver_check_insn = *(const volatile uint16_t *)(uintptr_t)0x003BD932u;
        ftr.gate_hw0       = *(const volatile uint16_t *)(uintptr_t)0x005918E4u;
        ftr.gate_hw1       = *(const volatile uint16_t *)(uintptr_t)0x005918E6u;
        ftr.cal_va         = S1_CAL_FULL_VA;
        ftr.cal_size       = S1_CAL_FULL_SIZE;
        ftr.payload_crc32  = crc ^ 0xFFFFFFFFu;
        ftr.boot_env_crc32 = api->crc32((const uint8_t *)(uintptr_t)S1_BOOT_ENV_VA, sizeof(S1BootstrapEnv));
        FW_SHA256_FIN(sha_ctx, ftr.payload_sha256);

        const uint8_t *fp = (const uint8_t *)&ftr;
        for (uint32_t i = 0u; i < sizeof(ftr); ++i) s_chunk[i] = fp[i];
        if (write_exact(api, handle, uc_buf, is_uc, s_chunk, (uint32_t)sizeof(ftr)) != 0) ok = 0;
    }

    if (uc_hnd < 0xFFFF0000u) {
        typedef void (*fw_dram_free_fn)(uint32_t hnd);
        ((fw_dram_free_fn)(uintptr_t)(S1_FW_DRAM_FREE | 1u))(uc_hnd);
    }

    api->vfs_close64(handle);
    if (!ok) { api->log_str("BAK_WRITE_FAIL"); g_bak_status = -1; return -3; }
    api->log_str("BAK_OK");
    g_bak_status = 1;
    return 0;
}

static void fmt_bak_status(char *buf, uint32_t cap) {
    const char *s = (g_bak_status == 1) ? "已导出 S1_BAK.BIN|Exported S1_BAK.BIN" :
                    (g_bak_status == 2) ? "卡内已存在|Already Exists" : "待机|Idle";
    uint32_t i = 0u;
    while (s[i] && i + 1u < cap) { buf[i] = s[i]; i++; }
    if (cap) buf[i] = '\0';
}

static void fmt_gate_info(char *buf, uint32_t cap) {
    uint16_t g0 = *(const volatile uint16_t *)(uintptr_t)0x005918E4u;
    const char *s = (g0 == 0xF066u) ? "ARMED · 0x005918E4" : "STOCK";
    uint32_t i = 0u;
    while (s[i] && i + 1u < cap) { buf[i] = s[i]; i++; }
    if (cap) buf[i] = '\0';
}

static int act_run_backup(void *ctx) {
    (void)ctx;
    int rc = g_api ? run_backup(g_api) : -1;
    if (g_api && g_api->ui_show_toast)
        g_api->ui_show_toast(rc == 0 ? "S1_BAK.BIN (524,352B) 就绪|S1_BAK.BIN Ready" : "备份失败|Backup Failed",
                             rc == 0 ? S1_UI_TOAST_OK : S1_UI_TOAST_WARN);
    return rc;
}

static const S1UiItem G_BAK_ITEMS[3] = {
    { .type = S1_UI_ACTION, .flags = S1_UI_FLAG_CONFIRM, .label = "导出 512K EEPROM|Export 512K EEPROM",
      .u.action = { "立即导出|EXPORT", act_run_backup, 0 } },
    { .type = S1_UI_INFO, .label = "备份状态|Backup Status", .u.info = { 0u, fmt_bak_status } },
    { .type = S1_UI_INFO, .label = "Safe-Gate v2", .u.info = { 0u, fmt_gate_info } },
};

static const S1UiPluginDesc G_BAK_DESC = {
    .tab_title = "BACKUP",
    .main_items = G_BAK_ITEMS,
    .main_count = 3u,
    .float_items = 0,
    .float_count = 0u,
    .default_hotkey = S1_KEY_NONE,
    .default_float_en = 0u,
};

__attribute__((section(".text.plugin_init")))
int plugin_init(const S1SdkApi *api) {
    if (!api || api->abi_major != S1_SDK_ABI_MAJOR) return -1;
    g_api = api;
    int rc = run_backup(api);
    if (api->abi_minor >= 1u && api->ui_register_plugin)
        (void)api->ui_register_plugin(&G_BAK_DESC);
    return rc;
}
