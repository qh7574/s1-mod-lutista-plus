/* Lutista+ (DC-S1 V2.40) 3-Core Cortex-A7 SMP uITRON Transient Worker Pool.
 *
 * All firmware symbols 100% statically verified against DC-S1 V2.40 03_program.bin:
 *   - _tx_thread_current_ptr  : 0x00020040 (0x006C1BE8 / 0x006D19B0)
 *   - _tx_thread_execute_ptr  : 0x0002004C (0x006C1BE4)
 *   - uITRON max_tid          : 0x026D708C (0 in single-core QEMU -> auto 1-core!)
 *   - uITRON tcb_tbl          : 0x02A5FBE4 (tcb+0xEC == 0x10 = TTS_DMT)
 *   - cre_tsk                 : 0x0021F5B0 | 1
 *   - sta_tsk                 : 0x00299C80 | 1
 *   - set_tsk_affinity        : 0x0032FEB6 | 1
 *   - dly_tsk                 : 0x004CBAB4 | 1
 *   - WFI Idle tasks (TID 2/3/4 @ 0x00210182..0x002101D8, fn 0x0021EB19):
 *       Core 0 = pri 217, Core 1 = pri 218, Core 2 = pri 219!
 *     Stock active tasks occupy pri 1..209 -> band 210..213 is 100% UNUSED,
 *     strictly HIGHER priority than all 3 WFI Idle tasks and strictly LOWER
 *     priority than every real-time camera/shutter/LV/UI/SD/CDU task!
 *
 * Clean-Exit Transient Workers (background priority 213):
 *   - Workers are created ONCE dormant (tskatr=0), pinned to the two sibling cores,
 *     started per JPEG bake job via sta_tsk(), and return naturally -> 0x003395A4
 *     -> uiSYST (0x0035E32C) -> tx_thread_terminate -> TTS_DMT.
 *   - Zero persistent sleeping threads; dormant TCB reuse across reloads;
 *     bounded 5-second dormancy join watchdog guarantees CDU can NEVER deadlock.
 */
#ifndef S1_LUT_SMP_POOL_H
#define S1_LUT_SMP_POOL_H

#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"

#define S1_SMP_BG_WORKER_PRI    213u /* 100% unused band 210..213, strictly above WFI Idle (217/218/219)! */
#define S1_SMP_COOP_YIELD_MS    12u  /* Main-core cooperative 1ms yield cadence (< 16.6ms 60fps LV!) */
#define S1_SMP_JOIN_TIMEOUT_MS  5000u
#define S1_SMP_AUX_SENTINEL     0xAAu

typedef struct {
    uint32_t tskatr;
    uint32_t exinf;
    void    *task;
    uint32_t itskpri;
    uint32_t stksz;
    void    *stk;
} S1RtosCtsk;

typedef int32_t (*s1_rtos_cre_tsk_fn)(int32_t tid, const S1RtosCtsk *ctsk);
typedef int32_t (*s1_rtos_set_aff_fn)(int32_t tid, uint32_t core_mask);
typedef int32_t (*s1_rtos_sta_tsk_fn)(int32_t tid, uint32_t stacd);

typedef void (*s1_smp_chunk_fn)(void *user_ctx, uint32_t u0, uint32_t u1, uint32_t worker_idx);
typedef void (*s1_smp_aux_fn)(void *aux_ctx);

struct S1SmpPool;
typedef struct {
    struct S1SmpPool *pool;
    uint32_t          idx;
} S1SmpWorkerCtx;

typedef struct S1SmpPool {
    uint8_t        *stacks_base;
    uint32_t        stack_size;
    uint8_t         state;      /* 0=uninit, 1=ready, 2=single-core */
    uint8_t         workers;
    uint8_t         fail_code;  /* 0=ok, 'r'=rtos, 's'=stk, 'c'=conflict, 'f'=notid, 'k'=cre, 'a'=aff, 'j'=join */
    uint8_t         pad;
    int32_t         w_tid[2];
    const volatile uint32_t *w_tcb[2];
    uint32_t        w_aff[2];
    S1SmpWorkerCtx  w_ctx[2];
    S1SmpWorkerCtx  aux_wctx;
    s1_smp_aux_fn   aux_fn;
    void           *aux_ctx;

    s1_smp_chunk_fn   job_fn;
    void             *job_ctx;
    uint32_t          job_total;
    uint32_t          job_chunk;
    volatile uint32_t running;

    volatile uint32_t init_lock;
    uint32_t          _pad0[15];
    volatile uint32_t next_unit   __attribute__((aligned(64)));
    uint32_t          _pad1[15];
    volatile uint32_t active_mask __attribute__((aligned(64)));
    uint32_t          _pad2[15];
} S1SmpPool;

