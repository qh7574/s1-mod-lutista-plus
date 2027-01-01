/* Lutista+ (DC-S1 V2.40) Film Simulation Expansion Pack Loader (.S1F Binary Packs & .INI + .S1L).
 *
 * Scans <A|B>:\LUTISTA\FILM\ (auto 8.3 directory scan + optional LIST.TXT manifest):
 *   1. Binary Film Pack (*.S1F, magic "S1F1"):
 *      - Single clean file containing 1..N film stocks, each with structured S1OpticsParams
 *        (Glow/Halation + spektrafilm 9-point grain_luma[9]) + embedded 9^3 0xBEEF + 17^3/33^3 LUT!
 *      - Zero-wait instant loading, CRC32-verified.
 *   2. Open Text Recipe (*.INI):
 *      - Human-editable INI sections ([Film Name]) specifying lut=<file.S1L>, style, strength,
 *        glow, grain, and optional 9-point grain_luma curve.
 *      - References sibling .S1L LUTs in the same <DRV>:\LUTISTA\FILM\ directory.
 *
 * Pure integer, zero-FPU, zero-libc, stack <= 384 B.
 */
#ifndef S1_LUT_FILM_H
#define S1_LUT_FILM_H

#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_style_abi.h"
#include "lut_math.h"
#include "lut_optics.h"

#define S1F_MAGIC             0x31463153u /* "S1F1" */
#define S1F_VERSION           1u
#define LUT_MAX_FILMS         64u

typedef struct __attribute__((packed)) S1FilmPackHeader {
    uint32_t magic;       /* S1F_MAGIC ("S1F1") */
    uint16_t version;     /* 1 */
    uint16_t film_count;  /* 1..64 */
    uint32_t flags;       /* Reserved (0) */
    uint32_t rec_crc32;   /* IEEE CRC32 over film_count * sizeof(S1FilmRecord) */
    char     pack_title[24];
    uint8_t  reserved[24];
} S1FilmPackHeader;

typedef struct __attribute__((packed)) S1FilmRecord {
    char           title[24];     /* UTF-8 display name */
    uint8_t        style_id;      /* S1StyleId */
    uint8_t        strength;      /* 0..100 */
    uint8_t        ycbcr_grid;    /* 17 or 33 */
    uint8_t        flags;         /* bit 0: has LUT; bit 1: has optics */
    S1OpticsParams optics;        /* 20 B: glow + spektrafilm 9-point grain */
    uint32_t       beef9_off;     /* Byte offset of 9^3 0xBEEF (2944 B) inside .S1F */
    uint32_t       ycbcr_off;     /* Byte offset of 17^3 or 33^3 Direct-YCbCr inside .S1F */
    uint32_t       ycbcr_bytes;   /* 19652 (17^3) or 143748 (33^3) */
    uint32_t       data_crc32;    /* IEEE CRC32 over beef9 + ycbcr */
    uint8_t        reserved[32];
} S1FilmRecord;

_Static_assert(sizeof(S1FilmPackHeader) == 64u, "S1FilmPackHeader must be 64 B");
_Static_assert(sizeof(S1FilmRecord)     == 96u, "S1FilmRecord must be 96 B");

enum {
    S1_FILM_SRC_S1L = 0u, /* .INI recipe referencing a sibling .S1L file */
    S1_FILM_SRC_S1F = 1u, /* Embedded inside a .S1F binary film pack */
};

typedef struct S1FilmEntry {
    char           title[24];
    char           path[64];      /* Full camera path (<DRV>:\LUTISTA\FILM\<file>) */
    uint8_t        src_kind;      /* S1_FILM_SRC_S1L or S1_FILM_SRC_S1F */
    uint8_t        style_id;
    uint8_t        strength;
    uint8_t        ycbcr_grid;
    S1OpticsParams optics;
    uint32_t       beef9_off;
    uint32_t       ycbcr_off;
    uint32_t       ycbcr_bytes;
    uint32_t       data_crc32;
} S1FilmEntry;

