/* Lutista+ (DC-S1 V2.40) VFS Directory Enumeration & Extended File I/O Service.
 *
 * Wraps verified DC-S1 V2.40 03_program.bin VFS primitives:
 *   - s1_fw_fs_parse_path (0x00558F22)
 *   - s1_fw_fs_find_first (0x0048F460) + s1_fw_fs_find_close (0x0048F54E)
 *   - s1_fw_fs_mkdir      (0x0055901C)
 *   - s1_fw_fs_file_exists(0x00558F88) / s1_fw_fs_dir_exists (0x00559066)
 *   - s1_fw_fs_unlink     (0x00558FF2)
 *   - s1_fw_vfs_seek64    (0x00554278) / s1_fw_vfs_size64 (0x005542FC)
 */
#include <stdint.h>
#include "s1_fs_abi.h"
#include "s1_fw_syms.h"

/* Streaming cross-chunk exFAT raw 32-byte directory entry parser (0x85 / 0xC0 / 0xC1).
 * Needed because stock s1_fw_fs_find_first (0x0048F460 -> 0x00666A5A) hardcodes an 8.3
 * filter even on exFAT, silently dropping every .CUBE (4-char ext) and long filename,
 * whereas stock vfs_open64 (0x0067742A) opens full exFAT long filenames up to 255 chars! */
typedef struct S1ExfatDirParser {
    uint8_t  seen_exfat;
    uint8_t  done;
    uint8_t  stopped;
    uint8_t  in_file;
    uint8_t  sec_rem;
    uint8_t  non_ascii;
    uint16_t name_len;
    uint16_t name_pos;
    uint16_t pad;
    uint32_t attr;
    uint64_t size;
    char     name[S1_FS_NAME_MAX];
    int      count;
} S1ExfatDirParser;

static void exfat_parser_init(S1ExfatDirParser *st) {
    uint8_t *p = (uint8_t *)st;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(*st); ++i) p[i] = 0u;
}

static uint32_t exfat_rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void exfat_parser_feed(S1ExfatDirParser *st, const uint8_t *raw32, uint32_t n_entries,
                              s1_dir_cb_fn cb, void *ctx) {
    for (uint32_t i = 0u; i < n_entries && !st->done && !st->stopped; ++i) {
        const uint8_t *e = raw32 + i * 32u;
        uint8_t typ = e[0];
        if (typ == 0x00u) {
            st->done = 1u;
            break;
        }
        /* Detect exFAT metadata / file markers (0x81=AllocBitmap, 0x82=UpCase, 0x83=VolLabel, 0x85=File) */
        if (typ == 0x81u || typ == 0x82u || typ == 0x83u || typ == 0x85u || typ == 0xC0u || typ == 0xC1u)
            st->seen_exfat = 1u;

        if (typ == 0x85u) {
            st->in_file   = (e[1] >= 2u) ? 1u : 0u;
            st->sec_rem   = e[1];
            st->attr      = (uint32_t)e[4] | ((uint32_t)e[5] << 8);
            st->size      = 0u;
            st->name_len  = 0u;
            st->name_pos  = 0u;
            st->non_ascii = 0u;
            st->name[0]   = '\0';
            continue;
        }
        if (!st->in_file)
            continue;

        if (typ == 0xC0u && st->sec_rem > 0u) {
            st->name_len = e[3];
            uint32_t lo = exfat_rd32(e + 0x18u);
            uint32_t hi = exfat_rd32(e + 0x1Cu);
            st->size = ((uint64_t)hi << 32) | (uint64_t)lo;
            st->sec_rem--;
        } else if (typ == 0xC1u && st->sec_rem > 0u) {
            for (uint32_t j = 0u; j < 15u && st->name_pos < st->name_len; ++j) {
                uint16_t u = (uint16_t)e[2u + j * 2u] | ((uint16_t)e[3u + j * 2u] << 8);
                if (u >= 0x20u && u < 0x7Fu) {
                    if (st->name_pos + 1u < S1_FS_NAME_MAX)
                        st->name[st->name_pos] = (char)u;
                    else
                        st->non_ascii = 1u; /* Filename > 63 chars: cannot safely open */
                } else {
                    st->non_ascii = 1u;
                }
                st->name_pos++;
            }
            st->sec_rem--;
            if (st->sec_rem == 0u) {
                st->in_file = 0u;
                if (!st->non_ascii && st->name_len > 0u && st->name_len < S1_FS_NAME_MAX) {
                    st->name[st->name_len] = '\0';
                    if (!(st->name[0] == '.' &&
                          (st->name[1] == '\0' || (st->name[1] == '.' && st->name[2] == '\0')))) {
                        S1DirEntry ent;
                        for (uint32_t k = 0u; k <= st->name_len; ++k) ent.name[k] = st->name[k];
                        ent.size = st->size;
                        ent.attr = st->attr;
                        st->count++;
                        if (cb && !cb(&ent, ctx))
                            st->stopped = 1u;
                    }
                }
            }
        } else {
            /* Unexpected / vendor secondary entry inside set */
            if (st->sec_rem > 0u) st->sec_rem--;
            if (st->sec_rem == 0u) st->in_file = 0u;
        }
    }
}

