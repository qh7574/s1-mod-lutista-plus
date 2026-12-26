/* REMOTE.S1P (Slot 3 @ 0x00E80000): Lutista+ Wi-Fi Remote & High-Speed File Bridge.
 *
 * Boot behavior: 100% READ-ONLY against Linux RAM (zero writes, zero hooks, zero NAND).
 * On-demand Wi-Fi modes:
 *   - Camera AP mode (2.4 GHz, custom SSID/password, default S1-Lutista+ / 12345678)
 *   - External Wi-Fi STA mode (supports 5 GHz phone hotspot / router for fast video export)
 * High-speed file streaming:
 *   - 256 KiB shared-memory transfer window (0x81010000..0x8104FFFF)
 *   - 15 ms uiTSK scheduler poll + cached sequential VFS read handle (eliminates per-chunk
 *     dfs open/seek/close overhead for RAW & MOV video downloads)
 * Remote Lutista+ Control:
 *   - Exposes S1SdkApi v2.5 ui_export_tree_json & ui_remote_invoke over shared memory so
 *     Web UI & companion mobile apps automatically control all loaded plugins in real time.
 */
#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"
#include "s1_linux_bridge_abi.h"
#include "s1_kstub_blob.h"

#define S1_SLRAM0_PA          0x80400000u
#define S1_SLRAM1_PA          0x80700000u
#define S1_SQUASHFS_MAGIC     0x73717368u /* "hsqs" */

#define S1_LINUX_RAM_PA       0x82000000u
#define S1_LINUX_RAM_SIZE     0x02000000u /* 32 MiB lowmem */
#define S1_LINUX_VA_BASE      0xC0000000u

#define S1_LINUX_GETTER_PA    0x8204F920u
#define S1_LINUX_BANNER_PA    0x8237C06Du
#define S1_LINUX_LOG_PTR_PA   0x824E4918u
#define S1_LINUX_LOG_LEN_PA   0x824E492Cu

#define S1_K_TIMER_SOFTIRQ_PA 0x8205BD20u
#define S1_K_TIMER_ORIG_INSN  0xE92D43F7u
#define S1_K_STUB_CAVE_PA     0x82498900u
#define S1_K_TIMER_BRANCH_B   0xEA10F2F6u

#define S1_MAX_LOG_DUMP       0x00004000u /* 16 KiB raw ring */
#define S1_TXT_BUF_CAP        0x00004800u /* 18 KiB decoded text */
#define S1_IO_CHUNK_SIZE      0x00002000u /*  8 KiB 64B-aligned DMA bounce */

typedef int32_t (*fw_vfs_write64_fn)(void *, const void *, uint32_t);
#define FW_VFS_WRITE64 ((fw_vfs_write64_fn)(uintptr_t)(S1_FW_VFS_WRITE64 | 1u))

static const S1SdkApi *g_api = 0;
static S1KvHandle      g_kv  = S1_KV_INVALID_HANDLE;

static uint8_t s_raw_buf[S1_MAX_LOG_DUMP]  __attribute__((aligned(64)));
static char    s_txt_buf[S1_TXT_BUF_CAP]   __attribute__((aligned(64)));
static uint8_t s_io_chunk[S1_IO_CHUNK_SIZE] __attribute__((aligned(64)));

/* High-speed Pool 1 Uncached DMA buffer (avoids NVMe prp1=0x00xxxxxx SCT=0/SC=4 on SanDisk CFE) */
static uint8_t *s_dma_buf       = 0;
static uint32_t s_dma_cap       = 0u;
static uint32_t s_dma_pool1_hnd = 0xFFFFFFFFu;
static uint8_t  s_dma_is_uc     = 0u;
static uint8_t  s_dma_from_heap = 0u;
static uint8_t  s_rc_open       = 0u;
static uint32_t s_rc_handle[8];
static char     s_rc_path[128];
static uint32_t s_rc_pos  = 0u;
static uint32_t s_rc_size = 0u;
static uint32_t s_rc_idle = 0u;
static uint8_t  s_pf_valid = 0u;
static uint32_t s_pf_off   = 0u;
static uint32_t s_pf_len   = 0u;

/* Persistent Wi-Fi credentials (KV-backed, editable on LCD & Web) */
static char g_ap_ssid[32]  = "S1-Lutista+";
static char g_ap_pass[32]  = "12345678";
static char g_sta_ssid[32] = "";
static char g_sta_pass[32] = "";

static int32_t   g_ap_on         = 0;
static int32_t   g_sta_on        = 0;
static int32_t   g_export_rc     = 0;
static uint32_t  g_last_bytes    = 0u;
static uint8_t   g_bridge_active = 0u;
static S1SchedId g_sched_id      = S1_SCHED_INVALID_ID;
static int32_t   g_launch_err    = 0;
static uint32_t  g_last_wifi_st  = S1_WIFI_ST_OFF;
static uint8_t   g_user_stopping = 0u;

typedef struct LinuxProbeState {
    uint32_t ttbr0;
    uint32_t l1_slram0;
    uint32_t l1_slram1;
    uint32_t l1_bridge;
    uint32_t l1_linux;
    uint32_t slram0_magic;
    uint32_t slram1_magic;
    uint32_t log_ptr_va;
    uint32_t log_len;
    uint32_t log_pa;
    uint8_t  mmu_ok;
    uint8_t  bridge_mmu_ok;
    uint8_t  banner_ok;
    uint8_t  ring_ok;
} LinuxProbeState;

static inline uint32_t read_ttbr0(void) {
#if defined(__arm__)
    uint32_t v;
    __asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(v));
    return v;
#else
    return 0x00128000u;
#endif
}

static inline uint32_t rd32_ro(uint32_t addr) { return *(const volatile uint32_t *)(uintptr_t)addr; }
static inline uint8_t  rd8_ro(uint32_t addr)  { return *(const volatile uint8_t *)(uintptr_t)addr; }

static uint32_t read_l1_desc(uint32_t ttbr0_base, uint32_t va) {
    return rd32_ro(ttbr0_base + ((va >> 20) << 2));
}

static void copy_str(char *dst, uint32_t cap, const char *s) {
    uint32_t i = 0u;
    if (s) {
        while (s[i] && i + 1u < cap) { dst[i] = s[i]; i++; }
    }
    if (cap) dst[i] = '\0';
}

static void copy_str_vol(volatile char *dst, uint32_t cap, const char *s) {
    uint32_t i = 0u;
    if (s) {
        while (s[i] && i + 1u < cap) { dst[i] = s[i]; i++; }
    }
    while (i < cap) dst[i++] = '\0';
}

static void copy_from_vol(char *dst, uint32_t cap, const volatile char *s) {
    uint32_t i = 0u;
    while (i + 1u < cap && s[i]) { dst[i] = s[i]; i++; }
    if (cap) dst[i] = '\0';
}

static int str_eq(const char *a, const char *b) {
    uint32_t i = 0u;
    while (a[i] && b[i]) {
        if (a[i] != b[i]) return 0;
        i++;
    }
    return a[i] == b[i];
}

