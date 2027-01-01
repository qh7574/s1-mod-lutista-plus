/* Lutista+ (DC-S1 V2.40) Core Photo Processing Pipeline Service (s1_photo.c).
 *
 * 100% statically verified against DC-S1 V2.40 (MC892) 03_program.bin & 02_loader3.bin:
 *   1. CDU JPEG Encoder inline prologue hook @ 0x005E00E0 (%4==0, 4B stmdb):
 *      intercepts all 4 callers (Path A 0x59d7fe/822, Path B 0x65e054/07a) atomically.
 *   2. Still-DAG builder post-hooks @ 0x0025B18C / 0x0025B158 / 0x0025B178 (%4==0 BL):
 *      serializes Resizer (kind==1) before CDU (kind==4/5) on shared Main YUV
 *      (stage stride 0x110, +0x0C dep_mask, +0x10 kind, +0xFC src_desc, desc+0x08 y_addr),
 *      runs stable Kahn topological sort (enforcing single-pass forward-scan bit < i),
 *      and remaps ONLY verified ctx->cfg stage-index slots 0x1D8..0x1F0 (never 0x1F4!).
 *   3. Official MC892 MMU table (0x00D18358, 02_loader3.bin @ 0x0E74..0x11A4, pools @ 0x00295D50):
 *      - Bank 0 Cached   DMA 0x82000000..0x960FFFFF -> Cached   CPU VA (addr - 0x80000000)
 *      - Bank 0 Uncached DMA 0x96100000..0xEFFFFFFF -> Uncached CPU VA (addr - 0x80000000)
 *      - Bank 1 Uncached DMA 0x02000000..0x7FFFFFFF -> Uncached CPU VA (addr + 0x80000000)
 *        (Pool 0x2C spans 0x0B900000..0x7FFFFFFF; SoC MMIO is CPU VA 0x70000000..0x7FFFFFFF, NOT DMA PA!)
 *      - Bank 1 High VA  0xF0000000..0xFFFFFFFF     -> Uncached CPU VA (identity, e.g. Pool 0x04)
 *   4. Fair RTOS-yielding ticket lock (dly_tsk @ 0x004CBAB4) + 8-slot cross-channel LRU
 *      exact-once pass planner (rate-control decimated estimate + remainder + MCU-8 clamp).
 */
#include <stdint.h>
#include "s1_photo_abi.h"
#include "s1_fw_syms.h"
#include "s1_hook.h"

#define S1_CDU_PREV_SLOTS           8u
#define S1_CDU_MAX_STRIDE           262144u
#define S1_DAG_MAX_STAGES           32u
#define S1_CDU_REGULAR_MAX_W        8192u
#define S1_CDU_REGULAR_MAX_H        6144u
#define S1_CDU_REGULAR_PLANE_BYTES  (256u * 1024u * 1024u)
#define S1_CDU_HIGHRES_EST_STEP     3u
#define S1_CDU_LARGE_MIN_W          1024u
#define S1_CDU_LARGE_MIN_H          512u
#define S1_LV_CAP_GRACE_MS          4500u /* Quiet-idle grace in Playback for in-flight MPF/RW2 covers */
#define S1_LV_DAG_Y_SLOTS           32u   /* Ring buffer of CDU y_addr from Live-View Still-DAGs */

typedef uint32_t (*s1_cdu_enc_fn)(void *param);
typedef void     (*s1_dag_build_fn)(void *ctx, uint32_t *out_count);
typedef int32_t  (*s1_fw_dly_tsk_fn)(uint32_t ms);

static inline void photo_dmb(void) {
#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif
}