#ifdef S1_HOST_TEST
int s1_fs_host_parse_exfat_raw32(const uint8_t *raw32, uint32_t n_entries, uint32_t chunk_entries,
                                 s1_dir_cb_fn cb, void *ctx, int *out_seen_exfat) {
    S1ExfatDirParser st;
    exfat_parser_init(&st);
    if (chunk_entries == 0u) chunk_entries = n_entries;
    for (uint32_t off = 0u; off < n_entries && !st.done && !st.stopped; off += chunk_entries) {
        uint32_t take = (off + chunk_entries <= n_entries) ? chunk_entries : (n_entries - off);
        exfat_parser_feed(&st, raw32 + off * 32u, take, cb, ctx);
    }
    if (out_seen_exfat) *out_seen_exfat = (int)st.seen_exfat;
    return st.count;
}
#endif

#ifdef S1_HOST_TEST
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>

static char s_host_root_a[256];
static char s_host_root_b[256];

void s1_fs_host_set_roots(const char *root_a, const char *root_b) {
    s_host_root_a[0] = '\0';
    s_host_root_b[0] = '\0';
    if (root_a) {
        size_t n = strlen(root_a);
        if (n >= sizeof(s_host_root_a)) n = sizeof(s_host_root_a) - 1u;
        memcpy(s_host_root_a, root_a, n);
        s_host_root_a[n] = '\0';
    }
    if (root_b) {
        size_t n = strlen(root_b);
        if (n >= sizeof(s_host_root_b)) n = sizeof(s_host_root_b) - 1u;
        memcpy(s_host_root_b, root_b, n);
        s_host_root_b[n] = '\0';
    }
}

static int host_map_path(const char *cam_path, char *out, size_t cap) {
    if (!cam_path || cam_path[1] != ':' || cam_path[2] != '\\') return -1;
    const char *root = 0;
    if (cam_path[0] == 'A' || cam_path[0] == 'a') root = s_host_root_a;
    else if (cam_path[0] == 'B' || cam_path[0] == 'b') root = s_host_root_b;
    if (!root || root[0] == '\0') return -1;
    size_t pos = 0u;
    for (const char *p = root; *p && pos + 2u < cap; ++p) out[pos++] = *p;
    if (pos > 0u && out[pos - 1u] != '/') out[pos++] = '/';
    for (const char *p = cam_path + 3; *p && pos + 1u < cap; ++p)
        out[pos++] = (*p == '\\') ? '/' : *p;
    out[pos] = '\0';
    return 0;
}

int s1_fs_dir_list(const char *dir_path, s1_dir_cb_fn cb, void *ctx) {
    if (!dir_path || !cb) return -1;
    char hp[512];
    if (host_map_path(dir_path, hp, sizeof(hp)) != 0) return -1;
    DIR *d = opendir(hp);
    if (!d) return -1;
    int count = 0;
    struct dirent *de;
    while ((de = readdir(d)) != 0) {
        if (de->d_name[0] == '.' &&
            (de->d_name[1] == '\0' || (de->d_name[1] == '.' && de->d_name[2] == '\0')))
            continue;
        S1DirEntry ent;
        memset(&ent, 0, sizeof(ent));
        size_t nl = strlen(de->d_name);
        if (nl >= S1_FS_NAME_MAX) nl = S1_FS_NAME_MAX - 1u;
        memcpy(ent.name, de->d_name, nl);
        ent.name[nl] = '\0';
        char full[768];
        snprintf(full, sizeof(full), "%s/%s", hp, de->d_name);
        struct stat st;
        if (stat(full, &st) == 0) {
            ent.size = (uint64_t)st.st_size;
            if (S_ISDIR(st.st_mode)) ent.attr |= S1_FS_ATTR_DIR;
        }
        count++;
        if (!cb(&ent, ctx)) break;
    }
    closedir(d);
    return count;
}