static void probe_linux_ro(LinuxProbeState *st) {
    uint8_t *p = (uint8_t *)st;
    for (uint32_t i = 0u; i < sizeof(*st); ++i) p[i] = 0u;

    uint32_t ttbr0 = read_ttbr0();
    st->ttbr0 = ttbr0;
    uint32_t l1_base = ttbr0 & 0xFFFFC000u;
    if (l1_base < 0x00010000u || l1_base >= 0x16000000u) return;

    st->l1_slram0 = read_l1_desc(l1_base, S1_SLRAM0_PA);
    st->l1_slram1 = read_l1_desc(l1_base, S1_SLRAM1_PA);
    st->l1_bridge = read_l1_desc(l1_base, S1_BRIDGE_CTRL_PA);
    st->l1_linux  = read_l1_desc(l1_base, S1_LINUX_RAM_PA);

    uint8_t ok_s0  = ((st->l1_slram0 & 3u) == 2u) && ((st->l1_slram0 & 0xFFF00000u) == S1_SLRAM0_PA);
    uint8_t ok_s1  = ((st->l1_slram1 & 3u) == 2u) && ((st->l1_slram1 & 0xFFF00000u) == S1_SLRAM1_PA);
    uint8_t ok_br  = ((st->l1_bridge & 3u) == 2u) && ((st->l1_bridge & 0xFFF00000u) == (S1_BRIDGE_CTRL_PA & 0xFFF00000u));
    uint8_t ok_lin = ((st->l1_linux  & 3u) == 2u) && ((st->l1_linux  & 0xFFF00000u) == S1_LINUX_RAM_PA);
    uint32_t l1_l4 = read_l1_desc(l1_base, 0x82400000u);
    uint8_t ok_l4  = ((l1_l4 & 3u) == 2u) && ((l1_l4 & 0xFFF00000u) == 0x82400000u);

    if (ok_s0) st->slram0_magic = rd32_ro(S1_SLRAM0_PA);
    if (ok_s1) st->slram1_magic = rd32_ro(S1_SLRAM1_PA);
    st->bridge_mmu_ok = ok_br;
    if (!ok_lin || !ok_l4) return;
    st->mmu_ok = 1u;

    static const char k_banner[14] = "Linux version";
    uint8_t bm = 1u;
    for (uint32_t i = 0u; i < 13u; ++i) {
        if (rd8_ro(S1_LINUX_BANNER_PA + i) != (uint8_t)k_banner[i]) { bm = 0u; break; }
    }
    st->banner_ok = bm;

    st->log_ptr_va = rd32_ro(S1_LINUX_LOG_PTR_PA);
    st->log_len    = rd32_ro(S1_LINUX_LOG_LEN_PA);
    if (st->log_ptr_va >= S1_LINUX_VA_BASE && st->log_len >= 0x1000u && st->log_len <= S1_LINUX_RAM_SIZE) {
        uint32_t off = st->log_ptr_va - S1_LINUX_VA_BASE;
        if (off <= S1_LINUX_RAM_SIZE - st->log_len) {
            uint32_t pa = S1_LINUX_RAM_PA + off;
            uint32_t l1_r = read_l1_desc(l1_base, pa);
            if ((l1_r & 3u) == 2u && (l1_r & 0xFFF00000u) == (pa & 0xFFF00000u)) {
                st->log_pa  = pa;
                st->ring_ok = 1u;
            }
        }
    }
}

/* ---------- Minimal formatting helpers ---------- */
typedef struct TxtWriter {
    char    *buf;
    uint32_t pos;
    uint32_t cap;
} TxtWriter;

static void tw_putc(TxtWriter *w, char c) { if (w->pos + 1u < w->cap) w->buf[w->pos++] = c; }
static void tw_puts(TxtWriter *w, const char *s) { while (*s) tw_putc(w, *s++); }
static void tw_hex32(TxtWriter *w, uint32_t v) {
    static const char hex[16] = "0123456789ABCDEF";
    tw_puts(w, "0x");
    for (int sh = 28; sh >= 0; sh -= 4) tw_putc(w, hex[(v >> sh) & 0xFu]);
}
static void tw_u32(TxtWriter *w, uint32_t v) {
    char tmp[12]; uint32_t n = 0u;
    if (v == 0u) { tw_putc(w, '0'); return; }
    while (v > 0u && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n > 0u) tw_putc(w, tmp[--n]);
}
static void tw_u32_pad(TxtWriter *w, uint32_t v, uint32_t width, char pad) {
    char tmp[12]; uint32_t n = 0u;
    if (v == 0u) tmp[n++] = '0';
    else while (v > 0u && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n < width) { tw_putc(w, pad); width--; }
    while (n > 0u) tw_putc(w, tmp[--n]);
}
static void tw_json_str(TxtWriter *w, const char *s) {
    tw_putc(w, '"');
    while (*s) {
        char c = *s++;
        if (c == '"' || c == '\\') { tw_putc(w, '\\'); tw_putc(w, c); }
        else if ((uint8_t)c >= 32u && (uint8_t)c < 127u) tw_putc(w, c);
    }
    tw_putc(w, '"');
}

static uint16_t rd_le16(const uint8_t *p) { return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); }
static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static char get_drive_char(const S1SdkApi *api) {
    uint8_t d = (api && api->boot_env) ? api->boot_env->drive_idx : 0u;
    return (d == 1u) ? 'B' : ((d == 2u) ? 'C' : 'A');
}

static void burst_copy_to_vol(volatile uint8_t *dst, const uint8_t *src, uint32_t len) {
    uint32_t i = 0u;
    volatile uint32_t *d32 = (volatile uint32_t *)(uintptr_t)dst;
    const uint32_t    *s32 = (const uint32_t *)(uintptr_t)src;
    uint32_t w = len >> 2;
    while (i + 4u <= w) {
        uint32_t a = s32[i], b = s32[i + 1u], c = s32[i + 2u], d = s32[i + 3u];
        d32[i] = a; d32[i + 1u] = b; d32[i + 2u] = c; d32[i + 3u] = d;
        i += 4u;
    }
    while (i < w) { d32[i] = s32[i]; i++; }
    for (uint32_t k = w << 2; k < len; ++k) dst[k] = src[k];
}

static void burst_copy_from_vol(uint8_t *dst, const volatile uint8_t *src, uint32_t len) {
    uint32_t i = 0u;
    uint32_t       *d32 = (uint32_t *)(uintptr_t)dst;
    const volatile uint32_t *s32 = (const volatile uint32_t *)(uintptr_t)src;
    uint32_t w = len >> 2;
    while (i + 4u <= w) {
        uint32_t a = s32[i], b = s32[i + 1u], c = s32[i + 2u], d = s32[i + 3u];
        d32[i] = a; d32[i + 1u] = b; d32[i + 2u] = c; d32[i + 3u] = d;
        i += 4u;
    }
    while (i < w) { d32[i] = s32[i]; i++; }
    for (uint32_t k = w << 2; k < len; ++k) dst[k] = src[k];
}

static void rcache_close(void) {
    if (s_rc_open && g_api && g_api->vfs_close64) {
        g_api->vfs_close64(s_rc_handle);
    }
    s_rc_open  = 0u;
    s_rc_path[0] = '\0';
    s_rc_pos   = 0u;
    s_rc_size  = 0u;
    s_rc_idle  = 0u;
    s_pf_valid = 0u;
    s_pf_off   = 0u;
    s_pf_len   = 0u;
}

__attribute__((noinline))
static uint8_t *ensure_io_dma_buf(const S1SdkApi *api, uint32_t *out_cap, uint8_t *out_is_uc) {
    if (!s_dma_buf) {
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

        static const uint32_t k_try_sizes[4] = { S1_FAST_BUF_MAX_SIZE, S1_BRIDGE_DATA_SIZE, 0x00010000u, 0x00004000u };
        for (uint32_t i = 0u; i < 4u; ++i) {
            uint32_t req = k_try_sizes[i];
            uint32_t h = fn_alloc(req, 1u, 0x0800u);
            if (h < 0xFFFF0000u) {
                uint32_t dma = fn_addr(h);
                uint32_t va  = fn_tova(dma);
                uint32_t sz  = fn_size(h);
                if (((va >= 0x16100000u && va < 0x70000000u) ||
                     (va >= 0x82000000u && va < 0xF0000000u)) &&
                    sz >= req && (va & 63u) == 0u) {
                    s_dma_buf       = (uint8_t *)(uintptr_t)va;
                    s_dma_cap       = req;
                    s_dma_pool1_hnd = h;
                    s_dma_is_uc     = 1u;
                    s_dma_from_heap = 0u;
                    break;
                }
                fn_free(h);
            }
        }
        if (!s_dma_buf && api && api->heap_alloc) {
            s_dma_buf = (uint8_t *)api->heap_alloc(S1_FAST_BUF_MAX_SIZE, 64u);
            if (s_dma_buf) {
                s_dma_cap = S1_FAST_BUF_MAX_SIZE;
                s_dma_from_heap = 1u;
            } else {
                s_dma_buf = (uint8_t *)api->heap_alloc(S1_BRIDGE_DATA_SIZE, 64u);
                s_dma_cap = s_dma_buf ? S1_BRIDGE_DATA_SIZE : 0u;
                s_dma_from_heap = s_dma_buf ? 1u : 0u;
            }
            s_dma_is_uc = 0u;
        }
    }
    if (s_dma_buf) {
        if (out_cap) *out_cap = s_dma_cap;
        if (out_is_uc) *out_is_uc = s_dma_is_uc;
        return s_dma_buf;
    }
    if (out_cap) *out_cap = S1_IO_CHUNK_SIZE;
    if (out_is_uc) *out_is_uc = 0u;
    return s_io_chunk;
}

