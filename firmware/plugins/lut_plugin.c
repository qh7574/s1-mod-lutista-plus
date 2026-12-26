/* Lutista+ (DC-S1 V2.40) Dual-LUT Real-Time Preview & SOOC Photo Plugin (LUT.S1P).
 *
 * Implements the locked 3-layer architecture:
 *   Layer 1: Card Catalog (A:\LUT\ + B:\LUT\, .S1L / .CUBE / .VLT + CACHE\*.S1L)
 *   Layer 2: Dual-LUT High-Precision Q8 Memory Pre-Composition (LUT1 -> LUT2)
 *            feeding single-table 9^3 AVIO Hardware Live View (60 fps, 0 CPU)
 *            and single-table 17^3/33^3 Direct-YCbCr SOOC JPEG baking
 *   Layer 3: Free LUT Mode + Initially-Empty Preset Groups (pure-ASCII naming)
 *            + Unidirectional Photo Style Auto-Linkage (reverts to STD on OFF/Unset)
 *
 * Zero NAND reflash required. Heavy tables allocated from Core s1_heap (PB3 3.06 MiB).
 */
#include <stdint.h>
#include <stddef.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"
#include "lut_math.h"
#include "lut_lv_avio.h"
#include "lut_smp_pool.h"
#include "lut_parser.h"
#include "lut_bake.h"

#ifndef S1_HOST_TEST
void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
    return dst;
}
void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    while (n--) *d++ = (uint8_t)c;
    return dst;
}
#endif

#define LUT_MAX_CATALOG    128u
#define LUT_MAX_PRESETS    16u
#define LUT_PRESET_MAGIC   0x504C3153u /* "S1LP" */

enum {
    LUT_WORK_FREE   = 0,
    LUT_WORK_PRESET = 1,
};

typedef struct S1LutPreset {
    uint32_t magic;
    char     name[16];  /* Pure ASCII English (1..15 chars + NUL) */
    char     lut1[64];  /* Filename in <DRV>:\LUT\ ("" = OFF) */
    char     lut2[64];  /* Filename in <DRV>:\LUT\ ("" = OFF) */
    uint8_t  str1;      /* 0..100 */
    uint8_t  str2;      /* 0..100 */
    uint8_t  style;     /* S1StyleId */
    uint8_t  flags;
} S1LutPreset;

/* Heap-allocated heavy buffers (~495 KiB in PB3 tail RAM, 0 bloat in 64 KiB slot) */
typedef struct S1LutHeapMem {
    uint32_t          lut1_raw[S1L_YCBCR33_NODES];
    uint32_t          lut2_raw[S1L_YCBCR33_NODES];
    uint32_t          comp_ycbcr[S1L_YCBCR33_NODES];
    uint32_t          comp_ycbcr17[S1L_YCBCR17_NODES]; /* Simultaneous 17^3 sub-grid for 17^3 Fast & preview fast path */
    uint8_t           y17_hot[S1L_YCBCR17_NODES]       __attribute__((aligned(64)));
    S1BakeBounce      bounce[3]                        __attribute__((aligned(64))); /* 3x3 KiB Cached L1 burst tiles */
    S1BakeBounce      bounce_tiny                      __attribute__((aligned(64))); /* 1x3 KiB dedicated CH1 tiny-thumb tile */
    uint32_t          smp_stk[2][2048]                 __attribute__((aligned(64))); /* 2x8 KiB shared SMP & Batch stacks */
    S1LutCatalogEntry catalog[LUT_MAX_CATALOG];
} S1LutHeapMem;

/* --- Persistent Plugin State --- */
static const S1SdkApi *s_api = 0;
static S1KvHandle      s_kv  = S1_KV_INVALID_HANDLE;
static S1LutHeapMem   *s_mem = 0;

static uint8_t         s_io_buf[S1_LUT_IO_CHUNK]     __attribute__((aligned(64)));
#ifdef S1_HOST_TEST
static uint8_t         s_host_uncached_io[S1_LUT_BATCH_IO] __attribute__((aligned(64)));
#else
static uint8_t        *s_uncached_io     = 0;
static uint32_t        s_uncached_io_cap = 0u;
static uint8_t         s_uncached_tried  = 0u;
#endif
/* Double-buffered ping-pong 9^3 0xBEEF tables: AVIO DMA reads s_beef_buf[s_beef_idx]
 * while lut_apply_all() composes/caches into s_beef_buf[s_beef_idx ^ 1u] (zero tearing!). */
static uint16_t        s_beef_buf[2][S1L_BEEF9_WORDS] __attribute__((aligned(64)));
static uint8_t         s_beef_idx = 0u;
static volatile uint32_t s_reconfig_busy       = 0u;
static volatile uint32_t s_batch_busy          = 0u;
static volatile uint32_t s_deferred_uitsk_sync = 0u;
static char            s_batch_msg[96];

static S1LvAvioState   s_lv;
static s1_lv_style_fn  s_next_style_gate = 0;
static s1_lv_apply_fn  s_next_lv_apply   = 0;
static s1_lv_hw_push_fn s_next_hw_lut    = 0;
static s1_pb_enter_fn  s_next_pb_enter   = 0;
static S1HookId        s_hid_style_gate  = S1_HOOK_INVALID_ID;
static S1HookId        s_hid_lv_apply    = S1_HOOK_INVALID_ID;
static S1HookId        s_hid_hw_lut      = S1_HOOK_INVALID_ID;
static S1HookId        s_hid_pb_enter    = S1_HOOK_INVALID_ID;
static volatile uint32_t s_pb_cdu_skips  = 0u;
static volatile uint8_t  s_pb_entering   = 0u;

typedef void (*s1_ui_hb_fn)(void);
static s1_ui_hb_fn     s_next_ui_hb      = 0;
static S1HookId        s_hid_ui_hb       = S1_HOOK_INVALID_ID;
static S1SchedId       s_sched_hb_id     = S1_SCHED_INVALID_ID;

/* Zero-blocking debounced Live View switching (coalesces rapid wheel spins & slider drags!) */
#define LUT_SWITCH_DEBOUNCE_MS    70u /* ~5.4 ticks @ 77.16 Hz */
#define LUT_SWITCH_DEBOUNCE_TICKS 6u  /* Fallback heartbeat count if 1ms timer is static */
static uint8_t           s_defer_mode_en  = 0u;
static volatile uint8_t  s_defer_apply    = 0u;
static volatile uint8_t  s_defer_style    = 0u;
static volatile uint8_t  s_defer_hb_ticks = 0u;
static volatile uint32_t s_defer_last_ms  = 0u;

static S1PhotoHandle   s_photo_h         = S1_PHOTO_INVALID_HANDLE;
static S1SmpPool       s_smp             __attribute__((aligned(64)));
static uint32_t        s_baked_shots     = 0u;

static uint32_t        s_cat_cnt       = 0u;
static uint32_t        s_cat_cnt_a     = 0u;
static uint32_t        s_cat_cnt_b     = 0u;
static uint32_t        s_cat_cnt_c     = 0u;
static int32_t         s_scan_rc_a     = 0;
static int32_t         s_scan_rc_b     = 0;
static int32_t         s_scan_rc_c     = 0;
static uint32_t        s_lut1_grid     = 0u; /* 0 = unloaded, 17 or 33 */
static uint32_t        s_lut2_grid     = 0u;
static uint32_t        s_comp_grid     = 17u;
static uint8_t         s_comp_ready    = 0u;
static uint8_t         s_comp_is_mono  = 0u;
static uint8_t         s_beef_ready    = 0u;
static int32_t         s_last_apply_rc = 0;
static char            s_loaded_l1[64];
static char            s_loaded_l2[64];

/* Master & mode controls (all persisted in s_kv) */
static int32_t         s_enabled       = 0; /* Master LUT switch (forces LV + SOOC together) */
static int32_t         s_work_mode     = LUT_WORK_FREE;
static int32_t         s_style_link    = 1; /* Photo Style linkage switch */
static int32_t         s_dither        = 1; /* 4x4 Bayer ordered dithering */
static int32_t         s_bake_prec     = 0; /* 0 = 17^3 Fast (L1-hot, default), 1 = 33^3 Fine (previews still 17^3) */

/* Free LUT mode state (all persisted in s_kv) */
static int32_t         s_free_l1_idx   = 0;   /* 0=OFF, 1..s_cat_cnt */
static int32_t         s_free_str1     = 100; /* 0..100% */
static int32_t         s_free_l2_idx   = 0;   /* 0=OFF, 1..s_cat_cnt */
static int32_t         s_free_str2     = 50;  /* 0..100% */
static int32_t         s_free_style    = (int32_t)S1_STYLE_UNSET;
static char            s_free_l1_name[64];
static char            s_free_l2_name[64];

/* Preset Group mode state (initially EMPTY = 0 presets!) */
static S1LutPreset     s_presets[LUT_MAX_PRESETS];
static int32_t         s_preset_cnt    = 0;
static int32_t         s_preset_idx    = 0; /* 0=OFF (or empty), 1..s_preset_cnt */

/* Mirror variables for Edit-Preset subpage & Float strength sliders */
static int32_t         s_ed_l1_idx     = 0;
static int32_t         s_ed_str1       = 100;
static int32_t         s_ed_l2_idx     = 0;
static int32_t         s_ed_str2       = 50;
static int32_t         s_ed_style      = (int32_t)S1_STYLE_UNSET;
static int32_t         s_flt_str1      = 100;
static int32_t         s_flt_str2      = 50;

static const char *const k_work_mode_opts[2] = {
    "自由 LUT|Free LUT",
    "预设组|Presets"
};

static const char *const k_prec_opts[2] = {
    "17^3 高速|17^3 Fast",
    "33^3 精细|33^3 Fine"
};

/* Forward declarations */
static void sync_ui_visibility(void);
static void lut_apply_all(int allow_style_switch);
static void lut_schedule_apply(int allow_style_switch);
static void lut_flush_deferred(void);
static void lut_save_kv(int do_flush);

/* --- Small string helpers --- */
static uint32_t append_str(char *dst, uint32_t pos, uint32_t cap, const char *s) {
    if (!dst || !s) return pos;
    while (*s && pos + 1u < cap) dst[pos++] = *s++;
    dst[pos] = '\0';
    return pos;
}

static uint32_t append_u32(char *dst, uint32_t pos, uint32_t cap, uint32_t v) {
    char tmp[12];
    uint32_t n = 0u;
    if (v == 0u) tmp[n++] = '0';
    else { while (v > 0u && n < sizeof(tmp)) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; } }
    while (n > 0u && pos + 1u < cap) dst[pos++] = tmp[--n];
    if (cap > 0u) dst[pos] = '\0';
    return pos;
}

static int find_catalog_by_fname(const char *fname) {
    if (!s_mem || !fname || !fname[0]) return 0;
    for (uint32_t i = 0u; i < s_cat_cnt; ++i) {
        if (lut_str_ieq(s_mem->catalog[i].fname, fname))
            return (int)(i + 1u);
    }
    return 0;
}

/* Allocate a persistent 16 KiB Uncached DRAM I/O buffer (Pool 1 @ 0x16100000..0x6FFFFFFF,
 * identical to stock s1_fw_fs_find_first @ 0x0048F49C) so vfs_read64 / vfs_write64 take the
 * Uncached dfs fast path (0x005B76EC: dsb sy) and NEVER trigger 0x0026CC8A (SMP-unsafe
 * full L1+L2 set/way DCCISW with IRQs disabled)! */
static uint8_t *get_dfs_io_buf(uint32_t *out_cap) {
#ifdef S1_HOST_TEST
    if (out_cap) *out_cap = S1_LUT_BATCH_IO;
    return s_host_uncached_io;
#else
    if (!s_uncached_tried) {
        s_uncached_tried = 1u;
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

        uint32_t h = fn_alloc(S1_LUT_BATCH_IO, 1u, 0x0800u);
        if (h < 0xFFFF0000u) {
            uint32_t dma = fn_addr(h);
            uint32_t va  = fn_tova(dma);
            uint32_t sz  = fn_size(h);
            if (((va >= 0x16100000u && va < 0x70000000u) ||
                 (va >= 0x82000000u && va < 0xF0000000u)) &&
                sz >= S1_LUT_BATCH_IO && (va & 63u) == 0u) {
                s_uncached_io     = (uint8_t *)(uintptr_t)va;
                s_uncached_io_cap = S1_LUT_BATCH_IO;
            } else {
                fn_free(h);
            }
        }
    }
    if (s_uncached_io) {
        if (out_cap) *out_cap = s_uncached_io_cap;
        return s_uncached_io;
    }
    if (out_cap) *out_cap = S1_LUT_IO_CHUNK;
    return s_io_buf;
#endif
}