int s1_fs_mkdir(const char *dir_path) {
    char hp[512];
    if (host_map_path(dir_path, hp, sizeof(hp)) != 0) return -1;
    struct stat st;
    if (stat(hp, &st) == 0 && S_ISDIR(st.st_mode)) return 0;
    return (mkdir(hp, 0755) == 0) ? 0 : -1;
}

int s1_fs_file_exists(const char *path) {
    char hp[512];
    if (host_map_path(path, hp, sizeof(hp)) != 0) return 0;
    struct stat st;
    return (stat(hp, &st) == 0 && S_ISREG(st.st_mode)) ? 1 : 0;
}

int s1_fs_dir_exists(const char *dir_path) {
    char hp[512];
    if (host_map_path(dir_path, hp, sizeof(hp)) != 0) return 0;
    struct stat st;
    return (stat(hp, &st) == 0 && S_ISDIR(st.st_mode)) ? 1 : 0;
}

int s1_fs_unlink(const char *path) {
    char hp[512];
    if (host_map_path(path, hp, sizeof(hp)) != 0) return -1;
    return (unlink(hp) == 0) ? 0 : -1;
}

int64_t s1_fs_vfs_seek64(void *handle_28b, int64_t offset, uint32_t whence) {
    FILE *fp = *(FILE **)handle_28b;
    if (!fp) return -1;
    int w = (whence == S1_FS_SEEK_END) ? SEEK_END : ((whence == S1_FS_SEEK_CUR) ? SEEK_CUR : SEEK_SET);
    if (fseeko(fp, (off_t)offset, w) != 0) return -1;
    return (int64_t)ftello(fp);
}

int64_t s1_fs_vfs_size64(void *handle_28b) {
    FILE *fp = *(FILE **)handle_28b;
    if (!fp) return -1;
    off_t cur = ftello(fp);
    if (fseeko(fp, 0, SEEK_END) != 0) return -1;
    off_t end = ftello(fp);
    (void)fseeko(fp, cur, SEEK_SET);
    return (int64_t)end;
}

#else /* ARMv7-A DC-S1 V2.40 firmware implementation */

typedef int32_t  (*fw_fs_parse_path_fn)(const char *path, uint32_t *out_drv, const char **out_rel);
typedef int32_t  (*fw_fs_path_fn)(const char *path);
typedef uint32_t (*fw_fs_find_first_fn)(uint32_t drv, void *spec_20b, uint32_t *out_hnd,
                                        void *out_entries, uint32_t *out_cnt,
                                        void *reserved_zero, uint32_t *out_extra);
typedef uint32_t (*fw_fs_find_close_fn)(uint32_t hnd, uint32_t extra);
typedef void    *(*fw_fs_dir_open_fn)(const char *path);
typedef int32_t  (*fw_fs_dir_read32_fn)(void *dir, void *buf32, uint32_t max_entries);
typedef int32_t  (*fw_fs_dir_close_fn)(void *dir);
typedef int64_t  (*fw_vfs_seek64_fn)(void *handle_28b, int64_t offset, uint32_t whence);
typedef int64_t  (*fw_vfs_size64_fn)(void *handle_28b);

#define FW_FS_PARSE_PATH  ((fw_fs_parse_path_fn)(uintptr_t)(S1_FW_FS_PARSE_PATH | 1u))
#define FW_FS_FILE_EXISTS ((fw_fs_path_fn)(uintptr_t)(S1_FW_FS_FILE_EXISTS | 1u))
#define FW_FS_DIR_EXISTS  ((fw_fs_path_fn)(uintptr_t)(S1_FW_FS_DIR_EXISTS | 1u))
#define FW_FS_MKDIR       ((fw_fs_path_fn)(uintptr_t)(S1_FW_FS_MKDIR | 1u))
#define FW_FS_UNLINK      ((fw_fs_path_fn)(uintptr_t)(S1_FW_FS_UNLINK | 1u))
#define FW_FS_FIND_FIRST  ((fw_fs_find_first_fn)(uintptr_t)(S1_FW_FS_FIND_FIRST | 1u))
#define FW_FS_FIND_CLOSE  ((fw_fs_find_close_fn)(uintptr_t)(S1_FW_FS_FIND_CLOSE | 1u))
#define FW_FS_DIR_OPEN    ((fw_fs_dir_open_fn)(uintptr_t)(S1_FW_FS_DIR_OPEN | 1u))
#define FW_FS_DIR_READ32  ((fw_fs_dir_read32_fn)(uintptr_t)(S1_FW_FS_DIR_READ32 | 1u))
#define FW_FS_DIR_CLOSE   ((fw_fs_dir_close_fn)(uintptr_t)(S1_FW_FS_DIR_CLOSE | 1u))
#define FW_VFS_SEEK64     ((fw_vfs_seek64_fn)(uintptr_t)(S1_FW_VFS_SEEK64 | 1u))
#define FW_VFS_SIZE64     ((fw_vfs_size64_fn)(uintptr_t)(S1_FW_VFS_SIZE64 | 1u))