static uint32_t rcache_read_into_dma(uint32_t want) {
    uint32_t cap = 0u;
    uint8_t  is_uc = 0u;
    uint8_t *buf = ensure_io_dma_buf(g_api, &cap, &is_uc);
    if (want > cap) want = cap;
    if (!is_uc && g_api->dcache_clean_inv)
        g_api->dcache_clean_inv((uint32_t)(uintptr_t)buf, want);
#if defined(__arm__)
    __asm__ volatile("dsb sy" ::: "memory");
#endif
    int32_t n = g_api->vfs_read64(s_rc_handle, buf, want);
    if (!is_uc && g_api->dcache_clean_inv)
        g_api->dcache_clean_inv((uint32_t)(uintptr_t)buf, want);
#if defined(__arm__)
    __asm__ volatile("dsb sy" ::: "memory");
#endif
    return (n > 0) ? (uint32_t)n : 0u;
}

static volatile uint8_t *active_data_buf(volatile S1BridgeCtrl *ctrl, uint32_t *out_cap) {
    if (ctrl->fast_buf_pa >= S1_LINUX_RAM_PA &&
        ctrl->fast_buf_size >= S1_BRIDGE_DATA_SIZE &&
        ctrl->fast_buf_size <= S1_FAST_BUF_MAX_SIZE &&
        ctrl->fast_buf_pa + ctrl->fast_buf_size <= S1_LINUX_RAM_PA + S1_LINUX_RAM_SIZE) {
        if (out_cap) *out_cap = ctrl->fast_buf_size;
        return (volatile uint8_t *)(uintptr_t)ctrl->fast_buf_pa;
    }
    if (out_cap) *out_cap = S1_BRIDGE_DATA_SIZE;
    return (volatile uint8_t *)(uintptr_t)S1_BRIDGE_DATA_PA;
}

static void sync_wifi_cfg_to_ctrl(volatile S1BridgeCtrl *ctrl) {
    copy_str_vol(ctrl->ap_ssid,  sizeof(ctrl->ap_ssid),  g_ap_ssid);
    copy_str_vol(ctrl->ap_pass,  sizeof(ctrl->ap_pass),  g_ap_pass);
    copy_str_vol(ctrl->sta_ssid, sizeof(ctrl->sta_ssid), g_sta_ssid);
    copy_str_vol(ctrl->sta_pass, sizeof(ctrl->sta_pass), g_sta_pass);
}

static void save_wifi_cfg_kv(void) {
    if (!g_api || g_kv == S1_KV_INVALID_HANDLE || !g_api->kv_set_str) return;
    g_api->kv_set_str(g_kv, "ap_ssid",  g_ap_ssid);
    g_api->kv_set_str(g_kv, "ap_pass",  g_ap_pass);
    g_api->kv_set_str(g_kv, "sta_ssid", g_sta_ssid);
    g_api->kv_set_str(g_kv, "sta_pass", g_sta_pass);
    if (g_api->kv_flush) (void)g_api->kv_flush();
}

static void load_wifi_cfg_kv(void) {
    if (!g_api || g_kv == S1_KV_INVALID_HANDLE || !g_api->kv_get_str) return;
    char tmp[32];
    uint32_t n = 0u;
    if (g_api->kv_get_str(g_kv, "ap_ssid", tmp, sizeof(tmp), &n) == S1_KV_OK && tmp[0])
        copy_str(g_ap_ssid, sizeof(g_ap_ssid), tmp);
    if (g_api->kv_get_str(g_kv, "ap_pass", tmp, sizeof(tmp), &n) == S1_KV_OK)
        copy_str(g_ap_pass, sizeof(g_ap_pass), tmp);
    if (g_api->kv_get_str(g_kv, "sta_ssid", tmp, sizeof(tmp), &n) == S1_KV_OK)
        copy_str(g_sta_ssid, sizeof(g_sta_ssid), tmp);
    if (g_api->kv_get_str(g_kv, "sta_pass", tmp, sizeof(tmp), &n) == S1_KV_OK)
        copy_str(g_sta_pass, sizeof(g_sta_pass), tmp);
}

static int write_file_exact(const S1SdkApi *api, const char *filename, const uint8_t *data, uint32_t len) {
    char path[24];
    path[0] = get_drive_char(api); path[1] = ':'; path[2] = '\\';
    uint32_t p = 3u;
    while (*filename && p + 1u < sizeof(path)) path[p++] = *filename++;
    path[p] = '\0';

    uint32_t io_cap = 0u;
    uint8_t  is_uc  = 0u;
    uint8_t *io_buf = ensure_io_dma_buf(api, &io_cap, &is_uc);

    uint32_t h[8];
    if (api->vfs_open64(h, path, S1_VFS_DISP_CREATE_ALWAYS, S1_VFS_MODE_WRITE_ONLY) != 0) return -1;
    uint32_t done = 0u;
    int ok = 1;
    while (done < len) {
        uint32_t chunk = len - done;
        if (chunk > io_cap) chunk = io_cap;
        for (uint32_t i = 0u; i < chunk; ++i) io_buf[i] = data[done + i];
        if (!is_uc && api->dcache_clean)
            api->dcache_clean((uint32_t)(uintptr_t)io_buf, chunk);
#if defined(__arm__)
        __asm__ volatile("dsb sy" ::: "memory");
#endif
        int32_t w = FW_VFS_WRITE64(h, io_buf, chunk);
        if (w <= 0) { ok = 0; break; }
        done += (uint32_t)w;
    }
    api->vfs_close64(h);
    return ok ? 0 : -2;
}

/* ---------- High-Speed RTOS RPC Service (15 ms uiTSK timer) ---------- */
typedef struct LsJsonCtx {
    TxtWriter tw;
    uint32_t  count;
} LsJsonCtx;

static int ls_json_cb(const S1DirEntry *ent, void *ctx) {
    LsJsonCtx *c = (LsJsonCtx *)ctx;
    if (c->tw.pos + 96u >= c->tw.cap) return 0;
    if (c->count > 0u) tw_putc(&c->tw, ',');
    tw_puts(&c->tw, "{\"name\":"); tw_json_str(&c->tw, ent->name);
    tw_puts(&c->tw, ",\"size\":");  tw_u32(&c->tw, (uint32_t)ent->size);
    tw_puts(&c->tw, ",\"dir\":");   tw_putc(&c->tw, (ent->attr & S1_FS_ATTR_DIR) ? '1' : '0');
    tw_putc(&c->tw, '}');
    c->count++;
    return 1;
}

