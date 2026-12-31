/* Lutista+ (DC-S1 V2.40) Core Unified uiTSK Scheduler & Lifecycle Deinit Registry (v2.3).
 *
 * 100% Zero-FPU, zero-libc, tiny static .bss, SMP-safe IRQ-masked slot lock.
 *
 * Architecture:
 *   - Core exclusively owns S1_SITE_UI_HEARTBEAT (0x002BD8AC, %4==0 BL 0x00584530).
 *   - On every uiTSK tick (~77.16 Hz), stock UI_DisplayUpdate() runs FIRST (zero UI lag),
 *     followed by all due periodic timers (period_ms == 0 runs every tick) and due one-shot
 *     deferred jobs.
 *   - Uses S1_VA_RTOS_TICK_MS (1 kHz hardware clock) with automatic +13 ms/tick monotonic
 *     fallback when the 1 ms timer is static (e.g. single-core QEMU).
 *   - Per-owner_slot tracking enables deterministic rollback on failed plugin_init() and
 *     clean LIFO deinit before Core unhooks during dram_sleep power-off.
 */
#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"
#include "s1_hook.h"
#include "s1_ui_skin.h"

typedef struct {
    uint8_t        in_use;
    int8_t         owner_slot;
    uint16_t       reserved;
    uint32_t       period_ms;
    uint32_t       next_due_ms;
    s1_sched_cb_fn cb;
    void          *ctx;
} S1SchedTimer;

typedef struct {
    uint8_t        in_use;
    int8_t         owner_slot;
    uint16_t       reserved;
    uint32_t       due_ms;
    s1_sched_cb_fn cb;
    void          *ctx;
} S1SchedJob;

typedef struct {
    uint8_t         in_use;
    int8_t          owner_slot;
    uint16_t        reserved;
    s1_deinit_cb_fn cb;
    void           *ctx;
} S1DeinitRec;

static S1SchedTimer      s_timers[S1_SCHED_MAX_TIMERS];
static S1SchedJob        s_jobs[S1_SCHED_MAX_JOBS];
static S1DeinitRec       s_deinit[S1_DEINIT_MAX_CBS];

static int32_t           s_sched_owner    = -1;
static int32_t           s_deinit_owner   = -1;
static volatile uint32_t s_sched_spin     = 0u;
static volatile uint32_t s_sched_stopping = 0u;
static volatile uint32_t s_now_ms         = 0u;
static uint32_t          s_last_hw_ms     = 0u;
static uint8_t           s_hw_ms_init     = 0u;

typedef void (*s1_ui_hb_fn)(void);
static S1HookId          s_hid_ui_hb      = S1_HOOK_INVALID_ID;
static s1_ui_hb_fn       s_next_ui_hb     = 0;

static uint32_t sched_lock(void) {
#ifndef S1_HOST_TEST
    uint32_t cpsr = 0u;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    while (__sync_lock_test_and_set(&s_sched_spin, 1u) != 0u)
        __asm__ volatile("yield" ::: "memory");
    return cpsr;
#else
    s_sched_spin = 1u;
    return 0u;
#endif
}

static void sched_unlock(uint32_t cpsr) {
#ifndef S1_HOST_TEST
    __sync_lock_release(&s_sched_spin);
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
#else
    (void)cpsr;
    s_sched_spin = 0u;
#endif
}

static int8_t resolve_cb_owner(const void *fn_ptr, int32_t fallback_owner) {
#ifndef S1_HOST_TEST
    uint32_t pc = (uint32_t)((uintptr_t)fn_ptr & ~(uintptr_t)1u);
    if (pc >= S1_PLUGIN_ARENA_VA && pc < S1_PLUGIN_SLOT_VA(S1_PLUGIN_MAX_SLOTS))
        return (int8_t)((pc - S1_PLUGIN_ARENA_VA) / S1_PLUGIN_SLOT_SIZE);
#else
    (void)fn_ptr;
#endif
    return (int8_t)fallback_owner;
}

