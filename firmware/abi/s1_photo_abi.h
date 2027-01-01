/* Lutista+ (DC-S1 V2.40) Core Photo Processing Pipeline Service ABI (v2.2).
 *
 * Plan-Once / Execute-Tight architecture:
 *   - Core owns the CDU JPEG encoder hook (0x005E00E0) and Still-DAG builder
 *     hooks (0x0025B18C / 0x0025B158 / 0x0025B178), fair CH0/CH1 ticket lock,
 *     verified MC892 MMU (0x00D18358) phys->CPU VA mapping, and 8-slot LRU
 *     exact-once pass planner (rate-control decimated estimate + remainder).
 *   - Plugins register a single per-pass callback receiving zero-overhead
 *     S1PhotoSlice descriptors (0% callback overhead inside NEON/SMP loops).
 */
#ifndef S1_PHOTO_ABI_H
#define S1_PHOTO_ABI_H

#include <stdint.h>

typedef int32_t S1PhotoHandle;
#define S1_PHOTO_INVALID_HANDLE     (-1)
#define S1_PHOTO_MAX_EFFECTS        8u
#define S1_PHOTO_MAX_SLICES         8u

/* Photo effect capability flags */
#define S1_PHOTO_FLAG_DECIMATED_NV16 (1u << 0) /* Can bake strided NV16 rate-control estimate passes */
#define S1_PHOTO_FLAG_NV12           (1u << 1) /* Can bake NV12 (4:2:0) full frames */
#define S1_PHOTO_FLAG_NO_DAG_SERIAL  (1u << 2) /* Does not mutate Main YUV in place; skip DAG serialize */
#define S1_PHOTO_FLAG_HIGHRES_JPEG   (1u << 3) /* Supports 96MP/48MP High-Res XL/LL JPEG layouts */
#define S1_PHOTO_FLAG_FULL_FRAME     (1u << 4) /* Needs contiguous full frame (2D spatial glow): skip decimated Pass-1 */

/* Single contiguous or strided YUV slice to process in-place */
typedef struct S1PhotoSlice {
    uint32_t y_va;      /* CPU VA of row 0 in this slice */
    uint32_t c_va;      /* CPU VA of chroma row 0 in this slice */
    uint32_t h;         /* Number of luma rows in this slice */
    uint32_t ys;        /* Byte stride between consecutive luma rows in this slice */
    uint32_t cs;        /* Byte stride between consecutive chroma rows in this slice */
    uint32_t dith_mul;  /* 2x2 Bayer parity multiplier (k & 1) */
    uint32_t dith_add;  /* 2x2 Bayer parity offset (ph & 1) */
    uint32_t phys_row0; /* Physical row index of slice row 0 in full frame */
    uint32_t phys_step; /* Physical row step between slice rows (1=full, 2..8=decimated) */
} S1PhotoSlice;

/* Per-encode pass descriptor handed to registered photo plugin effects */
typedef struct S1PhotoPass {
    uint32_t     w;               /* Frame width in pixels (even) */
    uint32_t     h;               /* Raw CDU param height */
    uint32_t     bake_h;          /* Safe clamped luma height */
    uint32_t     phys_h;          /* Full physical frame height */
    uint32_t     row_span;        /* (w + 31) & ~31 bytes per row */
    uint32_t     y_va;            /* Base Y plane CPU VA */
    uint32_t     c_va;            /* Base C plane CPU VA */
    uint32_t     y_stride;        /* Raw CDU Y stride (128B-aligned) */
    uint32_t     c_stride;        /* Raw CDU C stride (128B-aligned) */
    int          y_cached;        /* 1 if y_va is in Bank 0 cached region (needs DCCIMVAC/DCCMVAC) */
    int          c_cached;        /* 1 if c_va is in Bank 0 cached region */
    uint8_t      is_nv16;         /* 1 = NV16 (4:2:2), 0 = NV12 (4:2:0) */
    uint8_t      is_est;          /* 1 = rate-control estimate pass */
    uint8_t      decimated;       /* 1 = strided decimated estimate pass */
    uint8_t      ch;              /* Hardware CDU channel (0 or 1) */
    uint32_t     est_k;           /* Decimation factor (1 = full, 2..8 = decimated) */
    uint32_t     skip_step;       /* >1 on Pass-2 remainder after Pass-1 decimated bake */
    uint8_t      photo_style_raw; /* Live DC-S1 V2.40 Photo Style byte (0x029003CE) */
    uint8_t      modified;        /* Set to 1 by plugin if it modified pixels in place */
    uint8_t      touched_partial; /* Set to 1 if plugin only wrote a sub-region (forces post-fp inv) */
    uint8_t      from_lv_capture; /* 1 if pass belongs to a Live-View still capture (even if PB pressed immediately) */
    uint32_t     slice_count;
    S1PhotoSlice slices[S1_PHOTO_MAX_SLICES];
} S1PhotoPass;

