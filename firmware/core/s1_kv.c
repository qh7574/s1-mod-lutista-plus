/* Lutista+ (DC-S1 V2.40) A/B Ping-Pong Key-Value Persistence Service (s1_kv.c).
 *
 * Wire format (strictly byte-wise little-endian, zero unaligned access):
 *   Header (24 bytes):
 *     [0..3]   magic       = "S1KV" (0x564B3153)
 *     [4..5]   version     = 1
 *     [6..7]   mod_count
 *     [8..11]  generation  (monotonic uint32_t)
 *     [12..15] payload_len (bytes after header)
 *     [16..19] payload_crc32 (IEEE 802.3 CRC32 of payload)
 *     [20..23] header_crc32  (IEEE 802.3 CRC32 of bytes [0..19])
 *   Payload:
 *     For each mod (mod_count):
 *       [u8 name_len][name bytes][u8 flags][u16 entry_count]
 *       For each entry (entry_count):
 *         [u8 key_len][key bytes][u8 type][u16 val_len][val bytes]
 */
#include <stdint.h>
#include "s1_kv_abi.h"
#include "s1_fw_syms.h"
#include "s1_stage1_abi.h"

#ifdef S1_HOST_TEST
typedef int (*s1_kv_host_read_fn)(const char *path, uint8_t *buf, uint32_t max_len, uint32_t *out_len);
typedef int (*s1_kv_host_write_fn)(const char *path, const uint8_t *buf, uint32_t len);
static s1_kv_host_read_fn  s_host_read = 0;
static s1_kv_host_write_fn s_host_write = 0;

void s1_kv_host_set_io(s1_kv_host_read_fn rd, s1_kv_host_write_fn wr) {
    s_host_read = rd;
    s_host_write = wr;
}
#else
typedef int32_t (*fw_vfs_open64_fn)(void *handle_28b, const char *path, uint32_t disp, uint32_t mode);
typedef int32_t (*fw_vfs_read64_fn)(void *handle_28b, void *buf, uint32_t len);
typedef int32_t (*fw_vfs_write64_fn)(void *handle_28b, const void *buf, uint32_t len);
typedef int32_t (*fw_vfs_close64_fn)(void *handle_28b);

#define FW_VFS_OPEN64  ((fw_vfs_open64_fn)(uintptr_t)(S1_FW_VFS_OPEN64 | 1u))
#define FW_VFS_READ64  ((fw_vfs_read64_fn)(uintptr_t)(S1_FW_VFS_READ64 | 1u))
#define FW_VFS_WRITE64 ((fw_vfs_write64_fn)(uintptr_t)(S1_FW_VFS_WRITE64 | 1u))
#define FW_VFS_CLOSE64 ((fw_vfs_close64_fn)(uintptr_t)(S1_FW_VFS_CLOSE64 | 1u))
#endif

typedef struct {
    uint8_t  in_use;
    uint8_t  flags;
    uint16_t used_bytes;
    char     name[S1_KV_NAME_MAX];
} S1KvMod;

typedef struct {
    uint8_t  in_use;
    uint8_t  mod_idx;
    uint8_t  type;
    uint8_t  reserved;
    uint16_t val_off;
    uint16_t val_len;
    char     key[S1_KV_KEY_MAX];
} S1KvEntry;

static S1KvRuntimeState s_state;
static S1KvMod          s_mods[S1_KV_MAX_MODS];
static S1KvEntry        s_entries[S1_KV_MAX_ENTRIES];
static uint8_t          s_pool[S1_KV_POOL_BYTES];
static uint32_t         s_pool_used = 0u;
static char             s_loading_owner[S1_KV_NAME_MAX];
static uint8_t          s_wire_buf[S1_KV_WIRE_BUF_BYTES] __attribute__((aligned(64)));
#ifndef S1_HOST_TEST
static uint8_t         *s_kv_uc_io  = 0;
static uint32_t         s_kv_uc_hnd = 0xFFFFFFFFu;