static void service_bridge_rpc(volatile S1BridgeCtrl *ctrl) {
    uint32_t data_cap = S1_BRIDGE_DATA_SIZE;
    volatile uint8_t *data_buf = active_data_buf(ctrl, &data_cap);
    char path[128];
    copy_from_vol(path, sizeof(path), ctrl->path);

    uint32_t cmd = ctrl->cmd;
    int32_t  st  = S1_BR_ERR_UNSUP;
    uint32_t out_len = 0u;
    uint8_t  do_prefetch = 0u;

    if (cmd == S1_BR_CMD_PING) {
        st = S1_BR_OK;
    } else if (cmd == S1_BR_CMD_LS) {
        rcache_close();
        if (g_api->fs_dir_list) {
            LsJsonCtx lc;
            lc.tw.buf = (char *)(uintptr_t)data_buf;
            lc.tw.pos = 0u;
            lc.tw.cap = data_cap - 4u;
            lc.count  = 0u;
            tw_putc(&lc.tw, '[');
            int rc = g_api->fs_dir_list(path, ls_json_cb, &lc);
            tw_putc(&lc.tw, ']');
            lc.tw.buf[lc.tw.pos] = '\0';
            if (rc >= 0) { st = S1_BR_OK; out_len = lc.tw.pos; }
            else         { st = S1_BR_ERR_OPEN; }
        }
    } else if (cmd == S1_BR_CMD_READ_FILE) {
        uint32_t off  = ctrl->arg0;
        uint32_t want = ctrl->arg1;
        if (want == 0u || want > data_cap) want = data_cap;

        /* Fast path: hit 512 KiB prefetched buffer already read in parallel with Wi-Fi send! */
        if (s_rc_open && s_pf_valid && str_eq(s_rc_path, path) && off == s_pf_off && s_dma_buf) {
            uint32_t give = (s_pf_len < want) ? s_pf_len : want;
            ctrl->arg1 = s_rc_size;
            s_rc_idle = 0u;
            burst_copy_to_vol(data_buf, s_dma_buf, give);
            s_pf_valid = 0u;
            if (give < s_pf_len) {
                if (g_api->vfs_seek64) (void)g_api->vfs_seek64(s_rc_handle, (int64_t)(off + give), S1_FS_SEEK_SET);
                s_rc_pos = off + give;
            }
            if (s_rc_pos >= s_rc_size) rcache_close();
            else do_prefetch = 1u;
            out_len = give;
            st = S1_BR_OK;
        } else {
            if (!s_rc_open || !str_eq(s_rc_path, path) || off != s_rc_pos) {
                rcache_close();
                if (g_api->vfs_open64(s_rc_handle, path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) == 0) {
                    int64_t fsz = g_api->vfs_size64 ? g_api->vfs_size64(s_rc_handle) : 0;
                    if (fsz < 0) fsz = 0;
                    s_rc_size = (uint32_t)fsz;
                    if (off > 0u && g_api->vfs_seek64)
                        (void)g_api->vfs_seek64(s_rc_handle, (int64_t)off, S1_FS_SEEK_SET);
                    copy_str(s_rc_path, sizeof(s_rc_path), path);
                    s_rc_pos  = off;
                    s_rc_open = 1u;
                }
            }

            if (s_rc_open) {
                ctrl->arg1 = s_rc_size;
                s_rc_idle = 0u;
                s_pf_valid = 0u;
                uint32_t got_total = 0u;
                if (s_dma_buf) {
                    while (got_total < want) {
                        uint32_t chunk = want - got_total;
                        if (chunk > s_dma_cap) chunk = s_dma_cap;
                        uint32_t n = rcache_read_into_dma(chunk);
                        if (n == 0u) break;
                        burst_copy_to_vol(data_buf + got_total, s_dma_buf, n);
                        got_total += n;
                        if (n < chunk) break;
                    }
                } else {
                    while (got_total < want) {
                        uint32_t chunk = want - got_total;
                        if (chunk > S1_IO_CHUNK_SIZE) chunk = S1_IO_CHUNK_SIZE;
                        uint32_t n = rcache_read_into_dma(chunk);
                        if (n == 0u) break;
                        burst_copy_to_vol(data_buf + got_total, s_io_chunk, n);
                        got_total += n;
                        if (n < chunk) break;
                    }
                }
                s_rc_pos += got_total;
                if (s_rc_pos >= s_rc_size || got_total == 0u) rcache_close();
                else do_prefetch = 1u;
                out_len = got_total;
                st = S1_BR_OK;
            } else {
                st = S1_BR_ERR_OPEN;
            }
        }
    } else if (cmd == S1_BR_CMD_WRITE_FILE) {
        rcache_close();
        uint32_t off = ctrl->arg0;
        uint32_t len = ctrl->data_len;
        if (len > data_cap) {
            st = S1_BR_ERR_OVERFLOW;
        } else {
            uint32_t h[8];
            uint32_t disp = (off == 0u) ? S1_VFS_DISP_CREATE_ALWAYS : S1_VFS_DISP_OPEN_EXISTING;
            if (g_api->vfs_open64(h, path, disp, S1_VFS_MODE_WRITE_ONLY) == 0) {
                if (off > 0u && g_api->vfs_seek64)
                    (void)g_api->vfs_seek64(h, (int64_t)off, S1_FS_SEEK_SET);
                uint32_t wcap = 0u;
                uint8_t  is_uc = 0u;
                uint8_t *wbuf = ensure_io_dma_buf(g_api, &wcap, &is_uc);
                uint32_t done = 0u;
                int ok = 1;
                while (done < len) {
                    uint32_t chunk = len - done;
                    if (chunk > wcap) chunk = wcap;
                    burst_copy_from_vol(wbuf, data_buf + done, chunk);
                    if (!is_uc && g_api->dcache_clean)
                        g_api->dcache_clean((uint32_t)(uintptr_t)wbuf, chunk);
#if defined(__arm__)
                    __asm__ volatile("dsb sy" ::: "memory");
#endif
                    int32_t w = FW_VFS_WRITE64(h, wbuf, chunk);
                    if (w <= 0) { ok = 0; break; }
                    done += (uint32_t)w;
                }
                g_api->vfs_close64(h);
                st = ok ? S1_BR_OK : S1_BR_ERR_IO;
            } else {
                st = S1_BR_ERR_OPEN;
            }
        }
    } else if (cmd == S1_BR_CMD_DELETE_FILE) {
        rcache_close();
        st = (g_api->fs_unlink && g_api->fs_unlink(path) == 0) ? S1_BR_OK : S1_BR_ERR_IO;
    } else if (cmd == S1_BR_CMD_MKDIR) {
        st = (g_api->fs_mkdir && g_api->fs_mkdir(path) == 0) ? S1_BR_OK : S1_BR_ERR_IO;
    } else if (cmd == S1_BR_CMD_KV_FLUSH) {
        st = (g_api->kv_flush && g_api->kv_flush() == S1_KV_OK) ? S1_BR_OK : S1_BR_ERR_IO;
    } else if (cmd == S1_BR_CMD_UI_TREE) {
        if (g_api->abi_minor >= 5u && g_api->ui_export_tree_json) {
            out_len = g_api->ui_export_tree_json((char *)(uintptr_t)data_buf, data_cap - 4u);
            st = (out_len > 0u) ? S1_BR_OK : S1_BR_ERR_IO;
        }
    } else if (cmd == S1_BR_CMD_UI_SET) {
        if (g_api->abi_minor >= 5u && g_api->ui_remote_invoke) {
            int rc = g_api->ui_remote_invoke(ctrl->arg0, path, (int32_t)ctrl->arg1);
            if (rc == 1 && g_api->ui_remote_text_query) {
                out_len = g_api->ui_remote_text_query((char *)(uintptr_t)data_buf, data_cap - 4u);
                st = S1_BR_OK;
            } else {
                st = (rc >= 0) ? S1_BR_OK : S1_BR_ERR_INVAL;
            }
        }
    } else if (cmd == S1_BR_CMD_UI_TEXT) {
        if (g_api->abi_minor >= 5u && g_api->ui_remote_text_submit) {
            int rc = g_api->ui_remote_text_submit((int)ctrl->arg0, path);
            if (rc == 1 && g_api->ui_remote_text_query) {
                out_len = g_api->ui_remote_text_query((char *)(uintptr_t)data_buf, data_cap - 4u);
                st = S1_BR_OK;
            } else {
                st = (rc >= 0) ? S1_BR_OK : S1_BR_ERR_INVAL;
            }
        }
    } else if (cmd == S1_BR_CMD_WIFI_SAVE) {
        copy_from_vol(g_ap_ssid,  sizeof(g_ap_ssid),  ctrl->ap_ssid);
        copy_from_vol(g_ap_pass,  sizeof(g_ap_pass),  ctrl->ap_pass);
        copy_from_vol(g_sta_ssid, sizeof(g_sta_ssid), ctrl->sta_ssid);
        copy_from_vol(g_sta_pass, sizeof(g_sta_pass), ctrl->sta_pass);
        if (!g_ap_ssid[0]) copy_str(g_ap_ssid, sizeof(g_ap_ssid), "S1-Lutista+");
        save_wifi_cfg_kv();
        sync_wifi_cfg_to_ctrl(ctrl);
        st = S1_BR_OK;
    } else if (cmd == S1_BR_CMD_SET_RATING) {
        uint32_t new_r = ctrl->arg0;
        if (new_r > 5u || !g_api->vfs_seek64) {
            st = S1_BR_ERR_INVAL;
        } else {
            rcache_close();
            uint32_t h[8];
            if (g_api->vfs_open64(h, path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_WRITE) == 0) {
                uint32_t rcap_raw = 0u;
                uint8_t  is_uc = 0u;
                uint8_t *rbuf = ensure_io_dma_buf(g_api, &rcap_raw, &is_uc);
                uint32_t rcap = (rcap_raw > 131072u) ? 131072u : rcap_raw;
                uint32_t hits[4];
                uint32_t nhits = 0u;
                uint32_t scan_off = 0u;
                static const char k_pfx[12] = "<xmp:Rating>";
                static const char k_sfx[13] = "</xmp:Rating>";
                while (scan_off < 131072u && nhits < 4u) {
                    uint32_t want = 131072u - scan_off;
                    if (want > rcap) want = rcap;
                    (void)g_api->vfs_seek64(h, (int64_t)scan_off, S1_FS_SEEK_SET);
                    if (!is_uc && g_api->dcache_clean_inv)
                        g_api->dcache_clean_inv((uint32_t)(uintptr_t)rbuf, want);
#if defined(__arm__)
                    __asm__ volatile("dsb sy" ::: "memory");
#endif
                    int32_t n = g_api->vfs_read64(h, rbuf, want);
                    if (n <= 25) break;
                    if (!is_uc && g_api->dcache_clean_inv)
                        g_api->dcache_clean_inv((uint32_t)(uintptr_t)rbuf, (uint32_t)n);
#if defined(__arm__)
                    __asm__ volatile("dsb sy" ::: "memory");
#endif
                    uint32_t got = (uint32_t)n;
                    for (uint32_t p = 0u; p + 26u <= got && nhits < 4u; ++p) {
                        if (rbuf[p] == '<' && rbuf[p + 1u] == 'x' && rbuf[p + 4u] == ':' && rbuf[p + 5u] == 'R') {
                            int ok = 1;
                            for (uint32_t k = 0u; k < 12u; ++k) if (rbuf[p + k] != (uint8_t)k_pfx[k]) { ok = 0; break; }
                            if (ok && rbuf[p + 12u] >= '0' && rbuf[p + 12u] <= '5') {
                                for (uint32_t k = 0u; k < 13u; ++k) if (rbuf[p + 13u + k] != (uint8_t)k_sfx[k]) { ok = 0; break; }
                                if (ok) {
                                    uint32_t abs_p = scan_off + p + 12u;
                                    int dup = 0;
                                    for (uint32_t j = 0u; j < nhits; ++j) if (hits[j] == abs_p) dup = 1;
                                    if (!dup) hits[nhits++] = abs_p;
                                }
                            }
                        }
                    }
                    if (got < want || scan_off + got >= 131072u || got <= 32u) break;
                    scan_off += got - 32u;
                }
                uint32_t patched = 0u;
                for (uint32_t j = 0u; j < nhits; ++j) {
                    rbuf[0] = (uint8_t)('0' + new_r);
                    if (!is_uc && g_api->dcache_clean)
                        g_api->dcache_clean((uint32_t)(uintptr_t)rbuf, 64u);
#if defined(__arm__)
                    __asm__ volatile("dsb sy" ::: "memory");
#endif
                    if (g_api->vfs_seek64(h, (int64_t)hits[j], S1_FS_SEEK_SET) >= 0 &&
                        FW_VFS_WRITE64(h, rbuf, 1u) == 1) {
                        patched++;
                    }
                }
                g_api->vfs_close64(h);
                ctrl->arg1 = patched;
                st = (patched > 0u) ? S1_BR_OK : S1_BR_ERR_UNSUP;
            } else {
                st = S1_BR_ERR_OPEN;
            }
        }
    }

    ctrl->status   = st;
    ctrl->data_len = out_len;
#if defined(__arm__)
    __asm__ volatile("dmb sy" ::: "memory");
#endif
    ctrl->ack_seq  = ctrl->req_seq;

    /* TRUE PARALLEL PIPELINE: immediately wake Linux above, then prefetch next 512 KiB
     * into s_dma_buf right now while Linux copies & sends the current chunk over Wi-Fi! */
    if (do_prefetch && s_rc_open && s_dma_buf && !s_pf_valid && s_rc_pos < s_rc_size) {
        uint32_t rem = s_rc_size - s_rc_pos;
        uint32_t pfw = (rem > s_dma_cap) ? s_dma_cap : rem;
        if (pfw > data_cap) pfw = data_cap;
        uint32_t pfo = s_rc_pos;
        uint32_t pfn = rcache_read_into_dma(pfw);
        if (pfn > 0u) {
            s_pf_off   = pfo;
            s_pf_len   = pfn;
            s_pf_valid = 1u;
            s_rc_pos  += pfn;
        }
    }
}

