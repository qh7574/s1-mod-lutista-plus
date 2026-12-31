/* Lutista+ (DC-S1 V2.40) Core Unified uiTSK Scheduler & Deinit ABI (v2.3).
 *
 * Single Core-owned hook on S1_SITE_UI_HEARTBEAT (0x002BD8AC, ~77.16 Hz on uiTSK)
 * dispatches all plugin periodic timers & one-shot deferred jobs safely on uiTSK
 * right after stock UI_DisplayUpdate().
 *
 * Deinit callbacks run in reverse registration order (LIFO) on dram_sleep power-off
 * (before Core unhooks) or on failed plugin_init() rollback.
 */
#ifndef S1_SCHED_ABI_H
#define S1_SCHED_ABI_H

#include <stdint.h>

#define S1_SCHED_INVALID_ID   (-1)
#define S1_SCHED_MAX_TIMERS   16u
#define S1_SCHED_MAX_JOBS     16u
#define S1_DEINIT_MAX_CBS     32u

#define S1_DEINIT_POWER_OFF   0u /* Normal dram_sleep / power-switch OFF teardown */
#define S1_DEINIT_ROLLBACK    1u /* Plugin init() returned error -> Core rollback */

typedef int32_t S1SchedId;
typedef void (*s1_sched_cb_fn)(void *ctx);
typedef void (*s1_deinit_cb_fn)(void *ctx, uint32_t reason);

/* Core-internal scheduler lifecycle & API */
int       s1_sched_init(void);
void      s1_sched_set_loading_owner(int32_t owner_slot);
void      s1_sched_remove_owner(int32_t owner_slot);
void      s1_sched_shutdown(void);
S1SchedId s1_sched_add_timer(uint32_t period_ms, s1_sched_cb_fn cb, void *ctx);
int       s1_sched_del_timer(S1SchedId id);
int       s1_sched_post_deferred(uint32_t delay_ms, s1_sched_cb_fn cb, void *ctx);
/* Core input path only: drop the request rather than wait for another owner. */
int       s1_sched_try_post_deferred(uint32_t delay_ms, s1_sched_cb_fn cb, void *ctx);

/* Core-internal deinit registry (implemented in s1_core_main.c / host-testable in s1_sched.c) */
void      s1_deinit_init(void);
void      s1_deinit_set_loading_owner(int32_t owner_slot);
int       s1_deinit_register(s1_deinit_cb_fn cb, void *ctx);
void      s1_deinit_run_owner(int32_t owner_slot, uint32_t reason);
void      s1_deinit_run_all(uint32_t reason);

#ifdef S1_HOST_TEST
void      s1_sched_host_tick(uint32_t now_ms);
uint32_t  s1_sched_host_active_timers(void);
uint32_t  s1_sched_host_pending_jobs(void);
uint32_t  s1_deinit_host_count(void);
#endif

#endif /* S1_SCHED_ABI_H */