__attribute__((noinline))
static uint8_t *kv_get_uncached_io(void) {
    if (!s_kv_uc_io) {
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

        uint32_t h = fn_alloc(8192u, 1u, 0x0800u);
        if (h < 0xFFFF0000u) {
            uint32_t dma = fn_addr(h);
            uint32_t va  = fn_tova(dma);
            uint32_t sz  = fn_size(h);
            if (((va >= 0x16100000u && va < 0x70000000u) ||
                 (va >= 0x82000000u && va < 0xF0000000u)) &&
                sz >= 8192u && (va & 63u) == 0u) {
                s_kv_uc_io  = (uint8_t *)(uintptr_t)va;
                s_kv_uc_hnd = h;
            } else {
                fn_free(h);
            }
        }
    }
    return s_kv_uc_io;
}
#endif

void s1_kv_shutdown(void) {
#ifndef S1_HOST_TEST
    if (s_kv_uc_hnd < 0xFFFF0000u) {
        typedef void (*fw_dram_free_fn)(uint32_t hnd);
        ((fw_dram_free_fn)(uintptr_t)(S1_FW_DRAM_FREE | 1u))(s_kv_uc_hnd);
        s_kv_uc_hnd = 0xFFFFFFFFu;
        s_kv_uc_io  = 0;
    }
#endif
}