static uint32_t sched_sample_now_ms(int advance_fallback) {
#ifdef S1_HOST_TEST
    (void)advance_fallback;
    return s_now_ms;
#else
    uint32_t hw = *(const volatile uint32_t *)(uintptr_t)S1_VA_RTOS_TICK_MS;
    if (!s_hw_ms_init) {
        s_hw_ms_init = 1u;
        s_last_hw_ms = hw;
        s_now_ms     = hw;
        return hw;
    }
    if (hw != s_last_hw_ms) {
        s_last_hw_ms = hw;
        s_now_ms     = hw;
    } else if (advance_fallback) {
        s_now_ms += 13u; /* ~77.16 Hz uiTSK heartbeat fallback */
    }
    return s_now_ms;
#endif
}

static void sched_dispatch_tick(uint32_t now_ms) {
    if (s_sched_stopping) return;

    /* 1. Dispatch due periodic / every-tick timers (snapshot outside lock!) */
    for (uint32_t i = 0u; i < S1_SCHED_MAX_TIMERS; ++i) {
        if (s_sched_stopping) return;
        s1_sched_cb_fn cb = 0;
        void *ctx = 0;
        uint32_t f = sched_lock();
        if (s_timers[i].in_use && s_timers[i].cb) {
            if (s_timers[i].period_ms == 0u ||
                (int32_t)(now_ms - s_timers[i].next_due_ms) >= 0) {
                cb  = s_timers[i].cb;
                ctx = s_timers[i].ctx;
                if (s_timers[i].period_ms != 0u)
                    s_timers[i].next_due_ms = now_ms + s_timers[i].period_ms;
            }
        }
        sched_unlock(f);
        if (cb) cb(ctx);
    }

    /* 2. Dispatch due one-shot deferred jobs (clear slot BEFORE calling cb so cb may re-post!) */
    for (uint32_t i = 0u; i < S1_SCHED_MAX_JOBS; ++i) {
        if (s_sched_stopping) return;
        s1_sched_cb_fn cb = 0;
        void *ctx = 0;
        uint32_t f = sched_lock();
        if (s_jobs[i].in_use && s_jobs[i].cb &&
            (int32_t)(now_ms - s_jobs[i].due_ms) >= 0) {
            cb  = s_jobs[i].cb;
            ctx = s_jobs[i].ctx;
            s_jobs[i].in_use = 0u;
            s_jobs[i].cb     = 0;
            s_jobs[i].ctx    = 0;
        }
        sched_unlock(f);
        if (cb) cb(ctx);
    }
}

#ifndef S1_HOST_TEST
extern void s1_ui_sync_stock_labels(void);

static void hook_core_ui_heartbeat(void) {
    /* Keep stock "Online Manual" -> "Lutista+ 设置" label synced before stock UI paints */
    s1_ui_sync_stock_labels();
    /* Always paint stock UI / Float first (zero perceived UI lag!), then service scheduled work */
    if (s_next_ui_hb) s_next_ui_hb();
    if (s_sched_stopping) return;
    uint32_t now = sched_sample_now_ms(1);
    sched_dispatch_tick(now);
}
#endif

int s1_sched_init(void) {
    uint32_t f = sched_lock();
    for (uint32_t i = 0u; i < S1_SCHED_MAX_TIMERS; ++i) s_timers[i].in_use = 0u;
    for (uint32_t i = 0u; i < S1_SCHED_MAX_JOBS; ++i)   s_jobs[i].in_use   = 0u;
    s_sched_owner    = -1;
    s_sched_stopping = 0u;
    s_hw_ms_init     = 0u;
    s_last_hw_ms     = 0u;
    s_now_ms         = 0u;
    s_hid_ui_hb      = S1_HOOK_INVALID_ID;
    s_next_ui_hb     = 0;
    sched_unlock(f);

#ifndef S1_HOST_TEST
    (void)sched_sample_now_ms(0);
    s1_hook_set_loading_owner(-1);
    return s1_hook_bl(S1_SITE_UI_HEARTBEAT, (void *)hook_core_ui_heartbeat,
                      &s_hid_ui_hb, (void **)&s_next_ui_hb);
#else
    return 0;
#endif
}