static int ensure_heap_mem(void) {
    if (s_mem) return 1;
    if (!s_api || !s_api->heap_alloc) return 0;
    s_mem = (S1LutHeapMem *)s_api->heap_alloc((uint32_t)sizeof(S1LutHeapMem), 64u);
    if (s_mem)
        s1_smp_pool_init(&s_smp, s_mem->smp_stk, (uint32_t)sizeof(s_mem->smp_stk[0]));
    return (s_mem != 0);
}

/* --- Catalog Scanning (A:\LUT\ + B:\LUT\) --- */
typedef struct {
    uint8_t drv;
} ScanCtx;

static int on_dir_entry(const S1DirEntry *ent, void *ctx) {
    ScanCtx *sc = (ScanCtx *)ctx;
    if (!s_mem || !ent || s_cat_cnt >= LUT_MAX_CATALOG) return 0;
    if (ent->attr & (S1_FS_ATTR_DIR | S1_FS_ATTR_HIDDEN | S1_FS_ATTR_SYSTEM)) return 1;
    if (ent->name[0] == '.' || (ent->name[0] == '.' && ent->name[1] == '_')) return 1;
    if (ent->size == 0u || ent->size > (16u * 1024u * 1024u)) return 1;

    int fmt = lut_detect_fmt(ent->name);
    if (fmt < 0) return 1;

    /* Avoid duplicate filenames across A: and B: (A: takes priority) */
    for (uint32_t i = 0u; i < s_cat_cnt; ++i) {
        if (lut_str_ieq(s_mem->catalog[i].fname, ent->name))
            return 1;
    }

    S1LutCatalogEntry *dst = &s_mem->catalog[s_cat_cnt++];
    lut_str_copy(dst->fname, sizeof(dst->fname), ent->name);
    dst->drv   = sc->drv;
    dst->fmt   = (uint8_t)fmt;
    dst->style = S1_STYLE_UNSET;
    dst->title[0] = '\0';
    return (s_cat_cnt < LUT_MAX_CATALOG) ? 1 : 0;
}

static void sort_catalog_range_alpha(uint32_t start_idx, uint32_t end_idx) {
    if (!s_mem || end_idx <= start_idx + 1u) return;
    for (uint32_t i = start_idx + 1u; i < end_idx; ++i) {
        S1LutCatalogEntry key = s_mem->catalog[i];
        int32_t j = (int32_t)i - 1;
        while (j >= (int32_t)start_idx) {
            const char *a = s_mem->catalog[j].fname;
            const char *b = key.fname;
            int cmp = 0;
            while (*a && *b) {
                char ua = lut_to_upper(*a), ub = lut_to_upper(*b);
                if (ua != ub) { cmp = (int)ua - (int)ub; break; }
                a++; b++;
            }
            if (cmp == 0) cmp = (int)(uint8_t)*a - (int)(uint8_t)*b;
            if (cmp <= 0) break;
            s_mem->catalog[j + 1] = s_mem->catalog[j];
            j--;
        }
        s_mem->catalog[j + 1] = key;
    }
}

/* Layer 1: Manifest scan (<DRV>:\LUT\LIST.TXT) via direct vfs_open64.
 * On DC-S1 exFAT cards, Linux /usr/pvc/bin/dfs cmd 26 (find_first) hardcodes an 8.3 filter
 * (len <= 12, stem <= 8, ext <= 3), silently skipping .CUBE (4-char ext) and long filenames,
 * whereas vfs_open64 natively opens full 255-char exFAT filenames, spaces, and .CUBE!
 * Line syntax: "filename.cube" or "filename.cube|Custom UTF-8 Display Title". */
static char              s_man_path[32];
static uint32_t          s_man_hnd[8];
static char              s_man_fname[64];
static S1LutCatalogEntry s_man_tmp;