static void bridge_sched_tick(void *ctx) {
    (void)ctx;
    if (!g_bridge_active || !g_api) return;
    volatile S1BridgeCtrl *ctrl = (volatile S1BridgeCtrl *)(uintptr_t)S1_BRIDGE_CTRL_PA;
    if (ctrl->magic != S1_BRIDGE_MAGIC) return;

    /* Pick up fast_buf_pa once kworker allocates it in 0x82xxxxxx Normal RAM */
    if (ctrl->fast_buf_pa == 0u) {
        volatile S1ElfStageHdr *shdr = (volatile S1ElfStageHdr *)(uintptr_t)S1_ELF_STAGE_HDR_PA;
        if (shdr->magic == S1_ELF_STAGE_MAGIC && shdr->fast_buf_pa >= S1_LINUX_RAM_PA) {
            ctrl->fast_buf_pa   = shdr->fast_buf_pa;
            ctrl->fast_buf_size = shdr->fast_buf_size;
        }
    }

    ctrl->rtos_heartbeat++;
    if (ctrl->wifi_state != g_last_wifi_st) {
        uint32_t wst = ctrl->wifi_state;
        g_last_wifi_st = wst;
        if (wst == S1_WIFI_ST_AP_UP || wst == S1_WIFI_ST_STA_UP) {
            g_user_stopping = 0u;
            g_ap_on  = (wst == S1_WIFI_ST_AP_UP)  ? 1 : 0;
            g_sta_on = (wst == S1_WIFI_ST_STA_UP) ? 1 : 0;
            if (g_api->ui_show_toast) {
                char ip[24], msg[96];
                copy_from_vol(ip, sizeof(ip), ctrl->ip_str);
                TxtWriter tw = { msg, 0u, sizeof(msg) };
                tw_puts(&tw, (wst == S1_WIFI_ST_AP_UP) ? "已连接 相机热点模式\n" : "已连接 外部热点模式\n");
                tw_puts(&tw, ip[0] ? ip : "192.168.54.1");
                tw_puts(&tw, ":8080");
                tw.buf[tw.pos] = '\0';
                g_api->ui_show_toast(msg, S1_UI_TOAST_OK);
            }
        } else if (wst == S1_WIFI_ST_OFF) {
            g_ap_on = 0; g_sta_on = 0;
            if (g_user_stopping) {
                g_user_stopping = 0u;
                if (g_api->ui_show_toast)
                    g_api->ui_show_toast("Wi-Fi 已关闭|Wi-Fi Closed", S1_UI_TOAST_INFO);
            }
        } else if (wst == S1_WIFI_ST_ERR) {
            g_user_stopping = 0u;
            g_ap_on = 0; g_sta_on = 0;
            if (g_api->ui_show_toast) {
                if (ctrl->linux_last_err == -19)
                    g_api->ui_show_toast("Wi-Fi 启动失败，请检查蓝牙是否开启|Wi-Fi Failed: Check Bluetooth", S1_UI_TOAST_WARN);
                else
                    g_api->ui_show_toast("Wi-Fi 失败，请检查蓝牙是否开启与热点密码|Wi-Fi Failed: Check BT & Pass", S1_UI_TOAST_WARN);
            }
        }
        if (g_api->ui_invalidate) g_api->ui_invalidate();
    }
    if (g_api->core_state) {
        ctrl->rtos_plugins = g_api->core_state->plugins_loaded;
        ctrl->rtos_hooks   = g_api->core_state->active_hooks;
    }
    if (ctrl->req_seq != ctrl->ack_seq) {
        service_bridge_rpc(ctrl);
    } else if (s_rc_open) {
        /* Overlapped prefetch: while Linux sends current 256 KiB over Wi-Fi,
         * pre-read the next 256 KiB from CFexpress/SD into s_dma_buf! */
        if (s_dma_buf && !s_pf_valid && s_rc_pos < s_rc_size) {
            uint32_t rem = s_rc_size - s_rc_pos;
            uint32_t want = (rem > S1_BRIDGE_DATA_SIZE) ? S1_BRIDGE_DATA_SIZE : rem;
            uint32_t off = s_rc_pos;
            uint32_t n = rcache_read_into_dma(want);
            if (n > 0u) {
                s_pf_off   = off;
                s_pf_len   = n;
                s_pf_valid = 1u;
                s_rc_pos  += n;
            }
        } else {
            s_rc_idle++;
            if (s_rc_idle >= 200u) rcache_close();
        }
    }
}