typedef void (*s1_photo_process_fn)(void *ctx, S1PhotoPass *pass);

typedef struct S1PhotoEffectSpec {
    uint32_t            plugin_fourcc;
    uint32_t            flags;
    uint16_t            min_w;
    uint16_t            min_h;
    void               *ctx;
    s1_photo_process_fn process;
} S1PhotoEffectSpec;

typedef struct S1PhotoStats {
    uint32_t cdu_calls;
    uint32_t bakes_run;
    uint32_t dag_ser_hits;
    uint32_t active_count;
    uint32_t dag_refcount;
    uint8_t  hooks_installed;
    uint8_t  pad[3];
    uint32_t err_geom;       /* Rejects with w >= min_w (excludes 160x120 EXIF thumbs) */
    uint32_t err_addr;       /* MMU / plane-overlap rejects */
    uint32_t skip_est;       /* Skipped decimated estimate passes */
    uint32_t skip_dup;       /* Skipped duplicate/retry passes */
    uint32_t last_err_y_dma; /* Last rejected large-frame y_addr for HW diagnostics */
    uint16_t last_err_w;
    uint16_t last_err_h;
} S1PhotoStats;

/* Core internal lifecycle & public service functions */
int           s1_photo_init(void);
void          s1_photo_set_loading_owner(int32_t owner_slot);
void          s1_photo_remove_owner(int32_t owner_slot);
S1PhotoHandle s1_photo_register(const S1PhotoEffectSpec *spec);
int           s1_photo_unregister(S1PhotoHandle h);
int           s1_photo_set_active(S1PhotoHandle h, int active);
void          s1_photo_bump_cfg_gen(void);
void          s1_photo_get_stats(S1PhotoStats *out);
int           s1_photo_config_idle(void); /* Non-blocking software veto; not a stock media grant. */
void          s1_photo_yield_ms(uint32_t ms);

#ifdef S1_HOST_TEST
typedef uint32_t (*s1_photo_host_fp_fn)(void *ctx, int do_inv);
void     s1_photo_test_reset(void);
void     s1_photo_test_set_fp_cb(s1_photo_host_fp_fn cb, void *ctx);
void     s1_photo_test_set_rec_active(int active);
void     s1_photo_test_set_disp_mode(uint8_t disp_mode);
void     s1_photo_test_set_now_ms(uint32_t now_ms);
void     s1_photo_test_lock_main_lane(int lock);
void     s1_photo_test_dispatch_cdu(void *param);
void     s1_photo_test_dispatch_cdu_lr(void *param, uint32_t caller_lr);
uint32_t s1_photo_test_dag_add_edges(uint32_t *dep_arr, const uint8_t *kind_arr,
                                     const uint32_t *y_arr, uint32_t count);
int      s1_photo_test_dag_topo_order(uint32_t *dep_arr, uint32_t count,
                                      uint8_t out_new_to_old[32], uint8_t out_old_to_new[32]);
uint32_t s1_photo_test_dag_serialize(void *ctx, uint32_t *out_count);
uint32_t s1_photo_test_addr_to_va(uint32_t dma_addr, uint32_t bytes, int *out_cached);
#endif

#endif /* S1_PHOTO_ABI_H */