static inline void photo_dsb(void) {
#ifndef S1_HOST_TEST
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

static inline void photo_cpu_yield(void) {
#ifndef S1_HOST_TEST
    __asm__ volatile("yield" ::: "memory");
#endif
}

static inline uint32_t photo_rd_u32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint32_t photo_atomic_fetch_add(volatile uint32_t *p, uint32_t v) {
#ifndef S1_HOST_TEST
    return __sync_fetch_and_add(p, v);
#else
    uint32_t old = *p;
    *p = old + v;
    return old;
#endif
}

static inline uint32_t photo_atomic_fetch_sub(volatile uint32_t *p, uint32_t v) {
#ifndef S1_HOST_TEST
    return __sync_fetch_and_sub(p, v);
#else
    uint32_t old = *p;
    *p = old - v;
    return old;
#endif
}

/* --- Live-View Still Capture Ownership Tracking (survives immediate Playback / Auto Review!) --- */
static volatile uint32_t s_lv_dag_y[S1_LV_DAG_Y_SLOTS];
static volatile uint32_t s_lv_dag_y_wr      = 0u;
static volatile uint32_t s_lv_cap_last_ms   = 0u;
static volatile uint32_t s_lv_cdu_inflight  = 0u;
static volatile uint8_t  s_lv_cap_armed     = 0u;

#ifdef S1_HOST_TEST
static int      s_host_rec_active = 0;
static uint8_t  s_host_disp_mode  = 1u;
static uint32_t s_host_now_ms     = 1000u;
#endif

static inline uint32_t photo_now_ms(void) {
#ifdef S1_HOST_TEST
    return s_host_now_ms;
#else
    return *(const volatile uint32_t *)(uintptr_t)S1_VA_RTOS_TICK_MS;
#endif
}

static inline int photo_is_playback(void) {
#ifdef S1_HOST_TEST
    return (s_host_disp_mode == 2u) ? 1 : 0;
#else
    return (*(const volatile uint8_t *)(uintptr_t)S1_RAM_LV_DISP_MODE == 2u) ? 1 : 0;
#endif
}

static inline int photo_is_rec_active(void) {
#ifdef S1_HOST_TEST
    return s_host_rec_active ? 1 : 0;
#else
    return (*(const volatile uint32_t *)(uintptr_t)S1_RAM_REC_FLAG_A != 0u ||
            *(const volatile uint32_t *)(uintptr_t)S1_RAM_REC_FLAG_B != 0u ||
            *(const volatile uint32_t *)(uintptr_t)S1_RAM_REC_STATE  != 0u) ? 1 : 0;
#endif
}

static void lv_dag_record_y(uint32_t y_addr) {
    if (y_addr == 0u) return;
    uint32_t idx = photo_atomic_fetch_add(&s_lv_dag_y_wr, 1u) & (S1_LV_DAG_Y_SLOTS - 1u);
    s_lv_dag_y[idx] = y_addr;
}

static int lv_dag_has_y(uint32_t y_addr) {
    if (y_addr == 0u) return 0;
    for (uint32_t i = 0u; i < S1_LV_DAG_Y_SLOTS; ++i) {
        if (s_lv_dag_y[i] == y_addr) return 1;
    }
    return 0;
}

void s1_photo_yield_ms(uint32_t ms) {
#ifdef S1_HOST_TEST
    (void)ms;
#else
    if (ms == 0u) {
        photo_cpu_yield();
        return;
    }
    ((s1_fw_dly_tsk_fn)(uintptr_t)(S1_FW_RTOS_DLY_TSK | 1u))(ms);
#endif
}

/* --- Fair RTOS-Yielding Ticket Lock (CH0 / CH1 CDU Tasks) --- */
typedef struct {
    volatile uint32_t next;
    volatile uint32_t now;
} S1CduLock;

static void cdu_lock_acquire(S1CduLock *lk) {
    uint32_t my_ticket = photo_atomic_fetch_add(&lk->next, 1u);
    uint32_t spins = 0u;
    while (lk->now != my_ticket) {
        if (++spins < 1024u) {
            photo_cpu_yield();
        } else {
            s1_photo_yield_ms(1u);
            spins = 0u;
        }
    }
    photo_dmb();
}

static void cdu_lock_release(S1CduLock *lk) {
    photo_dmb();
    lk->now = lk->now + 1u;
    photo_dsb();
}

/* --- Still-Pipeline Hardware Stage DAG Serialization (DC-S1 V2.40, 0x110B Stages) ---
 * Verified adjacency couplings in 03_program.bin:
 *   1) 0x0025DD4E (dag_submit TBB): stage+0x04 == 2 or 3 triggers iff stage[i-1].state == trigger_mode
 *   2) 0x0026785C (Resizer_done):   kind==1 && stage+0x40 != 0 marks stage[i+1].state = 4 (DONE)
 * Contiguous coupled chains are contracted into atomic super-nodes so topological reordering
 * NEVER splits paired Resizers or adjacent-trigger stages! */
#define S1_DAG_OFF_TRIG      0x04u
#define S1_DAG_OFF_RSZ_PAIR  0x40u

static uint32_t dag_add_edges(uint32_t *dep_arr, const uint8_t *kind_arr,
                              const uint32_t *y_arr, const uint8_t *stage_grp,
                              uint32_t *grp_dep, uint32_t grp_cnt, uint32_t count) {
    if (!dep_arr || !kind_arr || !y_arr || !stage_grp || !grp_dep ||
        count < 2u || count > S1_DAG_MAX_STAGES || grp_cnt < 1u || grp_cnt > count)
        return 0u;

    uint32_t added = 0u;
    for (uint32_t e = 0u; e < count; ++e) {
        if ((kind_arr[e] != 4u && kind_arr[e] != 5u) || y_arr[e] == 0u)
            continue;
        for (uint32_t r = 0u; r < count; ++r) {
            if (r == e || kind_arr[r] != 1u || y_arr[r] != y_arr[e])
                continue;
            if ((dep_arr[e] & (1u << r)) != 0u)
                continue;
            uint32_t ge = stage_grp[e];
            uint32_t gr = stage_grp[r];
            if (ge == gr) {
                /* Inside an atomic coupled chain: only allow already-forward edge r < e */
                if (r > e) continue;
                dep_arr[e] |= (1u << r);
                added++;
                continue;
            }
            /* Transitive super-node reachability from gr to guarantee cycle-free edge (ge <- gr) */
            uint32_t reach = grp_dep[gr];
            for (uint32_t iter = 0u; iter < grp_cnt; ++iter) {
                uint32_t prev = reach;
                for (uint32_t k = 0u; k < grp_cnt; ++k) {
                    if ((reach & (1u << k)) != 0u)
                        reach |= grp_dep[k];
                }
                if (reach == prev)
                    break;
            }
            if ((reach & (1u << ge)) != 0u)
                continue;
            dep_arr[e]  |= (1u << r);
            grp_dep[ge] |= (1u << gr);
            added++;
        }
    }
    return added;
}

/* Stable super-node Kahn topological sort enforcing BOTH single-pass forward-scan invariant
 * (bit b < i) AND strict contiguity/order of coupled hardware stage chains.
 * Returns: 0 = cyclic/invalid, 1 = reordered, 2 = already strictly ordered. */
static __attribute__((noinline)) int dag_topo_order(uint32_t *dep_arr, uint32_t count,
                                                    const uint8_t *grp_start, const uint8_t *grp_len,
                                                    const uint32_t *grp_dep, uint32_t grp_cnt,
                                                    uint8_t out_new_to_old[S1_DAG_MAX_STAGES],
                                                    uint8_t out_old_to_new[S1_DAG_MAX_STAGES]) {
    if (!dep_arr || !grp_start || !grp_len || !grp_dep || !out_new_to_old || !out_old_to_new ||
        count < 1u || count > S1_DAG_MAX_STAGES || grp_cnt < 1u || grp_cnt > count)
        return 0;

    int already_ok = 1;
    for (uint32_t i = 0u; i < count; ++i) {
        uint32_t allowed = (i == 0u) ? 0u : ((1u << i) - 1u);
        if ((dep_arr[i] & ~allowed) != 0u) {
            already_ok = 0;
            break;
        }
    }
    if (already_ok) {
        for (uint32_t i = 0u; i < count; ++i) {
            out_new_to_old[i] = (uint8_t)i;
            out_old_to_new[i] = (uint8_t)i;
        }
        return 2;
    }

    uint32_t valid_grp  = (grp_cnt == 32u) ? 0xFFFFFFFFu : ((1u << grp_cnt) - 1u);
    uint32_t valid_mask = (count == 32u)   ? 0xFFFFFFFFu : ((1u << count) - 1u);
    uint32_t placed_grp = 0u;
    uint32_t out_pos    = 0u;
    for (uint32_t step = 0u; step < grp_cnt; ++step) {
        int32_t pick = -1;
        for (uint32_t g = 0u; g < grp_cnt; ++g) {
            if ((placed_grp & (1u << g)) != 0u)
                continue;
            if (((grp_dep[g] & valid_grp) & ~placed_grp) == 0u) {
                pick = (int32_t)g;
                break;
            }
        }
        if (pick < 0)
            return 0;
        uint32_t gs = grp_start[pick];
        uint32_t gl = grp_len[pick];
        for (uint32_t k = 0u; k < gl; ++k) {
            uint32_t u = gs + k;
            if (out_pos >= count || u >= count)
                return 0;
            out_new_to_old[out_pos] = (uint8_t)u;
            out_old_to_new[u]       = (uint8_t)out_pos;
            out_pos++;
        }
        placed_grp |= (1u << (uint32_t)pick);
    }
    if (out_pos != count)
        return 0;

    uint32_t new_dep[S1_DAG_MAX_STAGES];
    for (uint32_t new_i = 0u; new_i < count; ++new_i) {
        uint32_t old_m = dep_arr[out_new_to_old[new_i]];
        uint32_t remapped = old_m & ~valid_mask;
        for (uint32_t b = 0u; b < count; ++b) {
            if ((old_m & (1u << b)) != 0u)
                remapped |= (1u << out_old_to_new[b]);
        }
        uint32_t allowed = (new_i == 0u) ? 0u : ((1u << new_i) - 1u);
        if ((remapped & ~allowed) != 0u)
            return 0; /* Defensive: never emit a non-forward dependency */
        new_dep[new_i] = remapped;
    }
    for (uint32_t i = 0u; i < count; ++i)
        dep_arr[i] = new_dep[i];
    return 1;
}

static uint32_t dag_serialize_cdu(void *ctx, uint32_t *out_count) {
    if (!ctx || !out_count)
        return 0u;
    uint32_t count = *out_count;
    if (count < 1u || count > S1_DAG_MAX_STAGES)
        return 0u;

#ifdef S1_HOST_TEST
    uint8_t *stages = *(uint8_t **)((uint8_t *)ctx + 0x14u);
    uint8_t *cfg    = *(uint8_t **)((uint8_t *)ctx + 0x24u);
    if (!stages) return 0u;
#else
    uint32_t stages_va = photo_rd_u32le((const uint8_t *)ctx + 0x14u);
    if (stages_va < 0x00130000u || (stages_va & 3u) != 0u)
        return 0u;
    uint8_t *stages = (uint8_t *)(uintptr_t)stages_va;
    uint32_t cfg_va = photo_rd_u32le((const uint8_t *)ctx + 0x24u);
    uint8_t *cfg    = (cfg_va >= 0x00130000u && (cfg_va & 3u) == 0u) ? (uint8_t *)(uintptr_t)cfg_va : 0;
#endif

    int record_lv_dag = (!photo_is_playback() && !photo_is_rec_active()) ? 1 : 0;
    if (record_lv_dag) {
        s_lv_cap_last_ms = photo_now_ms();
        s_lv_cap_armed   = 1u;
    }

    uint8_t  kind_arr[S1_DAG_MAX_STAGES];
    uint32_t y_arr[S1_DAG_MAX_STAGES];
    uint32_t dep_arr[S1_DAG_MAX_STAGES];
    uint32_t coupled_mask = 0u; /* bit k set => stages (k, k+1) MUST remain contiguous! */

    for (uint32_t i = 0u; i < count; ++i) {
        const uint8_t *st = stages + i * S1_DAG_STAGE_STRIDE;
        uint32_t trig = *(const uint32_t *)(const void *)(st + S1_DAG_OFF_TRIG);
        dep_arr[i] = *(const uint32_t *)(const void *)(st + S1_DAG_OFF_DEP);
        uint32_t k = *(const uint32_t *)(const void *)(st + S1_DAG_OFF_KIND);
        kind_arr[i] = (k <= 255u) ? (uint8_t)k : 0xFFu;
        if (i > 0u && (trig == 2u || trig == 3u))
            coupled_mask |= (1u << (i - 1u));
        if (k == 1u && i + 1u < count &&
            *(const uint32_t *)(const void *)(st + S1_DAG_OFF_RSZ_PAIR) != 0u)
            coupled_mask |= (1u << i);
        uint32_t y = 0u;
        if (k == 1u || k == 4u || k == 5u) {
#ifdef S1_HOST_TEST
            const uint8_t *desc = *(const uint8_t *const *)(const void *)(st + S1_DAG_OFF_SRC_DESC);
            if (desc && *(const uint32_t *)(const void *)desc != 0u)
                y = *(const uint32_t *)(const void *)(desc + 0x08u);
#else
            uint32_t desc_va = *(const uint32_t *)(const void *)(st + S1_DAG_OFF_SRC_DESC);
            if (desc_va >= 0x00130000u && (desc_va & 3u) == 0u) {
                if (*(const uint32_t *)(uintptr_t)desc_va != 0u)
                    y = *(const uint32_t *)(uintptr_t)(desc_va + 0x08u);
            }
#endif
        }
        y_arr[i] = y;
        if (record_lv_dag && (k == 4u || k == 5u) && y != 0u)
            lv_dag_record_y(y);
    }
    if (count < 2u)
        return 0u;

    /* Partition 0..count-1 into contiguous atomic super-nodes */
    uint8_t  stage_grp[S1_DAG_MAX_STAGES];
    uint8_t  grp_start[S1_DAG_MAX_STAGES];
    uint8_t  grp_len[S1_DAG_MAX_STAGES];
    uint32_t grp_dep[S1_DAG_MAX_STAGES];
    uint32_t grp_cnt = 0u;
    for (uint32_t i = 0u; i < count; ) {
        uint32_t s = i;
        while (i + 1u < count && (coupled_mask & (1u << i)) != 0u)
            i++;
        uint32_t len = (i - s) + 1u;
        grp_start[grp_cnt] = (uint8_t)s;
        grp_len[grp_cnt]   = (uint8_t)len;
        grp_dep[grp_cnt]   = 0u;
        for (uint32_t u = s; u < s + len; ++u)
            stage_grp[u] = (uint8_t)grp_cnt;
        grp_cnt++;
        i++;
    }
    for (uint32_t u = 0u; u < count; ++u) {
        uint32_t gu = stage_grp[u];
        uint32_t dm = dep_arr[u];
        for (uint32_t b = 0u; b < count; ++b) {
            if ((dm & (1u << b)) != 0u && stage_grp[b] != gu)
                grp_dep[gu] |= (1u << stage_grp[b]);
        }
    }

    uint32_t added = dag_add_edges(dep_arr, kind_arr, y_arr, stage_grp, grp_dep, grp_cnt, count);
    if (added == 0u)
        return 0u;

    uint8_t new_to_old[S1_DAG_MAX_STAGES];
    uint8_t old_to_new[S1_DAG_MAX_STAGES];
    int ord = dag_topo_order(dep_arr, count, grp_start, grp_len, grp_dep, grp_cnt,
                             new_to_old, old_to_new);
    if (ord == 0)
        return 0u;

    if (ord == 2) {
        for (uint32_t e = 0u; e < count; ++e) {
            if (kind_arr[e] == 4u || kind_arr[e] == 5u)
                *(uint32_t *)(void *)(stages + e * S1_DAG_STAGE_STRIDE + S1_DAG_OFF_DEP) = dep_arr[e];
        }
        return added;
    }

    /* Zero-extra-stack in-place word-wise cycle permutation of 0x110-byte stages */
    uint32_t visited = 0u;
    for (uint32_t start = 0u; start < count; ++start) {
        if ((visited & (1u << start)) != 0u) continue;
        if ((uint32_t)new_to_old[start] == start) {
            visited |= (1u << start);
            continue;
        }
        for (uint32_t w = 0u; w < (S1_DAG_STAGE_STRIDE / 4u); ++w) {
            uint32_t cur = start;
            uint32_t saved = ((uint32_t *)(void *)(stages + cur * S1_DAG_STAGE_STRIDE))[w];
            for (;;) {
                uint32_t src = (uint32_t)new_to_old[cur];
                if (src == start) {
                    ((uint32_t *)(void *)(stages + cur * S1_DAG_STAGE_STRIDE))[w] = saved;
                    break;
                }
                ((uint32_t *)(void *)(stages + cur * S1_DAG_STAGE_STRIDE))[w] =
                    ((uint32_t *)(void *)(stages + src * S1_DAG_STAGE_STRIDE))[w];
                cur = src;
            }
        }
        uint32_t cur = start;
        do {
            visited |= (1u << cur);
            cur = (uint32_t)new_to_old[cur];
        } while (cur != start);
    }

    for (uint32_t i = 0u; i < count; ++i)
        *(uint32_t *)(void *)(stages + i * S1_DAG_STAGE_STRIDE + S1_DAG_OFF_DEP) = dep_arr[i];

    /* Remap ONLY verified DC-S1 V2.40 ctx->cfg stage-index slots 0x1D8..0x1F0 (never 0x1F4 flags!) */
    if (cfg) {
        for (uint32_t off = S1_DAG_CFG_IDX_LO; off <= S1_DAG_CFG_IDX_HI; off += 4u) {
            uint32_t old_idx = *(const uint32_t *)(const void *)(cfg + off);
            if (old_idx < count && (uint32_t)old_to_new[old_idx] != old_idx)
                *(uint32_t *)(void *)(cfg + off) = (uint32_t)old_to_new[old_idx];
        }
    }
    return added;
}

/* --- Verified DC-S1 V2.40 MC892 MMU DMA Address -> CPU VA Translation (0x00D18358) --- */

static uint32_t s1_cdu_addr_to_cpu_va_limit(uint32_t dma_addr, uint32_t bytes,
                                            uint32_t max_bytes, int *out_cached) {
    if (out_cached) *out_cached = 0;
    /* Main YUV (+0x1C0) applies optical distortion/overscan crop_x directly to
     * y_addr & c_addr in DAG_CDU_JOB (0x0024BBBA..0x0024BC26), so addresses are
     * 2-byte aligned (NV16/NV12 CbCr pairs), NOT guaranteed 32-byte aligned! */
    if (bytes == 0u || bytes > max_bytes || (dma_addr & 1u) != 0u)
        return 0u;

    /* Entry [1] of 0x00D18358: DMA 0x80000000..0x960FFFFF -> Cached CPU VA 0x00000000..0x160FFFFF.
     * Exclude low OS/firmware/postboot region < 0x82000000 (CPU VA < 0x02000000). */
    if (dma_addr >= 0x82000000u && dma_addr < 0x96100000u &&
        dma_addr <= 0x96100000u - bytes) {
        if (out_cached) *out_cached = 1;
        return dma_addr - 0x80000000u;
    }

    /* Entry [2] of 0x00D18358: DMA 0x96100000..0xEFFFFFFF -> Uncached CPU VA 0x16100000..0x6FFFFFFF */
    if (dma_addr >= 0x96100000u && dma_addr < 0xF0000000u &&
        dma_addr <= 0xF0000000u - bytes) {
        if (out_cached) *out_cached = 0;
        return dma_addr - 0x80000000u;
    }

    /* Entry [0] of 0x00D18358: DMA 0x00000000..0x7FFFFFFF -> Uncached CPU VA 0x80000000..0xFFFFFFFF.
     * Verified 02_loader3.bin @ 0x0FF4..0x11A0 & 03_program.bin @ 0x00295D5C:
     *   - SoC device MMIO is CPU VA 0x70000000..0x7FFFFFFF (NOT DMA PA 0x70000000..0x7FFFFFFF!).
     *   - DC-S1 main 1.86 GiB still image pool (Pool 0x2C) spans DMA PA 0x0B900000..0x7FFFFFFF,
     *     whose top 256 MiB (PA 0x70000000..0x7FFFFFFF) maps to Uncached DRAM CPU VA 0xF0000000..0xFFFFFFFF! */
    if (dma_addr >= 0x02000000u && dma_addr < 0x80000000u &&
        dma_addr <= 0x80000000u - bytes) {
        if (out_cached) *out_cached = 0;
        return dma_addr + 0x80000000u;
    }

    /* Already-translated Bank-1 Uncached high CPU VA (0xF0000000..0xFFFFFFFF, e.g. Pool 0x04 @ 0xF8000000;
     * 02_loader3.bin @ 0x1174 maps VA 0xF0000000..0xFFFFFFFF as 0x00011C02 Normal Uncached DRAM). */
    if (dma_addr >= 0xF0000000u && dma_addr <= 0xFFFFFFFFu - bytes) {
        if (out_cached) *out_cached = 0;
        return dma_addr;
    }
    return 0u;
}

/* --- CDU Raw Parameter Decoding, High-Res Match & MCU-8 Tight-Pack Clamp --- */

typedef struct {
    uint32_t ch;
    uint32_t y_addr;
    uint32_t c_addr;
    uint32_t w;
    uint32_t h;
    uint32_t y_stride;
    uint32_t c_stride;
    uint32_t packed;
    uint32_t fmt_44;
    uint32_t fmt_48;
    uint32_t dual_4c;
    uint32_t size_limit;
    uint32_t max_bytes;
    uint32_t nat_stride;
    uint32_t est_k;
    uint8_t  hw_is_est;
    uint8_t  decimated;
    uint8_t  is_est;
    uint8_t  is_nv16;
    uint8_t  hires_step;
    uint16_t hires_height;
} S1CduRawInfo;

typedef struct {
    S1CduRawInfo raw;
    uint32_t y_va;
    uint32_t c_va;
    uint32_t bake_h;
    uint32_t c_h;
    uint32_t row_span;
    uint32_t y_bytes;
    uint32_t c_bytes;
    int      y_cached;
    int      c_cached;
} S1CduFrame;

typedef struct {
    uint16_t width;
    uint16_t height;
    uint16_t pitch;
} S1CduHighresLayout;

static const S1CduHighresLayout s_highres_layouts[] = {
    { 12000u, 8000u, 14592u }, /* 3:2 XL 96MP */
    {  8000u, 8000u, 10496u }, /* 1:1 XL */
    { 10656u, 8000u, 14592u }, /* 4:3 XL */
    { 12000u, 6736u, 14592u }, /* 16:9 XL */
    {  7552u, 5662u, 10496u }, /* 4:3 LL */
    {  7552u, 5664u, 10496u }, /* 4:3 LL nominal */
    {  8496u, 4784u, 10496u }, /* 16:9 LL */
    {  5664u, 5664u,  6400u }, /* 1:1 LL */
};

static void cdu_decode_raw(const void *param, S1CduRawInfo *out, int allow_highres) {
    const uint8_t *p = (const uint8_t *)param;
    out->ch         = photo_rd_u32le(p + 0x00u);
    out->y_addr     = photo_rd_u32le(p + 0x04u);
    out->c_addr     = photo_rd_u32le(p + 0x08u);
    out->w          = photo_rd_u32le(p + 0x20u);
    out->h          = photo_rd_u32le(p + 0x24u);
    out->y_stride   = (photo_rd_u32le(p + 0x28u) + 127u) & ~127u;
    out->c_stride   = (photo_rd_u32le(p + 0x2Cu) + 127u) & ~127u;
    out->packed     = photo_rd_u32le(p + 0x3Cu);
    out->fmt_44     = photo_rd_u32le(p + 0x44u);
    out->fmt_48     = photo_rd_u32le(p + 0x48u);
    out->dual_4c    = photo_rd_u32le(p + 0x4Cu);
    out->size_limit = photo_rd_u32le(p + 0x58u);
    out->max_bytes  = photo_rd_u32le(p + 0x74u);

    /* Verified 03_program.bin @ 0x0059D0EA: ONLY param+0x74 == 0xFFFFFFFF marks HW estimate */
    out->hw_is_est    = (uint8_t)(out->max_bytes == 0xFFFFFFFFu ? 1u : 0u);
    out->is_nv16      = (uint8_t)(out->fmt_48 != 0u ? 1u : 0u);
    out->hires_step   = 0u;
    out->hires_height = 0u;
    out->nat_stride   = (out->w + 127u) & ~127u;

    if (allow_highres && out->ch <= 1u && out->packed == 0u &&
        out->fmt_44 == 1u && out->fmt_48 == 1u && out->dual_4c == 0u &&
        out->y_stride == out->c_stride) {
        uint32_t step = out->hw_is_est ? S1_CDU_HIGHRES_EST_STEP : 1u;
        for (uint32_t i = 0u; i < sizeof(s_highres_layouts) / sizeof(s_highres_layouts[0]); ++i) {
            const S1CduHighresLayout *l = &s_highres_layouts[i];
            if (out->w != l->width || out->y_stride < (uint32_t)l->pitch * step ||
                (out->y_stride % step) != 0u || out->y_stride > S1_CDU_MAX_STRIDE)
                continue;
            if (out->hw_is_est) {
                uint32_t est_rows = (uint32_t)l->height / step;
                if (out->h != ((est_rows + 7u) & ~7u) && out->h != (est_rows & ~7u))
                    continue;
            } else if (out->h != l->height) {
                continue;
            }
            out->hires_step   = (uint8_t)step;
            out->hires_height = l->height;
            out->nat_stride   = out->y_stride / step;
            break;
        }
    }

    /* Verified 03_program.bin @ 0x0059D0EA & 0x0065D452:
     *   - Final JPEG bitstream encode ALWAYS has param+0x74 != 0xFFFFFFFF (hw_is_est == 0)
     *     and is NEVER vertically decimated, even when MC892 DDRC_1 (0x7C181004) bank-pads
     *     or row-interleaves Main 6000x4000 YUV to y_stride = 12800 or 25600 (>= 2*nat_stride)!
     *   - Only rate-control estimate passes (hw_is_est != 0) can be vertically decimated. */
    out->decimated = 0u;
    out->est_k     = 1u;
    if (out->hw_is_est) {
        if (out->hires_step > 1u) {
            out->decimated = 1u;
            out->est_k     = out->hires_step;
        } else if (out->nat_stride > 0u &&
                   out->y_stride >= 2u * out->nat_stride &&
                   out->c_stride >= 2u * out->nat_stride) {
            if ((out->y_stride % out->nat_stride) == 0u) {
                uint32_t q = out->y_stride / out->nat_stride;
                if (q >= 2u && q <= 8u && out->c_stride == q * out->nat_stride &&
                    out->h * q <= S1_CDU_REGULAR_MAX_H + 64u) {
                    out->decimated = 1u;
                    out->est_k     = q;
                }
            }
            /* DDRC_1 bank-padded / optical-crop decimated estimate (e.g. 6000x1336 or 6000x1000):
             * mark decimated with est_k=1 so Pass 1 cleanly SKIP_EST and Pass 2 (hw_is_est==0)
             * bakes all full-res rows in one contiguous linear pass! */
            if (!out->decimated && out->w >= 2u * out->h) {
                out->decimated = 1u;
                out->est_k     = 1u;
            }
        }
    }
    out->is_est = (uint8_t)((out->hw_is_est || out->decimated) ? 1u : 0u);
}

static int cdu_validate_and_map(const S1CduRawInfo *raw, uint32_t min_w, uint32_t min_h,
                                int allow_highres, S1CduFrame *out) {
    uint8_t *od = (uint8_t *)&out->raw;
    const uint8_t *os = (const uint8_t *)raw;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(out->raw); ++i) od[i] = os[i];
    out->y_va     = 0u;
    out->c_va     = 0u;
    out->bake_h   = 0u;
    out->c_h      = 0u;
    out->row_span = 0u;
    out->y_bytes  = 0u;
    out->c_bytes  = 0u;
    out->y_cached = 0;
    out->c_cached = 0;

    int hires = allow_highres && raw->hires_step != 0u;
    uint32_t max_regular_h = S1_CDU_REGULAR_MAX_H;
    if (!hires && raw->decimated && raw->est_k > 1u)
        max_regular_h = ((max_regular_h / raw->est_k) + 7u) & ~7u;
    if (raw->packed != 0u || raw->w < min_w || (raw->w & 1u) || raw->h < min_h ||
        (!hires && (raw->w > S1_CDU_REGULAR_MAX_W || raw->h > max_regular_h)) ||
        (!raw->is_nv16 && (raw->h & 1u)) ||
        raw->y_stride < raw->w || raw->y_stride > S1_CDU_MAX_STRIDE ||
        raw->c_stride < raw->w || raw->c_stride > S1_CDU_MAX_STRIDE) {
        return 3; /* ERR_GEOM */
    }

    uint32_t bake_h = raw->h;
    if (hires && raw->decimated) {
        uint32_t rows = ((uint32_t)raw->hires_height + raw->hires_step - 1u) / raw->hires_step;
        if (bake_h > rows) bake_h = rows;
    }
    uint32_t c_h      = raw->is_nv16 ? bake_h : (bake_h >> 1);
    uint32_t row_span = raw->w;
    uint32_t y_bytes  = (bake_h - 1u) * raw->y_stride + row_span;
    uint32_t c_bytes  = (c_h - 1u) * raw->c_stride + row_span;

    int y_cached = 0, c_cached = 0;
    uint32_t y_va, c_va;
    uint32_t full_bytes = 0u;
    if (hires) {
        full_bytes = ((uint32_t)raw->hires_height - 1u) * raw->nat_stride + row_span;
        y_va = s1_cdu_addr_to_cpu_va_limit(raw->y_addr, full_bytes, full_bytes, &y_cached);
        c_va = s1_cdu_addr_to_cpu_va_limit(raw->c_addr, full_bytes, full_bytes, &c_cached);
    } else {
        y_va = s1_cdu_addr_to_cpu_va_limit(raw->y_addr, y_bytes, S1_CDU_REGULAR_PLANE_BYTES, &y_cached);
        c_va = s1_cdu_addr_to_cpu_va_limit(raw->c_addr, c_bytes, S1_CDU_REGULAR_PLANE_BYTES, &c_cached);
    }

    /* Check whether DDRC_1 row-interleaved Y and C inside the same allocation
     * (03_program.bin @ 0x003E79CC..0x003E7E22: y_stride == c_stride >= 2*row_span,
     * with Y at [0, row_span) and C at [phase, phase+row_span) modulo y_stride). */
    int row_interleaved = 0;
    if (y_va != 0u && c_va != 0u && raw->y_stride == raw->c_stride &&
        raw->y_stride >= 2u * row_span) {
        uint32_t delta = (y_va <= c_va) ? (c_va - y_va) : (y_va - c_va);
        uint32_t phase = delta % raw->y_stride;
        if (delta < 4u * raw->y_stride &&
            phase >= row_span && phase <= raw->y_stride - row_span)
            row_interleaved = 1;
    }

    /* MCU-8 tight-pack clamp if decimated Pass 1 rounded height UP into adjacent contiguous C plane */
    if (!hires && !row_interleaved && y_va != 0u && c_va != 0u &&
        raw->decimated && raw->is_nv16 && bake_h > 16u &&
        y_va < c_va && (c_va - y_va) < y_bytes &&
        (c_va - y_va) >= (bake_h - 16u) * raw->y_stride) {
        uint32_t max_rows = ((c_va - y_va - row_span) / raw->y_stride) + 1u;
        if (max_rows < bake_h && max_rows >= min_h && (bake_h - max_rows) <= 16u) {
            bake_h  = max_rows;
            c_h     = bake_h;
            y_bytes = (bake_h - 1u) * raw->y_stride + row_span;
            c_bytes = (c_h - 1u) * raw->c_stride + row_span;
        }
    }

    out->y_va     = y_va;
    out->c_va     = c_va;
    out->bake_h   = bake_h;
    out->c_h      = c_h;
    out->row_span = row_span;
    out->y_bytes  = y_bytes;
    out->c_bytes  = c_bytes;
    out->y_cached = y_cached;
    out->c_cached = c_cached;

    uint32_t y_span = hires ? full_bytes : y_bytes;
    uint32_t c_span = hires ? full_bytes : c_bytes;
    if (y_va == 0u || c_va == 0u ||
        (!row_interleaved &&
         (y_va <= c_va ? (c_va - y_va) < y_span : (y_va - c_va) < c_span))) {
        return 4; /* ERR_ADDR */
    }
    return 0;
}