void s1_sched_set_loading_owner(int32_t owner_slot) {
    uint32_t f = sched_lock();
    s_sched_owner = owner_slot;
    sched_unlock(f);
}

void s1_sched_remove_owner(int32_t owner_slot) {
    uint32_t f = sched_lock();
    for (uint32_t i = 0u; i < S1_SCHED_MAX_TIMERS; ++i)
        if (s_timers[i].in_use && s_timers[i].owner_slot == (int8_t)owner_slot)
            s_timers[i].in_use = 0u;
    for (uint32_t i = 0u; i < S1_SCHED_MAX_JOBS; ++i)
        if (s_jobs[i].in_use && s_jobs[i].owner_slot == (int8_t)owner_slot)
            s_jobs[i].in_use = 0u;
    sched_unlock(f);
}

void s1_sched_shutdown(void) {
    uint32_t f = sched_lock();
    s_sched_stopping = 1u;
    for (uint32_t i = 0u; i < S1_SCHED_MAX_TIMERS; ++i) s_timers[i].in_use = 0u;
    for (uint32_t i = 0u; i < S1_SCHED_MAX_JOBS; ++i)   s_jobs[i].in_use   = 0u;
    sched_unlock(f);
}

S1SchedId s1_sched_add_timer(uint32_t period_ms, s1_sched_cb_fn cb, void *ctx) {
    if (!cb || s_sched_stopping) return S1_SCHED_INVALID_ID;
    uint32_t f = sched_lock();
    uint32_t now = sched_sample_now_ms(0);
    S1SchedId id = S1_SCHED_INVALID_ID;
    for (uint32_t i = 0u; i < S1_SCHED_MAX_TIMERS; ++i) {
        if (!s_timers[i].in_use) {
            s_timers[i].in_use      = 1u;
            s_timers[i].owner_slot  = resolve_cb_owner((const void *)(uintptr_t)cb, s_sched_owner);
            s_timers[i].period_ms   = period_ms;
            s_timers[i].next_due_ms = now + period_ms;
            s_timers[i].cb          = cb;
            s_timers[i].ctx         = ctx;
            id = (S1SchedId)i;
            break;
        }
    }
    sched_unlock(f);
    return id;
}

int s1_sched_del_timer(S1SchedId id) {
    if (id < 0 || (uint32_t)id >= S1_SCHED_MAX_TIMERS) return -1;
    uint32_t f = sched_lock();
    int rc = -1;
    if (s_timers[id].in_use) {
        s_timers[id].in_use = 0u;
        s_timers[id].cb     = 0;
        s_timers[id].ctx    = 0;
        rc = 0;
    }
    sched_unlock(f);
    return rc;
}

static int post_job_locked(uint32_t delay_ms, s1_sched_cb_fn cb, void *ctx) {
    if (!cb || s_sched_stopping) return -1;
    uint32_t now = sched_sample_now_ms(0);
    for (uint32_t i = 0u; i < S1_SCHED_MAX_JOBS; ++i) {
        if (!s_jobs[i].in_use) {
            s_jobs[i].in_use     = 1u;
            s_jobs[i].owner_slot = resolve_cb_owner((const void *)(uintptr_t)cb, s_sched_owner);
            s_jobs[i].due_ms     = now + delay_ms;
            s_jobs[i].cb         = cb;
            s_jobs[i].ctx        = ctx;
            return 0;
        }
    }
    return -1;
}

int s1_sched_post_deferred(uint32_t delay_ms, s1_sched_cb_fn cb, void *ctx) {
    if (!cb || s_sched_stopping) return -1;
    uint32_t f = sched_lock();
    int rc = post_job_locked(delay_ms, cb, ctx);
    sched_unlock(f);
    return rc;
}

