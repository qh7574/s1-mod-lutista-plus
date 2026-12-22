/* Lutista+ (DC-S1 V2.40) Pure-Integer Streaming .S1L / .CUBE / .VLT Loader & Cache.
 *
 * Features:
 *   - 100% Zero-FPU (fixed-point Q15 parser for Adobe .CUBE / .CUB and 12-bit Panasonic .VLT)
 *   - Reads #LUMIXPHOTOSTYLE <TAG>, TITLE "...", LUT_3D_SIZE (9/17/33/65), DOMAIN_MIN/MAX
 *   - Automatic persistent binary cache in <DRV>:\LUT\CACHE\<id>.S1L with O(1)
 *     size + head/tail 4 KiB CRC32 fingerprint validation
 *   - Strict <= 1024 B single-function stack budget (uses caller-owned 4 KiB IO buffer
 *     and temporary s1_heap allocation for source RGB cube during rebake)
 */
#ifndef S1_LUT_PARSER_H
#define S1_LUT_PARSER_H

#include <stdint.h>
#include "s1_sdk_abi.h"
#include "lut_math.h"
#include "lut_smp_pool.h"

#define S1_LUT_IO_CHUNK   4096u
#define S1_LUT_BATCH_IO   16384u /* 16 KiB Uncached DRAM streaming IO (zero L1/L2 DCCISW!) */
#define LUT_ERR_NO_CACHE  (-6)
#define LUT_ERR_CACHE_WR  (-7)

typedef void (*s1_lut_prog_cb_fn)(uint32_t phase_pct, void *ctx);

enum {
    S1_LUT_FMT_S1L  = 0u,
    S1_LUT_FMT_VLT  = 1u,
    S1_LUT_FMT_CUBE = 2u,
};

typedef struct S1LutCatalogEntry {
    char    fname[64];  /* Filename inside <DRV>:\LUT\ (FAT32 8.3 or exFAT long <=63 chars) */
    uint8_t drv;        /* 0='A', 1='B' */
    uint8_t fmt;        /* S1_LUT_FMT_* */
    uint8_t style;      /* S1StyleId parsed from header / #LUMIXPHOTOSTYLE */
    uint8_t reserved;
    char    title[32];  /* Display title (UTF-8, up to ~10 CJK chars) */
} S1LutCatalogEntry;