/* --- 8-Slot Cross-Channel LRU Exact-Once Pass Planner --- */

static uint32_t cdu_decimation_step(uint32_t coarse_ys, uint32_t coarse_cs, uint32_t coarse_h,
                                    uint32_t fine_ys, uint32_t fine_cs, uint32_t fine_h) {
    if (fine_ys == 0u || fine_cs == 0u || (coarse_ys % fine_ys) != 0u)
        return 0u;
    uint32_t k = coarse_ys / fine_ys;
    if (k < 2u || k > 8u || coarse_cs != k * fine_cs)
        return 0u;
    uint32_t base_h = fine_h / k;
    uint32_t lo_h   = (base_h > 16u) ? (base_h - 16u) : 1u;
    uint32_t hi_h   = ((fine_h + k - 1u) / k) + 16u;
    if (coarse_h < lo_h || coarse_h > hi_h)
        return 0u;
    return k;
}

#ifndef S1_HOST_TEST
static inline void photo_dcache_clean_inv_line(uint32_t va) {
    __asm__ volatile("mcr p15, 0, %0, c7, c14, 1" :: "r"(va & ~63u) : "memory");
}

static uint32_t cdu_sample_row0_fp(const S1CduFrame *fr, int do_inv) {
    uint32_t max_off = (fr->raw.w >= 4u) ? ((fr->raw.w - 4u) & ~3u) : 0u;
    if (do_inv && (fr->y_cached || fr->c_cached)) {
        for (uint32_t i = 0u; i < 4u; ++i) {
            uint32_t off = ((max_off * i) / 3u) & ~3u;
            if (fr->y_cached) {
                photo_dcache_clean_inv_line(fr->y_va + off);
                photo_dcache_clean_inv_line(fr->y_va + off + 3u);
            }
            if (fr->c_cached) {
                photo_dcache_clean_inv_line(fr->c_va + off);
                photo_dcache_clean_inv_line(fr->c_va + off + 3u);
            }
        }
        photo_dsb();
    }
    uint32_t h = 0x811C9DC5u;
    for (uint32_t i = 0u; i < 4u; ++i) {
        uint32_t off = ((max_off * i) / 3u) & ~3u;
        h = (h ^ photo_rd_u32le((const uint8_t *)(uintptr_t)(fr->y_va + off))) * 0x01000193u;
        h = (h ^ photo_rd_u32le((const uint8_t *)(uintptr_t)(fr->c_va + off))) * 0x01000193u;
    }
    return h;
}
#endif