static inline void s1_smp_pool_init(S1SmpPool *pool, void *stacks_2x, uint32_t stack_size_each) {
    if (!pool) return;
    uint8_t *raw = (uint8_t *)pool;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(*pool); ++i) raw[i] = 0u;
    pool->stacks_base   = (uint8_t *)stacks_2x;
    pool->stack_size    = stack_size_each;
    pool->w_ctx[0].pool = pool;
    pool->w_ctx[0].idx  = 0u;
    pool->w_ctx[1].pool = pool;
    pool->w_ctx[1].idx  = 1u;
    pool->aux_wctx.pool = pool;
    pool->aux_wctx.idx  = S1_SMP_AUX_SENTINEL;
}

#ifndef S1_HOST_TEST
static inline uint32_t s1_smp_read_mpidr(void) {
    uint32_t m = 0u;
    __asm__ volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(m));
    return m;
}

static inline uint32_t s1_smp_tick_ms(void) {
    return *(const volatile uint32_t *)(uintptr_t)S1_VA_RTOS_TICK_MS;
}

static inline int s1_smp_rtos_is_live(uint32_t cur_core) {
    uint32_t mpidr   = s1_smp_read_mpidr();
    uint32_t max_tid = *(const volatile uint32_t *)(uintptr_t)S1_VA_RTOS_MAX_TID;
    if ((mpidr & 0xC0000000u) != 0x80000000u ||
        max_tid < 16u || max_tid > 2048u || cur_core >= 3u)
        return 0;
    void *const volatile *tcb_tbl    = (void *const volatile *)(uintptr_t)S1_VA_RTOS_TCB_TBL;
    const volatile uint32_t *cur_ptr = (const volatile uint32_t *)(uintptr_t)S1_VA_TX_CUR_PTR;
    uint32_t tid1_va = (uint32_t)(uintptr_t)tcb_tbl[0];
    uint32_t cur_va  = cur_ptr[cur_core];
    if (tid1_va < 0x00130000u || tid1_va >= 0x16100000u ||
        cur_va  < 0x00130000u || cur_va  >= 0x16100000u)
        return 0;
    return 1;
}

static inline int s1_smp_tcb_is_dormant(const volatile uint32_t *tcb, int allow_init_susp) {
    if (!tcb) return 1;
    uint32_t tskstat = tcb[0xECu / 4u];
    uint32_t tx_st   = tcb[0x30u / 4u];
    uint32_t tx_susp = tcb[0x38u / 4u];
    if (tskstat != 0x10u || tx_susp != 0u) return 0;
    if (!(tx_st == 1u || tx_st == 2u || (allow_init_susp && tx_st == 3u))) return 0;
    const volatile uint32_t *cur  = (const volatile uint32_t *)(uintptr_t)S1_VA_TX_CUR_PTR;
    const volatile uint32_t *exec = (const volatile uint32_t *)(uintptr_t)S1_VA_TX_EXEC_PTR;
    uint32_t tva = (uint32_t)(uintptr_t)tcb;
    for (uint32_t c = 0u; c < 3u; ++c) {
        if (cur[c] == tva || exec[c] == tva) return 0;
    }
    return 1;
}

static void s1_smp_worker_entry(uint32_t arg) {
    if (!arg) return;
    S1SmpWorkerCtx *wctx = (S1SmpWorkerCtx *)(uintptr_t)arg;
    S1SmpPool *pool = wctx->pool;
    if (!pool) return;

    if (wctx->idx == S1_SMP_AUX_SENTINEL) {
        __asm__ volatile("dmb sy" ::: "memory");
        s1_smp_aux_fn afn = pool->aux_fn;
        void *actx = pool->aux_ctx;
        if (afn) afn(actx);
        __asm__ volatile("dsb sy" ::: "memory");
        return;
    }

    uint32_t idx = (wctx->idx > 1u) ? 0u : wctx->idx;

    uint32_t bit = 1u << idx;
    __sync_fetch_and_or(&pool->active_mask, bit);
    __asm__ volatile("dmb sy" ::: "memory");

    if (pool->running && pool->job_fn && pool->job_chunk > 0u) {
        s1_smp_chunk_fn fn = pool->job_fn;
        void *ctx = pool->job_ctx;
        uint32_t total = pool->job_total;
        uint32_t chunk = pool->job_chunk;
        for (;;) {
            if (!pool->running) break;
            uint32_t u0 = __sync_fetch_and_add(&pool->next_unit, chunk);
            if (u0 >= total) break;
            uint32_t u1 = u0 + chunk;
            if (u1 > total) u1 = total;
            fn(ctx, u0, u1, idx + 1u);
        }
    }

    __asm__ volatile("dmb sy" ::: "memory");
    __sync_fetch_and_and(&pool->active_mask, ~bit);
    __asm__ volatile("dsb sy" ::: "memory");
}