static inline char lut_to_upper(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static inline int lut_str_ieq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (lut_to_upper(*a) != lut_to_upper(*b)) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

static inline void lut_str_copy(char *dst, uint32_t cap, const char *src) {
    if (!dst || cap == 0u) return;
    if (!src) { dst[0] = '\0'; return; }
    uint32_t i = 0u;
    while (src[i] && i + 1u < cap) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static inline int lut_detect_fmt(const char *fname) {
    if (!fname) return -1;
    const char *dot = 0;
    for (const char *p = fname; *p; ++p)
        if (*p == '.') dot = p;
    if (!dot || dot == fname) return -1;
    if (lut_str_ieq(dot, ".S1L") || lut_str_ieq(dot, ".S5L")) return (int)S1_LUT_FMT_S1L;
    if (lut_str_ieq(dot, ".VLT")) return (int)S1_LUT_FMT_VLT;
    if (lut_str_ieq(dot, ".CUB") || lut_str_ieq(dot, ".CUBE")) return (int)S1_LUT_FMT_CUBE;
    return -1;
}

static inline uint32_t lut_crc32_update(uint32_t crc, const uint8_t *buf, uint32_t len) {
    for (uint32_t i = 0u; i < len; ++i) {
        crc ^= buf[i];
        for (uint32_t b = 0u; b < 8u; ++b)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}

static inline uint32_t lut_crc32_buf(const uint8_t *buf, uint32_t len) {
    return ~lut_crc32_update(0xFFFFFFFFu, buf, len);
}

static inline void lut_build_path(char *out, uint32_t cap, uint8_t drv,
                                  const char *subdir, const char *fname) {
    uint32_t p = 0u;
    if (cap < 10u) return;
    out[p++] = (drv == 1u) ? 'B' : ((drv == 2u) ? 'C' : 'A');
    out[p++] = ':';
    out[p++] = '\\';
    out[p++] = 'L'; out[p++] = 'U'; out[p++] = 'T'; out[p++] = '\\';
    if (subdir && subdir[0]) {
        for (const char *s = subdir; *s && p + 2u < cap; ++s) out[p++] = *s;
        out[p++] = '\\';
    }
    if (fname) {
        for (const char *s = fname; *s && p + 1u < cap; ++s) out[p++] = *s;
    }
    out[p] = '\0';
}

/* Deterministic FAT32 8.3 cache filename: 4 alnum chars + 4-hex hash + .S1L */
static inline void lut_make_cache_name(const char *src_fname, uint8_t fmt, char out[16]) {
    static const char k_hex[16] = "0123456789ABCDEF";
    uint32_t h = 2166136261u;
    uint32_t p = 0u;
    for (const char *s = src_fname; *s; ++s) {
        char u = lut_to_upper(*s);
        h ^= (uint8_t)u;
        h *= 16777619u;
        if (p < 3u && ((u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9')))
            out[p++] = u;
    }
    while (p < 3u) out[p++] = 'L';
    out[p++] = (fmt == S1_LUT_FMT_VLT) ? 'V' : 'C';
    out[p++] = k_hex[(h >> 12) & 0xFu];
    out[p++] = k_hex[(h >> 8)  & 0xFu];
    out[p++] = k_hex[(h >> 4)  & 0xFu];
    out[p++] = k_hex[h & 0xFu];
    out[p++] = '.';
    out[p++] = 'S'; out[p++] = '1'; out[p++] = 'L';
    out[p] = '\0';
}

static inline int lut_ptr_is_cached(const void *p) {
#ifdef S1_HOST_TEST
    (void)p;
    return 0;
#else
    /* Entry [1] of 0x00D18358: Cached CPU VA is 0x00000000..0x160FFFFF.
     * Uncached DRAM VA is 0x16100000..0x6FFFFFFF and 0x80000000..0xFFFFFFFF. */
    return ((uintptr_t)p < 0x16100000u) ? 1 : 0;
#endif
}

static inline void lut_dsb_sy(void) {
#ifndef S1_HOST_TEST
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

static inline int32_t lut_vfs_read_dma(const S1SdkApi *api, void *hnd, uint8_t *io, uint32_t len) {
    int cached = lut_ptr_is_cached(io);
    if (cached && api->dcache_clean_inv) api->dcache_clean_inv((uint32_t)(uintptr_t)io, len);
    else lut_dsb_sy();
    int32_t n = api->vfs_read64(hnd, io, len);
    if (cached && api->dcache_clean_inv) api->dcache_clean_inv((uint32_t)(uintptr_t)io, len);
    else lut_dsb_sy();
    return n;
}

static inline int32_t lut_vfs_write_dma(const S1SdkApi *api, void *hnd, const uint8_t *io, uint32_t len) {
    if (lut_ptr_is_cached(io)) {
        if (api->dcache_clean) api->dcache_clean((uint32_t)(uintptr_t)io, len);
    } else {
        lut_dsb_sy();
    }
    return api->vfs_write64(hnd, io, len);
}

/* Parse a decimal float token (e.g. "0.123456", "-0.01", "1.0", "1e-3") into Q15 (1.0 == 32768). */
static inline const char *lut_parse_q15(const char *p, int32_t *out_q15, int *ok) {
    *ok = 0;
    while (*p == ' ' || *p == '\t') p++;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') { p++; }

    int has_digit = 0;
    uint32_t ipart = 0u;
    while (*p >= '0' && *p <= '9') {
        has_digit = 1;
        if (ipart < 10000u) ipart = ipart * 10u + (uint32_t)(*p - '0');
        p++;
    }
    uint32_t fpart = 0u;
    uint32_t fscale = 1u;
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') {
            has_digit = 1;
            /* 5 decimal digits -> fpart * 32768 <= 3.27e9 < 2^32 (pure 32-bit hardware UDIV!) */
            if (fscale < 100000u) {
                fpart = fpart * 10u + (uint32_t)(*p - '0');
                fscale *= 10u;
            }
            p++;
        }
    }
    if (!has_digit) return p;

    int32_t exp10 = 0;
    if (*p == 'e' || *p == 'E') {
        p++;
        int eneg = 0;
        if (*p == '-') { eneg = 1; p++; }
        else if (*p == '+') { p++; }
        while (*p >= '0' && *p <= '9') {
            if (exp10 < 20) exp10 = exp10 * 10 + (*p - '0');
            p++;
        }
        if (eneg) exp10 = -exp10;
    }

    uint32_t val = ipart * 32768u + ((fpart * 32768u + (fscale >> 1)) / fscale);
    while (exp10 > 0 && val < 20000000u) { val *= 10u; exp10--; }
    while (exp10 < 0 && val != 0u)       { val /= 10u; exp10++; }
    int32_t sval = (val > 131072u) ? 131072 : (int32_t)val;
    if (neg) sval = -sval;
    if (sval < -65536) sval = -65536;
    *out_q15 = sval;
    *ok = 1;
    return p;
}

/* Static scratch workspace (lives in plugin .bss, NOT on uiTSK stack!)
 * Cuts lut_load_entry stack frame from 824 B down to ~112 B, preventing uiTSK
 * stack overflow when switching .CUBE LUTs live in the 2-Row Quick Float. */
typedef struct S1LutParseScratch {
    char         path[96];
    char         cpath[96];
    char         cdir[32];
    char         cname[16];
    char         line[128];
    uint32_t     hnd[8];
    S1LHeader    hdr;
    S1LCacheMeta cmeta;
    int32_t      last_cache_rc;
} S1LutParseScratch;

static S1LutParseScratch s_lut_parse_scratch;

/* Probe header of a .S1L / .CUBE / .VLT file for title + #LUMIXPHOTOSTYLE style tag.
 * Preserves any pre-populated custom title (e.g. from LIST.TXT "file|Title").
 * Returns 1 if the file exists and was readable, 0 if open/read failed. */
static __attribute__((noinline)) int lut_probe_entry_meta(const S1SdkApi *api, S1LutCatalogEntry *ent,
                                                          uint8_t io_buf[S1_LUT_IO_CHUNK]) {
    int has_custom_title = (ent->title[0] != '\0');
    if (!has_custom_title) {
        /* Default title = filename stem */
        uint32_t stem = 0u;
        while (ent->fname[stem] && ent->fname[stem] != '.' && stem + 1u < sizeof(ent->title)) {
            ent->title[stem] = ent->fname[stem];
            stem++;
        }
        ent->title[stem] = '\0';
    }
    ent->style = S1_STYLE_UNSET;

    S1LutParseScratch *sc = &s_lut_parse_scratch;
    lut_build_path(sc->path, sizeof(sc->path), ent->drv, 0, ent->fname);
    if (api->vfs_open64(sc->hnd, sc->path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0)
        return 0;

    int32_t got = lut_vfs_read_dma(api, sc->hnd, io_buf, (ent->fmt == S1_LUT_FMT_S1L) ? S1L_HEADER_SIZE : 1024u);
    api->vfs_close64(sc->hnd);
    if (got <= 0) return 0;

    if (ent->fmt == S1_LUT_FMT_S1L && (uint32_t)got >= S1L_HEADER_SIZE) {
        const S1LHeader *hdr = (const S1LHeader *)io_buf;
        if (hdr->magic == S1L_MAGIC && hdr->version == S1L_VERSION) {
            if (!has_custom_title && hdr->title[0] >= 32 && hdr->title[0] < 127)
                lut_str_copy(ent->title, sizeof(ent->title), hdr->title);
            if (hdr->reserved[S1L_HDR_STYLE_IDX] < S1_STYLE_COUNT)
                ent->style = hdr->reserved[S1L_HDR_STYLE_IDX];
        }
        return 1;
    }

    /* Scan first <=1024 B of text .CUBE / .VLT for TITLE and #LUMIXPHOTOSTYLE */
    uint32_t n = (uint32_t)got;
    if (n >= S1_LUT_IO_CHUNK) n = S1_LUT_IO_CHUNK - 1u;
    io_buf[n] = '\0';
    const char *p = (const char *)io_buf;
    while (*p) {
        const char *line = p;
        while (*p && *p != '\n') p++;
        uint32_t ll = (uint32_t)(p - line);
        if (*p == '\n') p++;
        while (ll > 0u && (line[ll - 1u] == '\r' || line[ll - 1u] == ' ' || line[ll - 1u] == '\t')) ll--;
        while (ll > 0u && (*line == ' ' || *line == '\t')) { line++; ll--; }
        if (ll == 0u) continue;

        /* #LUMIXPHOTOSTYLE <TAG> */
        if (ll > 17u && line[0] == '#') {
            static const char k_ps[] = "#LUMIXPHOTOSTYLE";
            int match = 1;
            for (uint32_t k = 0u; k < 16u; ++k)
                if (lut_to_upper(line[k]) != k_ps[k]) { match = 0; break; }
            if (match && (line[16] == ' ' || line[16] == '\t')) {
                char tb[20];
                uint32_t tl = ll - 17u;
                if (tl >= sizeof(tb)) tl = sizeof(tb) - 1u;
                for (uint32_t k = 0u; k < tl; ++k) tb[k] = line[17u + k];
                tb[tl] = '\0';
                uint8_t st = api->style_parse_tag(tb);
                if (st != S1_STYLE_UNSET) ent->style = st;
            }
        }
        /* TITLE "..." (do not overwrite explicit LIST.TXT custom title) */
        if (!has_custom_title && ll > 6u && lut_to_upper(line[0]) == 'T' && lut_to_upper(line[1]) == 'I' &&
            lut_to_upper(line[2]) == 'T' && lut_to_upper(line[3]) == 'L' &&
            lut_to_upper(line[4]) == 'E' && (line[5] == ' ' || line[5] == '\t')) {
            const char *t = line + 6;
            const char *e = line + ll;
            while (t < e && (*t == ' ' || *t == '\t' || *t == '"')) t++;
            while (e > t && (e[-1] == '"' || e[-1] == ' ' || e[-1] == '\t')) e--;
            uint32_t tl = (uint32_t)(e - t);
            if (tl > 0u) {
                if (tl >= sizeof(ent->title)) tl = sizeof(ent->title) - 1u;
                for (uint32_t k = 0u; k < tl; ++k) ent->title[k] = t[k];
                ent->title[tl] = '\0';
            }
        }
    }
    return 1;
}

/* Load a verified .S1L binary file directly into out_ycbcr (17^3 or 33^3).
 * Optionally validates S1LCacheMeta if expect_cache != NULL.
 * Returns 0 on success (sets *out_grid and optional *out_style), <0 on error. */
static __attribute__((noinline)) int lut_load_s1l_file(const S1SdkApi *api, const char *path,
                                                       uint8_t *io_buf, uint32_t io_cap,
                                                       const S1LCacheMeta *expect_cache,
                                                       uint32_t *out_ycbcr, uint32_t *out_grid,
                                                       uint8_t *out_style) {
    if (io_cap < S1_LUT_IO_CHUNK) io_cap = S1_LUT_IO_CHUNK;
    S1LutParseScratch *sc = &s_lut_parse_scratch;
    if (api->vfs_open64(sc->hnd, path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0)
        return -1;

    /* Coalesce 64B header + 2920B BEEF9 + first Direct-YCbCr bytes into ONE io_cap read
     * (cuts 2 dfs IPC round-trips per LUT switch; 17^3 .S1L loads in just 2 reads total!) */
    const uint32_t prefix_len = S1L_HEADER_SIZE + S1L_BEEF9_BYTES;
    int32_t first = lut_vfs_read_dma(api, sc->hnd, io_buf, io_cap);
    if (first < (int32_t)prefix_len) { api->vfs_close64(sc->hnd); return -2; }

    S1LHeader *hdr = &sc->hdr;
    const uint8_t *hb = io_buf;
    for (uint32_t i = 0u; i < S1L_HEADER_SIZE; ++i) ((uint8_t *)hdr)[i] = hb[i];

    if (hdr->magic != S1L_MAGIC || hdr->version != S1L_VERSION) {
        api->vfs_close64(sc->hnd);
        return -2;
    }
    if (expect_cache) {
        const S1LCacheMeta *cm = (const S1LCacheMeta *)(const void *)&hdr->reserved[0];
        if (cm->magic != S1L_CACHE_MAGIC ||
            cm->src_size != expect_cache->src_size ||
            cm->head_crc != expect_cache->head_crc ||
            cm->tail_crc != expect_cache->tail_crc) {
            api->vfs_close64(sc->hnd);
            return -4; /* Cache stale */
        }
    }

    uint32_t grid = (hdr->flags & S1L_FLAG_YCBCR33) ? 33u : ((hdr->flags & S1L_FLAG_YCBCR17) ? 17u : 0u);
    if (grid == 0u) { api->vfs_close64(sc->hnd); return -2; }

    uint32_t y_bytes = grid * grid * grid * 4u;
    uint32_t crc = 0xFFFFFFFFu;

    /* CRC beef9 block already present in io_buf[64..prefix_len) */
    crc = lut_crc32_update(crc, io_buf + S1L_HEADER_SIZE, S1L_BEEF9_BYTES);

    /* Copy & CRC any Direct-YCbCr bytes already fetched in the first coalesced read */
    uint8_t *dst = (uint8_t *)out_ycbcr;
    uint32_t off = (uint32_t)first - prefix_len;
    if (off > y_bytes) off = y_bytes;
    if (off > 0u) {
        const uint8_t *yp = io_buf + prefix_len;
        crc = lut_crc32_update(crc, yp, off);
        for (uint32_t i = 0u; i < off; ++i) dst[i] = yp[i];
    }

    /* Stream remaining Direct-YCbCr bytes into out_ycbcr */
    uint32_t rem = y_bytes - off;
    while (rem > 0u) {
        uint32_t ch = (rem > io_cap) ? io_cap : rem;
        int32_t r = lut_vfs_read_dma(api, sc->hnd, io_buf, ch);
        if (r != (int32_t)ch) { api->vfs_close64(sc->hnd); return -2; }
        crc = lut_crc32_update(crc, io_buf, ch);
        for (uint32_t i = 0u; i < ch; ++i) dst[off + i] = io_buf[i];
        off += ch;
        rem -= ch;
    }
    api->vfs_close64(sc->hnd);

    if ((~crc) != hdr->crc32) return -3;
    *out_grid = grid;
    if (out_style && hdr->reserved[S1L_HDR_STYLE_IDX] < S1_STYLE_COUNT)
        *out_style = hdr->reserved[S1L_HDR_STYLE_IDX];
    return 0;
}

/* Save a baked Direct-YCbCr table + 9^3 0xBEEF into a persistent .S1L cache file. */
static __attribute__((noinline)) int lut_save_s1l_cache(const S1SdkApi *api, uint8_t drv, const char *cache_fname,
                                                        const char *title, uint8_t style_id,
                                                        const S1LCacheMeta *cmeta,
                                                        const uint32_t *ycbcr, uint32_t grid,
                                                        uint16_t tmp_beef9[S1L_BEEF9_WORDS],
                                                        uint8_t *io_buf, uint32_t io_cap) {
    if (io_cap < S1_LUT_IO_CHUNK) io_cap = S1_LUT_IO_CHUNK;
    S1LutParseScratch *sc = &s_lut_parse_scratch;
    sc->cdir[0] = (drv == 1u) ? 'B' : ((drv == 2u) ? 'C' : 'A');
    sc->cdir[1] = ':'; sc->cdir[2] = '\\'; sc->cdir[3] = 'L'; sc->cdir[4] = 'U'; sc->cdir[5] = 'T';
    sc->cdir[6] = '\\'; sc->cdir[7] = 'C'; sc->cdir[8] = 'A'; sc->cdir[9] = 'C'; sc->cdir[10] = 'H';
    sc->cdir[11] = 'E'; sc->cdir[12] = '\0';

    lut_build_path(sc->cpath, sizeof(sc->cpath), drv, "CACHE", cache_fname);

    s1_lut_build_beef9_from_ycbcr(ycbcr, grid, tmp_beef9);
    uint32_t y_bytes = grid * grid * grid * 4u;
    uint32_t crc = 0xFFFFFFFFu;
    crc = lut_crc32_update(crc, (const uint8_t *)tmp_beef9, S1L_BEEF9_BYTES);
    crc = lut_crc32_update(crc, (const uint8_t *)ycbcr, y_bytes);

    S1LHeader *hdr = &sc->hdr;
    for (uint32_t i = 0u; i < S1L_HEADER_SIZE; ++i) ((uint8_t *)hdr)[i] = 0u;
    hdr->magic   = S1L_MAGIC;
    hdr->version = S1L_VERSION;
    hdr->flags   = S1L_FLAG_BEEF9 | ((grid == 33u) ? S1L_FLAG_YCBCR33 : S1L_FLAG_YCBCR17);
    hdr->crc32   = ~crc;
    lut_str_copy(hdr->title, sizeof(hdr->title), title);
    if (cmeta) {
        const uint8_t *cm = (const uint8_t *)cmeta;
        for (uint32_t i = 0u; i < sizeof(S1LCacheMeta); ++i) hdr->reserved[i] = cm[i];
    }
    hdr->reserved[S1L_HDR_STYLE_IDX] = style_id;

    if (api->vfs_open64(sc->hnd, sc->cpath, S1_VFS_DISP_CREATE_ALWAYS, S1_VFS_MODE_WRITE_ONLY) != 0) {
        (void)api->fs_mkdir(sc->cdir);
        if (api->vfs_open64(sc->hnd, sc->cpath, S1_VFS_DISP_CREATE_ALWAYS, S1_VFS_MODE_WRITE_ONLY) != 0)
            return -1;
    }

    /* Coalesce 64B header + 2944B BEEF9 into a single 3008B write (saves 1 dfs IPC) */
    for (uint32_t i = 0u; i < S1L_HEADER_SIZE; ++i) io_buf[i] = ((const uint8_t *)hdr)[i];
    const uint8_t *bp = (const uint8_t *)tmp_beef9;
    for (uint32_t i = 0u; i < S1L_BEEF9_BYTES; ++i) io_buf[S1L_HEADER_SIZE + i] = bp[i];
    uint32_t prefix_len = S1L_HEADER_SIZE + S1L_BEEF9_BYTES;
    if (lut_vfs_write_dma(api, sc->hnd, io_buf, prefix_len) != (int32_t)prefix_len) {
        api->vfs_close64(sc->hnd);
        return -2;
    }

    const uint8_t *yp = (const uint8_t *)ycbcr;
    uint32_t off = 0u;
    while (off < y_bytes) {
        uint32_t ch = (y_bytes - off > io_cap) ? io_cap : (y_bytes - off);
        for (uint32_t i = 0u; i < ch; ++i) io_buf[i] = yp[off + i];
        if (lut_vfs_write_dma(api, sc->hnd, io_buf, ch) != (int32_t)ch) {
            api->vfs_close64(sc->hnd);
            return -2;
        }
        off += ch;
    }
    api->vfs_close64(sc->hnd);
    return 0;
}

/* Trilinear Q15 evaluation of a parsed source RGB cube (uint16_t rgb[N^3 * 3], R-fastest). */
static inline void lut_eval_src_rgb_q15(const uint16_t *rgb, uint32_t n,
                                        int32_t r_q15, int32_t g_q15, int32_t b_q15,
                                        int32_t *or_q15, int32_t *og_q15, int32_t *ob_q15) {
    if (r_q15 < 0) r_q15 = 0; else if (r_q15 > 32768) r_q15 = 32768;
    if (g_q15 < 0) g_q15 = 0; else if (g_q15 > 32768) g_q15 = 32768;
    if (b_q15 < 0) b_q15 = 0; else if (b_q15 > 32768) b_q15 = 32768;

    uint32_t nm1 = n - 1u;
    uint32_t rx = ((uint32_t)r_q15 * nm1) >> 7; /* Q8 index */
    uint32_t gx = ((uint32_t)g_q15 * nm1) >> 7;
    uint32_t bx = ((uint32_t)b_q15 * nm1) >> 7;

    uint32_t r0 = rx >> 8, fr = rx & 0xFFu;
    uint32_t g0 = gx >> 8, fg = gx & 0xFFu;
    uint32_t b0 = bx >> 8, fb = bx & 0xFFu;
    if (r0 >= nm1) { r0 = nm1 - 1u; fr = 256u; }
    if (g0 >= nm1) { g0 = nm1 - 1u; fg = 256u; }
    if (b0 >= nm1) { b0 = nm1 - 1u; fb = 256u; }

    uint32_t sg = n * 3u;
    uint32_t sb = n * n * 3u;
    const uint16_t *p000 = rgb + b0 * sb + g0 * sg + r0 * 3u;
    const uint16_t *p100 = p000 + 3u;
    const uint16_t *p010 = p000 + sg;
    const uint16_t *p110 = p010 + 3u;
    const uint16_t *p001 = p000 + sb;
    const uint16_t *p101 = p001 + 3u;
    const uint16_t *p011 = p001 + sg;
    const uint16_t *p111 = p011 + 3u;

    int32_t res[3];
    for (uint32_t c = 0u; c < 3u; ++c) {
        int32_t c00 = (int32_t)p000[c] + ((((int32_t)p100[c] - (int32_t)p000[c]) * (int32_t)fr + 128) >> 8);
        int32_t c10 = (int32_t)p010[c] + ((((int32_t)p110[c] - (int32_t)p010[c]) * (int32_t)fr + 128) >> 8);
        int32_t c01 = (int32_t)p001[c] + ((((int32_t)p101[c] - (int32_t)p001[c]) * (int32_t)fr + 128) >> 8);
        int32_t c11 = (int32_t)p011[c] + ((((int32_t)p111[c] - (int32_t)p011[c]) * (int32_t)fr + 128) >> 8);
        int32_t c0  = c00 + (((c10 - c00) * (int32_t)fg + 128) >> 8);
        int32_t c1  = c01 + (((c11 - c01) * (int32_t)fg + 128) >> 8);
        res[c]      = c0  + (((c1  - c0)  * (int32_t)fb + 128) >> 8);
    }
    *or_q15 = res[0]; *og_q15 = res[1]; *ob_q15 = res[2];
}

typedef struct {
    const S1SdkApi *api;
    const uint16_t *rgb_cube;
    uint32_t       *out_ycbcr;
    uint32_t        src_grid;
    uint32_t        target_grid;
    uint32_t        sh;
    int32_t         dom_min[3];
    int32_t         span[3];
} S1LutBakeCubeJob;

static void lut_bake_cube_worker(void *vctx, uint32_t u0, uint32_t u1, uint32_t worker_idx) {
    const S1LutBakeCubeJob *j = (const S1LutBakeCubeJob *)vctx;
    uint32_t tg = j->target_grid;
    uint32_t sh = j->sh;
    uint32_t plane = tg * tg;
    for (uint32_t cr_i = u0; cr_i < u1; ++cr_i) {
        int32_t cr = (int32_t)((cr_i == tg - 1u) ? 255u : (cr_i << sh)) - 128;
        uint32_t idx = cr_i * plane;
        for (uint32_t cb_i = 0u; cb_i < tg; ++cb_i) {
            int32_t cb = (int32_t)((cb_i == tg - 1u) ? 255u : (cb_i << sh)) - 128;
            for (uint32_t y_i = 0u; y_i < tg; ++y_i) {
                int32_t y = (int32_t)((y_i == tg - 1u) ? 255u : (y_i << sh));

                /* BT.601 Full-Range YCbCr -> RGB Q15 */
                int32_t r8 = s1_clamp_u8(y + ((359 * cr + 128) >> 8));
                int32_t g8 = s1_clamp_u8(y - ((88 * cb + 183 * cr + 128) >> 8));
                int32_t b8 = s1_clamp_u8(y + ((454 * cb + 128) >> 8));

                int32_t rq = ((r8 * 32768 + 127) / 255 - j->dom_min[0]) * 32768 / j->span[0];
                int32_t gq = ((g8 * 32768 + 127) / 255 - j->dom_min[1]) * 32768 / j->span[1];
                int32_t bq = ((b8 * 32768 + 127) / 255 - j->dom_min[2]) * 32768 / j->span[2];

                int32_t orq, ogq, obq;
                lut_eval_src_rgb_q15(j->rgb_cube, j->src_grid, rq, gq, bq, &orq, &ogq, &obq);

                int32_t ro = (orq * 255 + 16384) >> 15;
                int32_t go = (ogq * 255 + 16384) >> 15;
                int32_t bo = (obq * 255 + 16384) >> 15;

                uint32_t oy  = s1_clamp_u8(( 77 * ro + 150 * go +  29 * bo + 128) >> 8);
                uint32_t ocb = s1_clamp_u8(((-43 * ro -  85 * go + 128 * bo + 128) >> 8) + 128);
                uint32_t ocr = s1_clamp_u8(((128 * ro - 107 * go -  21 * bo + 128) >> 8) + 128);
                j->out_ycbcr[idx++] = oy | (ocb << 8) | (ocr << 16);
            }
        }
        if (worker_idx == 0u && j->api && j->api->yield_ms && ((cr_i & 7u) == 7u))
            j->api->yield_ms(1u);
    }
}

/* Load a catalog LUT entry:
 *   - .S1L: direct binary load (always instant).
 *   - .CUBE / .VLT with allow_bake == 0 (live switching): O(1) fingerprint check against
 *     <DRV>:\LUT\CACHE\<id>.S1L; returns LUT_ERR_NO_CACHE (-6) immediately if missing/stale
 *     (ZERO live parsing, ZERO heap_alloc, ZERO SD write -> freeze-proof Float switching!).
 *   - .CUBE / .VLT with allow_bake != 0 (batch cache builder): hits cache if valid, else
 *     stream-parses (with up to 64 KiB IO), SMP-bakes Direct-YCbCr across 3 cores, and
 *     writes persistent CACHE\<id>.S1L. */
static __attribute__((noinline)) int lut_load_entry_ex(const S1SdkApi *api, const S1LutCatalogEntry *ent,
                                                       uint8_t *io_buf, uint32_t io_cap,
                                                       uint16_t tmp_beef9[S1L_BEEF9_WORDS],
                                                       uint32_t *out_ycbcr, uint32_t *out_grid,
                                                       uint8_t *out_rebaked, int allow_bake,
                                                       S1SmpPool *smp,
                                                       s1_lut_prog_cb_fn on_prog, void *prog_ctx) {
    if (out_rebaked) *out_rebaked = 0u;
    if (io_cap < S1_LUT_IO_CHUNK) io_cap = S1_LUT_IO_CHUNK;
    S1LutParseScratch *sc = &s_lut_parse_scratch;
    lut_build_path(sc->path, sizeof(sc->path), ent->drv, 0, ent->fname);

    if (ent->fmt == S1_LUT_FMT_S1L) {
        sc->last_cache_rc = 0;
        return lut_load_s1l_file(api, sc->path, io_buf, io_cap, 0, out_ycbcr, out_grid, 0);
    }

    lut_make_cache_name(ent->fname, ent->fmt, sc->cname);
    lut_build_path(sc->cpath, sizeof(sc->cpath), ent->drv, "CACHE", sc->cname);

    /* Fast live-switching path (allow_bake == 0):
     * Skip opening/seeking/reading the source .CUBE/.VLT file entirely! Directly read
     * CACHE\<id>.S1L with full S1L header + payload IEEE CRC32 validation (saves 6 dfs IPCs).
     * Full source fingerprint validation still runs on every batch cache build (allow_bake == 1). */
    if (!allow_bake) {
        int cache_rc = lut_load_s1l_file(api, sc->cpath, io_buf, io_cap, 0, out_ycbcr, out_grid, 0);
        if (cache_rc == -1 || cache_rc == -2) {
            if (api->yield_ms) api->yield_ms(2u);
            cache_rc = lut_load_s1l_file(api, sc->cpath, io_buf, io_cap, 0, out_ycbcr, out_grid, 0);
        }
        sc->last_cache_rc = cache_rc;
        return (cache_rc == 0) ? 0 : LUT_ERR_NO_CACHE;
    }

    /* Batch cache build path (allow_bake != 0): compute full O(1) source fingerprint
     * (size + head 4 KiB CRC + tail 4 KiB CRC) to detect edited/replaced .CUBE/.VLT files. */
    if (api->vfs_open64(sc->hnd, sc->path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0)
        return -1;
    int64_t fsz = api->vfs_size64(sc->hnd);
    if (fsz <= 0 || fsz > (16LL * 1024LL * 1024LL)) { api->vfs_close64(sc->hnd); return -2; }

    uint32_t head_n = ((uint64_t)fsz < S1_LUT_IO_CHUNK) ? (uint32_t)fsz : S1_LUT_IO_CHUNK;
    int32_t hr = lut_vfs_read_dma(api, sc->hnd, io_buf, head_n);
    if (hr != (int32_t)head_n) { api->vfs_close64(sc->hnd); return -2; }
    uint32_t head_crc = lut_crc32_buf(io_buf, head_n);
    uint32_t tail_crc = head_crc;
    if ((uint64_t)fsz > S1_LUT_IO_CHUNK) {
        int64_t want_off = fsz - (int64_t)S1_LUT_IO_CHUNK;
        int64_t sk = api->vfs_seek64(sc->hnd, want_off, S1_FS_SEEK_SET);
        if (sk != want_off) {
            if (api->yield_ms) api->yield_ms(2u);
            sk = api->vfs_seek64(sc->hnd, want_off, S1_FS_SEEK_SET);
        }
        if (sk != want_off) {
            sc->last_cache_rc = -8;
            api->vfs_close64(sc->hnd);
            return -2;
        }
        int32_t tr = lut_vfs_read_dma(api, sc->hnd, io_buf, S1_LUT_IO_CHUNK);
        if (tr != (int32_t)S1_LUT_IO_CHUNK) { api->vfs_close64(sc->hnd); return -2; }
        tail_crc = lut_crc32_buf(io_buf, S1_LUT_IO_CHUNK);
    }
    api->vfs_close64(sc->hnd);

    sc->cmeta.magic    = S1L_CACHE_MAGIC;
    sc->cmeta.src_size = (uint32_t)fsz;
    sc->cmeta.head_crc = head_crc;
    sc->cmeta.tail_crc = tail_crc;
    sc->cmeta.src_grid = 0u;

    /* Check persistent CACHE\<id>.S1L against live source fingerprint */
    int cache_rc = lut_load_s1l_file(api, sc->cpath, io_buf, io_cap, &sc->cmeta, out_ycbcr, out_grid, 0);
    if (cache_rc == -1 || cache_rc == -2) {
        if (api->yield_ms) api->yield_ms(2u);
        cache_rc = lut_load_s1l_file(api, sc->cpath, io_buf, io_cap, &sc->cmeta, out_ycbcr, out_grid, 0);
    }
    sc->last_cache_rc = cache_rc;
    if (cache_rc == 0)
        return 0;

    /* Slow path: streaming fixed-point parse of .CUBE / .VLT (using up to 64 KiB IO buffer!) */
    if (api->vfs_open64(sc->hnd, sc->path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0)
        return -1;

    uint32_t src_grid = 0u;
    uint32_t total_nodes = 0u;
    uint32_t got_nodes = 0u;
    uint16_t *rgb_cube = 0;
    int32_t dom_min[3] = { 0, 0, 0 };
    int32_t dom_max[3] = { 32768, 32768, 32768 };

    char *line = sc->line;
    uint32_t llen = 0u;
    int parse_err = 0;
    uint32_t bytes_done = 0u;
    uint32_t fsz_u32 = (uint32_t)fsz;
    uint32_t last_prog_pct = 0u;

    for (;;) {
        int32_t r = lut_vfs_read_dma(api, sc->hnd, io_buf, io_cap);
        if (r <= 0) break;
        bytes_done += (uint32_t)r;
        if (api->yield_ms)
            api->yield_ms(1u);
        if (on_prog && fsz_u32 > 0u) {
            uint32_t pp = (bytes_done * 35u) / fsz_u32;
            if (pp > 35u) pp = 35u;
            if (pp >= last_prog_pct + 10u) {
                last_prog_pct = pp;
                on_prog(pp, prog_ctx);
            }
        }
        for (int32_t bi = 0; bi < r; ++bi) {
            char ch = (char)io_buf[bi];
            if (ch == '\r') continue;
            if (ch != '\n') {
                if (llen + 1u < sizeof(sc->line)) line[llen++] = ch;
                continue;
            }
            line[llen] = '\0';
            llen = 0u;

            const char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '\0' || *p == '#') continue;

            if ((*p >= '0' && *p <= '9') || *p == '-' || *p == '+' || *p == '.') {
                if (!rgb_cube) {
                    if (src_grid < 2u || src_grid > 65u) { parse_err = -2; break; }
                    total_nodes = src_grid * src_grid * src_grid;
                    rgb_cube = (uint16_t *)api->heap_alloc(total_nodes * 6u, 64u);
                    if (!rgb_cube) { parse_err = -5; break; }
                }
                if (got_nodes < total_nodes) {
                    int32_t v0, v1, v2;
                    int ok0 = 0, ok1 = 0, ok2 = 0;
                    p = lut_parse_q15(p, &v0, &ok0);
                    p = lut_parse_q15(p, &v1, &ok1);
                    p = lut_parse_q15(p, &v2, &ok2);
                    if (ok0 && ok1 && ok2) {
                        if (ent->fmt == S1_LUT_FMT_VLT) {
                            /* Panasonic .VLT uses 0..4095 12-bit integers -> Q15 */
                            v0 = (v0 >> 12); v1 = (v1 >> 12); v2 = (v2 >> 12);
                            v0 = (v0 * 32768 + 2047) / 4095;
                            v1 = (v1 * 32768 + 2047) / 4095;
                            v2 = (v2 * 32768 + 2047) / 4095;
                        }
                        if (v0 < 0) v0 = 0; else if (v0 > 32768) v0 = 32768;
                        if (v1 < 0) v1 = 0; else if (v1 > 32768) v1 = 32768;
                        if (v2 < 0) v2 = 0; else if (v2 > 32768) v2 = 32768;
                        rgb_cube[got_nodes * 3u + 0u] = (uint16_t)v0;
                        rgb_cube[got_nodes * 3u + 1u] = (uint16_t)v1;
                        rgb_cube[got_nodes * 3u + 2u] = (uint16_t)v2;
                        got_nodes++;
                    }
                }
                continue;
            }

            /* Keywords: LUT_3D_SIZE N, DOMAIN_MIN, DOMAIN_MAX */
            if (lut_to_upper(p[0]) == 'L' && lut_to_upper(p[1]) == 'U' && lut_to_upper(p[2]) == 'T') {
                while (*p && *p != ' ' && *p != '\t') p++;
                while (*p == ' ' || *p == '\t') p++;
                uint32_t sz = 0u;
                while (*p >= '0' && *p <= '9') { sz = sz * 10u + (uint32_t)(*p - '0'); p++; }
                if (sz >= 2u && sz <= 65u) src_grid = sz;
            } else if (lut_to_upper(p[0]) == 'D' && lut_to_upper(p[1]) == 'O' &&
                       lut_to_upper(p[6]) == '_') {
                int is_max = (lut_to_upper(p[7]) == 'M' && lut_to_upper(p[8]) == 'A');
                while (*p && *p != ' ' && *p != '\t') p++;
                int32_t v0, v1, v2;
                int ok0 = 0, ok1 = 0, ok2 = 0;
                p = lut_parse_q15(p, &v0, &ok0);
                p = lut_parse_q15(p, &v1, &ok1);
                p = lut_parse_q15(p, &v2, &ok2);
                if (ok0 && ok1 && ok2) {
                    int32_t *dst_d = is_max ? dom_max : dom_min;
                    dst_d[0] = v0; dst_d[1] = v1; dst_d[2] = v2;
                }
            }
        }
        if (parse_err != 0) break;
    }
    /* Handle trailing line without final '\n' */
    if (parse_err == 0 && llen > 0u && rgb_cube && got_nodes < total_nodes) {
        line[llen] = '\0';
        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if ((*p >= '0' && *p <= '9') || *p == '-' || *p == '+' || *p == '.') {
            int32_t v0, v1, v2;
            int ok0 = 0, ok1 = 0, ok2 = 0;
            p = lut_parse_q15(p, &v0, &ok0);
            p = lut_parse_q15(p, &v1, &ok1);
            p = lut_parse_q15(p, &v2, &ok2);
            if (ok0 && ok1 && ok2) {
                if (ent->fmt == S1_LUT_FMT_VLT) {
                    v0 = ((v0 >> 12) * 32768 + 2047) / 4095;
                    v1 = ((v1 >> 12) * 32768 + 2047) / 4095;
                    v2 = ((v2 >> 12) * 32768 + 2047) / 4095;
                }
                if (v0 < 0) v0 = 0; else if (v0 > 32768) v0 = 32768;
                if (v1 < 0) v1 = 0; else if (v1 > 32768) v1 = 32768;
                if (v2 < 0) v2 = 0; else if (v2 > 32768) v2 = 32768;
                rgb_cube[got_nodes * 3u + 0u] = (uint16_t)v0;
                rgb_cube[got_nodes * 3u + 1u] = (uint16_t)v1;
                rgb_cube[got_nodes * 3u + 2u] = (uint16_t)v2;
                got_nodes++;
            }
        }
    }
    api->vfs_close64(sc->hnd);

    if (parse_err != 0 || !rgb_cube || got_nodes != total_nodes) {
        if (rgb_cube) api->heap_free(rgb_cube);
        return (parse_err != 0) ? parse_err : -2;
    }

    if (on_prog) on_prog(40u, prog_ctx);

    /* Bake RGB Q15 cube -> Direct-YCbCr (17^3 if src_grid <= 17 else 33^3, 3-core SMP!) */
    uint32_t target_grid = (src_grid >= 33u) ? 33u : 17u;
    S1LutBakeCubeJob cjob;
    cjob.api         = api;
    cjob.rgb_cube    = rgb_cube;
    cjob.out_ycbcr   = out_ycbcr;
    cjob.src_grid    = src_grid;
    cjob.target_grid = target_grid;
    cjob.sh          = (target_grid == 33u) ? 3u : 4u;
    cjob.dom_min[0]  = dom_min[0];
    cjob.dom_min[1]  = dom_min[1];
    cjob.dom_min[2]  = dom_min[2];
    cjob.span[0]     = (dom_max[0] > dom_min[0]) ? (dom_max[0] - dom_min[0]) : 32768;
    cjob.span[1]     = (dom_max[1] > dom_min[1]) ? (dom_max[1] - dom_min[1]) : 32768;
    cjob.span[2]     = (dom_max[2] > dom_min[2]) ? (dom_max[2] - dom_min[2]) : 32768;

    s1_smp_pool_run(smp, api, target_grid, 3u, 17u, lut_bake_cube_worker, &cjob);
    api->heap_free(rgb_cube);

    if (on_prog) on_prog(85u, prog_ctx);

    sc->cmeta.src_grid = src_grid;
    if (lut_save_s1l_cache(api, ent->drv, sc->cname, ent->title, ent->style,
                           &sc->cmeta, out_ycbcr, target_grid, tmp_beef9, io_buf, io_cap) != 0)
        return LUT_ERR_CACHE_WR;
    if (on_prog) on_prog(100u, prog_ctx);
    *out_grid = target_grid;
    if (out_rebaked) *out_rebaked = 1u;
    return 0;
}

static inline int lut_load_entry(const S1SdkApi *api, const S1LutCatalogEntry *ent,
                                 uint8_t io_buf[S1_LUT_IO_CHUNK],
                                 uint16_t tmp_beef9[S1L_BEEF9_WORDS],
                                 uint32_t *out_ycbcr, uint32_t *out_grid,
                                 uint8_t *out_rebaked, int allow_bake) {
    return lut_load_entry_ex(api, ent, io_buf, S1_LUT_IO_CHUNK, tmp_beef9,
                             out_ycbcr, out_grid, out_rebaked, allow_bake, 0, 0, 0);
}

#endif /* S1_LUT_PARSER_H */