/* --- Byte helpers (strictly unaligned-safe) --- */
static uint16_t rd_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wr_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}
static void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t kv_crc32(const uint8_t *buf, uint32_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (uint32_t i = 0u; i < len; ++i) {
        crc ^= buf[i];
        for (uint32_t b = 0u; b < 8u; ++b)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static uint32_t kv_strlen(const char *s, uint32_t cap) {
    if (!s) return 0u;
    uint32_t n = 0u;
    while (n < cap && s[n]) n++;
    return n;
}

static int kv_streq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (*a != *b) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

static void kv_copy(uint8_t *dst, const uint8_t *src, uint32_t n) {
    for (uint32_t i = 0u; i < n; ++i) dst[i] = src[i];
}

static void kv_zero(uint8_t *dst, uint32_t n) {
    for (uint32_t i = 0u; i < n; ++i) dst[i] = 0u;
}

void s1_kv_normalize_mod_name(const char *raw, char *out, uint32_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!raw) return;

    /* Strip any path prefix */
    const char *base = raw;
    for (const char *p = raw; *p; ++p) {
        if (*p == '\\' || *p == '/' || *p == ':')
            base = p + 1;
    }

    uint32_t w = 0u;
    for (const char *p = base; *p && w < cap - 1u; ++p) {
        if (*p == '.') break; /* strip .S1P extension */
        char c = *p;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')
            out[w++] = c;
    }
    out[w] = '\0';
}

static void kv_build_slot_path(uint8_t drive_idx, uint8_t slot_b, char out[16]) {
    out[0] = (drive_idx == 1u) ? 'B' : ((drive_idx == 2u) ? 'C' : 'A');
    out[1] = ':';
    out[2] = '\\';
    const char *fn = slot_b ? "S1_UD_B.BIN" : "S1_UD_A.BIN";
    uint32_t p = 3u;
    while (*fn) out[p++] = *fn++;
    out[p] = '\0';
}

static int kv_io_read_file(const char *path, uint8_t *buf, uint32_t max_len, uint32_t *out_len) {
    *out_len = 0u;
#ifdef S1_HOST_TEST
    if (!s_host_read) return -1;
    return s_host_read(path, buf, max_len, out_len);
#else
    volatile S1BootstrapEnv *env = (volatile S1BootstrapEnv *)(uintptr_t)S1_BOOT_ENV_VA;
    uint8_t *uc_io = kv_get_uncached_io();
    uint32_t handle[8];
    if (FW_VFS_OPEN64(handle, path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0)
        return -1;

    uint32_t total = 0u;
    while (total < max_len) {
        uint32_t chunk = max_len - total;
        if (chunk > 8192u) chunk = 8192u;
        uint8_t *dst = uc_io ? uc_io : (buf + total);
        if (!uc_io && env->magic == S1_DK_ENV_MAGIC && env->dcache_clean_inv)
            env->dcache_clean_inv((uint32_t)(uintptr_t)dst, chunk);
#if defined(__arm__)
        __asm__ volatile("dsb sy" ::: "memory");
#endif
        int32_t got = FW_VFS_READ64(handle, dst, chunk);
        if (!uc_io && env->magic == S1_DK_ENV_MAGIC && env->dcache_clean_inv)
            env->dcache_clean_inv((uint32_t)(uintptr_t)dst, chunk);
#if defined(__arm__)
        __asm__ volatile("dsb sy" ::: "memory");
#endif
        if (got <= 0) break;
        if (uc_io) kv_copy(buf + total, uc_io, (uint32_t)got);
        total += (uint32_t)got;
        if ((uint32_t)got < chunk) break;
    }
    FW_VFS_CLOSE64(handle);
    *out_len = total;
    return (total >= 24u) ? 0 : -2;
#endif
}

static int kv_io_write_file(const char *path, const uint8_t *buf, uint32_t len) {
#ifdef S1_HOST_TEST
    if (!s_host_write) return -1;
    return s_host_write(path, buf, len);
#else
    volatile S1BootstrapEnv *env = (volatile S1BootstrapEnv *)(uintptr_t)S1_BOOT_ENV_VA;
    uint8_t *uc_io = kv_get_uncached_io();
    uint32_t handle[8];
    if (FW_VFS_OPEN64(handle, path, S1_VFS_DISP_CREATE_ALWAYS, S1_VFS_MODE_WRITE_ONLY) != 0)
        return -1;

    if (!uc_io && env->magic == S1_DK_ENV_MAGIC && env->dcache_clean)
        env->dcache_clean((uint32_t)(uintptr_t)buf, len);

    uint32_t done = 0u;
    int ok = 1;
    while (done < len) {
        uint32_t chunk = len - done;
        if (chunk > 8192u) chunk = 8192u;
        const uint8_t *src = buf + done;
        if (uc_io) {
            kv_copy(uc_io, buf + done, chunk);
            src = uc_io;
        }
#if defined(__arm__)
        __asm__ volatile("dsb sy" ::: "memory");
#endif
        int32_t w = FW_VFS_WRITE64(handle, src, chunk);
        if (w <= 0) { ok = 0; break; }
        done += (uint32_t)w;
    }
    FW_VFS_CLOSE64(handle);
    return ok ? 0 : -2;
#endif
}

static int kv_validate_wire(const uint8_t *buf, uint32_t len, uint32_t *out_gen) {
    if (len < 24u) return -1;
    uint32_t magic = rd_le32(buf + 0u);
    uint16_t ver = rd_le16(buf + 4u);
    uint16_t mod_cnt = rd_le16(buf + 6u);
    uint32_t gen = rd_le32(buf + 8u);
    uint32_t pay_len = rd_le32(buf + 12u);
    uint32_t pay_crc = rd_le32(buf + 16u);
    uint32_t hdr_crc = rd_le32(buf + 20u);

    if (magic != S1_KV_FILE_MAGIC || ver != S1_KV_FORMAT_VERSION) return -2;
    if (mod_cnt > S1_KV_MAX_MODS) return -3;
    if (hdr_crc != kv_crc32(buf, 20u)) return -4;
    if (pay_len > len - 24u) return -5;
    if (pay_crc != kv_crc32(buf + 24u, pay_len)) return -6;

    if (out_gen) *out_gen = gen;
    return 0;
}

static void kv_clear_ram(void) {
    kv_zero((uint8_t *)s_mods, (uint32_t)sizeof(s_mods));
    kv_zero((uint8_t *)s_entries, (uint32_t)sizeof(s_entries));
    s_pool_used = 0u;
    s_state.mod_count = 0u;
    s_state.entry_count = 0u;
    s_state.pool_used_bytes = 0u;
}

static void kv_repack_pool(void) {
    /* Compact pool in-place using s_wire_buf scratch (never called during wire encode/decode). */
    uint32_t new_used = 0u;
    for (uint32_t m = 0u; m < S1_KV_MAX_MODS; ++m)
        s_mods[m].used_bytes = 0u;
    for (uint32_t i = 0u; i < S1_KV_MAX_ENTRIES; ++i) {
        if (!s_entries[i].in_use) continue;
        uint16_t vlen = s_entries[i].val_len;
        if (new_used + vlen > S1_KV_POOL_BYTES) break;
        kv_copy(s_wire_buf + new_used, s_pool + s_entries[i].val_off, vlen);
        s_entries[i].val_off = (uint16_t)new_used;
        new_used += vlen;
        s_mods[s_entries[i].mod_idx].used_bytes = (uint16_t)(s_mods[s_entries[i].mod_idx].used_bytes + vlen);
    }
    kv_copy(s_pool, s_wire_buf, new_used);
    s_pool_used = new_used;
    s_state.pool_used_bytes = new_used;
}

static int kv_set_raw(S1KvHandle h, const char *key, uint8_t type, const uint8_t *val, uint32_t vlen) {
    if (!s_state.initialized) return S1_KV_ERR_INVAL;
    if (h < 0 || (uint32_t)h >= S1_KV_MAX_MODS || !s_mods[h].in_use) return S1_KV_ERR_INVAL;
    uint32_t klen = kv_strlen(key, S1_KV_KEY_MAX);
    if (klen == 0u || klen >= S1_KV_KEY_MAX) return S1_KV_ERR_INVAL;
    if (vlen > S1_KV_MAX_VAL_BYTES || (vlen > 0u && !val)) return S1_KV_ERR_INVAL;

    int32_t idx = -1;
    int32_t free_idx = -1;
    for (uint32_t i = 0u; i < S1_KV_MAX_ENTRIES; ++i) {
        if (s_entries[i].in_use) {
            if (s_entries[i].mod_idx == (uint8_t)h && kv_streq(s_entries[i].key, key)) {
                idx = (int32_t)i;
                break;
            }
        } else if (free_idx < 0) {
            free_idx = (int32_t)i;
        }
    }

    uint32_t old_len = (idx >= 0) ? s_entries[idx].val_len : 0u;
    if (idx < 0 && free_idx < 0) return S1_KV_ERR_FULL;

    /* Per-mod quota check (system __core__ gets 2x quota) */
    uint32_t quota = (s_mods[h].flags & S1_KV_MOD_FLAG_SYSTEM) ? (S1_KV_MOD_QUOTA * 2u) : S1_KV_MOD_QUOTA;
    uint32_t new_mod_used = (uint32_t)s_mods[h].used_bytes - old_len + vlen;
    if (new_mod_used > quota) return S1_KV_ERR_FULL;

    /* Check if identical value already stored (avoid dirtying unnecessarily) */
    if (idx >= 0 && s_entries[idx].type == type && s_entries[idx].val_len == vlen) {
        int same = 1;
        for (uint32_t i = 0u; i < vlen; ++i) {
            if (s_pool[s_entries[idx].val_off + i] != val[i]) { same = 0; break; }
        }
        if (same) return S1_KV_OK;
    }

    /* Fast overwrite in-place if new length <= old length */
    if (idx >= 0 && vlen <= old_len) {
        kv_copy(s_pool + s_entries[idx].val_off, val, vlen);
        s_entries[idx].type = type;
        s_entries[idx].val_len = (uint16_t)vlen;
        s_mods[h].used_bytes = (uint16_t)new_mod_used;
        s_state.dirty = 1u;
        return S1_KV_OK;
    }

    /* Need fresh tail space; compact pool if fragmented */
    if (s_pool_used + vlen > S1_KV_POOL_BYTES) {
        kv_repack_pool();
        if (s_pool_used + vlen > S1_KV_POOL_BYTES)
            return S1_KV_ERR_FULL;
    }

    int32_t target = (idx >= 0) ? idx : free_idx;
    if (idx < 0) {
        s_entries[target].in_use = 1u;
        s_entries[target].mod_idx = (uint8_t)h;
        kv_copy((uint8_t *)s_entries[target].key, (const uint8_t *)key, klen);
        s_entries[target].key[klen] = '\0';
        s_state.entry_count++;
    }
    s_entries[target].type = type;
    s_entries[target].val_off = (uint16_t)s_pool_used;
    s_entries[target].val_len = (uint16_t)vlen;
    kv_copy(s_pool + s_pool_used, val, vlen);
    s_pool_used += vlen;
    s_mods[h].used_bytes = (uint16_t)new_mod_used;
    s_state.pool_used_bytes = s_pool_used;
    s_state.dirty = 1u;
    return S1_KV_OK;
}

static int kv_decode_wire(const uint8_t *buf, uint32_t len) {
    uint32_t gen = 0u;
    if (kv_validate_wire(buf, len, &gen) != 0) return -1;

    kv_clear_ram();
    uint16_t mod_cnt = rd_le16(buf + 6u);
    uint32_t pay_len = rd_le32(buf + 12u);
    const uint8_t *p = buf + 24u;
    const uint8_t *end = p + pay_len;

    for (uint16_t m = 0u; m < mod_cnt; ++m) {
        if (p + 4u > end) return -2;
        uint8_t nlen = *p++;
        if (nlen == 0u || nlen >= S1_KV_NAME_MAX || p + nlen + 3u > end) return -3;
        char mname[S1_KV_NAME_MAX];
        kv_copy((uint8_t *)mname, p, nlen);
        mname[nlen] = '\0';
        p += nlen;
        uint8_t mflags = *p++;
        uint16_t ecnt = rd_le16(p);
        p += 2u;

        S1KvHandle h = s1_kv_open_internal(mname, (mflags & S1_KV_MOD_FLAG_SYSTEM) ? 1u : 0u);
        if (h < 0) return -4;

        for (uint16_t e = 0u; e < ecnt; ++e) {
            if (p + 4u > end) return -5;
            uint8_t klen = *p++;
            if (klen == 0u || klen >= S1_KV_KEY_MAX || p + klen + 3u > end) return -6;
            char kname[S1_KV_KEY_MAX];
            kv_copy((uint8_t *)kname, p, klen);
            kname[klen] = '\0';
            p += klen;
            uint8_t etype = *p++;
            uint16_t vlen = rd_le16(p);
            p += 2u;
            if (vlen > S1_KV_MAX_VAL_BYTES || p + vlen > end) return -7;
            (void)kv_set_raw(h, kname, etype, p, vlen);
            p += vlen;
        }
    }
    s_state.generation = gen;
    s_state.dirty = 0u;
    return 0;
}

void s1_kv_init(uint8_t drive_idx) {
    kv_zero((uint8_t *)&s_state, (uint32_t)sizeof(s_state));
    s_state.magic = S1_KV_STATE_MAGIC;
    s_state.initialized = 1u;
    s_state.drive_idx = drive_idx;
    s_loading_owner[0] = '\0';
    kv_clear_ram();

    char path_a[16], path_b[16];
    kv_build_slot_path(drive_idx, 0u, path_a);
    kv_build_slot_path(drive_idx, 1u, path_b);

    uint32_t len_a = 0u, gen_a = 0u;
    uint32_t len_b = 0u, gen_b = 0u;
    int ok_a = (kv_io_read_file(path_a, s_wire_buf, S1_KV_WIRE_BUF_BYTES, &len_a) == 0 &&
                kv_validate_wire(s_wire_buf, len_a, &gen_a) == 0);
    if (ok_a) s_state.load_ok_slots |= 1u;

    int ok_b = (kv_io_read_file(path_b, s_wire_buf, S1_KV_WIRE_BUF_BYTES, &len_b) == 0 &&
                kv_validate_wire(s_wire_buf, len_b, &gen_b) == 0);
    if (ok_b) s_state.load_ok_slots |= 2u;

    uint8_t winner = 0u;
    if (ok_a && ok_b) winner = (gen_b > gen_a) ? 2u : 1u;
    else if (ok_a) winner = 1u;
    else if (ok_b) winner = 2u;

    if (winner == 2u) {
        /* Slot B is already in s_wire_buf! */
        if (kv_decode_wire(s_wire_buf, len_b) == 0)
            s_state.active_slot = 2u;
    } else if (winner == 1u) {
        if (kv_io_read_file(path_a, s_wire_buf, S1_KV_WIRE_BUF_BYTES, &len_a) == 0 &&
            kv_decode_wire(s_wire_buf, len_a) == 0)
            s_state.active_slot = 1u;
    }

    (void)s1_kv_open_internal(S1_KV_SYS_MOD_NAME, 1u);
    s_state.dirty = 0u;
}

void s1_kv_set_loading_owner(const char *raw_plugin_name) {
    if (!raw_plugin_name) {
        s_loading_owner[0] = '\0';
        return;
    }
    s1_kv_normalize_mod_name(raw_plugin_name, s_loading_owner, S1_KV_NAME_MAX);
}

S1KvHandle s1_kv_open_internal(const char *raw_or_norm_name, uint8_t is_system) {
    if (!s_state.initialized || !raw_or_norm_name) return S1_KV_INVALID_HANDLE;
    char norm[S1_KV_NAME_MAX];
    if (is_system) {
        uint32_t n = kv_strlen(raw_or_norm_name, S1_KV_NAME_MAX - 1u);
        kv_copy((uint8_t *)norm, (const uint8_t *)raw_or_norm_name, n);
        norm[n] = '\0';
    } else {
        s1_kv_normalize_mod_name(raw_or_norm_name, norm, S1_KV_NAME_MAX);
    }
    if (norm[0] == '\0') return S1_KV_INVALID_HANDLE;

    int32_t free_idx = -1;
    for (uint32_t i = 0u; i < S1_KV_MAX_MODS; ++i) {
        if (s_mods[i].in_use) {
            if (kv_streq(s_mods[i].name, norm))
                return (S1KvHandle)i;
        } else if (free_idx < 0) {
            free_idx = (int32_t)i;
        }
    }
    if (free_idx < 0) return S1_KV_INVALID_HANDLE;

    uint32_t nlen = kv_strlen(norm, S1_KV_NAME_MAX - 1u);
    s_mods[free_idx].in_use = 1u;
    s_mods[free_idx].flags = is_system ? S1_KV_MOD_FLAG_SYSTEM : 0u;
    s_mods[free_idx].used_bytes = 0u;
    kv_copy((uint8_t *)s_mods[free_idx].name, (const uint8_t *)norm, nlen);
    s_mods[free_idx].name[nlen] = '\0';
    s_state.mod_count++;
    return (S1KvHandle)free_idx;
}

S1KvHandle s1_kv_open_self(void) {
    if (s_loading_owner[0] == '\0') return S1_KV_INVALID_HANDLE;
    return s1_kv_open_internal(s_loading_owner, 0u);
}

const char *s1_kv_mod_name(S1KvHandle h) {
    if (h < 0 || (uint32_t)h >= S1_KV_MAX_MODS || !s_mods[h].in_use) return 0;
    return s_mods[h].name;
}

const S1KvRuntimeState *s1_kv_get_state(void) {
    return &s_state;
}

static int kv_find_entry(S1KvHandle h, const char *key) {
    if (!s_state.initialized || h < 0 || (uint32_t)h >= S1_KV_MAX_MODS || !s_mods[h].in_use || !key)
        return -1;
    for (uint32_t i = 0u; i < S1_KV_MAX_ENTRIES; ++i) {
        if (s_entries[i].in_use && s_entries[i].mod_idx == (uint8_t)h && kv_streq(s_entries[i].key, key))
            return (int)i;
    }
    return -1;
}

int s1_kv_get_i32(S1KvHandle h, const char *key, int32_t *out_val) {
    if (!out_val) return S1_KV_ERR_INVAL;
    int idx = kv_find_entry(h, key);
    if (idx < 0) return S1_KV_ERR_NOT_FOUND;
    if (s_entries[idx].type != S1_KV_I32 || s_entries[idx].val_len != 4u) return S1_KV_ERR_TYPE;
    *out_val = (int32_t)rd_le32(s_pool + s_entries[idx].val_off);
    return S1_KV_OK;
}

int s1_kv_set_i32(S1KvHandle h, const char *key, int32_t val) {
    uint8_t b[4];
    wr_le32(b, (uint32_t)val);
    return kv_set_raw(h, key, S1_KV_I32, b, 4u);
}

int s1_kv_get_u32(S1KvHandle h, const char *key, uint32_t *out_val) {
    if (!out_val) return S1_KV_ERR_INVAL;
    int idx = kv_find_entry(h, key);
    if (idx < 0) return S1_KV_ERR_NOT_FOUND;
    if (s_entries[idx].type != S1_KV_U32 || s_entries[idx].val_len != 4u) return S1_KV_ERR_TYPE;
    *out_val = rd_le32(s_pool + s_entries[idx].val_off);
    return S1_KV_OK;
}

int s1_kv_set_u32(S1KvHandle h, const char *key, uint32_t val) {
    uint8_t b[4];
    wr_le32(b, val);
    return kv_set_raw(h, key, S1_KV_U32, b, 4u);
}

int s1_kv_get_str(S1KvHandle h, const char *key, char *dst, uint32_t cap, uint32_t *out_len) {
    int idx = kv_find_entry(h, key);
    if (idx < 0) return S1_KV_ERR_NOT_FOUND;
    if (s_entries[idx].type != S1_KV_STR) return S1_KV_ERR_TYPE;
    uint32_t vlen = s_entries[idx].val_len;
    if (out_len) *out_len = vlen;
    if (!dst || cap < vlen + 1u) return S1_KV_ERR_BUF_SMALL;
    kv_copy((uint8_t *)dst, s_pool + s_entries[idx].val_off, vlen);
    dst[vlen] = '\0';
    return S1_KV_OK;
}

int s1_kv_set_str(S1KvHandle h, const char *key, const char *str) {
    if (!str) return S1_KV_ERR_INVAL;
    uint32_t n = kv_strlen(str, S1_KV_MAX_VAL_BYTES + 1u);
    if (n > S1_KV_MAX_VAL_BYTES) return S1_KV_ERR_INVAL;
    return kv_set_raw(h, key, S1_KV_STR, (const uint8_t *)str, n);
}

int s1_kv_get_blob(S1KvHandle h, const char *key, void *dst, uint32_t cap, uint32_t *out_len) {
    int idx = kv_find_entry(h, key);
    if (idx < 0) return S1_KV_ERR_NOT_FOUND;
    if (s_entries[idx].type != S1_KV_BLOB) return S1_KV_ERR_TYPE;
    uint32_t vlen = s_entries[idx].val_len;
    if (out_len) *out_len = vlen;
    if (!dst || cap < vlen) return S1_KV_ERR_BUF_SMALL;
    kv_copy((uint8_t *)dst, s_pool + s_entries[idx].val_off, vlen);
    return S1_KV_OK;
}

int s1_kv_set_blob(S1KvHandle h, const char *key, const void *src, uint32_t len) {
    return kv_set_raw(h, key, S1_KV_BLOB, (const uint8_t *)src, len);
}

int s1_kv_exists(S1KvHandle h, const char *key, uint8_t *out_type, uint32_t *out_len) {
    int idx = kv_find_entry(h, key);
    if (idx < 0) return 0;
    if (out_type) *out_type = s_entries[idx].type;
    if (out_len) *out_len = s_entries[idx].val_len;
    return 1;
}

int s1_kv_del(S1KvHandle h, const char *key) {
    int idx = kv_find_entry(h, key);
    if (idx < 0) return S1_KV_ERR_NOT_FOUND;
    s_mods[h].used_bytes = (uint16_t)(s_mods[h].used_bytes - s_entries[idx].val_len);
    s_entries[idx].in_use = 0u;
    s_state.entry_count--;
    s_state.dirty = 1u;
    return S1_KV_OK;
}

int s1_kv_clear_self(S1KvHandle h) {
    if (!s_state.initialized || h < 0 || (uint32_t)h >= S1_KV_MAX_MODS || !s_mods[h].in_use)
        return S1_KV_ERR_INVAL;
    for (uint32_t i = 0u; i < S1_KV_MAX_ENTRIES; ++i) {
        if (s_entries[i].in_use && s_entries[i].mod_idx == (uint8_t)h) {
            s_entries[i].in_use = 0u;
            s_state.entry_count--;
            s_state.dirty = 1u;
        }
    }
    s_mods[h].used_bytes = 0u;
    return S1_KV_OK;
}

int s1_kv_flush(void) {
    if (!s_state.initialized) return S1_KV_ERR_INVAL;
    if (!s_state.dirty && s_state.active_slot != 0u) return S1_KV_OK;

    uint8_t *p = s_wire_buf + 24u;
    uint8_t *end = s_wire_buf + S1_KV_WIRE_BUF_BYTES;
    uint16_t active_mods = 0u;

    for (uint32_t m = 0u; m < S1_KV_MAX_MODS; ++m) {
        if (!s_mods[m].in_use) continue;
        uint16_t ecnt = 0u;
        for (uint32_t i = 0u; i < S1_KV_MAX_ENTRIES; ++i)
            if (s_entries[i].in_use && s_entries[i].mod_idx == (uint8_t)m)
                ecnt++;
        if (ecnt == 0u) continue;

        uint32_t nlen = kv_strlen(s_mods[m].name, S1_KV_NAME_MAX - 1u);
        if (p + 1u + nlen + 3u > end) return S1_KV_ERR_FULL;
        *p++ = (uint8_t)nlen;
        kv_copy(p, (const uint8_t *)s_mods[m].name, nlen);
        p += nlen;
        *p++ = s_mods[m].flags;
        wr_le16(p, ecnt);
        p += 2u;

        for (uint32_t i = 0u; i < S1_KV_MAX_ENTRIES; ++i) {
            if (!s_entries[i].in_use || s_entries[i].mod_idx != (uint8_t)m) continue;
            uint32_t klen = kv_strlen(s_entries[i].key, S1_KV_KEY_MAX - 1u);
            uint16_t vlen = s_entries[i].val_len;
            if (p + 1u + klen + 3u + vlen > end) return S1_KV_ERR_FULL;
            *p++ = (uint8_t)klen;
            kv_copy(p, (const uint8_t *)s_entries[i].key, klen);
            p += klen;
            *p++ = s_entries[i].type;
            wr_le16(p, vlen);
            p += 2u;
            kv_copy(p, s_pool + s_entries[i].val_off, vlen);
            p += vlen;
        }
        active_mods++;
    }

    uint32_t pay_len = (uint32_t)(p - (s_wire_buf + 24u));
    uint32_t next_gen = s_state.generation + 1u;
    uint32_t pay_crc = kv_crc32(s_wire_buf + 24u, pay_len);

    wr_le32(s_wire_buf + 0u, S1_KV_FILE_MAGIC);
    wr_le16(s_wire_buf + 4u, S1_KV_FORMAT_VERSION);
    wr_le16(s_wire_buf + 6u, active_mods);
    wr_le32(s_wire_buf + 8u, next_gen);
    wr_le32(s_wire_buf + 12u, pay_len);
    wr_le32(s_wire_buf + 16u, pay_crc);
    wr_le32(s_wire_buf + 20u, kv_crc32(s_wire_buf, 20u));

    /* Ping-pong: write into the INACTIVE slot (1->B, 2->A, 0->A) */
    uint8_t target_is_b = (s_state.active_slot == 1u) ? 1u : 0u;
    char path[16];
    kv_build_slot_path(s_state.drive_idx, target_is_b, path);

    if (kv_io_write_file(path, s_wire_buf, 24u + pay_len) != 0) {
        s_state.last_io_err++;
        return S1_KV_ERR_IO;
    }

    s_state.generation = next_gen;
    s_state.active_slot = target_is_b ? 2u : 1u;
    s_state.dirty = 0u;
    s_state.flush_count++;
    return S1_KV_OK;
}