static void remote_deinit_cb(void *ctx, uint32_t reason) {
    (void)ctx;
    (void)reason;
    rcache_close();
    g_bridge_active = 0u;
    if (g_api && g_api->sched_del_timer && g_sched_id != S1_SCHED_INVALID_ID) {
        g_api->sched_del_timer(g_sched_id);
        g_sched_id = S1_SCHED_INVALID_ID;
    }
    if (s_dma_pool1_hnd < 0xFFFF0000u) {
        typedef void (*fw_dram_free_fn)(uint32_t hnd);
        ((fw_dram_free_fn)(uintptr_t)(S1_FW_DRAM_FREE | 1u))(s_dma_pool1_hnd);
        s_dma_pool1_hnd = 0xFFFFFFFFu;
        s_dma_buf = 0;
        s_dma_cap = 0u;
        s_dma_is_uc = 0u;
    } else if (s_dma_buf && s_dma_from_heap && g_api && g_api->heap_free) {
        g_api->heap_free(s_dma_buf);
        s_dma_buf = 0;
        s_dma_cap = 0u;
        s_dma_from_heap = 0u;
    }
}

/* ---------- On-demand pure-RAM launcher for S1_WEB.ELF ---------- */
static int ensure_web_and_wifi(const S1SdkApi *api, uint32_t wifi_cmd) {
    LinuxProbeState st;
    probe_linux_ro(&st);
    if (!st.mmu_ok || !st.bridge_mmu_ok || !st.banner_ok) {
        g_launch_err = -1;
        return -1;
    }

    uint32_t io_cap = 0u;
    uint8_t  is_uc  = 0u;
    uint8_t *io_buf = ensure_io_dma_buf(api, &io_cap, &is_uc);

    volatile S1BridgeCtrl *ctrl = (volatile S1BridgeCtrl *)(uintptr_t)S1_BRIDGE_CTRL_PA;
    uint32_t stale_pid = 0u;
    if (ctrl->magic == S1_BRIDGE_MAGIC && ctrl->linux_ready && ctrl->linux_pid > 0u) {
        if (ctrl->version == S1_BRIDGE_VERSION) {
            g_bridge_active = 1u;
            if (g_sched_id == S1_SCHED_INVALID_ID && api->abi_minor >= 3u && api->sched_add_timer) {
                g_sched_id = api->sched_add_timer(1u, bridge_sched_tick, 0);
            }
            sync_wifi_cfg_to_ctrl(ctrl);
            g_user_stopping  = 0u;
            g_last_wifi_st   = S1_WIFI_ST_STARTING;
            ctrl->wifi_state = S1_WIFI_ST_STARTING;
            ctrl->want_wifi  = wifi_cmd;
            g_launch_err = 0;
            return 0;
        }
        /* Older S1_WEB.ELF survived dram_sleep suspend/resume: record its PID so new S1_WEB.ELF replaces it cleanly! */
        stale_pid = ctrl->linux_pid;
    }

    uint32_t orig_insn = rd32_ro(S1_K_TIMER_SOFTIRQ_PA);
    if (orig_insn != S1_K_TIMER_ORIG_INSN && orig_insn != S1_K_TIMER_BRANCH_B) {
        g_launch_err = -2;
        return -2;
    }

    char elf_path[24];
    elf_path[0] = get_drive_char(api); elf_path[1] = ':'; elf_path[2] = '\\';
    const char *fn = "S1_WEB.ELF";
    uint32_t p = 3u;
    while (*fn) elf_path[p++] = *fn++;
    elf_path[p] = '\0';

    uint32_t h[8];
    if (api->vfs_open64(h, elf_path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0) {
        g_launch_err = -3;
        return -3;
    }

    int64_t fsz = api->vfs_size64 ? api->vfs_size64(h) : -1;
    uint32_t expected_sz = (fsz > 0 && fsz <= (int64_t)S1_ELF_STAGE_MAX_SIZE) ? (uint32_t)fsz : 0u;
    uint32_t max_read = expected_sz ? expected_sz : S1_ELF_STAGE_MAX_SIZE;

    volatile uint8_t *stage_buf = (volatile uint8_t *)(uintptr_t)S1_ELF_STAGE_BUF_PA;
    uint32_t total = 0u;
    int32_t  read_err = 0;
    while (total < max_read) {
        uint32_t chunk = max_read - total;
        if (chunk > io_cap) chunk = io_cap;
        if (!is_uc && api->dcache_clean_inv)
            api->dcache_clean_inv((uint32_t)(uintptr_t)io_buf, chunk);
#if defined(__arm__)
        __asm__ volatile("dsb sy" ::: "memory");
#endif
        int32_t n = api->vfs_read64(h, io_buf, chunk);
        if (!is_uc && api->dcache_clean_inv)
            api->dcache_clean_inv((uint32_t)(uintptr_t)io_buf, chunk);
#if defined(__arm__)
        __asm__ volatile("dsb sy" ::: "memory");
#endif
        if (n < 0) { read_err = n; break; }
        if (n == 0) break;
        for (uint32_t i = 0u; i < (uint32_t)n; ++i) stage_buf[total + i] = io_buf[i];
        total += (uint32_t)n;
        if ((uint32_t)n < chunk) break;
    }
    api->vfs_close64(h);

    if (read_err < 0) {
        g_launch_err = -5;
        return -5;
    }
    if (total < 64u || (expected_sz > 0u && total != expected_sz) ||
        stage_buf[0] != 0x7Fu || stage_buf[1] != 'E' ||
        stage_buf[2] != 'L' || stage_buf[3] != 'F') {
        g_launch_err = -4;
        return -4;
    }

    volatile S1ElfStageHdr *shdr = (volatile S1ElfStageHdr *)(uintptr_t)S1_ELF_STAGE_HDR_PA;
    uint32_t prev_hits = (shdr->magic == S1_ELF_STAGE_MAGIC) ? shdr->kworker_hits : 0u;
    uint32_t prev_fpa  = (shdr->magic == S1_ELF_STAGE_MAGIC) ? shdr->fast_buf_pa  : 0u;
    uint32_t prev_fsz  = (shdr->magic == S1_ELF_STAGE_MAGIC) ? shdr->fast_buf_size : 0u;
    shdr->elf_size      = total;
    shdr->elf_crc32     = 0u;
    shdr->launch_state  = 0u;
    shdr->launch_rc     = 0;
    shdr->kworker_hits  = (prev_hits == 0u) ? 1u : prev_hits;
    shdr->fast_buf_pa   = prev_fpa;
    shdr->fast_buf_size = prev_fsz;
    shdr->magic         = S1_ELF_STAGE_MAGIC;

    volatile uint32_t *cp = (volatile uint32_t *)(uintptr_t)S1_BRIDGE_CTRL_PA;
    for (uint32_t i = 0u; i < sizeof(S1BridgeCtrl) / 4u; ++i) cp[i] = 0u;
    ctrl->version         = S1_BRIDGE_VERSION;
    ctrl->rtos_drive_char = (uint32_t)(uint8_t)get_drive_char(api);
    ctrl->rtos_plugins    = api->core_state ? api->core_state->plugins_loaded : 0u;
    ctrl->rtos_hooks      = api->core_state ? api->core_state->active_hooks : 0u;
    ctrl->rtos_reserved   = stale_pid;
    ctrl->fast_buf_pa     = prev_fpa;
    ctrl->fast_buf_size   = prev_fsz;
    sync_wifi_cfg_to_ctrl(ctrl);
    g_user_stopping       = 0u;
    g_last_wifi_st        = S1_WIFI_ST_STARTING;
    ctrl->wifi_state      = S1_WIFI_ST_STARTING;
    ctrl->want_wifi       = wifi_cmd;
    ctrl->rtos_ready      = 1u;
    ctrl->magic           = S1_BRIDGE_MAGIC;

    g_bridge_active = 1u;
    if (g_sched_id == S1_SCHED_INVALID_ID && api->abi_minor >= 3u && api->sched_add_timer) {
        g_sched_id = api->sched_add_timer(1u, bridge_sched_tick, 0);
    }

    volatile uint8_t *cave = (volatile uint8_t *)(uintptr_t)S1_K_STUB_CAVE_PA;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(k_s1_kstub_blob); ++i) cave[i] = k_s1_kstub_blob[i];
    if (api->dcache_clean_inv)
        api->dcache_clean_inv(S1_K_STUB_CAVE_PA, (uint32_t)sizeof(k_s1_kstub_blob));

    *(volatile uint32_t *)(uintptr_t)S1_K_TIMER_SOFTIRQ_PA = S1_K_TIMER_BRANCH_B;
    if (api->dcache_clean_inv) api->dcache_clean_inv(S1_K_TIMER_SOFTIRQ_PA, 4u);
    if (api->icache_sync_smp)  api->icache_sync_smp(S1_K_TIMER_SOFTIRQ_PA, 4u);
#if defined(__arm__)
    __asm__ volatile("dsb sy\n\tisb" ::: "memory");
#endif

    g_launch_err = 0;
    api->log_str("REMOTE_ARMED");
    return 0;
}

