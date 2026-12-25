/* LINUX.S1P (Slot 4 @ 0x00E90000): Linux CPU3 Probe + On-Demand Wi-Fi Web Bridge.
 *
 * Boot behavior: 100% READ-ONLY (zero writes to Linux RAM, zero hooks, zero NAND).
 * On-demand action ("Start Wi-Fi Web :8080"):
 *   1. Stages <drive>:\S1_WEB.ELF into unused slram1 tail RAM (0x81060000).
 *   2. Initializes RTOS <-> Linux shared memory bridge at 0x81000000 (slram1 tail).
 *   3. Copies one-shot self-unhooking kworker stub into permanent _etext zero cave
 *      (0x82498900) and triggers it once via run_timer_softirq (0x8205BD20),
 *      which immediately restores 0xC005BD20 on first hit (~10 ms).
 *   4. Services Linux HTTP file/status RPCs safely on uiTSK via s1_sched (50 ms)
 *      using api->fs_* / api->vfs_* (zero dual-core SD/CFexpress contention).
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

/* Verified DC-S1 V2.40 Linux 3.18.18 physical addresses */
#define S1_LINUX_GETTER_PA    0x8204F920u /* log_buf_addr_get */
#define S1_LINUX_BANNER_PA    0x8237C06Du /* linux_banner */
#define S1_LINUX_LOG_PTR_PA   0x824E4918u /* log_buf pointer */
#define S1_LINUX_LOG_LEN_PA   0x824E492Cu /* log_buf_len */

/* One-shot self-unhooking bootstrap target & cave */
#define S1_K_TIMER_SOFTIRQ_PA 0x8205BD20u /* VA 0xC005BD20 */
#define S1_K_TIMER_ORIG_INSN  0xE92D43F7u /* push {r0,r1,r2,r4,r5,r6,r7,r8,r9,lr} */
#define S1_K_STUB_CAVE_PA     0x82498900u /* VA 0xC0498900 (permanent _etext zero cave) */
#define S1_K_TIMER_BRANCH_B   0xEA10F2F6u /* ARM `b 0xC0498900` from 0xC005BD20 */

#define S1_MAX_LOG_DUMP       0x00004000u /* 16 KiB raw ring */
#define S1_TXT_BUF_CAP        0x00005000u /* 20 KiB decoded text */
#define S1_IO_CHUNK_SIZE      0x00002000u /*  8 KiB 64B-aligned DMA bounce */

typedef int32_t (*fw_vfs_write64_fn)(void *, const void *, uint32_t);
#define FW_VFS_WRITE64 ((fw_vfs_write64_fn)(uintptr_t)(S1_FW_VFS_WRITE64 | 1u))

static const S1SdkApi *g_api = 0;

static uint8_t s_raw_buf[S1_MAX_LOG_DUMP]  __attribute__((aligned(64)));
static char    s_txt_buf[S1_TXT_BUF_CAP]   __attribute__((aligned(64)));
static uint8_t s_io_chunk[S1_IO_CHUNK_SIZE] __attribute__((aligned(64)));

static int32_t   g_export_rc     = 0;
static uint32_t  g_last_bytes    = 0u;
static uint8_t   g_bridge_active = 0u;
static S1SchedId g_sched_id      = S1_SCHED_INVALID_ID;
static int32_t   g_launch_err    = 0;