static inline void s1_smp_ensure_init(S1SmpPool *pool, uint32_t cur_core) {
    if (!pool || pool->state == 2u) return;
    while (__sync_lock_test_and_set(&pool->init_lock, 1u) != 0u)
        __asm__ volatile("yield" ::: "memory");

    if (pool->state == 2u) {
        __sync_lock_release(&pool->init_lock);
        return;
    }
    if (!s1_smp_rtos_is_live(cur_core)) {
        pool->state     = 2u;
        pool->workers   = 0u;
        pool->fail_code = (uint8_t)'r';
        __sync_lock_release(&pool->init_lock);
        return;
    }
    if (!pool->stacks_base || pool->stack_size < 1024u) {
        pool->state     = 2u;
        pool->workers   = 0u;
        pool->fail_code = (uint8_t)'s';
        __sync_lock_release(&pool->init_lock);
        return;
    }

    uint32_t max_tid = *(const volatile uint32_t *)(uintptr_t)S1_VA_RTOS_MAX_TID;
    void *const volatile *tcb_tbl = (void *const volatile *)(uintptr_t)S1_VA_RTOS_TCB_TBL;
    uint32_t my_entry = (uint32_t)(uintptr_t)&s1_smp_worker_entry;

    /* NOTE: NEVER gate SMP on a single sample of _tx_thread_current_ptr[other]!
     * On real 3-core ThreadX SMP (0x006C1B30), cur_ptr[sibling] is transiently 0 during
     * every context switch; sampling 0 once would permanently lock the pool to 1C!
     * s1_smp_rtos_is_live(cur_core) + set_tsk_affinity(mask) already handle single-core QEMU. */
    uint32_t other[2] = { (cur_core + 1u) % 3u, (cur_core + 2u) % 3u };
    s1_rtos_set_aff_fn fn_aff = (s1_rtos_set_aff_fn)(uintptr_t)(S1_FW_RTOS_SET_AFF | 1u);
    if (pool->state == 1u) {
        /* Defense-in-depth: verify cached worker TCBs still belong to our worker entry */
        int valid = (pool->workers > 0u && pool->workers <= 2u);
        for (uint32_t i = 0u; valid && i < pool->workers; ++i) {
            int32_t tid = pool->w_tid[i];
            if (tid < 16 || (uint32_t)tid > max_tid) { valid = 0; break; }
            uint32_t cur_tva = (uint32_t)(uintptr_t)tcb_tbl[tid - 1];
            if (cur_tva == 0u || cur_tva != (uint32_t)(uintptr_t)pool->w_tcb[i] ||
                pool->w_tcb[i][0xD8u / 4u] != my_entry) {
                valid = 0;
                break;
            }
        }
        if (valid) {
            for (uint32_t i = 0u; i < pool->workers; ++i) {
                uint32_t want = 1u << other[i];
                if (pool->w_aff[i] != want && s1_smp_tcb_is_dormant(pool->w_tcb[i], 1)) {
                    if (fn_aff(pool->w_tid[i], want) == 0) pool->w_aff[i] = want;
                }
            }
            __sync_lock_release(&pool->init_lock);
            return;
        }
        /* Stale TCB table detected (e.g. RTOS reset) -> cleanly re-init workers! */
        pool->state   = 0u;
        pool->workers = 0u;
    }

    s1_rtos_cre_tsk_fn fn_cre = (s1_rtos_cre_tsk_fn)(uintptr_t)(S1_FW_RTOS_CRE_TSK | 1u);

    uint32_t my_stksz = pool->stack_size;
    uint32_t my_stk0  = (uint32_t)(uintptr_t)pool->stacks_base;
    uint32_t my_stk1  = my_stk0 + my_stksz;
    uint32_t my_end   = my_stk1 + my_stksz;

    /* Pass 1: Reuse exact dormant TCBs across reload (0 TID leak).
     * Only inspect plugin-arena entries (0x00E40000..0x00EC0000) or valid stack spans so
     * uninitialized/dummy stock TCB fields can never trigger a false stack-overlap conflict. */
    int32_t reused_tid[2] = { 0, 0 };
    const volatile uint32_t *reused_tcb[2] = { 0, 0 };
    int conflict_tcb = 0;
    uint32_t free_tids = 0u;

    for (int32_t tid = (int32_t)max_tid; tid >= 16; --tid) {
        uint32_t tva = (uint32_t)(uintptr_t)tcb_tbl[tid - 1];
        if (tva == 0u) {
            free_tids++;
            continue;
        }
        if (tva < 0x00130000u || tva >= 0x16100000u || (tva & 3u))
            continue;
        const volatile uint32_t *tcb = (const volatile uint32_t *)(uintptr_t)tva;
        uint32_t entry_fn = tcb[0xD8u / 4u];
        uint32_t stk_va   = tcb[0x0Cu / 4u];
        uint32_t stk_sz   = tcb[0x14u / 4u];
        int dormant       = s1_smp_tcb_is_dormant(tcb, 1);

        if (entry_fn == my_entry && stk_sz == my_stksz && dormant) {
            if (stk_va == my_stk0 && reused_tid[0] == 0) {
                reused_tid[0] = tid;
                reused_tcb[0] = tcb;
                continue;
            }
            if (stk_va == my_stk1 && reused_tid[1] == 0) {
                reused_tid[1] = tid;
                reused_tcb[1] = tcb;
                continue;
            }
        }
        if (entry_fn >= 0x00E40000u && entry_fn < 0x00EC0000u) {
            if (!dormant && entry_fn == my_entry)
                conflict_tcb = 1;
            if (stk_va >= 0x00130000u && stk_sz > 0u && stk_sz <= 0x01000000u) {
                uint32_t stk_end = (stk_va <= 0xFFFFFFFFu - stk_sz) ? (stk_va + stk_sz) : 0xFFFFFFFFu;
                if (stk_va < my_end && stk_end > my_stk0)
                    conflict_tcb = 1;
            }
        }
    }

    if (conflict_tcb) {
        pool->workers   = 0u;
        pool->state     = 2u;
        pool->fail_code = (uint8_t)'c';
        __sync_lock_release(&pool->init_lock);
        return;
    }

    /* Pass 2: Reuse matched dormant TCBs or create fresh dormant background tasks (pri=213).
     * Always preserve >= 1 spare stock TID! */
    uint32_t created = 0u;
    uint8_t  last_err = (uint8_t)'f';
    for (uint32_t i = 0u; i < 2u; ++i) {
        int32_t tid = reused_tid[i];
        const volatile uint32_t *tcb = reused_tcb[i];
        if (tid == 0) {
            if (free_tids < 2u) { last_err = (uint8_t)'f'; break; }
            for (int32_t cand = (int32_t)max_tid; cand >= 16; --cand) {
                if (tcb_tbl[cand - 1] == 0) { tid = cand; break; }
            }
            if (tid == 0) { last_err = (uint8_t)'f'; break; }

            S1RtosCtsk ct;
            ct.tskatr  = 0u;
            ct.exinf   = (uint32_t)(uintptr_t)&pool->w_ctx[i];
            ct.task    = (void *)(uintptr_t)my_entry;
            ct.itskpri = S1_SMP_BG_WORKER_PRI;
            ct.stksz   = my_stksz;
            ct.stk     = pool->stacks_base + i * my_stksz;
            if (fn_cre(tid, &ct) != 0) { last_err = (uint8_t)'k'; continue; }
            free_tids--;
            uint32_t tva = (uint32_t)(uintptr_t)tcb_tbl[tid - 1];
            if (tva < 0x00130000u || tva >= 0x16100000u || (tva & 3u)) { last_err = (uint8_t)'k'; continue; }
            tcb = (const volatile uint32_t *)(uintptr_t)tva;
        }
        uint32_t mask = 1u << other[i];
        if (fn_aff(tid, mask) == 0) {
            pool->w_tid[created] = tid;
            pool->w_tcb[created] = tcb;
            pool->w_aff[created] = mask;
            created++;
        } else {
            last_err = (uint8_t)'a';
        }
    }
    pool->workers   = (uint8_t)created;
    pool->state     = (created > 0u) ? 1u : 2u;
    pool->fail_code = (created > 0u) ? 0u : last_err;
    __sync_lock_release(&pool->init_lock);
}