typedef struct {
    uint32_t y_va;
    uint32_t c_va;
    uint32_t w;
    uint32_t h;
    uint32_t baked_h;
    uint32_t ys;
    uint32_t cs;
    uint32_t row0_fp;
    uint32_t cfg_gen;
    uint32_t seq;
    uint8_t  is_est;
    uint8_t  baked_step;
    uint8_t  pad[2];
} S1CduPrevState;

typedef struct {
    S1CduPrevState slots[S1_CDU_PREV_SLOTS];
    uint32_t       seq;
} S1CduTracker;

typedef enum {
    S1_CDU_ACT_SKIP_DUP       = 0,
    S1_CDU_ACT_SKIP_EST       = 1,
    S1_CDU_ACT_BAKE_FULL      = 2,
    S1_CDU_ACT_BAKE_EST       = 3,
    S1_CDU_ACT_BAKE_REMAINDER = 4,
} S1CduAction;

typedef struct {
    S1CduAction  action;
    int32_t      matched_slot;
    uint32_t     skip_step;
    uint32_t     est_k;
    uint32_t     phys_h;
    uint32_t     slice_count;
    S1PhotoSlice slices[S1_PHOTO_MAX_SLICES];
} S1CduPlan;

static S1CduPrevState *cdu_alloc_slot(S1CduTracker *tr, uint32_t y_va, uint32_t c_va) {
    S1CduPrevState *empty  = 0;
    S1CduPrevState *oldest = &tr->slots[0];
    for (uint32_t i = 0u; i < S1_CDU_PREV_SLOTS; ++i) {
        S1CduPrevState *ps = &tr->slots[i];
        if (ps->y_va == y_va && ps->c_va == c_va) return ps;
        if (ps->y_va == 0u && !empty) empty = ps;
        if (ps->y_va != 0u && (int32_t)(ps->seq - oldest->seq) < 0) oldest = ps;
    }
    return empty ? empty : oldest;
}