/* ---------- Read-only dmesg export ---------- */
static int export_linux_dmesg(const S1SdkApi *api) {
    LinuxProbeState st;
    probe_linux_ro(&st);

    TxtWriter tw = { s_txt_buf, 0u, S1_TXT_BUF_CAP };
    tw_puts(&tw, "=== DC-S1 REMOTE Probe ===\r\n");
    tw_puts(&tw, "TTBR0      = "); tw_hex32(&tw, st.ttbr0); tw_puts(&tw, "\r\n");
    if (st.mmu_ok) {
        tw_puts(&tw, "timer_insn = "); tw_hex32(&tw, rd32_ro(S1_K_TIMER_SOFTIRQ_PA)); tw_puts(&tw, "\r\n");
    }
    if (st.bridge_mmu_ok) {
        volatile S1ElfStageHdr *shdr = (volatile S1ElfStageHdr *)(uintptr_t)S1_ELF_STAGE_HDR_PA;
        volatile S1BridgeCtrl  *ctrl = (volatile S1BridgeCtrl *)(uintptr_t)S1_BRIDGE_CTRL_PA;
        char ip[24]; copy_from_vol(ip, sizeof(ip), ctrl->ip_str);
        tw_puts(&tw, "stage      = st="); tw_u32(&tw, shdr->launch_state);
        tw_puts(&tw, " rc=");
        if (shdr->launch_rc < 0) { tw_putc(&tw, '-'); tw_u32(&tw, (uint32_t)(-shdr->launch_rc)); }
        else tw_u32(&tw, (uint32_t)shdr->launch_rc);
        tw_puts(&tw, " pid="); tw_u32(&tw, ctrl->linux_pid);
        tw_puts(&tw, " wifi="); tw_u32(&tw, ctrl->wifi_state);
        tw_puts(&tw, " ip="); tw_puts(&tw, ip[0] ? ip : "-"); tw_puts(&tw, "\r\n");
    }
    tw_puts(&tw, "==========================\r\n");

    uint32_t raw_copy_len = 0u;
    int32_t rec_count = 0;
    if (st.ring_ok) {
        raw_copy_len = (st.log_len > S1_MAX_LOG_DUMP) ? S1_MAX_LOG_DUMP : st.log_len;
        for (uint32_t i = 0u; i < raw_copy_len; ++i) s_raw_buf[i] = rd8_ro(st.log_pa + i);
        uint32_t cur = 0u;
        while (cur + 16u <= raw_copy_len) {
            uint32_t ts_lo = rd_le32(&s_raw_buf[cur + 0u]);
            uint32_t ts_hi = rd_le32(&s_raw_buf[cur + 4u]);
            uint16_t rlen  = rd_le16(&s_raw_buf[cur + 8u]);
            uint16_t tlen  = rd_le16(&s_raw_buf[cur + 10u]);
            uint16_t dlen  = rd_le16(&s_raw_buf[cur + 12u]);
            if (rlen < 16u || (rlen & 3u) != 0u || cur + rlen > raw_copy_len ||
                (uint32_t)tlen + (uint32_t)dlen > (uint32_t)rlen - 16u) break;
            uint64_t rem = ((uint64_t)ts_hi << 32) | (uint64_t)ts_lo;
            uint32_t sec = 0u;
            static const uint64_t k_ns[5] = { 10000000000000ULL, 1000000000000ULL, 100000000000ULL, 10000000000ULL, 1000000000ULL };
            static const uint32_t k_sv[5] = { 10000u, 1000u, 100u, 10u, 1u };
            for (uint32_t k = 0u; k < 5u; ++k) while (rem >= k_ns[k]) { rem -= k_ns[k]; sec += k_sv[k]; }
            tw_putc(&tw, '['); tw_u32_pad(&tw, sec, 5u, ' '); tw_putc(&tw, '.');
            tw_u32_pad(&tw, ((uint32_t)rem) / 1000000u, 3u, '0'); tw_puts(&tw, "] ");
            for (uint32_t i = 0u; i < tlen; ++i) {
                uint8_t c = s_raw_buf[cur + 16u + i];
                if (c >= 32u && c < 127u) tw_putc(&tw, (char)c);
                else if (c == '\t') tw_putc(&tw, ' ');
            }
            tw_puts(&tw, "\r\n");
            cur += rlen;
            rec_count++;
            if (rec_count >= 400) break;
        }
    }
    s_txt_buf[tw.pos] = '\0';
    g_last_bytes = tw.pos;
    int rc_txt = write_file_exact(api, "LINUXDMG.TXT", (const uint8_t *)s_txt_buf, tw.pos);
    if (rc_txt != 0) { g_export_rc = -1; return -1; }
    g_export_rc = (rec_count > 0) ? rec_count : 1;
    return 0;
}

/* ---------- LCD UI callbacks ---------- */
static void fmt_web_status(char *buf, uint32_t cap) {
    if (!g_bridge_active) {
        if (g_launch_err == -3) copy_str(buf, cap, "缺少 S1_WEB.ELF|Missing S1_WEB.ELF");
        else if (g_launch_err == -5) copy_str(buf, cap, "读取 ELF 失败|ELF Read Err");
        else if (g_launch_err < 0) copy_str(buf, cap, "启动校验失败|Launch Err");
        else copy_str(buf, cap, "未启动|Stopped");
        return;
    }
    volatile S1BridgeCtrl *ctrl = (volatile S1BridgeCtrl *)(uintptr_t)S1_BRIDGE_CTRL_PA;
    TxtWriter tw = { buf, 0u, cap };
    if (ctrl->magic == S1_BRIDGE_MAGIC && ctrl->linux_ready) {
        char ip[24]; copy_from_vol(ip, sizeof(ip), ctrl->ip_str);
        if (ctrl->wifi_state == S1_WIFI_ST_AP_UP) tw_puts(&tw, "AP ");
        else if (ctrl->wifi_state == S1_WIFI_ST_STA_UP) tw_puts(&tw, "5G ");
        else if (ctrl->wifi_state == S1_WIFI_ST_STARTING) tw_puts(&tw, "连接中 ");
        else if (ctrl->wifi_state == S1_WIFI_ST_ERR) {
            tw_puts(&tw, (ctrl->linux_last_err == -19) ? "请开启蓝牙 " : "失败(查蓝牙) ");
        }
        if (ip[0]) { tw_puts(&tw, ip); tw_puts(&tw, ":8080"); }
        else { tw_puts(&tw, ":8080 H"); tw_u32(&tw, ctrl->linux_heartbeat); }
    } else {
        tw_puts(&tw, "启动中...|Starting...");
    }
    tw.buf[tw.pos] = '\0';
}

static void fmt_wifi_summary(char *buf, uint32_t cap) {
    copy_str(buf, cap, g_sta_ssid[0] ? g_sta_ssid : g_ap_ssid);
}
static void fmt_ap_ssid(char *buf, uint32_t cap)  { copy_str(buf, cap, g_ap_ssid); }
static void fmt_ap_pass(char *buf, uint32_t cap)  { copy_str(buf, cap, g_ap_pass); }
static void fmt_sta_ssid(char *buf, uint32_t cap) { copy_str(buf, cap, g_sta_ssid[0] ? g_sta_ssid : "(未设置)"); }
static void fmt_sta_pass(char *buf, uint32_t cap) { copy_str(buf, cap, g_sta_pass[0] ? "********" : "(无密码)"); }

static void on_text_edit_done(int confirmed, const char *text, void *ctx) {
    if (!confirmed || !text) return;
    uint32_t which = (uint32_t)(uintptr_t)ctx;
    if (which == 1u && text[0]) copy_str(g_ap_ssid,  sizeof(g_ap_ssid),  text);
    else if (which == 2u)       copy_str(g_ap_pass,  sizeof(g_ap_pass),  text);
    else if (which == 3u)       copy_str(g_sta_ssid, sizeof(g_sta_ssid), text);
    else if (which == 4u)       copy_str(g_sta_pass, sizeof(g_sta_pass), text);
    save_wifi_cfg_kv();
    if (g_api && g_api->ui_show_toast) g_api->ui_show_toast("Wi-Fi 配置已保存|Wi-Fi Saved", S1_UI_TOAST_OK);
    if (g_api && g_api->ui_invalidate) g_api->ui_invalidate();
}