/* Proactively create dormant SMP workers once the camera is booted (e.g. when Status opens)
 * so UI immediately reports 3C and the first photo has zero cre_tsk overhead. */
static inline void s1_smp_pool_warmup(S1SmpPool *pool) {
    if (!pool || pool->state != 0u) return;
    uint32_t cur_core = s1_smp_read_mpidr() & 3u;
    s1_smp_ensure_init(pool, cur_core);
}

/* Reuse dormant worker 0 (TID 297) for mutually-exclusive async menu jobs (e.g. batch LUT cache),
 * avoiding burning a 3rd TID out of DC-S1's 3 free TIDs (max_tid=297 vs 294 static tasks) so
 * photo baking ALWAYS gets full 3-Core SMP (TID 297 + TID 296, preserving TID 295 as spare)! */
static inline int s1_smp_pool_launch_aux(S1SmpPool *pool, const S1SdkApi *api,
                                         s1_smp_aux_fn fn, void *ctx) {
    if (!pool || !fn) return 0;
    uint32_t cur_core = s1_smp_read_mpidr() & 3u;
    s1_smp_ensure_init(pool, cur_core);
    if (pool->state != 1u || pool->workers == 0u)
        return 0;

    /* Briefly wait if worker 0 is finishing a preceding job */
    for (uint32_t w = 0u; w < 500u; ++w) {
        if (s1_smp_tcb_is_dormant(pool->w_tcb[0], 1))
            break;
        if (api && api->yield_ms) api->yield_ms(1u);
        else __asm__ volatile("yield" ::: "memory");
    }
    if (!s1_smp_tcb_is_dormant(pool->w_tcb[0], 1))
        return 0;

    pool->aux_fn  = fn;
    pool->aux_ctx = ctx;
    __asm__ volatile("dsb sy" ::: "memory");

    s1_rtos_sta_tsk_fn fn_sta = (s1_rtos_sta_tsk_fn)(uintptr_t)(S1_FW_RTOS_STA_TSK | 1u);
    return (fn_sta(pool->w_tid[0], (uint32_t)(uintptr_t)&pool->aux_wctx) == 0) ? 1 : 0;
}
#else
static inline void s1_smp_pool_warmup(S1SmpPool *pool) { (void)pool; }
#endif