static void __attribute__((noinline)) lut_scan_manifest(uint8_t drv) {
    if (!s_api || !s_api->vfs_open64 || !s_api->vfs_read64 || !s_api->vfs_close64 || !s_mem)
        return;
    lut_build_path(s_man_path, sizeof(s_man_path), drv, 0, "LIST.TXT");

    if (s_api->vfs_open64(s_man_hnd, s_man_path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0)
        return;

    /* Copy manifest text into scratch area (s_mem->lut1_raw has >=140 KiB, completely idle during scan!) */
    uint32_t io_cap = 0u;
    uint8_t *io_ptr = get_dfs_io_buf(&io_cap);
    uint8_t *mbuf = (uint8_t *)s_mem->lut1_raw;
    uint32_t mlen = 0u;
    const uint32_t mcap = 16383u;
    while (mlen < mcap) {
        uint32_t want = mcap - mlen;
        if (want > io_cap) want = io_cap;
        int32_t got = lut_vfs_read_dma(s_api, s_man_hnd, io_ptr, want);
        if (got <= 0) break;
        for (int32_t i = 0; i < got; ++i) mbuf[mlen++] = io_ptr[i];
        if ((uint32_t)got < want) break;
    }
    s_api->vfs_close64(s_man_hnd);
    mbuf[mlen] = '\0';

    const char *p = (const char *)mbuf;
    /* Strip UTF-8 BOM if present */
    if (mlen >= 3u && (uint8_t)p[0] == 0xEFu && (uint8_t)p[1] == 0xBBu && (uint8_t)p[2] == 0xBFu)
        p += 3;

    while (*p && s_cat_cnt < LUT_MAX_CATALOG) {
        const char *line = p;
        while (*p && *p != '\n') p++;
        uint32_t ll = (uint32_t)(p - line);
        if (*p == '\n') p++;
        while (ll > 0u && (line[ll - 1u] == '\r' || line[ll - 1u] == ' ' || line[ll - 1u] == '\t')) ll--;
        while (ll > 0u && (*line == ' ' || *line == '\t')) { line++; ll--; }
        if (ll == 0u || line[0] == '#') continue;

        /* Split optional "fname|Custom Display Title" */
        uint32_t fn_len = ll;
        const char *custom_title = 0;
        uint32_t ct_len = 0u;
        for (uint32_t k = 0u; k < ll; ++k) {
            if (line[k] == '|') {
                fn_len = k;
                custom_title = line + k + 1u;
                ct_len = ll - (k + 1u);
                break;
            }
        }
        while (fn_len > 0u && (line[fn_len - 1u] == ' ' || line[fn_len - 1u] == '\t')) fn_len--;
        if (fn_len == 0u || fn_len >= sizeof(s_mem->catalog[0].fname)) continue;

        for (uint32_t k = 0u; k < fn_len; ++k) s_man_fname[k] = line[k];
        s_man_fname[fn_len] = '\0';

        int fmt = lut_detect_fmt(s_man_fname);
        if (fmt < 0) continue;

        int dup = 0;
        for (uint32_t i = 0u; i < s_cat_cnt; ++i) {
            if (lut_str_ieq(s_mem->catalog[i].fname, s_man_fname)) { dup = 1; break; }
        }
        if (dup) continue;

        lut_str_copy(s_man_tmp.fname, sizeof(s_man_tmp.fname), s_man_fname);
        s_man_tmp.drv = drv;
        s_man_tmp.fmt = (uint8_t)fmt;
        s_man_tmp.style = S1_STYLE_UNSET;
        s_man_tmp.reserved = 0u;
        s_man_tmp.title[0] = '\0';
        if (custom_title && ct_len > 0u) {
            while (ct_len > 0u && (*custom_title == ' ' || *custom_title == '\t')) { custom_title++; ct_len--; }
            if (ct_len >= sizeof(s_man_tmp.title)) ct_len = sizeof(s_man_tmp.title) - 1u;
            for (uint32_t k = 0u; k < ct_len; ++k) s_man_tmp.title[k] = custom_title[k];
            s_man_tmp.title[ct_len] = '\0';
        }
        /* Verify the listed file actually exists & opens cleanly via vfs_open64 */
        if (lut_probe_entry_meta(s_api, &s_man_tmp, io_ptr)) {
            s_mem->catalog[s_cat_cnt++] = s_man_tmp;
        }
    }
}

static void lut_scan_catalog(void) {
    if (!s_api || !s_api->fs_dir_list || !ensure_heap_mem()) return;
    s_cat_cnt = 0u;
    s_cat_cnt_a = 0u;
    s_cat_cnt_b = 0u;
    s_cat_cnt_c = 0u;

    /* Layer 1: Manifest files (preserves user order, supports long .cube + spaces + UTF-8 titles on exFAT!) */
    lut_scan_manifest(0u);
    uint32_t man_a = s_cat_cnt;
    lut_scan_manifest(1u);
    uint32_t man_b = s_cat_cnt - man_a;
    uint32_t dir_start = s_cat_cnt;

    /* Layer 2: Native directory enumeration (zero-config 8.3 .CUB/.VLT/.S1L on exFAT, all names on FAT32).
     * Only probe real DC-S1 card slots A: (CFexpress) and B: (SD) — NEVER probe internal drive C:! */
    ScanCtx sc0 = { 0u };
    s_scan_rc_a = s_api->fs_dir_list("A:\\LUT", on_dir_entry, &sc0);
    uint32_t dir_a = s_cat_cnt - dir_start;

    ScanCtx sc1 = { 1u };
    s_scan_rc_b = s_api->fs_dir_list("B:\\LUT", on_dir_entry, &sc1);
    uint32_t dir_b = s_cat_cnt - dir_start - dir_a;

    s_scan_rc_c = -1;
    s_cat_cnt_c = 0u;

    s_cat_cnt_a = man_a + dir_a;
    s_cat_cnt_b = man_b + dir_b;

    /* Keep manifest entries in user order; sort auto-discovered entries alphabetically */
    sort_catalog_range_alpha(dir_start, s_cat_cnt);
    uint32_t probe_cap = 0u;
    uint8_t *probe_io = get_dfs_io_buf(&probe_cap);
    for (uint32_t i = dir_start; i < s_cat_cnt; ++i)
        (void)lut_probe_entry_meta(s_api, &s_mem->catalog[i], probe_io);

    /* Re-resolve filename bindings cleanly after scan */
    s_free_l1_idx = find_catalog_by_fname(s_free_l1_name);
    s_free_l2_idx = find_catalog_by_fname(s_free_l2_name);
}

/* Lazy rescan if card mounted after early boot plugin_init() */
static void lut_ensure_catalog(void) {
    if (s_cat_cnt == 0u)
        lut_scan_catalog();
}

/* --- Active Recipe Resolution (Free LUT vs Preset Mode) --- */
static void get_active_recipe(const char **out_l1, int32_t *out_s1,
                              const char **out_l2, int32_t *out_s2,
                              uint8_t *out_style) {
    *out_l1 = ""; *out_s1 = 0;
    *out_l2 = ""; *out_s2 = 0;
    *out_style = S1_STYLE_UNSET;

    if (s_work_mode == LUT_WORK_FREE) {
        if (s_free_l1_idx > 0 && (uint32_t)s_free_l1_idx <= s_cat_cnt && s_mem)
            *out_l1 = s_mem->catalog[s_free_l1_idx - 1].fname;
        if (s_free_l2_idx > 0 && (uint32_t)s_free_l2_idx <= s_cat_cnt && s_mem)
            *out_l2 = s_mem->catalog[s_free_l2_idx - 1].fname;
        *out_s1 = s_free_str1;
        *out_s2 = s_free_str2;
        *out_style = (uint8_t)s_free_style;
    } else {
        if (s_preset_idx > 0 && s_preset_idx <= s_preset_cnt) {
            const S1LutPreset *pr = &s_presets[s_preset_idx - 1];
            *out_l1 = pr->lut1;
            *out_s1 = (int32_t)pr->str1;
            *out_l2 = pr->lut2;
            *out_s2 = (int32_t)pr->str2;
            *out_style = pr->style;
        }
    }
}

static int has_active_lut_recipe(void) {
    const char *l1, *l2;
    int32_t s1, s2;
    uint8_t st;
    get_active_recipe(&l1, &s1, &l2, &s2, &st);
    return ((l1[0] != '\0' && s1 > 0) || (l2[0] != '\0' && s2 > 0));
}

static void sync_edit_and_float_mirrors(void) {
    if (s_work_mode == LUT_WORK_FREE) {
        s_flt_str1 = s_free_str1;
        s_flt_str2 = s_free_str2;
    } else if (s_preset_idx > 0 && s_preset_idx <= s_preset_cnt) {
        const S1LutPreset *pr = &s_presets[s_preset_idx - 1];
        s_ed_l1_idx = find_catalog_by_fname(pr->lut1);
        s_ed_str1   = (int32_t)pr->str1;
        s_ed_l2_idx = find_catalog_by_fname(pr->lut2);
        s_ed_str2   = (int32_t)pr->str2;
        s_ed_style  = (int32_t)pr->style;
        s_flt_str1  = (int32_t)pr->str1;
        s_flt_str2  = (int32_t)pr->str2;
    } else {
        s_ed_l1_idx = 0; s_ed_str1 = 100;
        s_ed_l2_idx = 0; s_ed_str2 = 50;
        s_ed_style  = (int32_t)S1_STYLE_UNSET;
        s_flt_str1  = 0; s_flt_str2 = 0;
    }
}

/* --- Photo Style Linkage (strictly per user spec: OFF/Unset -> STD) --- */
static void lut_apply_style_linkage(void) {
    if (!s_api || !s_api->style_apply_safe || !s_style_link)
        return;

    uint8_t target = S1_STYLE_STD;
    if (s_enabled && has_active_lut_recipe()) {
        const char *l1, *l2;
        int32_t s1, s2;
        uint8_t want = S1_STYLE_UNSET;
        get_active_recipe(&l1, &s1, &l2, &s2, &want);
        target = (want != S1_STYLE_UNSET && want < S1_STYLE_COUNT) ? want : S1_STYLE_STD;
    }
    int rc = s_api->style_apply_safe(target);
    if (rc == -2 && s_api->ui_show_toast)
        s_api->ui_show_toast("当前模式不支持该照片格调|Style Unsupported", S1_UI_TOAST_WARN);
}

/* --- Load Active Dual-LUT Slot (CACHE-ONLY during live switching: zero live .CUBE bake!) --- */
static int lut_ensure_slot_loaded(const char *fname, char loaded_name[64],
                                  uint32_t *raw_buf, uint32_t *out_grid) {
    if (!fname || !fname[0]) {
        loaded_name[0] = '\0';
        *out_grid = 0u;
        return 0;
    }
    if (*out_grid != 0u && lut_str_ieq(loaded_name, fname))
        return 0; /* Already resident in RAM! */

    int idx = find_catalog_by_fname(fname);
    if (idx <= 0 || !s_mem) {
        loaded_name[0] = '\0';
        *out_grid = 0u;
        return -1;
    }
    uint8_t rebaked = 0u;
    uint32_t io_cap = 0u;
    uint8_t *io_ptr = get_dfs_io_buf(&io_cap);
    uint16_t *scratch_beef = s_beef_buf[s_beef_idx ^ 1u];
    int rc = lut_load_entry_ex(s_api, &s_mem->catalog[idx - 1], io_ptr, io_cap, scratch_beef,
                               raw_buf, out_grid, &rebaked, 0 /* cache-only! */, 0, 0, 0);
    if (rc != 0) {
        loaded_name[0] = '\0';
        *out_grid = 0u;
        if (s_api && s_api->ui_show_toast) {
            if (rc == LUT_ERR_NO_CACHE) {
                s_api->ui_show_toast(
                    "当前LUT还没有高速缓存，请到Lutista+设置中生成|LUT not cached: Build in Lutista+ Menu",
                    S1_UI_TOAST_WARN);
            } else {
                s_api->ui_show_toast(rc == -3 ? "LUT 校验失败|LUT CRC Error" : "LUT 读取失败|LUT Read Error",
                                     S1_UI_TOAST_WARN);
            }
        }
        return rc;
    }
    lut_str_copy(loaded_name, 64u, fname);
    return 0;
}

static int lv_want_enable(void) {
    return (s_enabled && s_comp_ready && s_beef_ready && s1_lv_beef_valid(&s_lv));
}

static void sync_photo_active(int active) {
    if (s_api && s_api->photo_set_active && s_photo_h != S1_PHOTO_INVALID_HANDLE)
        (void)s_api->photo_set_active(s_photo_h, active ? 1 : 0);
}

static volatile uint32_t s_last_bake_ms = 0u;
static volatile uint32_t s_est_bake_ms  = 0u;
#ifdef S1_HOST_TEST
static uint32_t s_host_bake_tick_ms   = 1000u;
static uint32_t s_host_bake_tick_step = 42u;
static uint32_t lut_bake_now_ms(void) {
    uint32_t v = s_host_bake_tick_ms;
    s_host_bake_tick_ms += s_host_bake_tick_step;
    return v;
}
#else
static uint32_t lut_bake_now_ms(void) {
    return s1_smp_tick_ms();
}
#endif

static void lut_on_photo_pass(void *ctx, S1PhotoPass *pass) {
    (void)ctx;
    if (!pass || !s_enabled || !s_comp_ready || !s_mem)
        return;
#ifndef S1_HOST_TEST
    /* Never bake any CDU pass while in Playback mode (disp_mode == 2, sole write @ 0x4A4C18
     * from 0x4BC3AA; restored to 1 @ 0x4BC2F0 on exit) or during 0x4BC3A4->0x4BC3AA entry! */
    if (*(const volatile uint8_t *)(uintptr_t)S1_RAM_LV_DISP_MODE == 2u || s_pb_entering != 0u) {
        s_pb_cdu_skips++;
        return;
    }
#endif
    uint8_t dmode = S1_LUT_DITHER_OFF;
    if (s_dither) {
        /* Auto-select STRONG 5:6:5 Bayer on DC-S1 V-Log (0x0A / 0x24) */
        dmode = (pass->photo_style_raw == 0x0Au || pass->photo_style_raw == 0x24u)
                ? S1_LUT_DITHER_STRONG : S1_LUT_DITHER_STD;
    }
    uint8_t         bake_grid = (uint8_t)s_comp_grid;
    const uint32_t *bake_lut  = s_mem->comp_ycbcr;
    /* Scheme 3: Even in 33^3 Fine mode, bake RW2 (1920x1280), MPF (1620x1080) & EXIF/grid
     * thumbnail passes (w < 2560) using the L1-hot 17^3 sub-grid (0 perceptible loss, faster write-out!). */
    if (bake_grid == 33u && pass->w < 2560u) {
        bake_grid = 17u;
        bake_lut  = s_mem->comp_ycbcr17;
    }

    /* Dedicated single-core fast lane for small EXIF / Playback-Grid thumbnails (< 1024x1024,
     * e.g. 160x120 / 320x212 / 800x600): runs on CH1's core with dedicated bounce_tiny so it
     * NEVER touches s_smp, s_lut_bake_job, CH0's bounce[0..2], or shared timing stats! */
    if (pass->w < 1024u && pass->bake_h < 1024u) {
        s1_lut_bake_pass_single(pass, bake_grid, s_comp_is_mono,
                                dmode, s_mem->y17_hot, bake_lut, &s_mem->bounce_tiny);
        return;
    }

    uint32_t t0 = lut_bake_now_ms();
    s1_lut_bake_pass(&s_smp, s_api, pass, bake_grid, s_comp_is_mono,
                     dmode, s_mem->y17_hot, bake_lut, s_mem->bounce);
    uint32_t dt = (uint32_t)(lut_bake_now_ms() - t0);
    if (pass->w >= 2560u) {
        /* On DC-S1 V2.40, Pass 1 of the 6000x4000 Main JPEG is a FULL-FRAME estimate
         * (is_est=1, decimated=0) so Pass 2 is skipped as DUP; distinguish true
         * strided decimated estimates via pass->decimated, NEVER pass->is_est! */
        if (pass->decimated) {
            s_est_bake_ms = dt;
        } else {
            uint32_t tot = dt + ((pass->skip_step > 1u) ? s_est_bake_ms : 0u);
            s_est_bake_ms  = 0u;
            s_last_bake_ms = (tot > 0u) ? tot : 1u;
        }
    } else if (s_last_bake_ms == 0u && !pass->decimated) {
        /* Pure-RAW fallback (no w>=2560 Main JPEG pass): record CH1 preview bake ms */
        s_last_bake_ms = (dt > 0u) ? dt : 1u;
    }
    if (!pass->decimated)
        s_baked_shots++;
}

static void lut_apply_all(int allow_style_switch) {
    /* Any direct apply supersedes pending debounced requests */
    s_defer_apply    = 0u;
    s_defer_style    = 0u;
    s_defer_hb_ticks = 0u;
#ifndef S1_HOST_TEST
    if (__sync_lock_test_and_set(&s_reconfig_busy, 1u) != 0u)
        return;
#else
    if (s_reconfig_busy != 0u)
        return;
    s_reconfig_busy = 1u;
#endif

    s_last_apply_rc = 0;
    lut_ensure_catalog();
    sync_edit_and_float_mirrors();
    sync_ui_visibility();

    if (!s_enabled || !has_active_lut_recipe()) {
        s_comp_ready = 0u;
        s_beef_ready = 0u;
        sync_photo_active(0);
        s1_lv_avio_sync(&s_lv, 0);
        if (allow_style_switch) lut_apply_style_linkage();
        goto out_unlock;
    }

    if (!ensure_heap_mem()) {
        s_comp_ready = 0u;
        s_beef_ready = 0u;
        sync_photo_active(0);
        s1_lv_avio_sync(&s_lv, 0);
        goto out_unlock;
    }

    /* Drain any in-flight CDU bake BEFORE mutating s_mem->lut1_raw / comp_ycbcr! */
    s_comp_ready = 0u;
    sync_photo_active(0);

    const char *l1, *l2;
    int32_t s1, s2;
    uint8_t st;
    get_active_recipe(&l1, &s1, &l2, &s2, &st);

    int rc1 = 0, rc2 = 0;
    if (l1[0] != '\0' && s1 > 0)
        rc1 = lut_ensure_slot_loaded(l1, s_loaded_l1, s_mem->lut1_raw, &s_lut1_grid);
    else { s_loaded_l1[0] = '\0'; s_lut1_grid = 0u; }

    if (rc1 != LUT_ERR_NO_CACHE && l2[0] != '\0' && s2 > 0)
        rc2 = lut_ensure_slot_loaded(l2, s_loaded_l2, s_mem->lut2_raw, &s_lut2_grid);
    else if (l2[0] == '\0' || s2 <= 0) { s_loaded_l2[0] = '\0'; s_lut2_grid = 0u; }

    /* Refuse live preview & SOOC whenever any active LUT lacks a prebuilt high-speed cache! */
    if (rc1 == LUT_ERR_NO_CACHE || rc2 == LUT_ERR_NO_CACHE) {
        s_last_apply_rc = LUT_ERR_NO_CACHE;
        s_comp_ready = 0u;
        s_beef_ready = 0u;
        sync_photo_active(0);
        s1_lv_avio_sync(&s_lv, 0);
        goto out_unlock;
    }
    if (rc1 != 0 || rc2 != 0)
        s_last_apply_rc = (rc1 != 0) ? rc1 : rc2;

    const uint32_t *p1 = (s_lut1_grid != 0u && s1 > 0) ? s_mem->lut1_raw : 0;
    const uint32_t *p2 = (s_lut2_grid != 0u && s2 > 0) ? s_mem->lut2_raw : 0;
    if (!p1 && !p2) {
        s_comp_ready = 0u;
        s_beef_ready = 0u;
        s1_lv_avio_sync(&s_lv, 0);
        if (allow_style_switch) lut_apply_style_linkage();
        goto out_unlock;
    }

    /* Compose into INACTIVE ping-pong 0xBEEF buffer so live AVIO DMA never sees torn data */
    uint8_t next_idx = (uint8_t)(s_beef_idx ^ 1u);
    uint16_t *next_beef = s_beef_buf[next_idx];
    s_comp_grid = s1_lut_compose_dual_ex(
        p1, s_lut1_grid, s1,
        p2, s_lut2_grid, s2,
        s_bake_prec ? 33u : 17u,
        s_mem->comp_ycbcr, s_mem->comp_ycbcr17, s_mem->y17_hot,
        next_beef, &s_comp_is_mono
    );

#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif
    if (s_api && s_api->dcache_clean)
        s_api->dcache_clean((uint32_t)(uintptr_t)next_beef, S1L_BEEF9_BYTES);

    s_beef_idx = next_idx;
    s1_lv_avio_set_buf(&s_lv, next_beef);
    s_comp_ready = 1u;
    s_beef_ready = 1u;
    s_lv.pending_dirty = 1u;

    if (s_api && s_api->photo_bump_cfg_gen)
        s_api->photo_bump_cfg_gen();
    sync_photo_active(1);

    if (allow_style_switch) lut_apply_style_linkage();
    s1_lv_avio_sync(&s_lv, lv_want_enable());

out_unlock:
#ifndef S1_HOST_TEST
    __sync_lock_release(&s_reconfig_busy);
#else
    s_reconfig_busy = 0u;
#endif
}

/* Zero-blocking switch scheduler for Live View 2-Row Quick Float:
 *   - Updates UI labels, mirrors & visibility immediately (0 ms visual lag).
 *   - When turning OFF (0 SD I/O) or outside Live View (Main Menu): applies immediately.
 *   - During Live View Float scrolling/dragging: coalesces rapid wheel spins & slider
 *     drags and defers SD read + LUT compose to uiTSK heartbeat (0x002BD8AC) once the
 *     user pauses for ~70 ms — or flushes immediately on SET / UP / BACK / Shutter! */
static void lut_schedule_apply(int allow_style_switch) {
    lut_ensure_catalog();
    sync_edit_and_float_mirrors();
    sync_ui_visibility();

    if (s_defer_mode_en && !s_batch_busy && s_enabled && has_active_lut_recipe() &&
        s_api && s_api->key_get_screen_state &&
        s_api->key_get_screen_state() == S1_KEY_SCOPE_LIVEVIEW) {
        if (allow_style_switch) s_defer_style = 1u;
        s_defer_last_ms  = lut_bake_now_ms();
        s_defer_hb_ticks = 0u;
        s_defer_apply    = 1u;
        return;
    }
    lut_apply_all(allow_style_switch);
}

static void lut_flush_deferred(void) {
    if (!s_defer_apply || s_batch_busy) return;
    int allow_style = (s_defer_style != 0u) ? 1 : 0;
    s_defer_apply    = 0u;
    s_defer_style    = 0u;
    s_defer_hb_ticks = 0u;
    lut_apply_all(allow_style);
}

static void lut_heartbeat_tick(void) {
    if (s_batch_busy) return;
    if (s1_lv_is_playback(&s_lv)) {
        s_pb_entering = 0u;
    } else if (s_pb_entering > 0u) {
        s_pb_entering--;
    }
    if (s_deferred_uitsk_sync) {
        s_deferred_uitsk_sync = 0u;
        lut_apply_style_linkage();
        s1_lv_avio_sync(&s_lv, (s_pb_entering == 0u) ? lv_want_enable() : 0);
    } else if (s_pb_entering == 0u) {
        s1_lv_avio_tick(&s_lv, lv_want_enable());
    }
    if (s_defer_apply) {
        s_defer_hb_ticks++;
        uint32_t dt = (uint32_t)(lut_bake_now_ms() - s_defer_last_ms);
        if (dt >= LUT_SWITCH_DEBOUNCE_MS || s_defer_hb_ticks >= LUT_SWITCH_DEBOUNCE_TICKS)
            lut_flush_deferred();
    }
}

static void lut_sched_hb_cb(void *ctx) {
    (void)ctx;
    lut_heartbeat_tick();
}

static void hook_ui_heartbeat(void) {
    /* Legacy v2.2 fallback when Core v2.3 unified s1_sched is unavailable */
    if (s_next_ui_hb) s_next_ui_hb();
    lut_heartbeat_tick();
}

/* --- AVIO Live View 9^3 Hardware 3-Hook Handlers --- */
static int hook_lv_style_gate(uint32_t style) {
    return s1_lv_avio_on_style_gate(&s_lv, style, lv_want_enable(), s_next_style_gate);
}

static void hook_lv_lut_apply(uint32_t slot, uint32_t lcd_en, uint32_t hdmi_en) {
    s1_lv_avio_on_apply(&s_lv, slot, lcd_en, hdmi_en, lv_want_enable(), s_next_lv_apply);
}

static uint32_t hook_avio_hw_lut(uint32_t output, uint32_t layer, const void *cfg68) {
    return s1_lv_avio_on_hw_push(&s_lv, output, layer, cfg68, lv_want_enable(), s_next_hw_lut);
}

static void hook_pb_enter(uint32_t arg) {
    s_pb_entering = 16u; /* ~200ms safety latch across 0x4BC3A4 -> 0x4BC3AA set_disp_mode(2) */
    s1_lv_avio_on_pb_enter(&s_lv, lv_want_enable());
    if (s_next_pb_enter) s_next_pb_enter(arg);
}

/* --- KV Persistence (A/B Ping-Pong) --- */
static void make_preset_key(uint32_t idx, char out[8]) {
    out[0] = 'p'; out[1] = 'r';
    out[2] = (char)('0' + (idx / 10u) % 10u);
    out[3] = (char)('0' + (idx % 10u));
    out[4] = '\0';
}

static void lut_save_kv(int do_flush) {
    if (!s_api || s_kv == S1_KV_INVALID_HANDLE) return;
    (void)s_api->kv_set_i32(s_kv, "en",    s_enabled ? 1 : 0);
    (void)s_api->kv_set_i32(s_kv, "mode",  s_work_mode);
    (void)s_api->kv_set_i32(s_kv, "slink", s_style_link ? 1 : 0);
    (void)s_api->kv_set_i32(s_kv, "dith",  s_dither ? 1 : 0);
    (void)s_api->kv_set_i32(s_kv, "prec",  s_bake_prec ? 1 : 0);

    (void)s_api->kv_set_str(s_kv, "f_l1",  s_free_l1_name);
    (void)s_api->kv_set_i32(s_kv, "f_s1",  s_free_str1);
    (void)s_api->kv_set_str(s_kv, "f_l2",  s_free_l2_name);
    (void)s_api->kv_set_i32(s_kv, "f_s2",  s_free_str2);
    (void)s_api->kv_set_i32(s_kv, "f_st",  s_free_style);

    (void)s_api->kv_set_i32(s_kv, "p_cnt", s_preset_cnt);
    (void)s_api->kv_set_i32(s_kv, "p_idx", s_preset_idx);
    for (int32_t i = 0; i < s_preset_cnt && i < (int32_t)LUT_MAX_PRESETS; ++i) {
        char k[8];
        make_preset_key((uint32_t)i, k);
        (void)s_api->kv_set_blob(s_kv, k, &s_presets[i], (uint32_t)sizeof(S1LutPreset));
    }
    if (do_flush && s_api->kv_flush)
        (void)s_api->kv_flush();
}

static void lut_load_kv(void) {
    if (!s_api || s_kv == S1_KV_INVALID_HANDLE) return;
    int32_t v = 0;
    if (s_api->kv_get_i32(s_kv, "en", &v) == S1_KV_OK)    s_enabled    = v ? 1 : 0;
    if (s_api->kv_get_i32(s_kv, "mode", &v) == S1_KV_OK)  s_work_mode  = (v == LUT_WORK_PRESET) ? LUT_WORK_PRESET : LUT_WORK_FREE;
    if (s_api->kv_get_i32(s_kv, "slink", &v) == S1_KV_OK) s_style_link = v ? 1 : 0;
    if (s_api->kv_get_i32(s_kv, "dith", &v) == S1_KV_OK)  s_dither     = v ? 1 : 0;
    if (s_api->kv_get_i32(s_kv, "prec", &v) == S1_KV_OK)  s_bake_prec  = v ? 1 : 0;

    if (s_api->kv_get_str(s_kv, "f_l1", s_free_l1_name, sizeof(s_free_l1_name), 0) != S1_KV_OK)
        s_free_l1_name[0] = '\0';
    if (s_api->kv_get_i32(s_kv, "f_s1", &v) == S1_KV_OK && v >= 0 && v <= 100) s_free_str1 = v;
    if (s_api->kv_get_str(s_kv, "f_l2", s_free_l2_name, sizeof(s_free_l2_name), 0) != S1_KV_OK)
        s_free_l2_name[0] = '\0';
    if (s_api->kv_get_i32(s_kv, "f_s2", &v) == S1_KV_OK && v >= 0 && v <= 100) s_free_str2 = v;
    if (s_api->kv_get_i32(s_kv, "f_st", &v) == S1_KV_OK && v >= 0 && v < (int32_t)S1_STYLE_COUNT)
        s_free_style = v;

    /* Presets default to 0 (EMPTY!) when no KV entries exist */
    s_preset_cnt = 0;
    s_preset_idx = 0;
    if (s_api->kv_get_i32(s_kv, "p_cnt", &v) == S1_KV_OK && v > 0 && v <= (int32_t)LUT_MAX_PRESETS) {
        int32_t valid = 0;
        for (int32_t i = 0; i < v; ++i) {
            char k[8];
            make_preset_key((uint32_t)i, k);
            S1LutPreset tmp;
            uint32_t blen = 0u;
            if (s_api->kv_get_blob(s_kv, k, &tmp, (uint32_t)sizeof(tmp), &blen) == S1_KV_OK &&
                blen == (uint32_t)sizeof(tmp) && tmp.magic == LUT_PRESET_MAGIC) {
                tmp.name[sizeof(tmp.name) - 1u] = '\0';
                tmp.lut1[sizeof(tmp.lut1) - 1u] = '\0';
                tmp.lut2[sizeof(tmp.lut2) - 1u] = '\0';
                if (tmp.str1 > 100u) tmp.str1 = 100u;
                if (tmp.str2 > 100u) tmp.str2 = 100u;
                if (tmp.style >= S1_STYLE_COUNT) tmp.style = S1_STYLE_UNSET;
                s_presets[valid++] = tmp;
            }
        }
        s_preset_cnt = valid;
    }
    if (s_api->kv_get_i32(s_kv, "p_idx", &v) == S1_KV_OK && v >= 0 && v <= s_preset_cnt)
        s_preset_idx = v;
}

/* --- Dynamic Picker Callbacks --- */
static uint16_t pick_lut_count(void *ctx) {
    (void)ctx;
    lut_ensure_catalog();
    return (uint16_t)(s_cat_cnt + 1u); /* 0 = OFF, 1..s_cat_cnt = catalog */
}

static void pick_lut_label(uint16_t idx, char *buf, uint32_t cap, void *ctx) {
    (void)ctx;
    if (idx == 0u || !s_mem || idx > s_cat_cnt) {
        lut_str_copy(buf, cap, "OFF 关闭|OFF");
        return;
    }
    const S1LutCatalogEntry *e = &s_mem->catalog[idx - 1u];
    uint32_t p = append_str(buf, 0u, cap, e->title[0] ? e->title : e->fname);
    if (e->style != S1_STYLE_UNSET && s_api && s_api->style_short_tag) {
        p = append_str(buf, p, cap, " [");
        p = append_str(buf, p, cap, s_api->style_short_tag(e->style));
        (void)append_str(buf, p, cap, "]");
    }
}

static uint16_t pick_style_count(void *ctx) {
    (void)ctx;
    return (uint16_t)S1_STYLE_COUNT;
}

static void pick_style_label(uint16_t idx, char *buf, uint32_t cap, void *ctx) {
    (void)ctx;
    if (s_api && s_api->style_label)
        lut_str_copy(buf, cap, s_api->style_label((uint8_t)idx));
    else
        lut_str_copy(buf, cap, "STD");
}

static uint16_t pick_preset_count(void *ctx) {
    (void)ctx;
    return (uint16_t)(s_preset_cnt + 1); /* 0 = OFF or Empty hint */
}

static void pick_preset_label(uint16_t idx, char *buf, uint32_t cap, void *ctx) {
    (void)ctx;
    if (s_preset_cnt == 0) {
        lut_str_copy(buf, cap, "(空 - 请新建)|(Empty)");
        return;
    }
    if (idx == 0u || (int32_t)idx > s_preset_cnt) {
        lut_str_copy(buf, cap, "OFF 关闭|OFF");
        return;
    }
    const S1LutPreset *pr = &s_presets[idx - 1u];
    uint32_t p = append_str(buf, 0u, cap, pr->name[0] ? pr->name : "PRESET");
    if (pr->style != S1_STYLE_UNSET && s_api && s_api->style_short_tag) {
        p = append_str(buf, p, cap, " [");
        p = append_str(buf, p, cap, s_api->style_short_tag(pr->style));
        (void)append_str(buf, p, cap, "]");
    }
}

/* --- UI Change Callbacks --- */
static void on_enabled_chg(int32_t v) {
    s_enabled = v ? 1 : 0;
    lut_schedule_apply(1);
    lut_save_kv(0);
    if (s_enabled && s_api && s_api->ui_show_toast)
        s_api->ui_show_toast("仅支持照片直出\n视频为仅预览|Photo SOOC Only\nVideo Preview Only",
                             (uint8_t)(S1_UI_TOAST_INFO | S1_UI_TOAST_FLAG_LOW_PRI));
}

static void on_work_mode_chg(int32_t v) {
    s_work_mode = (v == LUT_WORK_PRESET) ? LUT_WORK_PRESET : LUT_WORK_FREE;
    lut_schedule_apply(1);
    lut_save_kv(0);
}

static void on_style_link_chg(int32_t v) {
    s_style_link = v ? 1 : 0;
    if (s_style_link) lut_apply_style_linkage();
    lut_save_kv(0);
}

static void on_dither_chg(int32_t v) {
    s_dither = v ? 1 : 0;
    if (s_api && s_api->photo_bump_cfg_gen)
        s_api->photo_bump_cfg_gen();
    lut_save_kv(0);
}

static void on_prec_chg(int32_t v) {
    s_bake_prec = v ? 1 : 0;
    lut_apply_all(0);
    lut_save_kv(1);
    if (s_api && s_api->ui_show_toast) {
        if (!s_bake_prec) {
            s_api->ui_show_toast(
                "已切至 17^3 高速 (无需重建缓存)|17^3 Fast (No rebuild needed)",
                S1_UI_TOAST_OK);
        } else if (s_comp_ready && s_comp_grid == 17u) {
            s_api->ui_show_toast(
                "33^3 精细 (当前LUT原生为17^3)|33^3 Fine (LUT is native 17^3)",
                S1_UI_TOAST_INFO);
        } else {
            s_api->ui_show_toast(
                "已切至 33^3 精细 (无需重建缓存)|33^3 Fine (No rebuild needed)",
                S1_UI_TOAST_OK);
        }
    }
}

static void on_free_l1_chg(int32_t idx) {
    s_free_l1_idx = idx;
    if (idx > 0 && (uint32_t)idx <= s_cat_cnt && s_mem) {
        const S1LutCatalogEntry *e = &s_mem->catalog[idx - 1];
        lut_str_copy(s_free_l1_name, sizeof(s_free_l1_name), e->fname);
        /* Auto-populate LUT 1's target Photo Style from file tag (can be overridden!) */
        s_free_style = (int32_t)e->style;
    } else {
        s_free_l1_name[0] = '\0';
        s_free_style = (int32_t)S1_STYLE_UNSET;
    }
    lut_schedule_apply(1);
    lut_save_kv(0);
}

static void on_free_str1_chg(int32_t v) {
    s_free_str1 = v;
    lut_schedule_apply(0);
    lut_save_kv(0);
}

static void on_free_l2_chg(int32_t idx) {
    s_free_l2_idx = idx;
    if (idx > 0 && (uint32_t)idx <= s_cat_cnt && s_mem)
        lut_str_copy(s_free_l2_name, sizeof(s_free_l2_name), s_mem->catalog[idx - 1].fname);
    else
        s_free_l2_name[0] = '\0';
    lut_schedule_apply(0);
    lut_save_kv(0);
}

static void on_free_str2_chg(int32_t v) {
    s_free_str2 = v;
    lut_schedule_apply(0);
    lut_save_kv(0);
}

static void on_free_style_chg(int32_t v) {
    s_free_style = v;
    lut_apply_style_linkage();
    lut_save_kv(0);
}

static void on_preset_sel_chg(int32_t idx) {
    if (s_preset_cnt == 0) { s_preset_idx = 0; return; }
    if (idx < 0 || idx > s_preset_cnt) idx = 0;
    s_preset_idx = idx;
    lut_schedule_apply(1);
    lut_save_kv(0);
}

/* Float-bar shared strength callbacks (routes to Free OR active Preset!) */
static void on_float_str1_chg(int32_t v) {
    s_flt_str1 = v;
    if (s_work_mode == LUT_WORK_FREE) {
        s_free_str1 = v;
    } else if (s_preset_idx > 0 && s_preset_idx <= s_preset_cnt) {
        s_presets[s_preset_idx - 1].str1 = (uint8_t)v;
        s_ed_str1 = v;
    }
    lut_schedule_apply(0);
    lut_save_kv(0);
}

static void on_float_str2_chg(int32_t v) {
    s_flt_str2 = v;
    if (s_work_mode == LUT_WORK_FREE) {
        s_free_str2 = v;
    } else if (s_preset_idx > 0 && s_preset_idx <= s_preset_cnt) {
        s_presets[s_preset_idx - 1].str2 = (uint8_t)v;
        s_ed_str2 = v;
    }
    lut_schedule_apply(0);
    lut_save_kv(0);
}

/* Edit-Preset Subpage Callbacks */
static void on_ed_l1_chg(int32_t idx) {
    if (s_preset_idx <= 0 || s_preset_idx > s_preset_cnt) return;
    S1LutPreset *pr = &s_presets[s_preset_idx - 1];
    s_ed_l1_idx = idx;
    if (idx > 0 && (uint32_t)idx <= s_cat_cnt && s_mem) {
        const S1LutCatalogEntry *e = &s_mem->catalog[idx - 1];
        lut_str_copy(pr->lut1, sizeof(pr->lut1), e->fname);
        pr->style = e->style;
        s_ed_style = (int32_t)e->style;
    } else {
        pr->lut1[0] = '\0';
    }
    lut_apply_all(1);
    lut_save_kv(0);
}

static void on_ed_str1_chg(int32_t v) {
    if (s_preset_idx <= 0 || s_preset_idx > s_preset_cnt) return;
    s_ed_str1 = v;
    s_presets[s_preset_idx - 1].str1 = (uint8_t)v;
    lut_apply_all(0);
    lut_save_kv(0);
}

static void on_ed_l2_chg(int32_t idx) {
    if (s_preset_idx <= 0 || s_preset_idx > s_preset_cnt) return;
    S1LutPreset *pr = &s_presets[s_preset_idx - 1];
    s_ed_l2_idx = idx;
    if (idx > 0 && (uint32_t)idx <= s_cat_cnt && s_mem)
        lut_str_copy(pr->lut2, sizeof(pr->lut2), s_mem->catalog[idx - 1].fname);
    else
        pr->lut2[0] = '\0';
    lut_apply_all(0);
    lut_save_kv(0);
}

static void on_ed_str2_chg(int32_t v) {
    if (s_preset_idx <= 0 || s_preset_idx > s_preset_cnt) return;
    s_ed_str2 = v;
    s_presets[s_preset_idx - 1].str2 = (uint8_t)v;
    lut_apply_all(0);
    lut_save_kv(0);
}

static void on_ed_style_chg(int32_t v) {
    if (s_preset_idx <= 0 || s_preset_idx > s_preset_cnt) return;
    s_ed_style = v;
    s_presets[s_preset_idx - 1].style = (uint8_t)v;
    lut_apply_style_linkage();
    lut_save_kv(0);
}

/* Preset CRUD (New / Rename via pure-ASCII English Modal + Delete) */
static void on_new_preset_named(int confirmed, const char *text, void *ctx) {
    (void)ctx;
    if (!confirmed || s_preset_cnt >= (int32_t)LUT_MAX_PRESETS) return;
    char nm[16];
    lut_str_copy(nm, sizeof(nm), text);
    if (nm[0] == '\0') {
        uint32_t p = append_str(nm, 0u, sizeof(nm), "PRESET_");
        (void)append_u32(nm, p, sizeof(nm), (uint32_t)(s_preset_cnt + 1));
    }

    S1LutPreset *pr = &s_presets[s_preset_cnt++];
    pr->magic = LUT_PRESET_MAGIC;
    lut_str_copy(pr->name, sizeof(pr->name), nm);
    /* Seed new preset from current Free LUT recipe so creating is effortless! */
    lut_str_copy(pr->lut1, sizeof(pr->lut1), s_free_l1_name);
    lut_str_copy(pr->lut2, sizeof(pr->lut2), s_free_l2_name);
    pr->str1  = (uint8_t)s_free_str1;
    pr->str2  = (uint8_t)s_free_str2;
    pr->style = (uint8_t)s_free_style;
    pr->flags = 0u;

    s_preset_idx = s_preset_cnt;
    lut_apply_all(1);
    lut_save_kv(1);
    if (s_api && s_api->ui_show_toast)
        s_api->ui_show_toast("已新建预设|Preset Created", S1_UI_TOAST_OK);
}

static int act_new_preset(void *ctx) {
    (void)ctx;
    if (s_preset_cnt >= (int32_t)LUT_MAX_PRESETS) {
        if (s_api && s_api->ui_show_toast)
            s_api->ui_show_toast("预设已满 (最多16组)|Max 16 Presets", S1_UI_TOAST_WARN);
        return -1;
    }
    if (s_api && s_api->ui_open_text_input)
        return s_api->ui_open_text_input("新建预设 (纯英文)|New Preset (ASCII)", "", 15u, on_new_preset_named, 0);
    return -1;
}

static void on_rename_preset_done(int confirmed, const char *text, void *ctx) {
    (void)ctx;
    if (!confirmed || !text || !text[0]) return;
    if (s_preset_idx <= 0 || s_preset_idx > s_preset_cnt) return;
    lut_str_copy(s_presets[s_preset_idx - 1].name, sizeof(s_presets[0].name), text);
    lut_save_kv(1);
    if (s_api && s_api->ui_show_toast)
        s_api->ui_show_toast("已重命名预设|Preset Renamed", S1_UI_TOAST_OK);
}

static int act_rename_preset(void *ctx) {
    (void)ctx;
    if (s_preset_idx <= 0 || s_preset_idx > s_preset_cnt) return -1;
    if (s_api && s_api->ui_open_text_input)
        return s_api->ui_open_text_input("重命名预设|Rename Preset",
                                         s_presets[s_preset_idx - 1].name, 15u,
                                         on_rename_preset_done, 0);
    return -1;
}

static int act_delete_preset(void *ctx) {
    (void)ctx;
    if (s_preset_idx <= 0 || s_preset_idx > s_preset_cnt) return -1;
    int32_t del_i = s_preset_idx - 1;
    for (int32_t i = del_i; i + 1 < s_preset_cnt; ++i)
        s_presets[i] = s_presets[i + 1];
    s_preset_cnt--;
    char k[8];
    make_preset_key((uint32_t)s_preset_cnt, k);
    if (s_api && s_api->kv_del) (void)s_api->kv_del(s_kv, k);

    if (s_preset_idx > s_preset_cnt) s_preset_idx = s_preset_cnt;
    lut_apply_all(1);
    lut_save_kv(1);
    if (s_api && s_api->ui_show_toast)
        s_api->ui_show_toast("已删除预设|Preset Deleted", S1_UI_TOAST_INFO);
    return 0;
}

static int on_batch_key_hook(const S1KeyEventInfo *ev, void *ctx) {
    (void)ctx;
    if (s_batch_busy)
        return S1_KEY_CONSUME_ALL;
    if (s_deferred_uitsk_sync) {
        s_deferred_uitsk_sync = 0u;
        lut_apply_style_linkage();
        s1_lv_avio_sync(&s_lv, lv_want_enable());
    }
    /* Immediately flush any debounced Live View LUT switch before capture, confirm, or UI exit! */
    if (s_defer_apply && ev && ev->ev_type == S1_KEY_EV_PRESS) {
        uint16_t k = ev->key_id;
        if (k == S1_KEY_ID_SHUTTER_HALF || k == S1_KEY_ID_SHUTTER_FULL ||
            k == S1_KEY_ID_CENTER       || k == S1_KEY_ID_JOY_CENTER ||
            k == S1_KEY_ID_UP           || k == S1_KEY_ID_JOY_UP ||
            k == S1_KEY_ID_BACK         || k == S1_KEY_ID_BACK_ALT ||
            k == S1_KEY_ID_Q_MENU) {
            lut_flush_deferred();
        }
    }
    return S1_KEY_PASS;
}

/* Pure RAM/SD active-LUT composition safe to invoke from background worker (zero UI/AVIO/Style FW calls!) */
static void lut_prepare_active_from_worker(void) {
    sync_edit_and_float_mirrors();
    sync_ui_visibility();
    if (!s_enabled || !has_active_lut_recipe() || !s_mem)
        return;

    const char *l1, *l2;
    int32_t s1, s2;
    uint8_t st;
    get_active_recipe(&l1, &s1, &l2, &s2, &st);

    uint32_t io_cap = 0u;
    uint8_t *io_ptr = get_dfs_io_buf(&io_cap);
    uint16_t *scratch_beef = s_beef_buf[s_beef_idx ^ 1u];

    if (l1[0] != '\0' && s1 > 0) {
        int idx = find_catalog_by_fname(l1);
        uint8_t rb = 0u;
        if (idx > 0 && lut_load_entry_ex(s_api, &s_mem->catalog[idx - 1], io_ptr, io_cap,
                                         scratch_beef, s_mem->lut1_raw, &s_lut1_grid, &rb, 0, 0, 0, 0) == 0)
            lut_str_copy(s_loaded_l1, sizeof(s_loaded_l1), l1);
        else { s_loaded_l1[0] = '\0'; s_lut1_grid = 0u; return; }
    } else {
        s_loaded_l1[0] = '\0'; s_lut1_grid = 0u;
    }

    if (l2[0] != '\0' && s2 > 0) {
        int idx = find_catalog_by_fname(l2);
        uint8_t rb = 0u;
        if (idx > 0 && lut_load_entry_ex(s_api, &s_mem->catalog[idx - 1], io_ptr, io_cap,
                                         scratch_beef, s_mem->lut2_raw, &s_lut2_grid, &rb, 0, 0, 0, 0) == 0)
            lut_str_copy(s_loaded_l2, sizeof(s_loaded_l2), l2);
        else { s_loaded_l2[0] = '\0'; s_lut2_grid = 0u; return; }
    } else {
        s_loaded_l2[0] = '\0'; s_lut2_grid = 0u;
    }

    const uint32_t *p1 = (s_lut1_grid != 0u && s1 > 0) ? s_mem->lut1_raw : 0;
    const uint32_t *p2 = (s_lut2_grid != 0u && s2 > 0) ? s_mem->lut2_raw : 0;
    if (!p1 && !p2) return;

    uint8_t next_idx = (uint8_t)(s_beef_idx ^ 1u);
    uint16_t *next_beef = s_beef_buf[next_idx];
    s_comp_grid = s1_lut_compose_dual_ex(
        p1, s_lut1_grid, s1,
        p2, s_lut2_grid, s2,
        s_bake_prec ? 33u : 17u,
        s_mem->comp_ycbcr, s_mem->comp_ycbcr17, s_mem->y17_hot,
        next_beef, &s_comp_is_mono
    );

#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif
    if (s_api && s_api->dcache_clean)
        s_api->dcache_clean((uint32_t)(uintptr_t)next_beef, S1L_BEEF9_BYTES);

    s_beef_idx = next_idx;
    s1_lv_avio_set_buf(&s_lv, next_beef);
    if (!s1_lv_is_playback(&s_lv)) {
        s1_lv_bind_slot1(&s_lv);
        s_lv.applied = 1u;
    } else {
        s1_lv_restore_slot1(&s_lv);
        s_lv.applied = 0u;
    }
    s_lv.pending_disable = 0u;
    s_lv.pending_dirty   = 1u;
    s1_lv_mark_force_dirty(&s_lv);
    s_comp_ready = 1u;
    s_beef_ready = 1u;

    if (s_api && s_api->photo_bump_cfg_gen)
        s_api->photo_bump_cfg_gen();
    sync_photo_active(1);
    s_deferred_uitsk_sync = 1u;
}

typedef struct {
    uint32_t idx;
    uint32_t total;
    const char *label;
} S1BatchProgCtx;

static const char k_batch_title[] = "生成高速缓存 (勿操作)|Building LUT Cache";

static void batch_on_file_prog(uint32_t phase_pct, void *vctx) {
    const S1BatchProgCtx *bc = (const S1BatchProgCtx *)vctx;
    if (!bc || !s_api || !s_api->ui_set_progress || bc->total == 0u) return;
    uint32_t overall = (bc->idx * 100u + phase_pct) / bc->total;
    if (overall > 99u) overall = 99u;
    s_api->ui_set_progress(1, (uint16_t)(bc->idx + 1u), (uint16_t)bc->total, (uint8_t)overall,
                           k_batch_title, bc->label);
}

static int lut_batch_worker_body(int is_async) {
    if (!s_api || !s_mem) return -1;

    uint32_t io_cap = 0u;
    uint8_t *io_ptr = get_dfs_io_buf(&io_cap);

    uint32_t built_cnt = 0u, already_cnt = 0u, fail_cnt = 0u;
    uint16_t *scratch_beef = s_beef_buf[s_beef_idx ^ 1u];

    for (uint32_t i = 0u; i < s_cat_cnt; ++i) {
        const S1LutCatalogEntry *e = &s_mem->catalog[i];
        const char *lbl = e->title[0] ? e->title : e->fname;
        uint8_t pct0 = (uint8_t)((i * 100u) / s_cat_cnt);
        if (s_api->ui_set_progress) {
            s_api->ui_set_progress(1, (uint16_t)(i + 1u), (uint16_t)s_cat_cnt, pct0,
                                   k_batch_title, lbl);
        }
        if (s_api->yield_ms)
            s_api->yield_ms(2u);

        if (e->fmt == S1_LUT_FMT_S1L) {
            already_cnt++;
        } else {
            S1BatchProgCtx bpc = { i, s_cat_cnt, lbl };
            uint32_t tmp_grid = 0u;
            uint8_t rebaked = 0u;
            /* Run single-core inside pinned s_batch_tid (smp = 0) to eliminate nested
             * 3-core SMP task re-pinning / TCB state races (~4 ms per 33^3 cube)! */
            int rc = lut_load_entry_ex(s_api, e, io_ptr, io_cap, scratch_beef,
                                       s_mem->lut1_raw, &tmp_grid, &rebaked,
                                       1 /* allow_bake */, 0 /* single-core */,
                                       batch_on_file_prog, &bpc);
            if (rc == 0) {
                if (rebaked) built_cnt++;
                else         already_cnt++;
            } else {
                fail_cnt++;
            }
        }

        uint8_t pct1 = (uint8_t)(((i + 1u) * 100u) / s_cat_cnt);
        if (s_api->ui_set_progress) {
            s_api->ui_set_progress(1, (uint16_t)(i + 1u), (uint16_t)s_cat_cnt, pct1,
                                   k_batch_title, lbl);
        }
        /* Yield between files so Linux sub-CPU dfs daemon flushes exFAT metadata cleanly */
        if (s_api->yield_ms)
            s_api->yield_ms(4u);
    }

    s_loaded_l1[0] = '\0'; s_lut1_grid = 0u;

    if (is_async) {
        lut_prepare_active_from_worker();
#ifndef S1_HOST_TEST
        __sync_lock_release(&s_reconfig_busy);
#else
        s_reconfig_busy = 0u;
#endif
    } else {
#ifndef S1_HOST_TEST
        __sync_lock_release(&s_reconfig_busy);
#else
        s_reconfig_busy = 0u;
#endif
        lut_apply_all(1);
    }

    if (s_api->ui_show_toast) {
        uint32_t p = 0u;
        if (fail_cnt > 0u) {
            p = append_str(s_batch_msg, p, sizeof(s_batch_msg), "缓存完成: 新建 ");
            p = append_u32(s_batch_msg, p, sizeof(s_batch_msg), built_cnt);
            p = append_str(s_batch_msg, p, sizeof(s_batch_msg), " 失败 ");
            p = append_u32(s_batch_msg, p, sizeof(s_batch_msg), fail_cnt);
            p = append_str(s_batch_msg, p, sizeof(s_batch_msg), "|Cache: ");
            p = append_u32(s_batch_msg, p, sizeof(s_batch_msg), built_cnt);
            p = append_str(s_batch_msg, p, sizeof(s_batch_msg), " ok ");
            p = append_u32(s_batch_msg, p, sizeof(s_batch_msg), fail_cnt);
            (void)append_str(s_batch_msg, p, sizeof(s_batch_msg), " fail");
            s_api->ui_show_toast(s_batch_msg, S1_UI_TOAST_WARN);
        } else if (built_cnt > 0u) {
            p = append_str(s_batch_msg, p, sizeof(s_batch_msg), "缓存生成完成: 新增 ");
            p = append_u32(s_batch_msg, p, sizeof(s_batch_msg), built_cnt);
            p = append_str(s_batch_msg, p, sizeof(s_batch_msg), " 个|Cache Built: ");
            p = append_u32(s_batch_msg, p, sizeof(s_batch_msg), built_cnt);
            (void)append_str(s_batch_msg, p, sizeof(s_batch_msg), " new");
            s_api->ui_show_toast(s_batch_msg, S1_UI_TOAST_OK);
        } else {
            p = append_str(s_batch_msg, p, sizeof(s_batch_msg), "全部 ");
            p = append_u32(s_batch_msg, p, sizeof(s_batch_msg), already_cnt);
            p = append_str(s_batch_msg, p, sizeof(s_batch_msg), " 个LUT已有高速缓存|All ");
            p = append_u32(s_batch_msg, p, sizeof(s_batch_msg), already_cnt);
            (void)append_str(s_batch_msg, p, sizeof(s_batch_msg), " LUTs Cached");
            s_api->ui_show_toast(s_batch_msg, S1_UI_TOAST_OK);
        }
    }

    if (s_api->ui_set_progress)
        s_api->ui_set_progress(0, 0u, 0u, 0u, 0, 0);
#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif
    s_batch_busy = 0u;
#ifndef S1_HOST_TEST
    /* One-shot post-expiry Menu dirty poke once UI timer advances >= 82 ticks (~1.06s > 77)
     * so the 1-second completion Toast auto-clears from static Menu even with no key input! */
    if (is_async && s_api->yield_ms) {
        uint32_t t0 = *(const volatile uint32_t *)(uintptr_t)0x026D6E2Cu;
        for (uint32_t w = 0u; w < 40u && !s_batch_busy; ++w) {
            if ((int32_t)(*(const volatile uint32_t *)(uintptr_t)0x026D6E2Cu - t0) >= 82)
                break;
            s_api->yield_ms(50u);
        }
        if (!s_batch_busy)
            *(volatile uint32_t *)(uintptr_t)0x026D22D8u = 1u;
    }
#endif
    return (fail_cnt == 0u) ? 0 : -1;
}

#ifndef S1_HOST_TEST
static void lut_batch_aux_entry(void *ctx) {
    (void)ctx;
    (void)lut_batch_worker_body(1);
}

/* Reuse dormant SMP worker 0 (TID 297, 8 KiB stack) for async batch cache generation so
 * we NEVER consume DC-S1's 3rd free TID -> photo baking ALWAYS gets full 3-Core SMP (3C)! */
static int lut_batch_launch_async(void) {
    if (!s_mem) return 0;
    return s1_smp_pool_launch_aux(&s_smp, s_api, lut_batch_aux_entry, 0);
}
#endif

static int act_build_lut_cache(void *ctx) {
    (void)ctx;
    if (!s_api) return -1;
#ifndef S1_HOST_TEST
    if (__sync_lock_test_and_set(&s_reconfig_busy, 1u) != 0u)
        return -1;
#else
    if (s_reconfig_busy != 0u)
        return -1;
    s_reconfig_busy = 1u;
#endif

    /* Reject user buttons/dials during batch cache generation (preserving hardware power switch!) */
    s_batch_busy = 1u;

    /* Rescan catalog if empty so newly inserted card LUTs are picked up automatically */
    if (s_cat_cnt == 0u)
        lut_scan_catalog();

    if (!s_mem || s_cat_cnt == 0u) {
        s_batch_busy = 0u;
#ifndef S1_HOST_TEST
        __sync_lock_release(&s_reconfig_busy);
#else
        s_reconfig_busy = 0u;
#endif
        if (s_api->ui_show_toast)
            s_api->ui_show_toast("LUT 目录无可用文件|No LUTs Found", S1_UI_TOAST_WARN);
        return 0;
    }

    /* Pause Live View & drain CDU ON uiTSK BEFORE spawning s_batch_tid! */
    s_comp_ready = 0u;
    s_beef_ready = 0u;
    sync_photo_active(0);
    s1_lv_avio_sync(&s_lv, 0);
    s_loaded_l1[0] = '\0'; s_lut1_grid = 0u;
    s_loaded_l2[0] = '\0'; s_lut2_grid = 0u;

    /* Pre-allocate Uncached 16 KiB dfs IO buffer on uiTSK before worker starts */
    (void)get_dfs_io_buf(0);

    /* Show initial 0% Progress Bar Modal BEFORE returning to uiTSK! */
    const char *first_lbl = s_mem->catalog[0].title[0] ? s_mem->catalog[0].title : s_mem->catalog[0].fname;
    if (s_api->ui_set_progress) {
        s_api->ui_set_progress(1, 1u, (uint16_t)s_cat_cnt, 0u,
                               k_batch_title, first_lbl);
    }
    if (s_api->ui_invalidate)
        s_api->ui_invalidate();

#ifndef S1_HOST_TEST
    if (lut_batch_launch_async())
        return 0; /* uiTSK returns immediately -> PB1 repaints live Progress Bar Modal! */
#endif
    return lut_batch_worker_body(0);
}

static int act_rescan_luts(void *ctx) {
    (void)ctx;
    if (!s_api) return -1;
#ifndef S1_HOST_TEST
    if (__sync_lock_test_and_set(&s_reconfig_busy, 1u) != 0u)
        return -1;
#else
    if (s_reconfig_busy != 0u)
        return -1;
    s_reconfig_busy = 1u;
#endif
    /* Drain any active CDU bake BEFORE lut_scan_manifest() reuses s_mem->lut1_raw & catalog[]! */
    s_comp_ready = 0u;
    sync_photo_active(0);
    s_loaded_l1[0] = '\0'; s_lut1_grid = 0u;
    s_loaded_l2[0] = '\0'; s_lut2_grid = 0u;
    lut_scan_catalog();
#ifndef S1_HOST_TEST
    __sync_lock_release(&s_reconfig_busy);
#else
    s_reconfig_busy = 0u;
#endif
    lut_apply_all(0);
    /* Preserve any LUT_ERR_NO_CACHE / read-error toast emitted by lut_apply_all(0)! */
    if (s_last_apply_rc == 0 && s_api->ui_show_toast)
        s_api->ui_show_toast(s_cat_cnt > 0u ? "已刷新 LUT 列表|LUTs Refreshed" : "LUT 目录无可用文件|No LUTs Found",
                             s_cat_cnt > 0u ? S1_UI_TOAST_OK : S1_UI_TOAST_WARN);
    return 0;
}

static void fmt_edit_preset_summary(char *buf, uint32_t cap) {
    if (s_preset_idx > 0 && s_preset_idx <= s_preset_cnt)
        lut_str_copy(buf, cap, s_presets[s_preset_idx - 1].name);
    else
        lut_str_copy(buf, cap, "--");
}

static void fmt_lut_status(char *buf, uint32_t cap) {
    uint32_t p = 0u;
    p = append_str(buf, p, cap, "A:");
    p = append_u32(buf, p, cap, s_cat_cnt_a);
    if (s_cat_cnt == 0u || s_cat_cnt_b > 0u) {
        p = append_str(buf, p, cap, " B:");
        p = append_u32(buf, p, cap, s_cat_cnt_b);
    }
    if (s_cat_cnt_c > 0u) {
        p = append_str(buf, p, cap, " C:");
        p = append_u32(buf, p, cap, s_cat_cnt_c);
    }
    p = append_str(buf, p, cap, " PR:");
    p = append_u32(buf, p, cap, (uint32_t)s_preset_cnt);
    if (!s_mem) {
        (void)append_str(buf, p, cap, " NOHEAP");
    } else if (s_cat_cnt == 0u) {
        p = append_str(buf, p, cap, " R(");
        p = append_str(buf, p, cap, s_scan_rc_a < 0 ? "-" : "+");
        p = append_str(buf, p, cap, s_scan_rc_b < 0 ? "-" : "+");
        p = append_str(buf, p, cap, s_scan_rc_c < 0 ? "-" : "+");
        (void)append_str(buf, p, cap, ")");
    } else if (s_enabled && s_comp_ready) {
        if (s_smp.state == 0u)
            s1_smp_pool_warmup(&s_smp);
        p = append_str(buf, p, cap, " ");
        p = append_u32(buf, p, cap, s_comp_grid);
        p = append_str(buf, p, cap, "^3");
        if (s_comp_is_mono) p = append_str(buf, p, cap, "M");
        p = append_str(buf, p, cap, " SH:");
        p = append_u32(buf, p, cap, s_baked_shots);
        if (s_pb_cdu_skips > 0u) {
            p = append_str(buf, p, cap, " PB:");
            p = append_u32(buf, p, cap, s_pb_cdu_skips);
        }
        if (s_api && s_api->photo_get_stats) {
            S1PhotoStats pst;
            s_api->photo_get_stats(&pst);
            if (pst.err_addr > 0u || pst.err_geom > 0u) {
                p = append_str(buf, p, cap, " E:");
                p = append_u32(buf, p, cap, pst.err_addr);
                p = append_str(buf, p, cap, "/");
                p = append_u32(buf, p, cap, pst.err_geom);
                if (pst.last_err_w > 0u) {
                    p = append_str(buf, p, cap, " ");
                    p = append_u32(buf, p, cap, pst.last_err_w);
                    p = append_str(buf, p, cap, "x");
                    p = append_u32(buf, p, cap, pst.last_err_h);
                    p = append_str(buf, p, cap, "@");
                    static const char k_hx[16] = "0123456789ABCDEF";
                    for (int sh = 28; sh >= 0 && p + 1u < cap; sh -= 4)
                        buf[p++] = k_hx[(pst.last_err_y_dma >> sh) & 0xFu];
                    if (cap > 0u) buf[p] = '\0';
                }
            }
        }
        p = append_str(buf, p, cap, " ");
        p = append_u32(buf, p, cap, (uint32_t)(1u + s_smp.workers));
        p = append_str(buf, p, cap, "C");
        if (s_smp.workers == 0u && s_smp.fail_code != 0u && p + 2u < cap) {
            buf[p++] = ':';
            buf[p++] = (char)s_smp.fail_code;
            buf[p]   = '\0';
        }
        if (s_last_bake_ms > 0u) {
            p = append_str(buf, p, cap, " ");
            p = append_u32(buf, p, cap, s_last_bake_ms);
            p = append_str(buf, p, cap, "ms");
        }
#ifndef S1_HOST_TEST
        if (s_api && s_api->heap_get_stats) {
            S1HeapStats hst;
            s_api->heap_get_stats(&hst);
            if (hst.pool_base >= 0x16100000u)
                (void)append_str(buf, p, cap, "U");
        }
#endif
    } else if (s_enabled && s_last_apply_rc == LUT_ERR_NO_CACHE && s_lut_parse_scratch.last_cache_rc != 0) {
        p = append_str(buf, p, cap, " NOCACHE(");
        int32_t cr = s_lut_parse_scratch.last_cache_rc;
        if (cr < 0) { p = append_str(buf, p, cap, "-"); cr = -cr; }
        p = append_u32(buf, p, cap, (uint32_t)cr);
        (void)append_str(buf, p, cap, ")");
    } else {
        (void)append_str(buf, p, cap, " BYPASS");
    }
}

/* --- Declarative UI Tables (Mutable so sync_ui_visibility() toggles S1_UI_FLAG_HIDDEN) --- */
static S1UiItem s_edit_preset_items[] = {
    {
        .type = S1_UI_ACTION, .flags = 0u, .persist_id = 0u,
        .label = "预设名称 (纯英文)|Preset Name",
        .u.action = { "重命名|Rename", act_rename_preset, 0 }
    },
    {
        .type = S1_UI_PICKER, .flags = 0u, .persist_id = 0u,
        .label = "LUT 1",
        .u.picker = { &s_ed_l1_idx, 0, 0u, pick_lut_count, pick_lut_label, 0, on_ed_l1_chg }
    },
    {
        .type = S1_UI_INT, .flags = 0u, .persist_id = 0u,
        .label = "LUT 1 强度|LUT 1 Strength",
        .u.num = { &s_ed_str1, 0, 100, 5, 4, 0, "%", on_ed_str1_chg }
    },
    {
        .type = S1_UI_PICKER, .flags = 0u, .persist_id = 0u,
        .label = "LUT 2",
        .u.picker = { &s_ed_l2_idx, 0, 0u, pick_lut_count, pick_lut_label, 0, on_ed_l2_chg }
    },
    {
        .type = S1_UI_INT, .flags = 0u, .persist_id = 0u,
        .label = "LUT 2 强度|LUT 2 Strength",
        .u.num = { &s_ed_str2, 0, 100, 5, 4, 0, "%", on_ed_str2_chg }
    },
    {
        .type = S1_UI_PICKER, .flags = 0u, .persist_id = 0u,
        .label = "目标照片格调|Target Style",
        .u.picker = { &s_ed_style, 0, 0u, pick_style_count, pick_style_label, 0, on_ed_style_chg }
    },
};

static const S1UiPage s_edit_preset_page = {
    .title = "编辑预设|Edit Preset",
    .items = s_edit_preset_items,
    .count = (uint16_t)(sizeof(s_edit_preset_items) / sizeof(s_edit_preset_items[0])),
};

/* Main Menu Indices */
enum {
    MI_ENABLE = 0,
    MI_MODE,
    MI_FREE_L1,
    MI_FREE_S1,
    MI_FREE_L2,
    MI_FREE_S2,
    MI_FREE_STYLE,
    MI_PR_ACTIVE,
    MI_PR_NEW,
    MI_PR_EDIT,
    MI_PR_DEL,
    MI_STYLE_LINK,
    MI_DITHER,
    MI_PREC,
    MI_RESCAN,
    MI_BUILD_CACHE,
    MI_STATUS,
    MI_COUNT
};

static S1UiItem s_main_items[MI_COUNT] = {
    [MI_ENABLE] = {
        .type = S1_UI_TOGGLE, .flags = 0u, .persist_id = 0u,
        .label = "启用 LUT (监看+直出)|Enable LUT",
        .u.toggle = { &s_enabled, on_enabled_chg }
    },
    [MI_MODE] = {
        .type = S1_UI_ENUM, .flags = 0u, .persist_id = 0u,
        .label = "工作模式|Work Mode",
        .u.enm = { &s_work_mode, k_work_mode_opts, 2u, on_work_mode_chg }
    },
    [MI_FREE_L1] = {
        .type = S1_UI_PICKER, .flags = 0u, .persist_id = 0u,
        .label = "LUT 1",
        .u.picker = { &s_free_l1_idx, 0, 0u, pick_lut_count, pick_lut_label, 0, on_free_l1_chg }
    },
    [MI_FREE_S1] = {
        .type = S1_UI_INT, .flags = 0u, .persist_id = 0u,
        .label = "LUT 1 强度|LUT 1 Strength",
        .u.num = { &s_free_str1, 0, 100, 5, 4, 0, "%", on_free_str1_chg }
    },
    [MI_FREE_L2] = {
        .type = S1_UI_PICKER, .flags = 0u, .persist_id = 0u,
        .label = "LUT 2 (叠加)|LUT 2 (Stack)",
        .u.picker = { &s_free_l2_idx, 0, 0u, pick_lut_count, pick_lut_label, 0, on_free_l2_chg }
    },
    [MI_FREE_S2] = {
        .type = S1_UI_INT, .flags = 0u, .persist_id = 0u,
        .label = "LUT 2 强度|LUT 2 Strength",
        .u.num = { &s_free_str2, 0, 100, 5, 4, 0, "%", on_free_str2_chg }
    },
    [MI_FREE_STYLE] = {
        .type = S1_UI_PICKER, .flags = 0u, .persist_id = 0u,
        .label = "LUT 1 目标格调|LUT 1 Style",
        .u.picker = { &s_free_style, 0, 0u, pick_style_count, pick_style_label, 0, on_free_style_chg }
    },
    [MI_PR_ACTIVE] = {
        .type = S1_UI_PICKER, .flags = 0u, .persist_id = 0u,
        .label = "当前预设|Active Preset",
        .u.picker = { &s_preset_idx, 0, 0u, pick_preset_count, pick_preset_label, 0, on_preset_sel_chg }
    },
    [MI_PR_NEW] = {
        .type = S1_UI_ACTION, .flags = 0u, .persist_id = 0u,
        .label = "新建预设|New Preset",
        .u.action = { "新建|Add", act_new_preset, 0 }
    },
    [MI_PR_EDIT] = {
        .type = S1_UI_SUBPAGE, .flags = 0u, .persist_id = 0u,
        .label = "编辑当前预设|Edit Preset",
        .u.subpage = { &s_edit_preset_page, fmt_edit_preset_summary }
    },
    [MI_PR_DEL] = {
        .type = S1_UI_ACTION, .flags = S1_UI_FLAG_CONFIRM, .persist_id = 0u,
        .label = "删除当前预设|Delete Preset",
        .u.action = { "删除|Delete", act_delete_preset, 0 }
    },
    [MI_STYLE_LINK] = {
        .type = S1_UI_TOGGLE, .flags = 0u, .persist_id = 0u,
        .label = "照片格调联动|Style Linkage",
        .u.toggle = { &s_style_link, on_style_link_chg }
    },
    [MI_DITHER] = {
        .type = S1_UI_TOGGLE, .flags = 0u, .persist_id = 0u,
        .label = "Bayer 防断层|Bayer Dither",
        .u.toggle = { &s_dither, on_dither_chg }
    },
    [MI_PREC] = {
        .type = S1_UI_ENUM, .flags = 0u, .persist_id = 0u,
        .label = "直出精度|Bake Precision",
        .u.enm = { &s_bake_prec, k_prec_opts, 2u, on_prec_chg }
    },
    [MI_RESCAN] = {
        .type = S1_UI_ACTION, .flags = 0u, .persist_id = 0u,
        .label = "刷新卡内 LUT|Rescan LUTs",
        .u.action = { "扫描|Scan", act_rescan_luts, 0 }
    },
    [MI_BUILD_CACHE] = {
        .type = S1_UI_ACTION, .flags = 0u, .persist_id = 0u,
        .label = "生成高速缓存|Build LUT Cache",
        .u.action = { "生成|Build", act_build_lut_cache, 0 }
    },
    [MI_STATUS] = {
        .type = S1_UI_INFO, .flags = 0u, .persist_id = 0u,
        .label = "运行状态|Status",
        .u.info = { 500u, fmt_lut_status }
    },
};

/* 2-Row Live View Quick Float Strip (Row 1 adaptive, Row 2 adjusts focused Row 1 item!) */
enum {
    FI_ENABLE = 0,
    FI_MODE,
    FI_PRESET,
    FI_LUT1,
    FI_STR1,
    FI_LUT2,
    FI_STR2,
    FI_STYLE_LINK,
    FI_FREE_STYLE,
    FI_COUNT
};

static S1UiItem s_float_items[FI_COUNT] = {
    [FI_ENABLE] = {
        .type = S1_UI_TOGGLE, .flags = 0u, .persist_id = 0u,
        .label = "LUT开关|LUT",
        .u.toggle = { &s_enabled, on_enabled_chg }
    },
    [FI_MODE] = {
        .type = S1_UI_ENUM, .flags = 0u, .persist_id = 0u,
        .label = "模式|Mode",
        .u.enm = { &s_work_mode, k_work_mode_opts, 2u, on_work_mode_chg }
    },
    [FI_PRESET] = {
        .type = S1_UI_PICKER, .flags = 0u, .persist_id = 0u,
        .label = "当前预设|Preset",
        .u.picker = { &s_preset_idx, 0, 0u, pick_preset_count, pick_preset_label, 0, on_preset_sel_chg }
    },
    [FI_LUT1] = {
        .type = S1_UI_PICKER, .flags = 0u, .persist_id = 0u,
        .label = "LUT 1",
        .u.picker = { &s_free_l1_idx, 0, 0u, pick_lut_count, pick_lut_label, 0, on_free_l1_chg }
    },
    [FI_STR1] = {
        .type = S1_UI_INT, .flags = 0u, .persist_id = 0u,
        .label = "LUT1强度|Str 1",
        .u.num = { &s_flt_str1, 0, 100, 5, 4, 0, "%", on_float_str1_chg }
    },
    [FI_LUT2] = {
        .type = S1_UI_PICKER, .flags = 0u, .persist_id = 0u,
        .label = "LUT 2",
        .u.picker = { &s_free_l2_idx, 0, 0u, pick_lut_count, pick_lut_label, 0, on_free_l2_chg }
    },
    [FI_STR2] = {
        .type = S1_UI_INT, .flags = 0u, .persist_id = 0u,
        .label = "LUT2强度|Str 2",
        .u.num = { &s_flt_str2, 0, 100, 5, 4, 0, "%", on_float_str2_chg }
    },
    [FI_STYLE_LINK] = {
        .type = S1_UI_TOGGLE, .flags = 0u, .persist_id = 0u,
        .label = "格调联动|Link",
        .u.toggle = { &s_style_link, on_style_link_chg }
    },
    [FI_FREE_STYLE] = {
        .type = S1_UI_PICKER, .flags = 0u, .persist_id = 0u,
        .label = "目标格调|Style",
        .u.picker = { &s_free_style, 0, 0u, pick_style_count, pick_style_label, 0, on_free_style_chg }
    },
};

static void set_hidden(S1UiItem *it, int hide) {
    if (hide) it->flags |= S1_UI_FLAG_HIDDEN;
    else      it->flags &= (uint8_t)~S1_UI_FLAG_HIDDEN;
}

static void sync_ui_visibility(void) {
    int is_free = (s_work_mode == LUT_WORK_FREE);
    int has_pr  = (!is_free && s_preset_idx > 0 && s_preset_idx <= s_preset_cnt);

    /* Main Menu adaptive rows */
    set_hidden(&s_main_items[MI_FREE_L1],    !is_free);
    set_hidden(&s_main_items[MI_FREE_S1],    !is_free);
    set_hidden(&s_main_items[MI_FREE_L2],    !is_free);
    set_hidden(&s_main_items[MI_FREE_S2],    !is_free);
    set_hidden(&s_main_items[MI_FREE_STYLE], !is_free);

    set_hidden(&s_main_items[MI_PR_ACTIVE],  is_free);
    set_hidden(&s_main_items[MI_PR_NEW],     is_free);
    set_hidden(&s_main_items[MI_PR_EDIT],    !has_pr);
    set_hidden(&s_main_items[MI_PR_DEL],     !has_pr);

    /* 2-Row Float adaptive strip:
     *   Free  : | LUT开关 | 模式 | LUT 1 | LUT1强度 | LUT 2 | LUT2强度 | 格调联动 | 目标格调 |
     *   Preset: | LUT开关 | 模式 | 当前预设 | (LUT1强度 | LUT2强度 when preset active) | 格调联动 | */
    set_hidden(&s_float_items[FI_PRESET],     is_free);
    set_hidden(&s_float_items[FI_LUT1],       !is_free);
    set_hidden(&s_float_items[FI_STR1],       (!is_free && !has_pr));
    set_hidden(&s_float_items[FI_LUT2],       !is_free);
    set_hidden(&s_float_items[FI_STR2],       (!is_free && !has_pr));
    set_hidden(&s_float_items[FI_FREE_STYLE], !is_free);
}

static const S1UiPluginDesc s_lut_ui_desc = {
    .tab_title        = "LUT",
    .main_items       = s_main_items,
    .main_count       = (uint16_t)MI_COUNT,
    .float_items      = s_float_items,
    .float_count      = (uint16_t)FI_COUNT,
    .default_hotkey   = S1_KEY_FN1,
    .default_float_en = 1u,
};

#ifndef S1_HOST_TEST
__attribute__((section(".text.plugin_init")))
#endif
int plugin_init(const S1SdkApi *api) {
    if (!api || api->abi_major != 2u || api->abi_minor < 2u || !api->ui_register_plugin)
        return -1;

    s_api = api;
    s_kv  = api->kv_open_self ? api->kv_open_self() : S1_KV_INVALID_HANDLE;
    s_beef_idx = 0u;
    s_reconfig_busy = 0u;
    s1_lv_avio_init(&s_lv, api, s_beef_buf[0]);

    /* Load saved settings & presets (initially empty if none saved), then scan A:\LUT\ & B:\LUT\ */
    lut_load_kv();
    lut_scan_catalog();
    sync_edit_and_float_mirrors();
    sync_ui_visibility();

    /* Install verified %4 == 0 AVIO Live View 9^3 LUT BL hooks & uiTSK scheduler tick */
    s_defer_mode_en  = 0u;
    s_defer_apply    = 0u;
    s_defer_style    = 0u;
    s_defer_hb_ticks = 0u;
    s_sched_hb_id    = S1_SCHED_INVALID_ID;
    if (api->hook_bl) {
        (void)api->hook_bl(S1_SITE_LV_STYLE_GATE, (void *)hook_lv_style_gate,
                           &s_hid_style_gate, (void **)&s_next_style_gate);
        (void)api->hook_bl(S1_SITE_LV_LUT_APPLY, (void *)hook_lv_lut_apply,
                           &s_hid_lv_apply, (void **)&s_next_lv_apply);
        (void)api->hook_bl(S1_SITE_AVIO_HW_LUT_PUSH, (void *)hook_avio_hw_lut,
                           &s_hid_hw_lut, (void **)&s_next_hw_lut);
        (void)api->hook_bl(S1_SITE_PLAYBACK_ENTER, (void *)hook_pb_enter,
                           &s_hid_pb_enter, (void **)&s_next_pb_enter);
    }
    if (api->abi_minor >= 3u && api->sched_add_timer) {
        s_sched_hb_id = api->sched_add_timer(0u, lut_sched_hb_cb, 0);
        if (s_sched_hb_id != S1_SCHED_INVALID_ID) {
#ifndef S1_HOST_TEST
            s_defer_mode_en = 1u;
#endif
        }
    } else if (api->hook_bl) {
        if (api->hook_bl(S1_SITE_UI_HEARTBEAT, (void *)hook_ui_heartbeat,
                         &s_hid_ui_hb, (void **)&s_next_ui_hb) == S1_HOOK_OK) {
#ifndef S1_HOST_TEST
            s_defer_mode_en = 1u;
#endif
        }
    }

    /* Register permanent batch key-lockout & uiTSK deferred sync hook (zero cross-thread register/unregister!).
     * IMPORTANT: Do NOT include S1_KEY_EV_LONG_PRESS on S1_KEY_ID_ANY, otherwise s1_key would
     * defer rising edges on every button across all screens! */
    if (api->key_register) {
        S1KeyHookSpec lk = {
            .key_id        = S1_KEY_ID_ANY,
            .events        = S1_KEY_EV_PRESS | S1_KEY_EV_REPEAT | S1_KEY_EV_RELEASE,
            .scope         = S1_KEY_SCOPE_ALL,
            .long_press_ms = 0u,
            .priority      = 255u,
            .reserved      = 0u,
            .cb            = on_batch_key_hook,
            .ctx           = 0,
        };
        (void)api->key_register(&lk);
    }

    /* Register SOOC JPEG Direct-YCbCr baker with Core Photo Pipeline Service */
    if (api->photo_register) {
        S1PhotoEffectSpec pspec;
        pspec.plugin_fourcc = 0x4C555450u; /* "LUTP" */
        pspec.flags         = S1_PHOTO_FLAG_DECIMATED_NV16 | S1_PHOTO_FLAG_NV12 | S1_PHOTO_FLAG_HIGHRES_JPEG;
        pspec.min_w         = 64u;
        pspec.min_h         = 48u;
        pspec.ctx           = 0;
        pspec.process       = lut_on_photo_pass;
        s_photo_h = api->photo_register(&pspec);
    }

    if (api->ui_register_plugin(&s_lut_ui_desc) < 0)
        return -2;

    /* Apply persisted LUT silently on boot (avoid jarring style switch mid-boot) */
    if (s_enabled && has_active_lut_recipe())
        lut_apply_all(0);

    if (api->log_str) api->log_str("LUT_PLUGIN_OK");
    return 0;
}