typedef struct LinuxProbeState {
    uint32_t ttbr0;
    uint32_t l1_slram0;
    uint32_t l1_slram1;
    uint32_t l1_bridge;
    uint32_t l1_linux;
    uint32_t slram0_magic;
    uint32_t slram1_magic;
    uint32_t getter_w0;
    uint32_t getter_w3;
    uint32_t log_ptr_va;
    uint32_t log_len;
    uint32_t log_pa;
    uint8_t  mmu_ok;
    uint8_t  bridge_mmu_ok;
    uint8_t  banner_ok;
    uint8_t  getter_ok;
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

static inline uint32_t rd32_ro(uint32_t addr) {
    return *(const volatile uint32_t *)(uintptr_t)addr;
}

static inline uint8_t rd8_ro(uint32_t addr) {
    return *(const volatile uint8_t *)(uintptr_t)addr;
}

static uint32_t read_l1_desc(uint32_t ttbr0_base, uint32_t va) {
    uint32_t idx = va >> 20;
    return rd32_ro(ttbr0_base + (idx << 2));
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
    uint8_t ok_br  = ((st->l1_bridge & 3u) == 2u) && ((st->l1_bridge & 0xFFF00000u) == S1_BRIDGE_CTRL_PA);
    uint8_t ok_lin = ((st->l1_linux  & 3u) == 2u) && ((st->l1_linux  & 0xFFF00000u) == S1_LINUX_RAM_PA);

    uint32_t l1_lin4 = read_l1_desc(l1_base, 0x82400000u);
    uint8_t ok_lin4  = ((l1_lin4 & 3u) == 2u) && ((l1_lin4 & 0xFFF00000u) == 0x82400000u);

    if (ok_s0) st->slram0_magic = rd32_ro(S1_SLRAM0_PA);
    if (ok_s1) st->slram1_magic = rd32_ro(S1_SLRAM1_PA);
    st->bridge_mmu_ok = ok_br;

    if (!ok_lin || !ok_lin4) return;
    st->mmu_ok = 1u;

    static const char k_banner[14] = "Linux version";
    uint8_t b_match = 1u;
    for (uint32_t i = 0u; i < 13u; ++i) {
        if (rd8_ro(S1_LINUX_BANNER_PA + i) != (uint8_t)k_banner[i]) {
            b_match = 0u;
            break;
        }
    }
    st->banner_ok = b_match;

    st->getter_w0 = rd32_ro(S1_LINUX_GETTER_PA);
    st->getter_w3 = rd32_ro(S1_LINUX_GETTER_PA + 12u);
    if (st->getter_w0 == 0xE59F3004u && st->getter_w3 == 0xC04E4918u) {
        st->getter_ok = 1u;
    }

    st->log_ptr_va = rd32_ro(S1_LINUX_LOG_PTR_PA);
    st->log_len    = rd32_ro(S1_LINUX_LOG_LEN_PA);

    if (st->log_ptr_va >= S1_LINUX_VA_BASE &&
        st->log_len >= 0x1000u &&
        st->log_len <= S1_LINUX_RAM_SIZE) {
        uint32_t off = st->log_ptr_va - S1_LINUX_VA_BASE;
        if (off <= S1_LINUX_RAM_SIZE - st->log_len) {
            uint32_t pa = S1_LINUX_RAM_PA + off;
            uint32_t l1_ring = read_l1_desc(l1_base, pa);
            if ((l1_ring & 3u) == 2u && (l1_ring & 0xFFF00000u) == (pa & 0xFFF00000u)) {
                st->log_pa  = pa;
                st->ring_ok = 1u;
            }
        }
    }
}

/* ---------- Minimal string/number formatting helpers ---------- */
typedef struct TxtWriter {
    char    *buf;
    uint32_t pos;
    uint32_t cap;
} TxtWriter;

static void tw_putc(TxtWriter *w, char c) {
    if (w->pos + 1u < w->cap) w->buf[w->pos++] = c;
}
static void tw_puts(TxtWriter *w, const char *s) {
    while (*s) tw_putc(w, *s++);
}
static void tw_hex32(TxtWriter *w, uint32_t v) {
    static const char hex[16] = "0123456789ABCDEF";
    tw_puts(w, "0x");
    for (int shift = 28; shift >= 0; shift -= 4)
        tw_putc(w, hex[(v >> shift) & 0xFu]);
}
static void tw_u32(TxtWriter *w, uint32_t v) {
    char tmp[12];
    uint32_t n = 0u;
    if (v == 0u) { tw_putc(w, '0'); return; }
    while (v > 0u && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u) tw_putc(w, tmp[--n]);
}
static void tw_u32_pad(TxtWriter *w, uint32_t v, uint32_t width, char pad) {
    char tmp[12];
    uint32_t n = 0u;
    if (v == 0u) tmp[n++] = '0';
    else {
        while (v > 0u && n < sizeof(tmp)) {
            tmp[n++] = (char)('0' + (v % 10u));
            v /= 10u;
        }
    }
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

static uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static char get_drive_char(const S1SdkApi *api) {
    uint8_t d = (api && api->boot_env) ? api->boot_env->drive_idx : 0u;
    return (d == 1u) ? 'B' : ((d == 2u) ? 'C' : 'A');
}

static int write_file_exact(const S1SdkApi *api, const char *filename, const uint8_t *data, uint32_t len) {
    char path[24];
    path[0] = get_drive_char(api);
    path[1] = ':';
    path[2] = '\\';
    uint32_t p = 3u;
    while (*filename && p + 1u < sizeof(path)) path[p++] = *filename++;
    path[p] = '\0';

    uint32_t handle[8];
    if (api->vfs_open64(handle, path, S1_VFS_DISP_CREATE_ALWAYS, S1_VFS_MODE_WRITE_ONLY) != 0)
        return -1;

    api->dcache_clean((uint32_t)(uintptr_t)data, len);
    uint32_t done = 0u;
    int ok = 1;
    while (done < len) {
        int32_t w = FW_VFS_WRITE64(handle, data + done, len - done);
        if (w <= 0) { ok = 0; break; }
        done += (uint32_t)w;
    }
    api->vfs_close64(handle);
    return ok ? 0 : -2;
}

/* ---------- RTOS RPC Service (runs safely on uiTSK every 50 ms) ---------- */
typedef struct LsJsonCtx {
    TxtWriter tw;
    uint32_t  count;
} LsJsonCtx;

static int ls_json_cb(const S1DirEntry *ent, void *ctx) {
    LsJsonCtx *c = (LsJsonCtx *)ctx;
    if (c->tw.pos + 96u >= c->tw.cap) return 0;
    if (c->count > 0u) tw_putc(&c->tw, ',');
    tw_puts(&c->tw, "{\"name\":");
    tw_json_str(&c->tw, ent->name);
    tw_puts(&c->tw, ",\"size\":");
    tw_u32(&c->tw, (uint32_t)ent->size);
    tw_puts(&c->tw, ",\"dir\":");
    tw_putc(&c->tw, (ent->attr & S1_FS_ATTR_DIR) ? '1' : '0');
    tw_putc(&c->tw, '}');
    c->count++;
    return 1;
}

static void service_bridge_rpc(volatile S1BridgeCtrl *ctrl) {
    volatile uint8_t *data_buf = (volatile uint8_t *)(uintptr_t)S1_BRIDGE_DATA_PA;
    char path[128];
    for (uint32_t i = 0u; i < sizeof(path) - 1u; ++i) {
        path[i] = ctrl->path[i];
        if (!path[i]) break;
    }
    path[sizeof(path) - 1u] = '\0';

    uint32_t cmd = ctrl->cmd;
    int32_t  st  = S1_BR_ERR_UNSUP;
    uint32_t out_len = 0u;

    if (cmd == S1_BR_CMD_PING) {
        st = S1_BR_OK;
    } else if (cmd == S1_BR_CMD_LS) {
        if (g_api->fs_dir_list) {
            LsJsonCtx lc;
            lc.tw.buf = (char *)(uintptr_t)S1_BRIDGE_DATA_PA;
            lc.tw.pos = 0u;
            lc.tw.cap = S1_BRIDGE_DATA_SIZE - 4u;
            lc.count  = 0u;
            tw_putc(&lc.tw, '[');
            int rc = g_api->fs_dir_list(path, ls_json_cb, &lc);
            tw_putc(&lc.tw, ']');
            lc.tw.buf[lc.tw.pos] = '\0';
            if (rc >= 0) {
                st = S1_BR_OK;
                out_len = lc.tw.pos;
            } else {
                st = S1_BR_ERR_OPEN;
            }
        }
    } else if (cmd == S1_BR_CMD_READ_FILE) {
        uint32_t off = ctrl->arg0;
        uint32_t want = ctrl->arg1;
        if (want == 0u || want > S1_BRIDGE_DATA_SIZE) want = S1_BRIDGE_DATA_SIZE;

        uint32_t h[8];
        if (g_api->vfs_open64(h, path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) == 0) {
            int64_t fsz = g_api->vfs_size64 ? g_api->vfs_size64(h) : 0;
            if (fsz < 0) fsz = 0;
            ctrl->arg1 = (uint32_t)fsz;
            if (off > 0u && g_api->vfs_seek64) {
                (void)g_api->vfs_seek64(h, (int64_t)off, S1_FS_SEEK_SET);
            }
            uint32_t got_total = 0u;
            while (got_total < want) {
                uint32_t chunk = want - got_total;
                if (chunk > S1_IO_CHUNK_SIZE) chunk = S1_IO_CHUNK_SIZE;
                g_api->dcache_clean_inv((uint32_t)(uintptr_t)s_io_chunk, chunk);
                int32_t n = g_api->vfs_read64(h, s_io_chunk, chunk);
                g_api->dcache_clean_inv((uint32_t)(uintptr_t)s_io_chunk, chunk);
                if (n <= 0) break;
                for (uint32_t i = 0u; i < (uint32_t)n; ++i)
                    data_buf[got_total + i] = s_io_chunk[i];
                got_total += (uint32_t)n;
                if ((uint32_t)n < chunk) break;
            }
            g_api->vfs_close64(h);
            out_len = got_total;
            st = S1_BR_OK;
        } else {
            st = S1_BR_ERR_OPEN;
        }
    } else if (cmd == S1_BR_CMD_WRITE_FILE) {
        uint32_t off = ctrl->arg0;
        uint32_t len = ctrl->data_len;
        if (len > S1_BRIDGE_DATA_SIZE) {
            st = S1_BR_ERR_OVERFLOW;
        } else {
            uint32_t h[8];
            uint32_t disp = (off == 0u) ? S1_VFS_DISP_CREATE_ALWAYS : S1_VFS_DISP_OPEN_EXISTING;
            if (g_api->vfs_open64(h, path, disp, S1_VFS_MODE_WRITE_ONLY) == 0) {
                if (off > 0u && g_api->vfs_seek64) {
                    (void)g_api->vfs_seek64(h, (int64_t)off, S1_FS_SEEK_SET);
                }
                uint32_t done = 0u;
                int ok = 1;
                while (done < len) {
                    uint32_t chunk = len - done;
                    if (chunk > S1_IO_CHUNK_SIZE) chunk = S1_IO_CHUNK_SIZE;
                    for (uint32_t i = 0u; i < chunk; ++i)
                        s_io_chunk[i] = data_buf[done + i];
                    g_api->dcache_clean((uint32_t)(uintptr_t)s_io_chunk, chunk);
                    int32_t w = FW_VFS_WRITE64(h, s_io_chunk, chunk);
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
        st = (g_api->fs_unlink && g_api->fs_unlink(path) == 0) ? S1_BR_OK : S1_BR_ERR_IO;
    } else if (cmd == S1_BR_CMD_MKDIR) {
        st = (g_api->fs_mkdir && g_api->fs_mkdir(path) == 0) ? S1_BR_OK : S1_BR_ERR_IO;
    } else if (cmd == S1_BR_CMD_KV_FLUSH) {
        st = (g_api->kv_flush && g_api->kv_flush() == S1_KV_OK) ? S1_BR_OK : S1_BR_ERR_IO;
    }

    ctrl->status   = st;
    ctrl->data_len = out_len;
#if defined(__arm__)
    __asm__ volatile("dmb sy" ::: "memory");
#endif
    ctrl->ack_seq  = ctrl->req_seq;
}

static void bridge_sched_tick(void *ctx) {
    (void)ctx;
    if (!g_bridge_active || !g_api) return;
    volatile S1BridgeCtrl *ctrl = (volatile S1BridgeCtrl *)(uintptr_t)S1_BRIDGE_CTRL_PA;
    if (ctrl->magic != S1_BRIDGE_MAGIC) return;

    ctrl->rtos_heartbeat++;
    if (g_api->core_state) {
        ctrl->rtos_plugins = g_api->core_state->plugins_loaded;
        ctrl->rtos_hooks   = g_api->core_state->active_hooks;
    }
    if (ctrl->req_seq != ctrl->ack_seq) {
        service_bridge_rpc(ctrl);
    }
}

static void linux_deinit_cb(void *ctx, uint32_t reason) {
    (void)ctx;
    (void)reason;
    g_bridge_active = 0u;
    if (g_api && g_api->sched_del_timer && g_sched_id != S1_SCHED_INVALID_ID) {
        g_api->sched_del_timer(g_sched_id);
        g_sched_id = S1_SCHED_INVALID_ID;
    }
}

/* ---------- On-demand pure-RAM launcher for S1_WEB.ELF ---------- */
static int start_linux_web_service(const S1SdkApi *api, uint32_t auto_ap) {
    LinuxProbeState st;
    probe_linux_ro(&st);
    if (!st.mmu_ok || !st.bridge_mmu_ok || !st.banner_ok) {
        g_launch_err = -1;
        return -1;
    }

    /* Check if s1_web is already running */
    volatile S1BridgeCtrl *ctrl = (volatile S1BridgeCtrl *)(uintptr_t)S1_BRIDGE_CTRL_PA;
    if (ctrl->magic == S1_BRIDGE_MAGIC && ctrl->linux_ready && ctrl->linux_pid > 0u) {
        g_bridge_active = 1u;
        if (auto_ap) ctrl->want_ap = 1u;
        g_launch_err = 0;
        return 0;
    }

    /* Verify stock run_timer_softirq first instruction before touching anything */
    uint32_t orig_insn = rd32_ro(S1_K_TIMER_SOFTIRQ_PA);
    if (orig_insn != S1_K_TIMER_ORIG_INSN && orig_insn != S1_K_TIMER_BRANCH_B) {
        g_launch_err = -2;
        return -2;
    }

    /* Read <drive>:\S1_WEB.ELF into slram1 tail staging buffer @ 0x81060000 */
    char elf_path[24];
    elf_path[0] = get_drive_char(api);
    elf_path[1] = ':'; elf_path[2] = '\\';
    const char *fn = "S1_WEB.ELF";
    uint32_t p = 3u;
    while (*fn) elf_path[p++] = *fn++;
    elf_path[p] = '\0';

    uint32_t h[8];
    if (api->vfs_open64(h, elf_path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0) {
        g_launch_err = -3; /* S1_WEB.ELF missing on card */
        return -3;
    }

    volatile uint8_t *stage_buf = (volatile uint8_t *)(uintptr_t)S1_ELF_STAGE_BUF_PA;
    uint32_t total = 0u;
    while (total < S1_ELF_STAGE_MAX_SIZE) {
        uint32_t chunk = S1_ELF_STAGE_MAX_SIZE - total;
        if (chunk > S1_IO_CHUNK_SIZE) chunk = S1_IO_CHUNK_SIZE;
        api->dcache_clean_inv((uint32_t)(uintptr_t)s_io_chunk, chunk);
        int32_t n = api->vfs_read64(h, s_io_chunk, chunk);
        api->dcache_clean_inv((uint32_t)(uintptr_t)s_io_chunk, chunk);
        if (n <= 0) break;
        for (uint32_t i = 0u; i < (uint32_t)n; ++i) stage_buf[total + i] = s_io_chunk[i];
        total += (uint32_t)n;
        if ((uint32_t)n < chunk) break;
    }
    api->vfs_close64(h);

    /* Validate ELF magic (0x7F 'E' 'L' 'F') */
    if (total < 64u || stage_buf[0] != 0x7Fu || stage_buf[1] != 'E' ||
        stage_buf[2] != 'L' || stage_buf[3] != 'F') {
        g_launch_err = -4;
        return -4;
    }

    /* Populate S1ElfStageHdr @ 0x8105F000 */
    volatile S1ElfStageHdr *shdr = (volatile S1ElfStageHdr *)(uintptr_t)S1_ELF_STAGE_HDR_PA;
    shdr->elf_size     = total;
    shdr->elf_crc32    = 0u;
    shdr->launch_state = 0u;
    shdr->launch_rc    = 0;
    shdr->kworker_hits = 0u;
    shdr->magic        = S1_ELF_STAGE_MAGIC;

    /* Initialize S1BridgeCtrl @ 0x81000000 */
    volatile uint32_t *cp = (volatile uint32_t *)(uintptr_t)S1_BRIDGE_CTRL_PA;
    for (uint32_t i = 0u; i < sizeof(S1BridgeCtrl) / 4u; ++i) cp[i] = 0u;
    ctrl->version         = S1_BRIDGE_VERSION;
    ctrl->rtos_drive_char = (uint32_t)(uint8_t)get_drive_char(api);
    ctrl->rtos_plugins    = api->core_state ? api->core_state->plugins_loaded : 0u;
    ctrl->rtos_hooks      = api->core_state ? api->core_state->active_hooks : 0u;
    ctrl->want_ap         = auto_ap ? 1u : 0u;
    ctrl->rtos_ready      = 1u;
    ctrl->magic           = S1_BRIDGE_MAGIC;

    /* Register 50 ms uiTSK RPC timer if not yet registered */
    g_bridge_active = 1u;
    if (g_sched_id == S1_SCHED_INVALID_ID && api->abi_minor >= 3u && api->sched_add_timer) {
        g_sched_id = api->sched_add_timer(50u, bridge_sched_tick, 0);
    }

    /* Copy self-unhooking kworker stub into permanent _etext zero cave @ 0x82498900 */
    volatile uint8_t *cave = (volatile uint8_t *)(uintptr_t)S1_K_STUB_CAVE_PA;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(k_s1_kstub_blob); ++i) {
        cave[i] = k_s1_kstub_blob[i];
    }
    if (api->dcache_clean_inv)
        api->dcache_clean_inv(S1_K_STUB_CAVE_PA, (uint32_t)sizeof(k_s1_kstub_blob));

    /* Arm one-shot trigger AND broadcast Inner-Shareable I-cache invalidate (ICIALLUIS)
     * + L2 D-cache clean/inv so CPU3 (Linux) immediately fetches the branch! */
    *(volatile uint32_t *)(uintptr_t)S1_K_TIMER_SOFTIRQ_PA = S1_K_TIMER_BRANCH_B;
    if (api->dcache_clean_inv)
        api->dcache_clean_inv(S1_K_TIMER_SOFTIRQ_PA, 4u);
    if (api->icache_sync_smp)
        api->icache_sync_smp(S1_K_TIMER_SOFTIRQ_PA, 4u);
#if defined(__arm__)
    __asm__ volatile("dsb sy\n\tisb" ::: "memory");
#endif

    g_launch_err = 0;
    api->log_str("LINUX_WEB_ARMED");
    return 0;
}

/* ---------- Read-only dmesg export (unchanged, always available) ---------- */
static int export_linux_dmesg(const S1SdkApi *api) {
    LinuxProbeState st;
    probe_linux_ro(&st);

    TxtWriter tw = { s_txt_buf, 0u, S1_TXT_BUF_CAP };
    tw_puts(&tw, "=== DC-S1 Linux Probe (LINUX.S1P) ===\r\n");
    tw_puts(&tw, "TTBR0      = "); tw_hex32(&tw, st.ttbr0); tw_puts(&tw, "\r\n");
    tw_puts(&tw, "L1[0x804]  = "); tw_hex32(&tw, st.l1_slram0);
    tw_puts(&tw, "  slram0="); tw_hex32(&tw, st.slram0_magic); tw_puts(&tw, "\r\n");
    tw_puts(&tw, "L1[0x807]  = "); tw_hex32(&tw, st.l1_slram1);
    tw_puts(&tw, "  slram1="); tw_hex32(&tw, st.slram1_magic); tw_puts(&tw, "\r\n");
    tw_puts(&tw, "L1[0x810]  = "); tw_hex32(&tw, st.l1_bridge);
    tw_puts(&tw, "  br_ok="); tw_u32(&tw, st.bridge_mmu_ok); tw_puts(&tw, "\r\n");
    tw_puts(&tw, "L1[0x820]  = "); tw_hex32(&tw, st.l1_linux);
    tw_puts(&tw, "  mmu_ok="); tw_u32(&tw, st.mmu_ok);
    tw_puts(&tw, " banner_ok="); tw_u32(&tw, st.banner_ok); tw_puts(&tw, "\r\n");
    if (st.mmu_ok) {
        tw_puts(&tw, "timer_insn = "); tw_hex32(&tw, rd32_ro(S1_K_TIMER_SOFTIRQ_PA));
        tw_puts(&tw, "  cave0="); tw_hex32(&tw, rd32_ro(S1_K_STUB_CAVE_PA)); tw_puts(&tw, "\r\n");
    }
    if (st.bridge_mmu_ok) {
        volatile S1ElfStageHdr *shdr = (volatile S1ElfStageHdr *)(uintptr_t)S1_ELF_STAGE_HDR_PA;
        volatile S1BridgeCtrl  *ctrl = (volatile S1BridgeCtrl *)(uintptr_t)S1_BRIDGE_CTRL_PA;
        tw_puts(&tw, "stage_hdr  = magic="); tw_hex32(&tw, shdr->magic);
        tw_puts(&tw, " sz="); tw_u32(&tw, shdr->elf_size);
        tw_puts(&tw, " st="); tw_u32(&tw, shdr->launch_state);
        tw_puts(&tw, " kh="); tw_u32(&tw, shdr->kworker_hits);
        tw_puts(&tw, " rc=");
        if (shdr->launch_rc < 0) { tw_putc(&tw, '-'); tw_u32(&tw, (uint32_t)(-shdr->launch_rc)); }
        else tw_u32(&tw, (uint32_t)shdr->launch_rc);
        tw_puts(&tw, "\r\n");
        tw_puts(&tw, "bridge     = magic="); tw_hex32(&tw, ctrl->magic);
        tw_puts(&tw, " l_rdy="); tw_u32(&tw, ctrl->linux_ready);
        tw_puts(&tw, " pid="); tw_u32(&tw, ctrl->linux_pid);
        tw_puts(&tw, " hb="); tw_u32(&tw, ctrl->linux_heartbeat);
        tw_puts(&tw, " ap="); tw_u32(&tw, ctrl->ap_state);
        tw_puts(&tw, " err=");
        if (ctrl->linux_last_err < 0) { tw_putc(&tw, '-'); tw_u32(&tw, (uint32_t)(-ctrl->linux_last_err)); }
        else tw_u32(&tw, (uint32_t)ctrl->linux_last_err);
        tw_puts(&tw, "\r\n");
    }
    tw_puts(&tw, "=====================================\r\n");

    uint32_t raw_copy_len = 0u;
    int32_t rec_count = 0;
    if (st.ring_ok) {
        raw_copy_len = (st.log_len > S1_MAX_LOG_DUMP) ? S1_MAX_LOG_DUMP : st.log_len;
        for (uint32_t i = 0u; i < raw_copy_len; ++i) s_raw_buf[i] = rd8_ro(st.log_pa + i);

        uint32_t cur = 0u;
        while (cur + 16u <= raw_copy_len) {
            uint32_t ts_lo    = rd_le32(&s_raw_buf[cur + 0u]);
            uint32_t ts_hi    = rd_le32(&s_raw_buf[cur + 4u]);
            uint16_t rec_len  = rd_le16(&s_raw_buf[cur + 8u]);
            uint16_t text_len = rd_le16(&s_raw_buf[cur + 10u]);
            uint16_t dict_len = rd_le16(&s_raw_buf[cur + 12u]);
            if (rec_len < 16u || (rec_len & 3u) != 0u ||
                cur + rec_len > raw_copy_len ||
                (uint32_t)text_len + (uint32_t)dict_len > (uint32_t)rec_len - 16u) break;

            uint64_t rem = ((uint64_t)ts_hi << 32) | (uint64_t)ts_lo;
            uint32_t sec = 0u;
            static const uint64_t k_sec_ns[5] = {
                10000000000000ULL, 1000000000000ULL, 100000000000ULL, 10000000000ULL, 1000000000ULL
            };
            static const uint32_t k_sec_val[5] = { 10000u, 1000u, 100u, 10u, 1u };
            for (uint32_t k = 0u; k < 5u; ++k) {
                while (rem >= k_sec_ns[k]) { rem -= k_sec_ns[k]; sec += k_sec_val[k]; }
            }
            uint32_t ms = ((uint32_t)rem) / 1000000u;

            tw_putc(&tw, '['); tw_u32_pad(&tw, sec, 5u, ' '); tw_putc(&tw, '.');
            tw_u32_pad(&tw, ms, 3u, '0'); tw_puts(&tw, "] ");
            for (uint32_t i = 0u; i < text_len; ++i) {
                uint8_t c = s_raw_buf[cur + 16u + i];
                if (c >= 32u && c < 127u) tw_putc(&tw, (char)c);
                else if (c == '\t') tw_putc(&tw, ' ');
            }
            tw_puts(&tw, "\r\n");
            cur += rec_len;
            rec_count++;
            if (rec_count >= 512) break;
        }
    }

    s_txt_buf[tw.pos] = '\0';
    g_last_bytes = tw.pos;
    int rc_txt = write_file_exact(api, "LINUXDMG.TXT", (const uint8_t *)s_txt_buf, tw.pos);
    int rc_bin = (raw_copy_len > 0u) ? write_file_exact(api, "LINUXLOG.BIN", s_raw_buf, raw_copy_len) : 0;
    if (rc_txt != 0 || rc_bin != 0) { g_export_rc = -1; return -1; }
    g_export_rc = (rec_count > 0) ? rec_count : 1;
    return 0;
}

/* ---------- UI formatters & actions ---------- */
static void copy_str(char *dst, uint32_t cap, const char *s) {
    uint32_t i = 0u;
    while (s[i] && i + 1u < cap) { dst[i] = s[i]; i++; }
    if (cap) dst[i] = '\0';
}

static void fmt_web_status(char *buf, uint32_t cap) {
    if (!g_bridge_active) {
        if (g_launch_err == -3) copy_str(buf, cap, "缺少 S1_WEB.ELF|Missing S1_WEB.ELF");
        else if (g_launch_err < 0) copy_str(buf, cap, "启动校验失败|Launch Err");
        else copy_str(buf, cap, "未启动 (纯只读)|Stopped (RO)");
        return;
    }
    volatile S1BridgeCtrl  *ctrl = (volatile S1BridgeCtrl *)(uintptr_t)S1_BRIDGE_CTRL_PA;
    volatile S1ElfStageHdr *shdr = (volatile S1ElfStageHdr *)(uintptr_t)S1_ELF_STAGE_HDR_PA;
    TxtWriter tw = { buf, 0u, cap };
    if (ctrl->magic == S1_BRIDGE_MAGIC && ctrl->linux_ready) {
        if (ctrl->ap_state == 2u) tw_puts(&tw, "AP开 ");
        else if (ctrl->ap_state == 1u) tw_puts(&tw, "AP中 ");
        tw_puts(&tw, ":8080 P");
        tw_u32(&tw, ctrl->linux_pid);
        tw_puts(&tw, " H");
        tw_u32(&tw, ctrl->linux_heartbeat);
        tw_puts(&tw, " R");
        tw_u32(&tw, ctrl->linux_req_count);
    } else if (shdr->magic == S1_ELF_STAGE_MAGIC) {
        tw_puts(&tw, "ST=");
        tw_u32(&tw, shdr->launch_state);
        tw_puts(&tw, " K=");
        tw_u32(&tw, shdr->kworker_hits);
        tw_puts(&tw, " RC=");
        if (shdr->launch_rc < 0) { tw_putc(&tw, '-'); tw_u32(&tw, (uint32_t)(-shdr->launch_rc)); }
        else tw_u32(&tw, (uint32_t)shdr->launch_rc);
    } else {
        tw_puts(&tw, "启动中...|Starting...");
    }
    tw.buf[tw.pos] = '\0';
}

static void fmt_kernel_status(char *buf, uint32_t cap) {
    LinuxProbeState st;
    probe_linux_ro(&st);
    if (!st.mmu_ok) copy_str(buf, cap, "MMU 未映射|MMU Unmapped");
    else if (st.banner_ok && st.ring_ok) copy_str(buf, cap, "3.18.18 就绪|3.18.18 OK");
    else copy_str(buf, cap, "签名不匹配|Sig Mismatch");
}

static void fmt_export_status(char *buf, uint32_t cap) {
    if (g_export_rc == 0) { copy_str(buf, cap, "待机|Idle"); return; }
    if (g_export_rc < 0)  { copy_str(buf, cap, "写卡失败|Failed"); return; }
    TxtWriter tw = { buf, 0u, cap };
    tw_puts(&tw, "OK "); tw_u32(&tw, (uint32_t)g_export_rc);
    tw_puts(&tw, "L / "); tw_u32(&tw, g_last_bytes); tw_puts(&tw, "B");
    tw.buf[tw.pos] = '\0';
}

static int act_start_ap_web(void *ctx) {
    (void)ctx;
    if (!g_api) return -1;
    int rc = start_linux_web_service(g_api, 1u);
    if (g_api->ui_show_toast) {
        if (rc == 0) {
            g_api->ui_show_toast(
                "热点 Lumix-S1-Mod / 12345678\n网页 http://192.168.54.1:8080|AP Lumix-S1-Mod / 12345678",
                S1_UI_TOAST_OK);
        } else if (rc == -3) {
            g_api->ui_show_toast("卡根目录缺少 S1_WEB.ELF|Missing S1_WEB.ELF", S1_UI_TOAST_WARN);
        } else {
            g_api->ui_show_toast("启动失败，请导出日志|Launch Failed", S1_UI_TOAST_WARN);
        }
    }
    if (g_api->ui_invalidate) g_api->ui_invalidate();
    return rc;
}

static int act_stop_ap(void *ctx) {
    (void)ctx;
    if (!g_api) return -1;
    volatile S1BridgeCtrl *ctrl = (volatile S1BridgeCtrl *)(uintptr_t)S1_BRIDGE_CTRL_PA;
    if (g_bridge_active && ctrl->magic == S1_BRIDGE_MAGIC && ctrl->linux_ready) {
        ctrl->want_ap = 2u;
        if (g_api->ui_show_toast)
            g_api->ui_show_toast("正在关闭热点...|Stopping AP...", S1_UI_TOAST_OK);
    } else if (g_api->ui_show_toast) {
        g_api->ui_show_toast("服务未运行|Service Not Running", S1_UI_TOAST_WARN);
    }
    if (g_api->ui_invalidate) g_api->ui_invalidate();
    return 0;
}

static int act_export_dmesg(void *ctx) {
    (void)ctx;
    if (!g_api) return -1;
    int rc = export_linux_dmesg(g_api);
    if (g_api->ui_show_toast) {
        g_api->ui_show_toast(
            rc == 0 ? "已导出 LINUXDMG.TXT + BIN|Exported LINUXDMG.TXT"
                    : "导出失败|Export Failed",
            rc == 0 ? S1_UI_TOAST_OK : S1_UI_TOAST_WARN);
    }
    if (g_api->ui_invalidate) g_api->ui_invalidate();
    return rc;
}

static const S1UiItem G_LINUX_ITEMS[6] = {
    { .type = S1_UI_ACTION, .flags = 0u, .persist_id = 0u,
      .label = "一键开启热点+Web (:8080)|Start AP + Web (:8080)",
      .u.action = { "开启|START", act_start_ap_web, 0 } },
    { .type = S1_UI_ACTION, .flags = 0u, .persist_id = 0u,
      .label = "关闭热点|Stop Wi-Fi AP",
      .u.action = { "关闭|STOP", act_stop_ap, 0 } },
    { .type = S1_UI_INFO, .flags = 0u, .persist_id = 0u,
      .label = "Web 服务状态|Web Status",
      .u.info = { 500u, fmt_web_status } },
    { .type = S1_UI_ACTION, .flags = 0u, .persist_id = 0u,
      .label = "导出 Linux 日志|Export Linux dmesg",
      .u.action = { "导出|EXPORT", act_export_dmesg, 0 } },
    { .type = S1_UI_INFO, .flags = 0u, .persist_id = 0u,
      .label = "Linux 内核状态|Linux Kernel",
      .u.info = { 1000u, fmt_kernel_status } },
    { .type = S1_UI_INFO, .flags = 0u, .persist_id = 0u,
      .label = "上次导出状态|Last Export",
      .u.info = { 0u, fmt_export_status } },
};

static const S1UiPluginDesc G_LINUX_DESC = {
    .tab_title        = "LINUX",
    .main_items       = G_LINUX_ITEMS,
    .main_count       = 6u,
    .float_items      = 0,
    .float_count      = 0u,
    .default_hotkey   = S1_KEY_NONE,
    .default_float_en = 0u,
};

__attribute__((section(".text.plugin_init")))
int plugin_init(const S1SdkApi *api) {
    if (!api || api->abi_major != S1_SDK_ABI_MAJOR) return -1;
    g_api = api;
    if (api->abi_minor >= 3u && api->deinit_register) {
        (void)api->deinit_register(linux_deinit_cb, 0);
    }
    if (api->abi_minor >= 1u && api->ui_register_plugin) {
        if (api->ui_register_plugin(&G_LINUX_DESC) < 0) return -2;
    }
    api->log_str("LINUX_BRIDGE_READY");
    return 0;
}