#ifdef S1_HOST_TEST
static s1_photo_host_fp_fn s_host_fp_cb  = 0;
static void               *s_host_fp_ctx = 0;
#endif

static uint32_t get_row0_fp(const S1CduFrame *fr, int do_inv) {
#ifdef S1_HOST_TEST
    if (s_host_fp_cb) return s_host_fp_cb(s_host_fp_ctx, do_inv);
    (void)fr; (void)do_inv;
    return 0u;
#else
    return cdu_sample_row0_fp(fr, do_inv);
#endif
}

static void cdu_plan_pass(S1CduTracker *tr, const S1CduFrame *fr, uint32_t cfg_gen,
                          int allow_decimated_nv16, S1CduPlan *plan) {
    plan->action       = S1_CDU_ACT_BAKE_FULL;
    plan->matched_slot = -1;
    plan->skip_step    = 0u;
    plan->est_k        = fr->raw.est_k;
    plan->phys_h       = fr->raw.h;
    plan->slice_count  = 0u;

    uint32_t skip_step    = 0u;
    uint32_t prev_baked_h = 0u;
    int32_t  matched_slot = -1;

    for (uint32_t m = 0u; m < S1_CDU_PREV_SLOTS; ++m) {
        S1CduPrevState *ps = &tr->slots[m];
        if (ps->y_va == 0u || fr->y_va != ps->y_va || fr->c_va != ps->c_va || fr->raw.w != ps->w)
            continue;
        if (fr->raw.hw_is_est && !ps->is_est) {
            ps->y_va = 0u;
            break;
        }
        if (ps->cfg_gen != cfg_gen) {
            ps->y_va = 0u;
            break;
        }
        if (get_row0_fp(fr, 1) != ps->row0_fp) {
            ps->y_va = 0u;
            break;
        }
        if (fr->raw.h == ps->h && fr->raw.y_stride == ps->ys && fr->raw.c_stride == ps->cs) {
            if (!fr->raw.is_est) {
                ps->is_est = 0u;
                if (!fr->raw.decimated) ps->baked_step = 1u;
            }
            ps->seq = ++tr->seq;
            plan->action = S1_CDU_ACT_SKIP_DUP;
            return;
        }
        if (!fr->raw.hw_is_est && ps->baked_step == 1u && !ps->is_est &&
            cdu_decimation_step(fr->raw.y_stride, fr->raw.c_stride, fr->raw.h,
                                ps->ys, ps->cs, ps->h) != 0u) {
            ps->seq = ++tr->seq;
            plan->action = S1_CDU_ACT_SKIP_DUP;
            return;
        }
        if (fr->raw.is_nv16 && !fr->raw.decimated && ps->baked_step > 1u) {
            uint32_t k = cdu_decimation_step(ps->ys, ps->cs, ps->h,
                                             fr->raw.y_stride, fr->raw.c_stride, fr->raw.h);
            if (k > 1u) {
                skip_step    = k;
                prev_baked_h = ps->baked_h;
                matched_slot = (int32_t)m;
                break;
            }
        }
        if (fr->raw.decimated && ps->baked_step > 1u) {
            ps->seq = ++tr->seq;
            plan->action = S1_CDU_ACT_SKIP_EST;
            return;
        }
        break;
    }

    if (fr->raw.decimated && (!fr->raw.is_nv16 || !allow_decimated_nv16 || fr->raw.est_k < 2u)) {
        plan->action = S1_CDU_ACT_SKIP_EST;
        return;
    }

    if (fr->raw.is_nv16 && skip_step > 1u) {
        plan->action       = S1_CDU_ACT_BAKE_REMAINDER;
        plan->matched_slot = matched_slot;
        plan->skip_step    = skip_step;
        plan->phys_h       = fr->bake_h;
        uint32_t sc = 0u;

        for (uint32_t ph = 1u; ph < skip_step && ph < fr->bake_h && sc < S1_PHOTO_MAX_SLICES; ++ph) {
            S1PhotoSlice *sl = &plan->slices[sc++];
            sl->y_va      = fr->y_va + ph * fr->raw.y_stride;
            sl->c_va      = fr->c_va + ph * fr->raw.c_stride;
            sl->h         = (fr->bake_h - ph + skip_step - 1u) / skip_step;
            sl->ys        = fr->raw.y_stride * skip_step;
            sl->cs        = fr->raw.c_stride * skip_step;
            sl->dith_mul  = skip_step & 1u;
            sl->dith_add  = ph & 1u;
            sl->phys_row0 = ph;
            sl->phys_step = skip_step;
        }

        uint32_t ph0_total = (fr->bake_h + skip_step - 1u) / skip_step;
        if (prev_baked_h < ph0_total && sc < S1_PHOTO_MAX_SLICES) {
            uint32_t r_phys0 = prev_baked_h * skip_step;
            S1PhotoSlice *sl = &plan->slices[sc++];
            sl->y_va      = fr->y_va + r_phys0 * fr->raw.y_stride;
            sl->c_va      = fr->c_va + r_phys0 * fr->raw.c_stride;
            sl->h         = ph0_total - prev_baked_h;
            sl->ys        = fr->raw.y_stride * skip_step;
            sl->cs        = fr->raw.c_stride * skip_step;
            sl->dith_mul  = skip_step & 1u;
            sl->dith_add  = r_phys0 & 1u;
            sl->phys_row0 = r_phys0;
            sl->phys_step = skip_step;
        }
        plan->slice_count = sc;
        return;
    }

    plan->action      = fr->raw.decimated ? S1_CDU_ACT_BAKE_EST : S1_CDU_ACT_BAKE_FULL;
    plan->slice_count = 1u;
    S1PhotoSlice *sl  = &plan->slices[0];
    sl->y_va          = fr->y_va;
    sl->c_va          = fr->c_va;
    sl->h             = fr->bake_h;
    sl->ys            = fr->raw.y_stride;
    sl->cs            = fr->raw.c_stride;
    if (fr->raw.decimated) {
        uint32_t k    = fr->raw.est_k;
        sl->dith_mul  = k & 1u;
        sl->dith_add  = 0u;
        sl->phys_row0 = 0u;
        sl->phys_step = k;
        plan->phys_h  = fr->raw.hires_step ? (uint32_t)fr->raw.hires_height : (fr->bake_h * k);
    } else {
        sl->dith_mul  = 1u;
        sl->dith_add  = 0u;
        sl->phys_row0 = 0u;
        sl->phys_step = 1u;
        plan->phys_h  = fr->bake_h;
    }
}

static void cdu_commit_pass(S1CduTracker *tr, const S1CduFrame *fr,
                            const S1CduPlan *plan, uint32_t cfg_gen, uint32_t post_fp) {
    S1CduPrevState *ps = (plan->matched_slot >= 0 && (uint32_t)plan->matched_slot < S1_CDU_PREV_SLOTS)
                         ? &tr->slots[plan->matched_slot]
                         : cdu_alloc_slot(tr, fr->y_va, fr->c_va);
    ps->y_va       = fr->y_va;
    ps->c_va       = fr->c_va;
    ps->w          = fr->raw.w;
    ps->h          = fr->raw.h;
    ps->baked_h    = fr->bake_h;
    ps->ys         = fr->raw.y_stride;
    ps->cs         = fr->raw.c_stride;
    ps->row0_fp    = post_fp;
    ps->cfg_gen    = cfg_gen;
    ps->seq        = ++tr->seq;
    ps->is_est     = fr->raw.is_est;
    ps->baked_step = (uint8_t)(fr->raw.decimated ? fr->raw.est_k : 1u);
}

/* --- Core Photo Pipeline Service State (.bss under s_cdu_lock -> tiny RTOS stack!) --- */

typedef struct {
    uint8_t           used;
    uint8_t           active;
    int8_t            owner_slot;
    uint8_t           pad;
    S1PhotoEffectSpec spec;
} S1PhotoSlot;

static S1PhotoSlot       s_slots[S1_PHOTO_MAX_EFFECTS];
static volatile uint32_t s_active_count   = 0u;
static volatile uint32_t s_dag_refcount   = 0u;
static volatile uint32_t s_eff_min_w      = 1024u;
static volatile uint32_t s_eff_min_h      = 512u;
static volatile uint32_t s_eff_any_nv12   = 0u;
static volatile uint32_t s_cdu_calls      = 0u;
static volatile uint32_t s_bakes_run      = 0u;
static volatile uint32_t s_dag_ser_hits   = 0u;
static volatile uint32_t s_err_geom       = 0u;
static volatile uint32_t s_err_addr       = 0u;
static volatile uint32_t s_skip_est       = 0u;
static volatile uint32_t s_skip_dup       = 0u;
static volatile uint32_t s_last_err_y_dma = 0u;
static volatile uint16_t s_last_err_w     = 0u;
static volatile uint16_t s_last_err_h     = 0u;
static volatile uint32_t s_cfg_gen        = 1u;
static int32_t           s_loading_owner  = -1;
static uint8_t           s_hooks_installed = 0u;