int s1_sched_try_post_deferred(uint32_t delay_ms, s1_sched_cb_fn cb, void *ctx) {
    uint32_t f = 0u, free = 0u;
#ifndef S1_HOST_TEST
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(f) :: "memory");
#endif
    if (!__atomic_compare_exchange_n(&s_sched_spin, &free, 1u, 1,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
#ifndef S1_HOST_TEST
        __asm__ volatile("msr cpsr_c, %0" :: "r"(f) : "memory");
#endif
        return -1;
    }
    int rc = post_job_locked(delay_ms, cb, ctx);
    sched_unlock(f);
    return rc;
}

/* --- Per-Slot LIFO Deinit Callback Registry --- */
void s1_deinit_init(void) {
    uint32_t f = sched_lock();
    for (uint32_t i = 0u; i < S1_DEINIT_MAX_CBS; ++i) s_deinit[i].in_use = 0u;
    s_deinit_owner = -1;
    sched_unlock(f);
}

void s1_deinit_set_loading_owner(int32_t owner_slot) {
    uint32_t f = sched_lock();
    s_deinit_owner = owner_slot;
    sched_unlock(f);
}

int s1_deinit_register(s1_deinit_cb_fn cb, void *ctx) {
    if (!cb) return -1;
    uint32_t f = sched_lock();
    int rc = -1;
    for (uint32_t i = 0u; i < S1_DEINIT_MAX_CBS; ++i) {
        if (!s_deinit[i].in_use) {
            s_deinit[i].in_use     = 1u;
            s_deinit[i].owner_slot = resolve_cb_owner((const void *)(uintptr_t)cb, s_deinit_owner);
            s_deinit[i].cb         = cb;
            s_deinit[i].ctx        = ctx;
            rc = (int)i;
            break;
        }
    }
    sched_unlock(f);
    return rc;
}

void s1_deinit_run_owner(int32_t owner_slot, uint32_t reason) {
    ui_unregister_skin(owner_slot);
    for (int32_t i = (int32_t)S1_DEINIT_MAX_CBS - 1; i >= 0; --i) {
        s1_deinit_cb_fn cb = 0;
        void *ctx = 0;
        uint32_t f = sched_lock();
        if (s_deinit[i].in_use && s_deinit[i].owner_slot == (int8_t)owner_slot) {
            cb  = s_deinit[i].cb;
            ctx = s_deinit[i].ctx;
            s_deinit[i].in_use = 0u;
            s_deinit[i].cb     = 0;
            s_deinit[i].ctx    = 0;
        }
        sched_unlock(f);
        if (cb) cb(ctx, reason);
    }
}

void s1_deinit_run_all(uint32_t reason) {
    ui_skin_shutdown();
    for (int32_t i = (int32_t)S1_DEINIT_MAX_CBS - 1; i >= 0; --i) {
        s1_deinit_cb_fn cb = 0;
        void *ctx = 0;
        uint32_t f = sched_lock();
        if (s_deinit[i].in_use) {
            cb  = s_deinit[i].cb;
            ctx = s_deinit[i].ctx;
            s_deinit[i].in_use = 0u;
            s_deinit[i].cb     = 0;
            s_deinit[i].ctx    = 0;
        }
        sched_unlock(f);
        if (cb) cb(ctx, reason);
    }
}

#ifdef S1_HOST_TEST
void s1_sched_host_tick(uint32_t now_ms) {
    s_now_ms = now_ms;
    sched_dispatch_tick(now_ms);
}

uint32_t s1_sched_host_active_timers(void) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < S1_SCHED_MAX_TIMERS; ++i)
        if (s_timers[i].in_use) n++;
    return n;
}

uint32_t s1_sched_host_pending_jobs(void) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < S1_SCHED_MAX_JOBS; ++i)
        if (s_jobs[i].in_use) n++;
    return n;
}

uint32_t s1_deinit_host_count(void) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < S1_DEINIT_MAX_CBS; ++i)
        if (s_deinit[i].in_use) n++;
    return n;
}
#endif
