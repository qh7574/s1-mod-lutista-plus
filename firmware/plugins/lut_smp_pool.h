/* Lutista+ (DC-S1 V2.40) 3-Core Cortex-A7 SMP uITRON Transient Worker Pool.
 *
 * All firmware symbols 100% statically verified against DC-S1 V2.40 03_program.bin:
 *   - _tx_thread_current_ptr  : 0x00020040
 *   - _tx_thread_execute_ptr  : 0x0002004C
 *   - uITRON max_tid          : 0x026D708C (0 in single-core QEMU -> auto 1-core!)
 *   - uITRON tcb_tbl          : 0x02A5FBE4 (tcb+0xEC == 0x10 = TTS_DMT)
 *   - cre_tsk                 : 0x0021F5B0 | 1
 *   - sta_tsk                 : 0x00299C80 | 1
 *   - set_tsk_affinity        : 0x0032FEB6 | 1
 *   - dly_tsk                 : 0x004CBAB4 | 1
 *
 * Clean-Exit Transient Workers (background priority 222):
 *   - Workers are created ONCE dormant (tskatr=0), pinned to the two sibling cores,
 *     started per JPEG bake job via sta_tsk(), and return naturally to TTS_DMT.
 *   - Zero persistent sleeping threads in plugin arena; gracefully falls back to
 *     1-core execution on host tests or single-core QEMU.
 */
#ifndef S1_LUT_SMP_POOL_H
#define S1_LUT_SMP_POOL_H

#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"

#define S1_SMP_BG_WORKER_PRI    222u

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
    uint8_t         pad[2];
    int32_t         w_tid[2];
    const volatile uint32_t *w_tcb[2];
    uint32_t        w_aff[2];
    S1SmpWorkerCtx  w_ctx[2];

    s1_smp_chunk_fn   job_fn;
    void             *job_ctx;
    uint32_t          job_total;
    uint32_t          job_chunk;
    volatile uint32_t running;

    uint32_t          _pad0[16];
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
}

#ifndef S1_HOST_TEST
static inline uint32_t s1_smp_read_mpidr(void) {
    uint32_t m = 0u;
    __asm__ volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(m));
    return m;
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
    uint32_t idx = (wctx->idx > 1u) ? 0u : wctx->idx;
    if (!pool) return;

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
    if (!s1_smp_rtos_is_live(cur_core) || !pool->stacks_base || pool->stack_size < 1024u) {
        pool->state = 2u;
        pool->workers = 0u;
        return;
    }

    uint32_t other[2] = { (cur_core + 1u) % 3u, (cur_core + 2u) % 3u };
    s1_rtos_set_aff_fn fn_aff = (s1_rtos_set_aff_fn)(uintptr_t)(S1_FW_RTOS_SET_AFF | 1u);
    if (pool->state == 1u) {
        for (uint32_t i = 0u; i < pool->workers; ++i) {
            uint32_t want = 1u << other[i];
            if (pool->w_aff[i] != want && s1_smp_tcb_is_dormant(pool->w_tcb[i], 1)) {
                if (fn_aff(pool->w_tid[i], want) == 0) pool->w_aff[i] = want;
            }
        }
        return;
    }

    uint32_t max_tid = *(const volatile uint32_t *)(uintptr_t)S1_VA_RTOS_MAX_TID;
    void *const volatile *tcb_tbl = (void *const volatile *)(uintptr_t)S1_VA_RTOS_TCB_TBL;
    s1_rtos_cre_tsk_fn fn_cre = (s1_rtos_cre_tsk_fn)(uintptr_t)(S1_FW_RTOS_CRE_TSK | 1u);

    uint32_t created = 0u;
    for (int32_t tid = (int32_t)max_tid; tid >= 16 && created < 2u; --tid) {
        if (tcb_tbl[tid - 1] != 0) continue;
        S1RtosCtsk ct;
        ct.tskatr  = 0u;
        ct.exinf   = 0u;
        ct.task    = (void *)(uintptr_t)s1_smp_worker_entry;
        ct.itskpri = S1_SMP_BG_WORKER_PRI;
        ct.stksz   = pool->stack_size;
        ct.stk     = pool->stacks_base + created * pool->stack_size;
        if (fn_cre(tid, &ct) == 0 && tcb_tbl[tid - 1] != 0) {
            uint32_t mask = 1u << other[created];
            (void)fn_aff(tid, mask);
            pool->w_tid[created] = tid;
            pool->w_tcb[created] = (const volatile uint32_t *)tcb_tbl[tid - 1];
            pool->w_aff[created] = mask;
            created++;
        }
    }
    pool->workers = (uint8_t)created;
    pool->state   = (created > 0u) ? 1u : 2u;
}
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
    if (!pool || total_units < min_units_for_smp) {
        for (uint32_t u0 = 0u; u0 < total_units; u0 += chunk_units) {
            uint32_t u1 = u0 + chunk_units;
            if (u1 > total_units) u1 = total_units;
            fn(user_ctx, u0, u1, 0u);
        }
        return;
    }

    uint32_t cur_core = s1_smp_read_mpidr() & 3u;
    s1_smp_ensure_init(pool, cur_core);
    if (pool->state != 1u || pool->workers == 0u) {
        for (uint32_t u0 = 0u; u0 < total_units; u0 += chunk_units) {
            uint32_t u1 = u0 + chunk_units;
            if (u1 > total_units) u1 = total_units;
            fn(user_ctx, u0, u1, 0u);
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

    uint32_t strips_since_yield = 0u;
    for (;;) {
        uint32_t u0 = __sync_fetch_and_add(&pool->next_unit, chunk_units);
        if (u0 >= total_units) break;
        uint32_t u1 = u0 + chunk_units;
        if (u1 > total_units) u1 = total_units;
        fn(user_ctx, u0, u1, 0u);
        if (cur_core == 0u && (++strips_since_yield >= 8u) && api && api->yield_ms) {
            api->yield_ms(1u);
            strips_since_yield = 0u;
        }
    }

    /* Full kernel TCB dormancy join before returning */
    uint32_t spins = 0u;
    for (;;) {
        int all_done = (pool->active_mask == 0u);
        if (all_done) {
            for (uint32_t i = 0u; i < pool->workers; ++i) {
                if ((launched & (1u << i)) != 0u && !s1_smp_tcb_is_dormant(pool->w_tcb[i], 0)) {
                    all_done = 0;
                    break;
                }
            }
        }
        if (all_done) break;
        if (++spins < 2048u) {
            __asm__ volatile("yield" ::: "memory");
        } else {
            if (api && api->yield_ms) api->yield_ms(1u);
            spins = 0u;
        }
    }
    pool->running = 0u;
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

#endif /* S1_LUT_SMP_POOL_H */