static inline void s1_smp_pool_run(S1SmpPool *pool, const S1SdkApi *api,
                                   uint32_t total_units, uint32_t chunk_units,
                                   uint32_t min_units_for_smp,
                                   s1_smp_chunk_fn fn, void *user_ctx) {
    if (!fn || total_units == 0u) return;
    if (chunk_units == 0u) chunk_units = 1u;

#ifdef S1_HOST_TEST
    (void)pool; (void)api; (void)min_units_for_smp;
    for (uint32_t u0 = 0u; u0 < total_units; u0 += chunk_units) {
        uint32_t u1 = u0 + chunk_units;
        if (u1 > total_units) u1 = total_units;
        fn(user_ctx, u0, u1, 0u);
    }
#else
    uint32_t cur_core = s1_smp_read_mpidr() & 3u;
    int      can_yield = (api && api->yield_ms && s1_smp_rtos_is_live(cur_core));

    if (!pool || total_units < min_units_for_smp) {
        uint32_t last_ms = can_yield ? s1_smp_tick_ms() : 0u;
        uint32_t ch_cnt  = 0u;
        for (uint32_t u0 = 0u; u0 < total_units; u0 += chunk_units) {
            uint32_t u1 = u0 + chunk_units;
            if (u1 > total_units) u1 = total_units;
            fn(user_ctx, u0, u1, 0u);
            if (can_yield) {
                uint32_t now = s1_smp_tick_ms();
                if ((uint32_t)(now - last_ms) >= S1_SMP_COOP_YIELD_MS || ++ch_cnt >= 16u) {
                    api->yield_ms(1u);
                    last_ms = s1_smp_tick_ms();
                    ch_cnt = 0u;
                }
            }
        }
        return;
    }

    s1_smp_ensure_init(pool, cur_core);
    if (pool->state != 1u || pool->workers == 0u) {
        /* 1-core fallback: still yield every 12ms so high-pri CDU never starves Core-0 Live View! */
        uint32_t last_ms = can_yield ? s1_smp_tick_ms() : 0u;
        uint32_t ch_cnt  = 0u;
        for (uint32_t u0 = 0u; u0 < total_units; u0 += chunk_units) {
            uint32_t u1 = u0 + chunk_units;
            if (u1 > total_units) u1 = total_units;
            fn(user_ctx, u0, u1, 0u);
            if (can_yield) {
                uint32_t now = s1_smp_tick_ms();
                if ((uint32_t)(now - last_ms) >= S1_SMP_COOP_YIELD_MS || ++ch_cnt >= 16u) {
                    api->yield_ms(1u);
                    last_ms = s1_smp_tick_ms();
                    ch_cnt = 0u;
                }
            }
        }
        return;
    }

    pool->job_fn      = fn;
    pool->job_ctx     = user_ctx;
    pool->job_total   = total_units;
    pool->job_chunk   = chunk_units;
    pool->next_unit   = 0u;
    pool->active_mask = 0u;
    pool->running     = 1u;
    __asm__ volatile("dsb sy" ::: "memory");

    s1_rtos_sta_tsk_fn fn_sta = (s1_rtos_sta_tsk_fn)(uintptr_t)(S1_FW_RTOS_STA_TSK | 1u);
    uint32_t launched = 0u;
    for (uint32_t i = 0u; i < pool->workers; ++i) {
        if (s1_smp_tcb_is_dormant(pool->w_tcb[i], 1)) {
            if (fn_sta(pool->w_tid[i], (uint32_t)(uintptr_t)&pool->w_ctx[i]) == 0)
                launched |= (1u << i);
        }
    }

    /* Main CDU core (pri 33/35) steals chunks in parallel with 12ms cooperative yield so
     * 60fps Live View / AVIO / UI on Core 0 stay smooth while Core 1 & Core 2 keep baking! */
    uint32_t last_ms = can_yield ? s1_smp_tick_ms() : 0u;
    uint32_t ch_cnt  = 0u;
    for (;;) {
        uint32_t u0 = __sync_fetch_and_add(&pool->next_unit, chunk_units);
        if (u0 >= total_units) break;
        uint32_t u1 = u0 + chunk_units;
        if (u1 > total_units) u1 = total_units;
        fn(user_ctx, u0, u1, 0u);
        if (can_yield) {
            uint32_t now = s1_smp_tick_ms();
            if ((uint32_t)(now - last_ms) >= S1_SMP_COOP_YIELD_MS || ++ch_cnt >= 16u) {
                api->yield_ms(1u);
                last_ms = s1_smp_tick_ms();
                ch_cnt = 0u;
            }
        }
    }

    /* Close dispatch BEFORE waiting for active_mask == 0 & full kernel TCB dormancy */
    pool->running = 0u;
    __asm__ volatile("dsb sy" ::: "memory");

    /* Bounded kernel TCB dormancy join: guarantees CDU task can NEVER deadlock! */
    if (launched != 0u) {
        uint32_t spins = 0u;
        uint32_t wait_ms = 0u;
        int joined = 0;
        while (wait_ms < S1_SMP_JOIN_TIMEOUT_MS) {
            __asm__ volatile("dmb sy" ::: "memory");
            int all_done = (pool->active_mask == 0u);
            if (all_done) {
                for (uint32_t i = 0u; i < pool->workers; ++i) {
                    if ((launched & (1u << i)) != 0u && !s1_smp_tcb_is_dormant(pool->w_tcb[i], 0)) {
                        all_done = 0;
                        break;
                    }
                }
            }
            if (all_done) { joined = 1; break; }
            if (++spins < 2048u) {
                __asm__ volatile("yield" ::: "memory");
            } else {
                if (api && api->yield_ms) api->yield_ms(1u);
                wait_ms++;
                spins = 0u;
            }
        }
        if (!joined) {
            /* Safety fuse: permanently disable SMP fallback to 1-core so camera never hangs */
            pool->state     = 2u;
            pool->workers   = 0u;
            pool->fail_code = (uint8_t)'j';
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

#endif /* S1_LUT_SMP_POOL_H */