static uint32_t film_crc32_upd(uint32_t crc, const uint8_t *buf, uint32_t len) {
    for (uint32_t i = 0u; i < len; ++i) {
        crc ^= buf[i];
        for (uint32_t b = 0u; b < 8u; ++b)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}

static char film_up(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

static int film_ends_with_ci(const char *s, const char *suf) {
    uint32_t sl = 0u, fl = 0u;
    while (s[sl]) sl++;
    while (suf[fl]) fl++;
    if (sl < fl) return 0;
    for (uint32_t i = 0u; i < fl; ++i)
        if (film_up(s[sl - fl + i]) != film_up(suf[i])) return 0;
    return 1;
}

static int film_streq_ci(const char *a, const char *b) {
    uint32_t i = 0u;
    while (a[i] && b[i]) {
        if (film_up(a[i]) != film_up(b[i])) return 0;
        i++;
    }
    return a[i] == b[i];
}

static void film_str_copy(char *dst, uint32_t cap, const char *src) {
    uint32_t i = 0u;
    if (src) {
        while (src[i] && i + 1u < cap) { dst[i] = src[i]; i++; }
    }
    if (cap) dst[i] = '\0';
}

static void film_build_path(char *dst, uint32_t cap, char drv, const char *fname) {
    uint32_t p = 0u;
    if (cap < 16u) { if (cap) dst[0] = '\0'; return; }
    dst[p++] = drv; dst[p++] = ':'; dst[p++] = '\\';
    const char *sub = "LUTISTA\\FILM\\";
    while (*sub && p + 1u < cap) dst[p++] = *sub++;
    if (fname) {
        while (*fname && p + 1u < cap) dst[p++] = *fname++;
    }
    dst[p] = '\0';
}

static int32_t film_read_exact(const S1SdkApi *api, void *h, uint8_t *io, uint32_t io_cap,
                               uint8_t *dst, uint32_t len) {
    uint32_t done = 0u;
    while (done < len) {
        uint32_t ch = len - done;
        if (ch > io_cap) ch = io_cap;
        if (api->dcache_clean_inv) api->dcache_clean_inv((uint32_t)(uintptr_t)io, ch);
        int32_t n = api->vfs_read64(h, io, ch);
        if (api->dcache_clean_inv) api->dcache_clean_inv((uint32_t)(uintptr_t)io, ch);
        if (n <= 0) return -1;
        if (dst) {
            for (uint32_t i = 0u; i < (uint32_t)n; ++i) dst[done + i] = io[i];
        }
        done += (uint32_t)n;
        if ((uint32_t)n < ch) break;
    }
    return (done == len) ? 0 : -1;
}

/* Parse a .S1F binary film pack header & record table and append entries to catalog[]. */
static void film_parse_s1f(const S1SdkApi *api, const char *full_path,
                           uint8_t *io, uint32_t io_cap,
                           S1FilmEntry *cat, uint32_t *cat_cnt) {
    if (!api || !api->vfs_open64 || !cat || !cat_cnt || *cat_cnt >= LUT_MAX_FILMS) return;
    uint32_t h[8];
    if (api->vfs_open64(h, full_path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0)
        return;

    S1FilmPackHeader hdr;
    if (film_read_exact(api, h, io, io_cap, (uint8_t *)&hdr, (uint32_t)sizeof(hdr)) != 0 ||
        hdr.magic != S1F_MAGIC || hdr.version != S1F_VERSION ||
        hdr.film_count == 0u || hdr.film_count > LUT_MAX_FILMS) {
        api->vfs_close64(h);
        return;
    }

    uint32_t rec_cnt = hdr.film_count;
    uint32_t crc = 0xFFFFFFFFu;
    uint32_t added_start = *cat_cnt;

    for (uint32_t i = 0u; i < rec_cnt; ++i) {
        S1FilmRecord rec;
        if (film_read_exact(api, h, io, io_cap, (uint8_t *)&rec, (uint32_t)sizeof(rec)) != 0) {
            *cat_cnt = added_start;
            api->vfs_close64(h);
            return;
        }
        crc = film_crc32_upd(crc, (const uint8_t *)&rec, (uint32_t)sizeof(rec));

        if (*cat_cnt >= LUT_MAX_FILMS) continue;
        if (rec.ycbcr_grid != 17u && rec.ycbcr_grid != 33u && rec.ycbcr_grid != 0u) continue;
        /* Avoid duplicate entries if listed in both LIST.TXT and fs_dir_list */
        const char *rt = rec.title[0] ? rec.title : "Film";
        int dup = 0;
        for (uint32_t k = 0u; k < *cat_cnt; ++k) {
            if (cat[k].style_id == rec.style_id && film_streq_ci(cat[k].path, full_path) &&
                film_streq_ci(cat[k].title, rt)) {
                dup = 1;
                break;
            }
        }
        if (dup) continue;
        S1FilmEntry *e = &cat[*cat_cnt];
        film_str_copy(e->title, sizeof(e->title), rt);
        film_str_copy(e->path, sizeof(e->path), full_path);
        e->src_kind    = S1_FILM_SRC_S1F;
        e->style_id    = rec.style_id;
        e->strength    = (rec.strength > 100u) ? 100u : rec.strength;
        e->ycbcr_grid  = rec.ycbcr_grid;
        e->optics      = rec.optics;
        s1_optics_clamp(&e->optics);
        e->beef9_off   = rec.beef9_off;
        e->ycbcr_off   = rec.ycbcr_off;
        e->ycbcr_bytes = rec.ycbcr_bytes;
        e->data_crc32  = rec.data_crc32;
        (*cat_cnt)++;
    }
    api->vfs_close64(h);

    if ((crc ^ 0xFFFFFFFFu) != hdr.rec_crc32)
        *cat_cnt = added_start; /* Roll back corrupt pack cleanly! */
}

static uint32_t film_parse_u32(const char *s) {
    uint32_t v = 0u;
    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') { v = v * 10u + (uint32_t)(*s - '0'); s++; }
    return v;
}

static uint8_t film_parse_style_tag(const char *v) {
    if (film_streq_ci(v, "VLOG") || film_streq_ci(v, "V-LOG")) return (uint8_t)S1_STYLE_VLOG;
    if (film_streq_ci(v, "STD"))    return (uint8_t)S1_STYLE_STD;
    if (film_streq_ci(v, "VIVD"))   return (uint8_t)S1_STYLE_VIVD;
    if (film_streq_ci(v, "NAT"))    return (uint8_t)S1_STYLE_NAT;
    if (film_streq_ci(v, "FLAT"))   return (uint8_t)S1_STYLE_FLAT;
    if (film_streq_ci(v, "LAND"))   return (uint8_t)S1_STYLE_LAND;
    if (film_streq_ci(v, "PORT"))   return (uint8_t)S1_STYLE_PORT;
    if (film_streq_ci(v, "MONO"))   return (uint8_t)S1_STYLE_MONO;
    if (film_streq_ci(v, "LMONO"))  return (uint8_t)S1_STYLE_LMONO;
    if (film_streq_ci(v, "LMONOD")) return (uint8_t)S1_STYLE_LMONOD;
    if (film_streq_ci(v, "CNED") || film_streq_ci(v, "CNED2")) return (uint8_t)S1_STYLE_CNED;
    if (film_streq_ci(v, "CNEV") || film_streq_ci(v, "CNEV2")) return (uint8_t)S1_STYLE_CNEV;
    if (film_streq_ci(v, "709L") || film_streq_ci(v, "LIKE709")) return (uint8_t)S1_STYLE_709L;
    if (film_streq_ci(v, "HLG")  || film_streq_ci(v, "2100HLG")) return (uint8_t)S1_STYLE_HLG;
    if (film_streq_ci(v, "CLASN"))  return (uint8_t)S1_STYLE_CLASN;
    return (uint8_t)S1_STYLE_UNSET;
}

static void film_parse_ini_kv(S1FilmEntry *cur, char drv, const char *k, const char *v) {
    if (film_streq_ci(k, "lut")) {
        film_build_path(cur->path, sizeof(cur->path), drv, v);
    } else if (film_streq_ci(k, "style")) {
        cur->style_id = film_parse_style_tag(v);
    } else if (film_streq_ci(k, "strength")) {
        uint32_t s = film_parse_u32(v);
        cur->strength = (uint8_t)(s > 100u ? 100u : s);
    } else if (film_streq_ci(k, "glow")) {
        if (film_streq_ci(v, "mist") || film_streq_ci(v, "1"))          cur->optics.glow_mode = OPT_GLOW_MIST;
        else if (film_streq_ci(v, "halation") || film_streq_ci(v, "2")) cur->optics.glow_mode = OPT_GLOW_HALATION;
        else if (film_streq_ci(v, "both") || film_streq_ci(v, "3"))     cur->optics.glow_mode = OPT_GLOW_BOTH;
        else                                                            cur->optics.glow_mode = OPT_GLOW_OFF;
    } else if (film_streq_ci(k, "glow_str")) {
        uint32_t s = film_parse_u32(v);
        cur->optics.glow_str = (uint8_t)(s > 100u ? 100u : s);
    } else if (film_streq_ci(k, "glow_rad")) {
        if (film_streq_ci(v, "small") || film_streq_ci(v, "0"))      cur->optics.glow_rad = OPT_RAD_SMALL;
        else if (film_streq_ci(v, "large") || film_streq_ci(v, "2")) cur->optics.glow_rad = OPT_RAD_LARGE;
        else                                                         cur->optics.glow_rad = OPT_RAD_MED;
    } else if (film_streq_ci(k, "glow_thr")) {
        uint32_t s = film_parse_u32(v);
        cur->optics.glow_thr = (uint8_t)(s > 100u ? 100u : s);
    } else if (film_streq_ci(k, "glow_tint")) {
        cur->optics.glow_no_tint = (film_parse_u32(v) == 0u && !film_streq_ci(v, "on")) ? 1u : 0u;
    } else if (film_streq_ci(k, "grain")) {
        if (film_streq_ci(v, "fine") || film_streq_ci(v, "1"))        cur->optics.grain_mode = OPT_GRAIN_FINE;
        else if (film_streq_ci(v, "med") || film_streq_ci(v, "2"))    cur->optics.grain_mode = OPT_GRAIN_MED;
        else if (film_streq_ci(v, "coarse") || film_streq_ci(v, "3")) cur->optics.grain_mode = OPT_GRAIN_COARSE;
        else                                                          cur->optics.grain_mode = OPT_GRAIN_OFF;
    } else if (film_streq_ci(k, "grain_str")) {
        uint32_t s = film_parse_u32(v);
        cur->optics.grain_str = (uint8_t)(s > 100u ? 100u : s);
    } else if (film_streq_ci(k, "grain_profile")) {
        if (film_streq_ci(v, "slide") || film_streq_ci(v, "1"))     cur->optics.grain_profile = OPT_GPROF_SLIDE;
        else if (film_streq_ci(v, "push") || film_streq_ci(v, "bw") || film_streq_ci(v, "2"))
                                                                     cur->optics.grain_profile = OPT_GPROF_PUSH;
        else                                                         cur->optics.grain_profile = OPT_GPROF_NEG;
    } else if (film_streq_ci(k, "grain_chroma")) {
        cur->optics.grain_chroma = (film_parse_u32(v) != 0u || film_streq_ci(v, "on")) ? 1u : 0u;
    } else if (film_streq_ci(k, "grain_luma")) {
        /* 9 comma-separated integers 0..255 */
        const char *p = v;
        uint32_t idx = 0u;
        while (*p && idx < 9u) {
            uint32_t val = film_parse_u32(p);
            cur->optics.grain_luma[idx++] = (uint8_t)(val > 255u ? 255u : val);
            while (*p && *p != ',') p++;
            if (*p == ',') p++;
        }
        if (idx == 9u) cur->optics.grain_profile = OPT_GPROF_CUSTOM;
    }
}

/* Parse an open human-editable .INI film recipe file (up to 16 KiB) referencing sibling .S1L LUTs. */
static void film_parse_ini(const S1SdkApi *api, char drv, const char *full_path,
                           uint8_t *txt_buf, uint32_t txt_cap, uint8_t *io, uint32_t io_cap,
                           S1FilmEntry *cat, uint32_t *cat_cnt) {
    if (!api || !api->vfs_open64 || !txt_buf || txt_cap < 256u) return;
    uint32_t h[8];
    if (api->vfs_open64(h, full_path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0)
        return;

    uint32_t total = 0u;
    while (total + 1u < txt_cap) {
        uint32_t ch = (txt_cap - 1u) - total;
        if (ch > io_cap) ch = io_cap;
        if (api->dcache_clean_inv) api->dcache_clean_inv((uint32_t)(uintptr_t)io, ch);
        int32_t n = api->vfs_read64(h, io, ch);
        if (api->dcache_clean_inv) api->dcache_clean_inv((uint32_t)(uintptr_t)io, ch);
        if (n <= 0) break;
        for (uint32_t i = 0u; i < (uint32_t)n; ++i) txt_buf[total + i] = io[i];
        total += (uint32_t)n;
        if ((uint32_t)n < ch) break;
    }
    api->vfs_close64(h);
    txt_buf[total] = '\0';

    uint32_t i = 0u;
    if (total >= 3u && txt_buf[0] == 0xEFu && txt_buf[1] == 0xBBu && txt_buf[2] == 0xBFu) i = 3u;

    S1FilmEntry *cur = 0;
    while (i < total) {
        while (i < total && (txt_buf[i] == ' ' || txt_buf[i] == '\t' ||
                             txt_buf[i] == '\r' || txt_buf[i] == '\n')) i++;
        if (i >= total) break;
        uint32_t ls = i;
        while (i < total && txt_buf[i] != '\r' && txt_buf[i] != '\n') i++;
        uint32_t le = i;
        while (le > ls && (txt_buf[le - 1u] == ' ' || txt_buf[le - 1u] == '\t')) le--;
        if (ls >= le || txt_buf[ls] == '#' || txt_buf[ls] == ';') continue;

        if (txt_buf[ls] == '[') {
            uint32_t rb = ls + 1u;
            while (rb < le && txt_buf[rb] != ']') rb++;
            if (rb > ls + 1u && *cat_cnt < LUT_MAX_FILMS) {
                char tbuf[24];
                uint32_t tl = rb - (ls + 1u);
                if (tl >= sizeof(tbuf)) tl = sizeof(tbuf) - 1u;
                for (uint32_t k = 0u; k < tl; ++k) tbuf[k] = (char)txt_buf[ls + 1u + k];
                tbuf[tl] = '\0';
                int dup = 0;
                for (uint32_t k = 0u; k < *cat_cnt; ++k) {
                    if (cat[k].src_kind == S1_FILM_SRC_S1L && film_streq_ci(cat[k].title, tbuf)) {
                        dup = 1;
                        break;
                    }
                }
                if (dup) {
                    cur = 0;
                } else {
                    cur = &cat[(*cat_cnt)++];
                    for (uint32_t z = 0u; z < sizeof(*cur); ++z) ((uint8_t *)cur)[z] = 0u;
                    film_str_copy(cur->title, sizeof(cur->title), tbuf);
                    cur->src_kind = S1_FILM_SRC_S1L;
                    cur->style_id = (uint8_t)S1_STYLE_UNSET;
                    cur->strength = 100u;
                    s1_optics_set_defaults(&cur->optics);
                }
            } else {
                cur = 0;
            }
            continue;
        }
        if (!cur) continue;

        /* Strip inline # or ; comments */
        for (uint32_t c = ls; c < le; ++c) {
            if (txt_buf[c] == '#' || txt_buf[c] == ';') { le = c; break; }
        }
        while (le > ls && (txt_buf[le - 1u] == ' ' || txt_buf[le - 1u] == '\t')) le--;

        uint32_t eq = ls;
        while (eq < le && txt_buf[eq] != '=') eq++;
        if (eq >= le) continue;

        uint32_t ke = eq;
        while (ke > ls && (txt_buf[ke - 1u] == ' ' || txt_buf[ke - 1u] == '\t')) ke--;
        uint32_t vs = eq + 1u;
        while (vs < le && (txt_buf[vs] == ' ' || txt_buf[vs] == '\t')) vs++;

        char kbuf[24], vbuf[64];
        uint32_t kl = ke - ls; if (kl >= sizeof(kbuf)) kl = sizeof(kbuf) - 1u;
        for (uint32_t k = 0u; k < kl; ++k) kbuf[k] = (char)txt_buf[ls + k];
        kbuf[kl] = '\0';
        uint32_t vl = le - vs; if (vl >= sizeof(vbuf)) vl = sizeof(vbuf) - 1u;
        for (uint32_t k = 0u; k < vl; ++k) vbuf[k] = (char)txt_buf[vs + k];
        vbuf[vl] = '\0';
        film_parse_ini_kv(cur, drv, kbuf, vbuf);
    }
}

typedef struct FilmScanCtx {
    const S1SdkApi *api;
    char            drv;
    uint8_t        *txt_buf;
    uint32_t        txt_cap;
    uint8_t        *io;
    uint32_t        io_cap;
    S1FilmEntry    *cat;
    uint32_t       *cat_cnt;
} FilmScanCtx;

static int film_dir_cb(const S1DirEntry *ent, void *ctx) {
    FilmScanCtx *sc = (FilmScanCtx *)ctx;
    if (!ent || !ent->name[0]) return 1;
    if ((ent->attr & (S1_FS_ATTR_DIR | S1_FS_ATTR_HIDDEN | S1_FS_ATTR_SYSTEM)) != 0u) return 1;
    if (ent->name[0] == '.') return 1;
    if (*sc->cat_cnt >= LUT_MAX_FILMS) return 0;
    char fp[64];
    film_build_path(fp, sizeof(fp), sc->drv, ent->name);
    if (film_ends_with_ci(ent->name, ".S1F")) {
        film_parse_s1f(sc->api, fp, sc->io, sc->io_cap, sc->cat, sc->cat_cnt);
    } else if (film_ends_with_ci(ent->name, ".INI")) {
        film_parse_ini(sc->api, sc->drv, fp, sc->txt_buf, sc->txt_cap, sc->io, sc->io_cap, sc->cat, sc->cat_cnt);
    }
    return (*sc->cat_cnt < LUT_MAX_FILMS) ? 1 : 0;
}

/* Optional manifest (<DRV>:\LUTISTA\FILM\LIST.TXT) for long .S1F/.INI names on exFAT cards */
static void film_scan_manifest(const S1SdkApi *api, char drv,
                               uint8_t *txt_buf, uint32_t txt_cap,
                               uint8_t *io, uint32_t io_cap,
                               S1FilmEntry *cat, uint32_t *cat_cnt) {
    if (!api || !api->vfs_open64 || !txt_buf || txt_cap < 512u || *cat_cnt >= LUT_MAX_FILMS) return;
    char mpath[40];
    film_build_path(mpath, sizeof(mpath), drv, "LIST.TXT");
    uint32_t h[8];
    if (api->vfs_open64(h, mpath, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0)
        return;
    /* Read LIST.TXT into tail half of txt_buf so film_parse_ini() can safely use front half! */
    uint32_t half = txt_cap >> 1;
    uint8_t *mbuf = txt_buf + half;
    uint32_t total = 0u;
    while (total + 1u < half) {
        uint32_t ch = (half - 1u) - total;
        if (ch > io_cap) ch = io_cap;
        if (api->dcache_clean_inv) api->dcache_clean_inv((uint32_t)(uintptr_t)io, ch);
        int32_t n = api->vfs_read64(h, io, ch);
        if (api->dcache_clean_inv) api->dcache_clean_inv((uint32_t)(uintptr_t)io, ch);
        if (n <= 0) break;
        for (uint32_t i = 0u; i < (uint32_t)n; ++i) mbuf[total + i] = io[i];
        total += (uint32_t)n;
        if ((uint32_t)n < ch) break;
    }
    api->vfs_close64(h);
    mbuf[total] = '\0';

    uint32_t i = 0u;
    if (total >= 3u && mbuf[0] == 0xEFu && mbuf[1] == 0xBBu && mbuf[2] == 0xBFu) i = 3u;
    while (i < total && *cat_cnt < LUT_MAX_FILMS) {
        while (i < total && (mbuf[i] == ' ' || mbuf[i] == '\t' || mbuf[i] == '\r' || mbuf[i] == '\n')) i++;
        uint32_t ls = i;
        while (i < total && mbuf[i] != '\r' && mbuf[i] != '\n') i++;
        uint32_t le = i;
        while (le > ls && (mbuf[le - 1u] == ' ' || mbuf[le - 1u] == '\t')) le--;
        if (ls >= le || mbuf[ls] == '#' || mbuf[ls] == ';') continue;
        char fn[40], fp[64];
        uint32_t fl = le - ls;
        if (fl >= sizeof(fn)) fl = sizeof(fn) - 1u;
        for (uint32_t k = 0u; k < fl; ++k) fn[k] = (char)mbuf[ls + k];
        fn[fl] = '\0';
        film_build_path(fp, sizeof(fp), drv, fn);
        if (film_ends_with_ci(fn, ".S1F")) {
            film_parse_s1f(api, fp, io, io_cap, cat, cat_cnt);
        } else if (film_ends_with_ci(fn, ".INI")) {
            film_parse_ini(api, drv, fp, txt_buf, half, io, io_cap, cat, cat_cnt);
        }
    }
}

/* Scan A:\LUTISTA\FILM and B:\LUTISTA\FILM for both .S1F binary packs and .INI recipes. */
static uint32_t s1_film_scan_all(const S1SdkApi *api, uint8_t *txt_buf, uint32_t txt_cap,
                                 uint8_t *io, uint32_t io_cap, S1FilmEntry *cat) {
    uint32_t cnt = 0u;
    if (!api || !cat) return 0u;
    static const char k_drvs[2] = { 'A', 'B' };
    for (uint32_t d = 0u; d < 2u && cnt < LUT_MAX_FILMS; ++d) {
        film_scan_manifest(api, k_drvs[d], txt_buf, txt_cap, io, io_cap, cat, &cnt);
        if (api->fs_dir_list && cnt < LUT_MAX_FILMS) {
            char dir[20];
            dir[0] = k_drvs[d]; dir[1] = ':'; dir[2] = '\\';
            const char *sub = "LUTISTA\\FILM";
            uint32_t p = 3u;
            while (*sub) dir[p++] = *sub++;
            dir[p] = '\0';

            FilmScanCtx sc = { api, k_drvs[d], txt_buf, txt_cap, io, io_cap, cat, &cnt };
            (void)api->fs_dir_list(dir, film_dir_cb, &sc);
        }
    }
    return cnt;
}

/* Load a Film entry's embedded .S1F LUT (or sibling .S1L LUT) into out_beef9 + out_ycbcr.
 * Returns 0 on success (out_grid = 17 or 33, or 0 if optics-only recipe without LUT), <0 on error. */
static int s1_film_load_lut(const S1SdkApi *api, const S1FilmEntry *e,
                            uint8_t *io, uint32_t io_cap,
                            uint16_t *out_beef9, uint32_t *out_ycbcr, uint32_t *out_grid) {
    if (!api || !e || !out_grid) return -1;
    *out_grid = 0u;
    if (e->path[0] == '\0') return 0; /* Pure optics recipe (no LUT) */

    uint32_t h[8];
    if (api->vfs_open64(h, e->path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0)
        return -2;

    if (e->src_kind == S1_FILM_SRC_S1F) {
        if (e->ycbcr_grid != 17u && e->ycbcr_grid != 33u) {
            api->vfs_close64(h);
            return 0; /* Pure optics entry inside .S1F */
        }
        uint32_t want_bytes = (e->ycbcr_grid == 33u) ? (S1L_YCBCR33_NODES * 4u) : (S1L_YCBCR17_NODES * 4u);
        if (e->ycbcr_bytes != want_bytes || !api->vfs_seek64) {
            api->vfs_close64(h);
            return -3;
        }
        if (api->vfs_seek64(h, (int64_t)e->beef9_off, 0u) < 0 ||
            film_read_exact(api, h, io, io_cap, (uint8_t *)out_beef9, S1L_BEEF9_BYTES) != 0) {
            api->vfs_close64(h);
            return -4;
        }
        if (api->vfs_seek64(h, (int64_t)e->ycbcr_off, 0u) < 0 ||
            film_read_exact(api, h, io, io_cap, (uint8_t *)out_ycbcr, want_bytes) != 0) {
            api->vfs_close64(h);
            return -5;
        }
        api->vfs_close64(h);
        uint32_t crc = film_crc32_upd(0xFFFFFFFFu, (const uint8_t *)out_beef9, S1L_BEEF9_BYTES);
        crc = film_crc32_upd(crc, (const uint8_t *)out_ycbcr, want_bytes) ^ 0xFFFFFFFFu;
        if (crc != e->data_crc32) return -6;
        *out_grid = e->ycbcr_grid;
        return 0;
    }

    /* S1_FILM_SRC_S1L: standard S1L1 binary file */
    S1LHeader hdr;
    if (film_read_exact(api, h, io, io_cap, (uint8_t *)&hdr, (uint32_t)sizeof(hdr)) != 0 ||
        hdr.magic != S1L_MAGIC || hdr.version != S1L_VERSION) {
        api->vfs_close64(h);
        return -3;
    }
    uint32_t grid = (hdr.flags & S1L_FLAG_YCBCR33) ? 33u : ((hdr.flags & S1L_FLAG_YCBCR17) ? 17u : 0u);
    if (grid == 0u) { api->vfs_close64(h); return -3; }
    uint32_t want_bytes = (grid == 33u) ? (S1L_YCBCR33_NODES * 4u) : (S1L_YCBCR17_NODES * 4u);
    if (film_read_exact(api, h, io, io_cap, (uint8_t *)out_beef9, S1L_BEEF9_BYTES) != 0 ||
        film_read_exact(api, h, io, io_cap, (uint8_t *)out_ycbcr, want_bytes) != 0) {
        api->vfs_close64(h);
        return -4;
    }
    api->vfs_close64(h);
    uint32_t crc = film_crc32_upd(0xFFFFFFFFu, (const uint8_t *)out_beef9, S1L_BEEF9_BYTES);
    crc = film_crc32_upd(crc, (const uint8_t *)out_ycbcr, want_bytes) ^ 0xFFFFFFFFu;
    if (crc != hdr.crc32) return -6;
    *out_grid = grid;
    return 0;
}

#endif /* S1_LUT_FILM_H */