#define S1_FS_RAW_DIR_SLOTS 64u /* Multiple of 16 (4 sectors = 2048 B) */
static uint8_t s_raw_dir_buf[S1_FS_RAW_DIR_SLOTS * 32u] __attribute__((aligned(64)));

static inline void fs_dcache_clean_inv(const void *buf, uint32_t bytes) {
    uint32_t p = ((uint32_t)(uintptr_t)buf) & ~63u;
    uint32_t end = (((uint32_t)(uintptr_t)buf) + bytes + 63u) & ~63u;
    for (; p < end; p += 64u)
        __asm__ volatile("mcr p15, 0, %0, c7, c14, 1" :: "r"(p) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

typedef struct {
    const char *pattern;
    uint16_t    flags;
    uint16_t    max_count;
    uint32_t    reserved;
    void       *cb;
    void       *cb_ctx;
} S1FwFindSpec;

typedef struct {
    s1_dir_cb_fn cb;
    void        *ctx;
    int          count;
} S1DirBridge;

static volatile uint32_t s_dir_busy = 0u;

static uint32_t fs_rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int is_valid_dir_char(char c) {
    if (c >= 'A' && c <= 'Z') return 1;
    if (c >= 'a' && c <= 'z') return 1;
    if (c >= '0' && c <= '9') return 1;
    return (c == '_' || c == '-');
}

static int dir_fw_cb(const uint8_t *raw128, const uintptr_t *info) {
    if (!raw128 || !info || !info[1]) return 0;
    S1DirBridge *br = (S1DirBridge *)info[1];
    S1DirEntry ent;

    /* Prefer exFAT/long full basename @ +0x0D..+0x4B; fallback to 8.3 name @ +0x00 */
    const char *src = (const char *)(raw128 + 0x0Du);
    const char *base = src;
    for (uint32_t i = 0u; i < 63u && src[i] != '\0'; ++i) {
        if (src[i] == '\\' || src[i] == '/') base = src + i + 1u;
    }
    if (base[0] == '\0') base = (const char *)raw128;

    uint32_t n = 0u;
    while (n + 1u < S1_FS_NAME_MAX && base[n] != '\0') {
        ent.name[n] = base[n];
        n++;
    }
    ent.name[n] = '\0';
    if (ent.name[0] == '\0' ||
        (ent.name[0] == '.' && (ent.name[1] == '\0' || (ent.name[1] == '.' && ent.name[2] == '\0'))))
        return 1;

    uint32_t sz_lo = fs_rd32(raw128 + 0x50u);
    uint32_t sz_hi = fs_rd32(raw128 + 0x54u);
    ent.size = ((uint64_t)sz_hi << 32) | (uint64_t)sz_lo;
    ent.attr = fs_rd32(raw128 + 0x58u);
    br->count++;
    return br->cb(&ent, br->ctx) ? 1 : 0;
}

int s1_fs_dir_list(const char *dir_path, s1_dir_cb_fn cb, void *ctx) {
    if (!dir_path || !cb) return -1;
    if (!((dir_path[0] == 'A' || dir_path[0] == 'B' || dir_path[0] == 'C') &&
          dir_path[1] == ':' && dir_path[2] == '\\'))
        return -1;

    char pat[64];
    char clean_dir[64];
    pat[0] = dir_path[0];
    pat[1] = ':';
    pat[2] = '\\';
    uint32_t plen = 3u;
    const char *p = dir_path + 3;
    while (*p) {
        uint32_t seg = 0u;
        while (*p && *p != '\\') {
            if (!is_valid_dir_char(*p) || ++seg > 8u || plen + 5u >= sizeof(pat))
                return -1;
            pat[plen++] = *p++;
        }
        if (seg == 0u) return -1;
        if (*p == '\\') { pat[plen++] = '\\'; p++; }
    }
    uint32_t dlen = (plen > 3u && pat[plen - 1u] == '\\') ? (plen - 1u) : plen;
    for (uint32_t k = 0u; k < dlen; ++k) clean_dir[k] = pat[k];
    clean_dir[dlen] = '\0';

    if (pat[plen - 1u] != '\\') {
        if (plen + 4u >= sizeof(pat)) return -1;
        pat[plen++] = '\\';
    }
    if (plen + 3u >= sizeof(pat)) return -1;
    pat[plen++] = '*';
    pat[plen++] = '.';
    pat[plen++] = '*';
    pat[plen]   = '\0';

    if (__sync_lock_test_and_set(&s_dir_busy, 1u) != 0u)
        return -2;

    /* Fast path for exFAT: read raw 32-byte directory entries via 0x005A82AA/37E/34A
     * so .CUBE (4-char ext), long filenames (<=63 chars), and spaces are ALL found!
     * On FAT32, no 0x85/0xC0/0xC1 markers appear -> falls through seamlessly to FIND_FIRST. */
    void *raw_dir = FW_FS_DIR_OPEN(clean_dir);
    if (raw_dir) {
        S1ExfatDirParser ex;
        exfat_parser_init(&ex);
        for (uint32_t iter = 0u; iter < 64u && !ex.done && !ex.stopped; ++iter) {
            fs_dcache_clean_inv(s_raw_dir_buf, (uint32_t)sizeof(s_raw_dir_buf));
            int32_t got = FW_FS_DIR_READ32(raw_dir, s_raw_dir_buf, S1_FS_RAW_DIR_SLOTS);
            if (got <= 0) break;
            if ((uint32_t)got > S1_FS_RAW_DIR_SLOTS) got = (int32_t)S1_FS_RAW_DIR_SLOTS;
            fs_dcache_clean_inv(s_raw_dir_buf, (uint32_t)got * 32u);
            exfat_parser_feed(&ex, s_raw_dir_buf, (uint32_t)got, cb, ctx);
            if (iter == 0u && !ex.seen_exfat)
                break; /* FAT32 directory -> let FIND_FIRST handle it */
        }
        (void)FW_FS_DIR_CLOSE(raw_dir);
        if (ex.seen_exfat) {
            __sync_lock_release(&s_dir_busy);
            return ex.count;
        }
    }

    uint32_t drv = 0u, hnd = 0u, found = 0u, extra = 0u;
    const char *rel = 0;
    if (FW_FS_PARSE_PATH(pat, &drv, &rel) < 0) {
        __sync_lock_release(&s_dir_busy);
        return -1;
    }

    S1DirBridge br;
    br.cb    = cb;
    br.ctx   = ctx;
    br.count = 0;

    S1FwFindSpec spec;
    spec.pattern   = rel;
    spec.flags     = 3u; /* skip "." and ".." */
    spec.max_count = 0u; /* streaming via callback */
    spec.reserved  = 0u;
    spec.cb        = (void *)(uintptr_t)dir_fw_cb;
    spec.cb_ctx    = &br;

    uint32_t rc = FW_FS_FIND_FIRST(drv, &spec, &hnd, 0, &found, 0, &extra);
    (void)FW_FS_FIND_CLOSE(hnd, extra);
    __sync_lock_release(&s_dir_busy);

    if (rc != 0u && rc != 0xA508u) return -1;
    return br.count;
}

int s1_fs_mkdir(const char *dir_path) {
    if (!dir_path) return -1;
    if (FW_FS_DIR_EXISTS(dir_path) != 0) return 0;
    return (FW_FS_MKDIR(dir_path) == 0) ? 0 : -1;
}

int s1_fs_file_exists(const char *path) {
    if (!path) return 0;
    return (FW_FS_FILE_EXISTS(path) != 0) ? 1 : 0;
}

int s1_fs_dir_exists(const char *dir_path) {
    if (!dir_path) return 0;
    return (FW_FS_DIR_EXISTS(dir_path) != 0) ? 1 : 0;
}

int s1_fs_unlink(const char *path) {
    if (!path) return -1;
    return (FW_FS_UNLINK(path) == 0) ? 0 : -1;
}

int64_t s1_fs_vfs_seek64(void *handle_28b, int64_t offset, uint32_t whence) {
    return FW_VFS_SEEK64(handle_28b, offset, whence);
}

int64_t s1_fs_vfs_size64(void *handle_28b) {
    return FW_VFS_SIZE64(handle_28b);
}
#endif