#ifndef S1_HOST_TEST
static S1HookId          s_hk_cdu         = S1_HOOK_INVALID_ID;
static S1HookId          s_hk_dag_norm    = S1_HOOK_INVALID_ID;
static S1HookId          s_hk_dag_alt1    = S1_HOOK_INVALID_ID;
static S1HookId          s_hk_dag_alt2    = S1_HOOK_INVALID_ID;
static S1HookId          s_hk_dag_alt3    = S1_HOOK_INVALID_ID;
static S1HookId          s_hk_dag_alt4    = S1_HOOK_INVALID_ID;
static s1_cdu_enc_fn     s_next_cdu       = 0;
static s1_dag_build_fn   s_next_dag_norm  = 0;
static s1_dag_build_fn   s_next_dag_alt1  = 0;
static s1_dag_build_fn   s_next_dag_alt2  = 0;
static s1_dag_build_fn   s_next_dag_alt3  = 0;
static s1_dag_build_fn   s_next_dag_alt4  = 0;
#endif

/* Dual-lane scratch state (.bss under per-lane lock -> tiny RTOS stack!):
 *   - s_lane_main: >= 1024x512 Main JPEG, High-Res, MPF & RW2 Screen-nail (SMP 3-core)
 *   - s_lane_tiny: < 1024x1024 Still EXIF/Grid thumbnails (160x120 / 320x212 / 800x600)
 *                  with an independent lock & LRU tracker so CH1 NEVER waits behind
 *                  CH0's 24MP Main JPEG bake during burst shooting! */
typedef struct {
    S1CduLock    lock;
    S1CduTracker tracker;
    S1CduRawInfo raw;
    S1CduFrame   fr;
    S1CduPlan    plan;
    S1PhotoPass  pass;
} S1PhotoLane;

static S1PhotoLane s_lane_main;
static S1PhotoLane s_lane_tiny;

static void photo_locks_acquire_all(void) {
    cdu_lock_acquire(&s_lane_main.lock);
    cdu_lock_acquire(&s_lane_tiny.lock);
}

static void photo_locks_release_all(void) {
    cdu_lock_release(&s_lane_tiny.lock);
    cdu_lock_release(&s_lane_main.lock);
}

/* A configuration save may check a lane, but must never queue behind a
 * CDU callback or hold that lane while calling VFS. */
