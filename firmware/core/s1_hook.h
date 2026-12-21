/* Lutista+ (DC-S1 V2.40) SMP-Atomic Thumb-2 Chained Dynamic Hook Engine. */
#ifndef S1_HOOK_H
#define S1_HOOK_H

#include <stdint.h>
#include "s1_sdk_abi.h"

void     s1_hook_init(volatile S1BootstrapEnv *env);
int      s1_hook_bl(uint32_t callsite_addr, void *replacement, S1HookId *out_id, void **next_fn_slot);
int      s1_hook_inline(uint32_t func_addr, void *replacement, S1HookId *out_id, void **next_fn_slot);
int      s1_hook_remove(S1HookId id);
void     s1_hook_remove_all(void);
void     s1_hook_set_loading_owner(int32_t owner_slot);
uint32_t s1_hook_remove_owner(int32_t owner_slot);
uint32_t s1_hook_active_count(void);
uint32_t s1_hook_site_count(void);

#endif /* S1_HOOK_H */