static int act_edit_field(void *ctx) {
    if (!g_api || !g_api->ui_open_text_input) return -1;
    uint32_t which = (uint32_t)(uintptr_t)ctx;
    const char *title = (which == 1u) ? "相机热点名 (AP SSID)" :
                        (which == 2u) ? "相机热点密码 (8+位)" :
                        (which == 3u) ? "外部热点名 (5G/STA)" : "外部热点密码";
    const char *init  = (which == 1u) ? g_ap_ssid :
                        (which == 2u) ? g_ap_pass :
                        (which == 3u) ? g_sta_ssid : g_sta_pass;
    return g_api->ui_open_text_input(title, init, 23u, on_text_edit_done, ctx);
}

static void stop_wifi_now(void) {
    if (!g_api) return;
    volatile S1BridgeCtrl *ctrl = (volatile S1BridgeCtrl *)(uintptr_t)S1_BRIDGE_CTRL_PA;
    if (g_bridge_active && ctrl->magic == S1_BRIDGE_MAGIC && ctrl->linux_ready) {
        g_user_stopping = 1u;
        ctrl->want_wifi = S1_WIFI_CMD_STOP;
        if (g_api->ui_show_toast) g_api->ui_show_toast("正在关闭 Wi-Fi...|Stopping Wi-Fi...", S1_UI_TOAST_INFO);
    }
    if (g_api->ui_invalidate) g_api->ui_invalidate();
}

static void on_ap_toggle(int32_t new_val) {
    if (!g_api) { g_ap_on = 0; return; }
    if (new_val) {
        g_sta_on = 0;
        int rc = ensure_web_and_wifi(g_api, S1_WIFI_CMD_START_AP);
        if (rc == 0) {
            g_ap_on = 1;
            if (g_api->ui_show_toast)
                g_api->ui_show_toast("正在启动相机热点...|Starting Camera AP...", S1_UI_TOAST_INFO);
        } else {
            g_ap_on = 0;
            if (g_api->ui_show_toast)
                g_api->ui_show_toast(rc == -3 ? "缺少 S1_WEB.ELF|Missing S1_WEB.ELF" : "启动失败|Launch Failed",
                                     S1_UI_TOAST_WARN);
        }
    } else {
        g_ap_on = 0;
        if (!g_sta_on) stop_wifi_now();
    }
    if (g_api->ui_invalidate) g_api->ui_invalidate();
}

static void on_sta_toggle(int32_t new_val) {
    if (!g_api) { g_sta_on = 0; return; }
    if (new_val) {
        if (!g_sta_ssid[0]) {
            g_sta_on = 0;
            if (g_api->ui_show_toast)
                g_api->ui_show_toast("请先在网络设置中填写外部热点|Set External Wi-Fi First", S1_UI_TOAST_WARN);
            if (g_api->ui_invalidate) g_api->ui_invalidate();
            return;
        }
        g_ap_on = 0;
        int rc = ensure_web_and_wifi(g_api, S1_WIFI_CMD_START_STA);
        if (rc == 0) {
            g_sta_on = 1;
            if (g_api->ui_show_toast)
                g_api->ui_show_toast("正在连接外部热点 (支持5G)...|Joining Wi-Fi...", S1_UI_TOAST_INFO);
        } else {
            g_sta_on = 0;
            if (g_api->ui_show_toast)
                g_api->ui_show_toast(rc == -3 ? "缺少 S1_WEB.ELF|Missing S1_WEB.ELF" : "启动失败|Launch Failed",
                                     S1_UI_TOAST_WARN);
        }
    } else {
        g_sta_on = 0;
        if (!g_ap_on) stop_wifi_now();
    }
    if (g_api->ui_invalidate) g_api->ui_invalidate();
}

static int act_export_dmesg(void *ctx) {
    (void)ctx;
    if (!g_api) return -1;
    int rc = export_linux_dmesg(g_api);
    if (g_api->ui_show_toast)
        g_api->ui_show_toast(rc == 0 ? "已导出 LINUXDMG.TXT|Exported LINUXDMG.TXT" : "导出失败|Export Failed",
                             rc == 0 ? S1_UI_TOAST_OK : S1_UI_TOAST_WARN);
    if (g_api->ui_invalidate) g_api->ui_invalidate();
    return rc;
}

static const S1UiItem G_WIFI_CFG_ITEMS[8] = {
    { .type = S1_UI_ACTION, .label = "修改相机热点名 (AP)|Edit AP SSID",
      .u.action = { "编辑|EDIT", act_edit_field, (void *)1u } },
    { .type = S1_UI_INFO,   .label = "当前 AP 名称|AP SSID", .u.info = { 0u, fmt_ap_ssid } },
    { .type = S1_UI_ACTION, .label = "修改相机热点密码|Edit AP Password",
      .u.action = { "编辑|EDIT", act_edit_field, (void *)2u } },
    { .type = S1_UI_INFO,   .label = "当前 AP 密码|AP Pass", .u.info = { 0u, fmt_ap_pass } },
    { .type = S1_UI_ACTION, .label = "修改外部热点名 (5G)|Edit External SSID",
      .u.action = { "编辑|EDIT", act_edit_field, (void *)3u } },
    { .type = S1_UI_INFO,   .label = "外部热点名|External SSID", .u.info = { 0u, fmt_sta_ssid } },
    { .type = S1_UI_ACTION, .label = "修改外部热点密码|Edit External Pass",
      .u.action = { "编辑|EDIT", act_edit_field, (void *)4u } },
    { .type = S1_UI_INFO,   .label = "外部热点密码|External Pass", .u.info = { 0u, fmt_sta_pass } },
};
static const S1UiPage G_WIFI_CFG_PAGE = { "网络设置 (AP / 5G)|Wi-Fi Settings", G_WIFI_CFG_ITEMS, 8u };

static const S1UiItem G_REMOTE_ITEMS[5] = {
    { .type = S1_UI_TOGGLE,  .label = "相机热点 (AP + Web)|Camera AP + Web",
      .u.toggle = { &g_ap_on, on_ap_toggle } },
    { .type = S1_UI_TOGGLE,  .label = "连接外部热点 (5G + Web)|External 5G Wi-Fi",
      .u.toggle = { &g_sta_on, on_sta_toggle } },
    { .type = S1_UI_SUBPAGE, .label = "网络设置|Wi-Fi Settings",
      .u.subpage = { &G_WIFI_CFG_PAGE, fmt_wifi_summary } },
    { .type = S1_UI_INFO,    .label = "服务地址与状态|Status & URL",
      .u.info = { 500u, fmt_web_status } },
    { .type = S1_UI_ACTION,  .label = "导出 Linux 诊断日志|Export Linux dmesg",
      .u.action = { "导出|LOG", act_export_dmesg, 0 } },
};

static const S1UiItem G_REMOTE_FLOAT[2] = {
    { .type = S1_UI_TOGGLE, .label = "相机热点 (AP)|CAMERA AP",
      .u.toggle = { &g_ap_on, on_ap_toggle } },
    { .type = S1_UI_TOGGLE, .label = "外部 5G 热点|EXT 5G WIFI",
      .u.toggle = { &g_sta_on, on_sta_toggle } },
};

static const S1UiPluginDesc G_REMOTE_DESC = {
    .tab_title        = "REMOTE",
    .main_items       = G_REMOTE_ITEMS,
    .main_count       = 5u,
    .float_items      = G_REMOTE_FLOAT,
    .float_count      = 2u,
    .default_hotkey   = S1_UI_HOTKEY_EXPOSE,
    .default_float_en = 0u,
};

__attribute__((section(".text.plugin_init")))
int plugin_init(const S1SdkApi *api) {
    if (!api || api->abi_major != S1_SDK_ABI_MAJOR) return -1;
    g_api = api;
    if (api->kv_open_self) {
        g_kv = api->kv_open_self();
        load_wifi_cfg_kv();
    }
    if (api->abi_minor >= 3u && api->deinit_register) {
        (void)api->deinit_register(remote_deinit_cb, 0);
    }
    if (api->abi_minor >= 1u && api->ui_register_plugin) {
        if (api->ui_register_plugin(&G_REMOTE_DESC) < 0) return -2;
    }
    api->log_str("REMOTE_READY");
    return 0;
}