static int photo_try_idle(S1CduLock *lock) {
    uint32_t turn = __atomic_load_n(&lock->now, __ATOMIC_ACQUIRE);
    return __atomic_compare_exchange_n(&lock->next, &turn, turn + 1u, 1,
                                       __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

static int photo_has_estimate(const S1PhotoLane *lane) {
    for (uint32_t i = 0; i < S1_CDU_PREV_SLOTS; ++i)
        if (lane->tracker.slots[i].y_va && lane->tracker.slots[i].is_est) return 1;
    return 0;
}

int s1_photo_config_idle(void) {
#ifndef S1_HOST_TEST
    if (*(const volatile uint32_t *)(uintptr_t)S1_RAM_REC_FLAG_A ||
        *(const volatile uint32_t *)(uintptr_t)S1_RAM_REC_FLAG_B ||
        *(const volatile uint32_t *)(uintptr_t)S1_RAM_REC_STATE) return 0;
#endif
    if (!photo_try_idle(&s_lane_main.lock)) return 0;
    int idle = 0;
    if (photo_try_idle(&s_lane_tiny.lock)) {
        idle = !photo_has_estimate(&s_lane_main) && !photo_has_estimate(&s_lane_tiny);
        cdu_lock_release(&s_lane_tiny.lock);
    }
    cdu_lock_release(&s_lane_main.lock);
    return idle;
}

/* Strictly exclude MovieSoft video cover / poster thumbnail encodes:
 *   1. Verified 07_postboot3.bin @ 0x014FE50C (VclCduJpegControlEnc::... -> blx 0x005E00E0):
 *      ONLY MovieSoft video codec caller in 07_postboot3.bin (0x013F0000..0x01890300).
 *      Because s1_hook_inline patches 0x005E00E0 via B.W + LDR PC, caller LR is 100% preserved!
 *   2. Belt-and-suspenders: never process any CDU encode while movie REC is active
 *      (verified 3-word RTOS movie-recorder flags S1_RAM_REC_FLAG_A/B/STATE). */
static int cdu_is_video_context(uint32_t caller_lr) {
    uint32_t lr = caller_lr & ~1u;
    if (lr >= S1_DOMAIN_PB3_BASE && lr < S1_PB3_CODE_END)
        return 1;
    if (photo_is_rec_active())
        return 1;
    return 0;
}

static void recalc_counts_locked(void) {
    uint32_t act = 0u, dag = 0u, min_w = 0xFFFFu, min_h = 0xFFFFu, any_nv12 = 0u;
    for (uint32_t i = 0u; i < S1_PHOTO_MAX_EFFECTS; ++i) {
        if (!s_slots[i].used || !s_slots[i].active || !s_slots[i].spec.process)
            continue;
        act++;
        uint32_t mw = s_slots[i].spec.min_w ? (uint32_t)s_slots[i].spec.min_w : 1024u;
        uint32_t mh = s_slots[i].spec.min_h ? (uint32_t)s_slots[i].spec.min_h : 512u;
        if (mw < min_w) min_w = mw;
        if (mh < min_h) min_h = mh;
        if ((s_slots[i].spec.flags & S1_PHOTO_FLAG_NV12) != 0u) any_nv12 = 1u;
        if ((s_slots[i].spec.flags & S1_PHOTO_FLAG_NO_DAG_SERIAL) == 0u)
            dag++;
    }
    s_eff_min_w    = act ? min_w : 1024u;
    s_eff_min_h    = act ? min_h : 512u;
    s_eff_any_nv12 = any_nv12;
    photo_dmb();
    s_active_count = act;
    s_dag_refcount = dag;
    photo_dmb();
}

static void photo_dispatch_lane(void *param, S1PhotoLane *lane, int tiny_lane) {
    cdu_lock_acquire(&lane->lock);

    uint32_t eff_min_w = 0xFFFFu;
    uint32_t eff_min_h = 0xFFFFu;
    int any_dec16 = 0, any_full_req = 0, any_nv12 = 0, any_hires = 0, any_active = 0;

    for (uint32_t i = 0u; i < S1_PHOTO_MAX_EFFECTS; ++i) {
        const S1PhotoSlot *sl = &s_slots[i];
        if (!sl->used || !sl->active || !sl->spec.process) continue;
        any_active = 1;
        uint32_t mw = sl->spec.min_w ? (uint32_t)sl->spec.min_w : 1024u;
        uint32_t mh = sl->spec.min_h ? (uint32_t)sl->spec.min_h : 512u;
        if (mw < eff_min_w) eff_min_w = mw;
        if (mh < eff_min_h) eff_min_h = mh;
        if ((sl->spec.flags & S1_PHOTO_FLAG_DECIMATED_NV16) != 0u) any_dec16 = 1;
        if ((sl->spec.flags & S1_PHOTO_FLAG_FULL_FRAME) != 0u)     any_full_req = 1;
        if ((sl->spec.flags & S1_PHOTO_FLAG_NV12) != 0u)           any_nv12  = 1;
        if (!tiny_lane && (sl->spec.flags & S1_PHOTO_FLAG_HIGHRES_JPEG) != 0u) any_hires = 1;
    }
    if (!any_active) {
        cdu_lock_release(&lane->lock);
        return;
    }

    cdu_decode_raw(param, &lane->raw, any_hires);
    if (!lane->raw.is_nv16 && !any_nv12) {
        cdu_lock_release(&lane->lock);
        return;
    }
    int map_rc = cdu_validate_and_map(&lane->raw, eff_min_w, eff_min_h, any_hires, &lane->fr);
    if (map_rc != 0) {
        /* Never wipe LRU history on unsupported/non-still geometry! */
        if (map_rc == 4) {
            (void)photo_atomic_fetch_add(&s_err_addr, 1u);
            s_last_err_y_dma = lane->raw.y_addr;
            s_last_err_w     = (uint16_t)lane->raw.w;
            s_last_err_h     = (uint16_t)lane->raw.h;
        } else if (map_rc == 3 && lane->raw.w >= eff_min_w) {
            (void)photo_atomic_fetch_add(&s_err_geom, 1u);
            s_last_err_y_dma = lane->raw.y_addr;
            s_last_err_w     = (uint16_t)lane->raw.w;
            s_last_err_h     = (uint16_t)lane->raw.h;
        }
        cdu_lock_release(&lane->lock);
        return;
    }

    uint32_t gen = s_cfg_gen;
    cdu_plan_pass(&lane->tracker, &lane->fr, gen, (any_dec16 && !any_full_req) ? 1 : 0, &lane->plan);
    if (lane->plan.action == S1_CDU_ACT_SKIP_DUP ||
        lane->plan.action == S1_CDU_ACT_SKIP_EST ||
        lane->plan.slice_count == 0u) {
        if (lane->plan.action == S1_CDU_ACT_SKIP_DUP) (void)photo_atomic_fetch_add(&s_skip_dup, 1u);
        else if (lane->plan.action == S1_CDU_ACT_SKIP_EST) (void)photo_atomic_fetch_add(&s_skip_est, 1u);
        cdu_lock_release(&lane->lock);
        return;
    }

    /* Determine whether this CDU pass belongs to a Live-View still capture (even if the user
     * pressed Playback immediately after shutter or Auto Review popped up before CH1 covers!). */
    uint32_t now_ms  = photo_now_ms();
    int      from_lv = 0;
    if (!photo_is_playback()) {
        from_lv = 1;
    } else if (s_lv_cdu_inflight > 0u ||
               (s_lv_cap_armed != 0u &&
                ((uint32_t)(now_ms - s_lv_cap_last_ms) <= S1_LV_CAP_GRACE_MS ||
                 (lv_dag_has_y(lane->raw.y_addr) &&
                  (uint32_t)(now_ms - s_lv_cap_last_ms) <= 15000u)))) {
        from_lv = 1;
    } else if (s_lv_cap_armed != 0u) {
        s_lv_cap_armed = 0u;
        for (uint32_t i = 0u; i < S1_LV_DAG_Y_SLOTS; ++i)
            s_lv_dag_y[i] = 0u;
    }
    if (from_lv) {
        s_lv_cap_armed   = 1u;
        s_lv_cap_last_ms = now_ms;
        (void)photo_atomic_fetch_add(&s_lv_cdu_inflight, 1u);
    }

    S1PhotoPass *ps = &lane->pass;
    ps->w               = lane->fr.raw.w;
    ps->h               = lane->fr.raw.h;
    ps->bake_h          = lane->fr.bake_h;
    ps->phys_h          = lane->plan.phys_h;
    ps->row_span        = lane->fr.row_span;
    ps->y_va            = lane->fr.y_va;
    ps->c_va            = lane->fr.c_va;
    ps->y_stride        = lane->fr.raw.y_stride;
    ps->c_stride        = lane->fr.raw.c_stride;
    ps->y_cached        = lane->fr.y_cached;
    ps->c_cached        = lane->fr.c_cached;
    ps->is_nv16         = lane->fr.raw.is_nv16;
    ps->is_est          = lane->fr.raw.is_est;
    ps->decimated       = lane->fr.raw.decimated;
    ps->ch              = (uint8_t)lane->fr.raw.ch;
    ps->est_k           = lane->plan.est_k;
    ps->skip_step       = lane->plan.skip_step;
#ifdef S1_HOST_TEST
    ps->photo_style_raw = 0u;
#else
    ps->photo_style_raw = *(const volatile uint8_t *)(uintptr_t)S1_RAM_PHOTO_STYLE;
#endif
    ps->modified        = 0u;
    ps->touched_partial = 0u;
    ps->from_lv_capture = (uint8_t)from_lv;
    ps->slice_count     = lane->plan.slice_count;
    for (uint32_t i = 0u; i < lane->plan.slice_count; ++i) {
        ps->slices[i].y_va      = lane->plan.slices[i].y_va;
        ps->slices[i].c_va      = lane->plan.slices[i].c_va;
        ps->slices[i].h         = lane->plan.slices[i].h;
        ps->slices[i].ys        = lane->plan.slices[i].ys;
        ps->slices[i].cs        = lane->plan.slices[i].cs;
        ps->slices[i].dith_mul  = lane->plan.slices[i].dith_mul;
        ps->slices[i].dith_add  = lane->plan.slices[i].dith_add;
        ps->slices[i].phys_row0 = lane->plan.slices[i].phys_row0;
        ps->slices[i].phys_step = lane->plan.slices[i].phys_step;
    }

    int any_mod = 0;
    int any_full_row0 = 0;
    for (uint32_t i = 0u; i < S1_PHOTO_MAX_EFFECTS; ++i) {
        const S1PhotoSlot *sl = &s_slots[i];
        if (!sl->used || !sl->active || !sl->spec.process) continue;
        uint32_t mw = sl->spec.min_w ? (uint32_t)sl->spec.min_w : 1024u;
        uint32_t mh = sl->spec.min_h ? (uint32_t)sl->spec.min_h : 512u;
        if (ps->w < mw || ps->bake_h < mh) continue;
        if (!ps->is_nv16 && (sl->spec.flags & S1_PHOTO_FLAG_NV12) == 0u) continue;
        if (ps->decimated && (sl->spec.flags & S1_PHOTO_FLAG_DECIMATED_NV16) == 0u) continue;
        if (lane->fr.raw.hires_step != 0u && (sl->spec.flags & S1_PHOTO_FLAG_HIGHRES_JPEG) == 0u) continue;

        ps->modified        = 0u;
        ps->touched_partial = 0u;
        sl->spec.process(sl->spec.ctx, ps);
        if (ps->modified) {
            any_mod = 1;
            if (!ps->touched_partial) any_full_row0 = 1;
        }
    }

    if (any_mod) {
        photo_dsb();
        int need_inv = (!any_full_row0 || lane->plan.skip_step > 1u) ? 1 : 0;
        uint32_t post_fp = get_row0_fp(&lane->fr, need_inv);
        cdu_commit_pass(&lane->tracker, &lane->fr, &lane->plan, gen, post_fp);
        (void)photo_atomic_fetch_add(&s_bakes_run, 1u);
    }
    if (from_lv) {
        /* Refresh quiet-idle window at pass END so 2.6s Film Sim / 96MP CH0 keeps CH1 covers armed! */
        s_lv_cap_last_ms = photo_now_ms();
        (void)photo_atomic_fetch_sub(&s_lv_cdu_inflight, 1u);
    }

    cdu_lock_release(&lane->lock);
}

static void photo_dispatch_cdu_ex(void *param, uint32_t caller_lr) {
    (void)photo_atomic_fetch_add(&s_cdu_calls, 1u);
    if (!param || s_active_count == 0u || cdu_is_video_context(caller_lr))
        return;

    /* Lock-free fast-filter & lane routing BEFORE acquiring any lock:
     *   - Small Still EXIF/Grid thumbnails (< 1024x1024, e.g. 160x120 / 320x212 / 800x600)
     *     route to independent s_lane_tiny so CH1 NEVER stalls behind CH0's 24MP bake
     *     (prevents .RW2 writer timeout / 0-byte .RW2 corruption during burst shooting!).
     *   - Large Still frames (>= 1024x512, Main / High-Res / MPF / RW2 Screen-nail)
     *     route to s_lane_main (unchanged!). */
    const uint8_t *rp = (const uint8_t *)param;
    uint32_t rw      = photo_rd_u32le(rp + 0x20u);
    uint32_t rh      = photo_rd_u32le(rp + 0x24u);
    uint32_t rpacked = photo_rd_u32le(rp + 0x3Cu);
    uint32_t rfmt48  = photo_rd_u32le(rp + 0x48u);
    if (rpacked != 0u || rw < s_eff_min_w || rh < s_eff_min_h ||
        (rfmt48 == 0u && s_eff_any_nv12 == 0u))
        return;

    if (rw < S1_CDU_LARGE_MIN_W && rh < S1_CDU_LARGE_MIN_W) {
        photo_dispatch_lane(param, &s_lane_tiny, 1);
    } else if (rw >= S1_CDU_LARGE_MIN_W && rh >= S1_CDU_LARGE_MIN_H) {
        photo_dispatch_lane(param, &s_lane_main, 0);
    }
}

#ifndef S1_HOST_TEST
static uint32_t hook_cdu_jpeg_enc(void *param) {
    if (s_active_count != 0u) {
        uint32_t caller_lr = (uint32_t)(uintptr_t)__builtin_return_address(0);
        photo_dispatch_cdu_ex(param, caller_lr);
    }
    return s_next_cdu ? s_next_cdu(param) : 0x12Fu;
}

static void hook_dag_norm(void *ctx, uint32_t *out_count) {
    if (s_next_dag_norm) s_next_dag_norm(ctx, out_count);
    if (s_dag_refcount != 0u) s_dag_ser_hits += dag_serialize_cdu(ctx, out_count);
}

static void hook_dag_alt1(void *ctx, uint32_t *out_count) {
    if (s_next_dag_alt1) s_next_dag_alt1(ctx, out_count);
    if (s_dag_refcount != 0u) s_dag_ser_hits += dag_serialize_cdu(ctx, out_count);
}

static void hook_dag_alt2(void *ctx, uint32_t *out_count) {
    if (s_next_dag_alt2) s_next_dag_alt2(ctx, out_count);
    if (s_dag_refcount != 0u) s_dag_ser_hits += dag_serialize_cdu(ctx, out_count);
}

static void hook_dag_alt3(void *ctx, uint32_t *out_count) {
    if (s_next_dag_alt3) s_next_dag_alt3(ctx, out_count);
    if (s_dag_refcount != 0u) s_dag_ser_hits += dag_serialize_cdu(ctx, out_count);
}

static void hook_dag_alt4(void *ctx, uint32_t *out_count) {
    if (s_next_dag_alt4) s_next_dag_alt4(ctx, out_count);
    if (s_dag_refcount != 0u) s_dag_ser_hits += dag_serialize_cdu(ctx, out_count);
}
#endif

static int photo_ensure_hooks_installed(void) {
    if (s_hooks_installed)
        return 0;
#ifdef S1_HOST_TEST
    s_hooks_installed = 1u;
    return 0;
#else
    /* Core owns these shared hooks (-1) so plugin unload never orphans DAG/CDU */
    s1_hook_set_loading_owner(-1);
    int rc = s1_hook_inline(S1_FW_CDU_JPEG_ENC, (void *)hook_cdu_jpeg_enc,
                            &s_hk_cdu, (void **)&s_next_cdu);
    if (rc != S1_HOOK_OK) {
        s1_hook_set_loading_owner(s_loading_owner);
        return rc;
    }

    (void)s1_hook_bl(S1_SITE_DAG_BUILD_NORMAL, (void *)hook_dag_norm,
                     &s_hk_dag_norm, (void **)&s_next_dag_norm);
    (void)s1_hook_bl(S1_SITE_DAG_BUILD_ALT1, (void *)hook_dag_alt1,
                     &s_hk_dag_alt1, (void **)&s_next_dag_alt1);
    (void)s1_hook_bl(S1_SITE_DAG_BUILD_ALT2, (void *)hook_dag_alt2,
                     &s_hk_dag_alt2, (void **)&s_next_dag_alt2);
    (void)s1_hook_inline(S1_FW_DAG_BUILD_ALT3, (void *)hook_dag_alt3,
                         &s_hk_dag_alt3, (void **)&s_next_dag_alt3);
    (void)s1_hook_inline(S1_FW_DAG_BUILD_ALT4, (void *)hook_dag_alt4,
                         &s_hk_dag_alt4, (void **)&s_next_dag_alt4);

    s1_hook_set_loading_owner(s_loading_owner);
    s_hooks_installed = 1u;
    return 0;
#endif
}

int s1_photo_init(void) {
    for (uint32_t i = 0u; i < S1_PHOTO_MAX_EFFECTS; ++i) {
        s_slots[i].used = 0u;
        s_slots[i].active = 0u;
        s_slots[i].owner_slot = -1;
    }
    for (uint32_t i = 0u; i < S1_CDU_PREV_SLOTS; ++i) {
        s_lane_main.tracker.slots[i].y_va = 0u;
        s_lane_tiny.tracker.slots[i].y_va = 0u;
    }
    s_lane_main.tracker.seq = 0u;
    s_lane_tiny.tracker.seq = 0u;
    s_lane_main.lock.next   = 0u;
    s_lane_main.lock.now    = 0u;
    s_lane_tiny.lock.next   = 0u;
    s_lane_tiny.lock.now    = 0u;
    s_active_count  = 0u;
    s_dag_refcount  = 0u;
    s_eff_min_w     = 1024u;
    s_eff_min_h     = 512u;
    s_eff_any_nv12  = 0u;
    s_cdu_calls     = 0u;
    s_bakes_run     = 0u;
    s_dag_ser_hits  = 0u;
    s_err_geom      = 0u;
    s_err_addr      = 0u;
    s_skip_est      = 0u;
    s_skip_dup      = 0u;
    s_last_err_y_dma = 0u;
    s_last_err_w    = 0u;
    s_last_err_h    = 0u;
    s_cfg_gen       = 1u;
    for (uint32_t i = 0u; i < S1_LV_DAG_Y_SLOTS; ++i)
        s_lv_dag_y[i] = 0u;
    s_lv_dag_y_wr     = 0u;
    s_lv_cap_last_ms  = 0u;
    s_lv_cdu_inflight = 0u;
    s_lv_cap_armed    = 0u;
    s_loading_owner   = -1;
    s_hooks_installed = 0u;
    return 0;
}

void s1_photo_set_loading_owner(int32_t owner_slot) {
    s_loading_owner = owner_slot;
}

void s1_photo_remove_owner(int32_t owner_slot) {
    photo_locks_acquire_all();
    for (uint32_t i = 0u; i < S1_PHOTO_MAX_EFFECTS; ++i) {
        if (s_slots[i].used && s_slots[i].owner_slot == (int8_t)owner_slot) {
            s_slots[i].used = 0u;
            s_slots[i].active = 0u;
            s_slots[i].owner_slot = -1;
        }
    }
    recalc_counts_locked();
    photo_locks_release_all();
}

S1PhotoHandle s1_photo_register(const S1PhotoEffectSpec *spec) {
    if (!spec || !spec->process)
        return S1_PHOTO_INVALID_HANDLE;
    if (photo_ensure_hooks_installed() != 0)
        return S1_PHOTO_INVALID_HANDLE;

    photo_locks_acquire_all();
    S1PhotoHandle h = S1_PHOTO_INVALID_HANDLE;
    for (uint32_t i = 0u; i < S1_PHOTO_MAX_EFFECTS; ++i) {
        if (!s_slots[i].used) {
            s_slots[i].used               = 1u;
            s_slots[i].active             = 0u;
            s_slots[i].owner_slot         = (int8_t)s_loading_owner;
            s_slots[i].spec.plugin_fourcc = spec->plugin_fourcc;
            s_slots[i].spec.flags         = spec->flags;
            s_slots[i].spec.min_w         = spec->min_w;
            s_slots[i].spec.min_h         = spec->min_h;
            s_slots[i].spec.ctx           = spec->ctx;
            s_slots[i].spec.process       = spec->process;
            h = (S1PhotoHandle)i;
            break;
        }
    }
    recalc_counts_locked();
    photo_locks_release_all();
    return h;
}

int s1_photo_unregister(S1PhotoHandle h) {
    if (h < 0 || (uint32_t)h >= S1_PHOTO_MAX_EFFECTS)
        return -1;
    photo_locks_acquire_all();
    s_slots[h].used = 0u;
    s_slots[h].active = 0u;
    s_slots[h].owner_slot = -1;
    recalc_counts_locked();
    photo_locks_release_all();
    return 0;
}

int s1_photo_set_active(S1PhotoHandle h, int active) {
    if (h < 0 || (uint32_t)h >= S1_PHOTO_MAX_EFFECTS)
        return -1;
    photo_locks_acquire_all();
    if (!s_slots[h].used) {
        photo_locks_release_all();
        return -1;
    }
    s_slots[h].active = active ? 1u : 0u;
    recalc_counts_locked();
    photo_locks_release_all();
    return 0;
}

void s1_photo_shutdown(void) {
    photo_locks_acquire_all();
    for (uint32_t i = 0u; i < S1_PHOTO_MAX_EFFECTS; ++i)
        s_slots[i].active = 0u;
    s_active_count    = 0u;
    s_dag_refcount    = 0u;
    s_hooks_installed = 0u;
    photo_dmb();
    photo_locks_release_all();
}

void s1_photo_bump_cfg_gen(void) {
    (void)photo_atomic_fetch_add(&s_cfg_gen, 1u);
}

void s1_photo_get_stats(S1PhotoStats *out) {
    if (!out) return;
    out->cdu_calls       = s_cdu_calls;
    out->bakes_run       = s_bakes_run;
    out->dag_ser_hits    = s_dag_ser_hits;
    out->active_count    = s_active_count;
    out->dag_refcount    = s_dag_refcount;
    out->hooks_installed = s_hooks_installed;
    out->pad[0] = out->pad[1] = out->pad[2] = 0u;
    out->err_geom       = s_err_geom;
    out->err_addr       = s_err_addr;
    out->skip_est       = s_skip_est;
    out->skip_dup       = s_skip_dup;
    out->last_err_y_dma = s_last_err_y_dma;
    out->last_err_w     = s_last_err_w;
    out->last_err_h     = s_last_err_h;
}

#ifdef S1_HOST_TEST
void s1_photo_test_reset(void) {
    (void)s1_photo_init();
    s_host_fp_cb      = 0;
    s_host_fp_ctx     = 0;
    s_host_rec_active = 0;
    s_host_disp_mode  = 1u;
    s_host_now_ms     = 1000u;
}

void s1_photo_test_set_fp_cb(s1_photo_host_fp_fn cb, void *ctx) {
    s_host_fp_cb  = cb;
    s_host_fp_ctx = ctx;
}

void s1_photo_test_set_rec_active(int active) {
    s_host_rec_active = active ? 1 : 0;
}

void s1_photo_test_set_disp_mode(uint8_t disp_mode) {
    s_host_disp_mode = disp_mode;
}

void s1_photo_test_set_now_ms(uint32_t now_ms) {
    s_host_now_ms = now_ms;
}

void s1_photo_test_lock_main_lane(int lock) {
    if (lock) cdu_lock_acquire(&s_lane_main.lock);
    else      cdu_lock_release(&s_lane_main.lock);
}

void s1_photo_test_dispatch_cdu_lr(void *param, uint32_t caller_lr) {
    photo_dispatch_cdu_ex(param, caller_lr);
}

void s1_photo_test_dispatch_cdu(void *param) {
    photo_dispatch_cdu_ex(param, 0x0059D803u); /* Simulated 03_program.bin Still caller */
}

uint32_t s1_photo_test_dag_add_edges(uint32_t *dep_arr, const uint8_t *kind_arr,
                                     const uint32_t *y_arr, uint32_t count) {
    if (!dep_arr || count < 2u || count > S1_DAG_MAX_STAGES)
        return 0u;
    uint8_t  stage_grp[S1_DAG_MAX_STAGES];
    uint32_t grp_dep[S1_DAG_MAX_STAGES];
    uint32_t valid = (count == 32u) ? 0xFFFFFFFFu : ((1u << count) - 1u);
    for (uint32_t i = 0u; i < count; ++i) {
        stage_grp[i] = (uint8_t)i;
        grp_dep[i]   = dep_arr[i] & valid;
    }
    return dag_add_edges(dep_arr, kind_arr, y_arr, stage_grp, grp_dep, count, count);
}

int s1_photo_test_dag_topo_order(uint32_t *dep_arr, uint32_t count,
                                 uint8_t out_new_to_old[32], uint8_t out_old_to_new[32]) {
    if (!dep_arr || count < 1u || count > S1_DAG_MAX_STAGES)
        return 0;
    uint8_t  grp_start[S1_DAG_MAX_STAGES];
    uint8_t  grp_len[S1_DAG_MAX_STAGES];
    uint32_t grp_dep[S1_DAG_MAX_STAGES];
    uint32_t valid = (count == 32u) ? 0xFFFFFFFFu : ((1u << count) - 1u);
    for (uint32_t i = 0u; i < count; ++i) {
        grp_start[i] = (uint8_t)i;
        grp_len[i]   = 1u;
        grp_dep[i]   = dep_arr[i] & valid;
    }
    return dag_topo_order(dep_arr, count, grp_start, grp_len, grp_dep, count,
                          out_new_to_old, out_old_to_new);
}

uint32_t s1_photo_test_dag_serialize(void *ctx, uint32_t *out_count) {
    return dag_serialize_cdu(ctx, out_count);
}

uint32_t s1_photo_test_addr_to_va(uint32_t dma_addr, uint32_t bytes, int *out_cached) {
    return s1_cdu_addr_to_cpu_va_limit(dma_addr, bytes, S1_CDU_REGULAR_PLANE_BYTES, out_cached);
}
#endif
