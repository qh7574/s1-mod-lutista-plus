/* Lutista+ (DC-S1 V2.40) Clean-Slate ARMv7 Thumb-2 Chained Dynamic Hook Engine.
 *
 * SMP Hardening:
 *   1. STRICT 4-byte alignment ((addr & 3u) == 0u) & 4-byte atomic single-copy
 *      32-bit STR writes ONLY! Rejects %4 == 2 patches with S1_HOOK_ERR_UNALIGNED.
 *   2. Monotonic (never-recycled) 256-slot trampoline pool eliminates cross-core
 *      trampoline UAF when hooks are removed at runtime.
 *   3. Comprehensive Hardware Redline Firewall protecting vectors, live EEPROM
 *      RAM (0x00150000..0x001D0000), menu/body/Channel-4 updaters, Safe-Gate,
 *      SHA-256 engine, RTOS IRQ/GIC, .data LMA, and Stage-1 trigger callsites.
 *   4. Verified 05_postboot1 (0x00F50020..0x013C0000) hooking permitted ONLY when
 *      0x00F50000 == "LOAD" (0x44414F4C), guarding against async DMA boot race.
 */
#include "s1_hook.h"
#include "s1_fw_syms.h"

#define S1_TRAMP_SLOT_BYTES  32u
#define S1_TRAMP_MAX_SLOTS   (S1_LOW_TRAMP_POOL_SIZE / S1_TRAMP_SLOT_BYTES) /* 256 */

typedef enum {
    S1_HOOK_KIND_NONE   = 0u,
    S1_HOOK_KIND_BL     = 1u,
    S1_HOOK_KIND_INLINE = 2u,
} s1_hook_kind_t;

typedef struct {
    uint8_t   in_use;
    uint8_t   kind;
    uint8_t   patch_len;
    uint8_t   reserved;
    uint32_t  target_addr;
    uint32_t  tramp_addr;
    uintptr_t orig_callable;
    int16_t   tramp_idx;
    int16_t   head_node;
    int16_t   tail_node;
    uint32_t  orig_word;
} S1HookSite;

typedef struct {
    uint8_t  in_use;
    int8_t   owner_slot;
    int16_t  site_idx;
    int16_t  prev_node;
    int16_t  next_node;
    void    *replacement;
    void   **next_fn_slot;
} S1HookNode;

static volatile S1BootstrapEnv *s_env = 0;
static S1HookSite s_sites[S1_HOOK_MAX_SITES];
static S1HookNode s_nodes[S1_HOOK_MAX_NODES];
static uint32_t   s_tramp_next = 0u;
static int32_t    s_loading_owner = -1;
static volatile uint32_t s_hook_spin = 0u;

#ifdef S1_HOST_TEST
static uint8_t s_host_tramp_pool[S1_LOW_TRAMP_POOL_SIZE] __attribute__((aligned(4)));
#endif

static inline void mem_barrier(void) {
#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif
}

static uint32_t irq_save_disable(void) {
#ifndef S1_HOST_TEST
    uint32_t cpsr = 0u;
    __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
    return cpsr;
#else
    return 0u;
#endif
}

static void irq_restore(uint32_t cpsr) {
#ifndef S1_HOST_TEST
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
#else
    (void)cpsr;
#endif
}

static uint32_t lock_acquire(void) {
    uint32_t flags = irq_save_disable();
#ifndef S1_HOST_TEST
    while (__sync_lock_test_and_set(&s_hook_spin, 1u) != 0u)
        __asm__ volatile("yield" ::: "memory");
#else
    s_hook_spin = 1u;
#endif
    return flags;
}

static void lock_release(uint32_t flags) {
#ifndef S1_HOST_TEST
    __sync_lock_release(&s_hook_spin);
#else
    s_hook_spin = 0u;
#endif
    irq_restore(flags);
}

static void write_next_slot(void **slot, void *val) {
    if (!slot) return;
    *(void *volatile *)slot = val;
    mem_barrier();
}

static int range_overlaps(uint32_t a_lo, uint32_t a_hi, uint32_t b_lo, uint32_t b_hi) {
    return (a_lo < b_hi) && (a_hi > b_lo);
}

/* Comprehensive Hardware Redline Firewall (DC-S1 V2.40 MC892) */
static int addr_is_protected(uint32_t addr, uint32_t len) {
    uint32_t end = addr + len;
    if (end < addr) return 1;

    /* Permit 05_postboot1 code (0x00F50020..0x013C0000) ONLY if "LOAD" header is live */
    if (addr >= 0x00F50020u && end <= 0x013C0000u) {
#ifdef S1_HOST_TEST
        return 0;
#else
        return (*(const volatile uint32_t *)(uintptr_t)S1_DOMAIN_PB1_BASE != S1_DOMAIN_PB1_MAGIC);
#endif
    }

    /* Permit 07_postboot3 code (0x013F0020..0x01890300, strictly before s1_heap @ 0x018B0000)
     * ONLY if both "LOAD" header and .data VMA sentinel are live! */
    if (addr >= 0x013F0020u && end <= S1_PB3_CODE_END) {
#ifdef S1_HOST_TEST
        return 0;
#else
        return (*(const volatile uint32_t *)(uintptr_t)S1_DOMAIN_PB3_BASE != S1_DOMAIN_PB3_MAGIC ||
                *(const volatile uint32_t *)(uintptr_t)S1_PB3_DATA_VMA_CHECK != S1_PB3_DATA_VMA_MAGIC);
#endif
    }

    /* Block vectors, early boot, live EEPROM RAM (0x00130000..0x001D0000),
     * and .data LMA + tail cave (>= 0x00DB5000). */
    if (addr < 0x001D0000u || end > 0x00DB5000u) return 1;
    if (range_overlaps(addr, end, 0x0021D000u, 0x0021D700u)) return 1;
    if (range_overlaps(addr, end, 0x00224900u, 0x00224A80u)) return 1;
    if (range_overlaps(addr, end, 0x00227800u, 0x00227B00u)) return 1;
    if (range_overlaps(addr, end, 0x003BCF00u, 0x003BDC00u)) return 1;
    if (range_overlaps(addr, end, S1_SITE_UI_KEY_DISP_A, S1_SITE_UI_KEY_DISP_A + 4u)) return 1;
    if (range_overlaps(addr, end, S1_SITE_UI_KEY_DISP_B, S1_SITE_UI_KEY_DISP_B + 4u)) return 1;
    if (range_overlaps(addr, end, 0x0048E800u, 0x0048F740u)) return 1;
    if (range_overlaps(addr, end, 0x00554058u, 0x005542A0u)) return 1;
    if (range_overlaps(addr, end, 0x00591000u, 0x00591A80u)) return 1;
    if (range_overlaps(addr, end, 0x00614C00u, 0x00614F00u)) return 1;
    if (range_overlaps(addr, end, 0x006C0000u, 0x006E0000u)) return 1;
    return 0;
}

void s1_hook_init(volatile S1BootstrapEnv *env) {
    s_env = env;
    s_loading_owner = -1;
    s_tramp_next = 0u;
    s_hook_spin = 0u;
    for (uint32_t i = 0u; i < S1_HOOK_MAX_SITES; ++i) {
        s_sites[i].in_use = 0u;
        s_sites[i].head_node = -1;
        s_sites[i].tail_node = -1;
    }
    for (uint32_t i = 0u; i < S1_HOOK_MAX_NODES; ++i) {
        s_nodes[i].in_use = 0u;
        s_nodes[i].owner_slot = -1;
    }
}

void s1_hook_set_loading_owner(int32_t owner_slot) {
    uint32_t f = lock_acquire();
    s_loading_owner = owner_slot;
    lock_release(f);
}

#ifndef S1_HOST_TEST
static int is_thumb32_first_hw(uint16_t hw1) {
    uint16_t top = hw1 & 0xF800u;
    return (top == 0xE800u || top == 0xF000u || top == 0xF800u);
}
#endif

static int is_thumb_bl(uint16_t hw1, uint16_t hw2) {
    return ((hw1 & 0xF800u) == 0xF000u) && ((hw2 & 0xD000u) == 0xD000u);
}

static uint32_t decode_thumb_bl(uint32_t pc, uint16_t hw1, uint16_t hw2) {
    uint32_t S     = (hw1 >> 10) & 1u;
    uint32_t imm10 = hw1 & 0x3FFu;
    uint32_t J1    = (hw2 >> 13) & 1u;
    uint32_t J2    = (hw2 >> 11) & 1u;
    uint32_t imm11 = hw2 & 0x7FFu;
    uint32_t I1    = (~(J1 ^ S)) & 1u;
    uint32_t I2    = (~(J2 ^ S)) & 1u;
    int32_t  imm25 = (int32_t)((S << 24) | (I1 << 23) | (I2 << 22) | (imm10 << 12) | (imm11 << 1));
    if (S) imm25 |= (int32_t)0xFE000000u;
    return ((uint32_t)((int32_t)(pc + 4u) + imm25)) | 1u;
}

static int encode_thumb_branch24(uint32_t pc, uint32_t target, uint16_t type_bits,
                                 uint16_t *out_hw1, uint16_t *out_hw2) {
    int32_t diff = (int32_t)((target & ~1u) - (pc + 4u));
    if (diff < -16777216 || diff > 16777214 || (diff & 1))
        return S1_HOOK_ERR_RANGE;
    uint32_t S     = ((uint32_t)diff >> 24) & 1u;
    uint32_t I1    = ((uint32_t)diff >> 23) & 1u;
    uint32_t I2    = ((uint32_t)diff >> 22) & 1u;
    uint32_t imm10 = ((uint32_t)diff >> 12) & 0x3FFu;
    uint32_t imm11 = ((uint32_t)diff >> 1)  & 0x7FFu;
    uint32_t J1    = ((~I1) ^ S) & 1u;
    uint32_t J2    = ((~I2) ^ S) & 1u;
    *out_hw1 = (uint16_t)(0xF000u | (S << 10) | imm10);
    *out_hw2 = (uint16_t)(type_bits | (J1 << 13) | (J2 << 11) | imm11);
    return S1_HOOK_OK;
}

#ifndef S1_HOST_TEST
static int thumb32_is_reloc_safe(uint16_t hw1, uint16_t hw2) {
    if ((hw1 & 0xF800u) == 0xF000u && (hw2 & 0x8000u) != 0u) return 0;
    if ((hw1 & 0xFB5Fu) == 0xF20Fu) return 0;
    if ((hw1 & 0xFFF0u) == 0xE8D0u) return 0;
    if ((hw1 & 0xFE1Fu) == 0xF81Fu) return 0;
    if ((hw1 & 0xFE5Fu) == 0xE85Fu) return 0;
    if ((hw1 & 0xFF1Fu) == 0xED1Fu) return 0;
    if ((hw1 & 0xFE50u) == 0xE810u && (hw1 & 0x0010u) && (hw2 & 0x8000u)) return 0;
    if ((hw1 & 0xFE10u) == 0xF810u && (hw2 & 0xF000u) == 0xF000u) return 0;
    if ((hw1 & 0xFE0Fu) == 0xEA0Fu && (hw1 & 0xFFC0u) != 0xEA40u) return 0;
    if ((hw1 & 0xFBEFu) == 0xF10Fu || (hw1 & 0xFBEFu) == 0xF1AFu) return 0;
    if ((hw1 & 0xFFE0u) == 0xEA40u && (hw2 & 0x000Fu) == 0x000Fu) return 0;
    return 1;
}

/* Verify a 16-bit Thumb-1 instruction can be safely relocated to a trampoline:
 * rejects all PC-relative loads/ADR, branches, BX/BLX, CBZ/CBNZ, IT, BKPT, POP {pc},
 * and high-register ADD/CMP/MOV referencing PC (r15). */
static int thumb16_is_reloc_safe(uint16_t hw) {
    if (is_thumb32_first_hw(hw)) return 0;
    if ((hw & 0xF800u) == 0x4800u) return 0; /* LDR Rt, [PC, #imm] */
    if ((hw & 0xF800u) == 0xA000u) return 0; /* ADR Rd, label */
    if ((hw & 0xFC00u) == 0x4400u) {
        if ((hw & 0xFF00u) == 0x4700u) return 0; /* BX / BLX */
        uint32_t rm = (hw >> 3) & 0xFu;
        uint32_t rd = (hw & 7u) | ((hw >> 4) & 8u);
        if (rm == 15u || rd == 15u) return 0;    /* High-reg op touching PC */
    }
    if ((hw & 0xF500u) == 0xB100u) return 0; /* CBZ / CBNZ */
    if ((hw & 0xFF00u) == 0xBD00u) return 0; /* POP {..., pc} */
    if ((hw & 0xFF00u) == 0xBE00u) return 0; /* BKPT */
    if ((hw & 0xFF00u) == 0xBF00u && (hw & 0x000Fu) != 0u) return 0; /* IT block */
    if ((hw & 0xF000u) >= 0xD000u) return 0; /* B<cc>, UDF, SVC, B, Thumb-32 */
    return 1;
}
#endif

static int find_site_exact(uint32_t target) {
    for (uint32_t i = 0u; i < S1_HOOK_MAX_SITES; ++i)
        if (s_sites[i].in_use && s_sites[i].target_addr == target)
            return (int)i;
    return -1;
}

static int has_partial_overlap(uint32_t target, uint32_t len) {
    uint32_t end = target + len;
    for (uint32_t i = 0u; i < S1_HOOK_MAX_SITES; ++i) {
        if (!s_sites[i].in_use) continue;
        uint32_t lo = s_sites[i].target_addr;
        if (lo == target) continue;
        uint32_t hi = lo + s_sites[i].patch_len;
        if (target < hi && end > lo) return 1;
    }
    return 0;
}

static int alloc_site(void) {
    for (uint32_t i = 0u; i < S1_HOOK_MAX_SITES; ++i)
        if (!s_sites[i].in_use) return (int)i;
    return -1;
}

static int alloc_node(void) {
    for (uint32_t i = 0u; i < S1_HOOK_MAX_NODES; ++i)
        if (!s_nodes[i].in_use) return (int)i;
    return -1;
}

static int alloc_tramp_slot(int16_t *out_idx, uint32_t *out_va) {
    if (s_tramp_next >= S1_TRAMP_MAX_SLOTS)
        return S1_HOOK_ERR_FULL;
    uint32_t idx = s_tramp_next++;
    *out_idx = (int16_t)idx;
    *out_va  = S1_LOW_TRAMP_POOL_VA + idx * S1_TRAMP_SLOT_BYTES;
    return S1_HOOK_OK;
}

static volatile uint32_t *tramp_words(int16_t idx, uint32_t va) {
#ifdef S1_HOST_TEST
    (void)va;
    return (volatile uint32_t *)(void *)(s_host_tramp_pool + (uint32_t)idx * S1_TRAMP_SLOT_BYTES);
#else
    (void)idx;
    return (volatile uint32_t *)(uintptr_t)va;
#endif
}

static void emit_abs_thumb_jump_aligned(volatile uint32_t *dst_w, uint32_t target_va) {
    dst_w[0] = 0xF000F8DFu;
    mem_barrier();
    dst_w[1] = target_va | 1u;
}

#ifndef S1_HOST_TEST
static void sync_code_va(uint32_t va, uint32_t len) {
    __asm__ volatile("dsb sy" ::: "memory");
    if (s_env && s_env->icache_sync_smp)
        s_env->icache_sync_smp(va, len);
}
#endif

static int site_retarget_head(S1HookSite *s, void *head_fn) {
#ifdef S1_HOST_TEST
    (void)s; (void)head_fn;
    return S1_HOOK_OK;
#else
    uint32_t target_va = s->target_addr;
    if ((target_va & 3u) != 0u)
        return S1_HOOK_ERR_UNALIGNED;
    uint32_t head_va = (uint32_t)(uintptr_t)head_fn;
    uint16_t type_bits = (s->kind == S1_HOOK_KIND_BL) ? 0xD000u : 0x9000u;
    uint16_t hw1 = 0u, hw2 = 0u;

    if (encode_thumb_branch24(target_va, head_va, type_bits, &hw1, &hw2) != S1_HOOK_OK) {
        if (s->tramp_addr == 0u) {
            int arc = alloc_tramp_slot(&s->tramp_idx, &s->tramp_addr);
            if (arc != S1_HOOK_OK) return arc;
        }
        if (encode_thumb_branch24(target_va, s->tramp_addr, type_bits, &hw1, &hw2) != S1_HOOK_OK)
            return S1_HOOK_ERR_RANGE;
        volatile uint32_t *tw = tramp_words(s->tramp_idx, s->tramp_addr);
        emit_abs_thumb_jump_aligned(&tw[0], head_va);
        sync_code_va(s->tramp_addr, 8u);
    }

    *(volatile uint32_t *)(uintptr_t)target_va = ((uint32_t)hw2 << 16) | (uint32_t)hw1;
    sync_code_va(target_va, 4u);
    return S1_HOOK_OK;
#endif
}

static int8_t resolve_owner(void *replacement) {
    uint32_t pc = (uint32_t)((uintptr_t)replacement & ~(uintptr_t)1u);
    if (pc >= S1_PLUGIN_ARENA_VA && pc < S1_PLUGIN_SLOT_VA(S1_PLUGIN_MAX_SLOTS))
        return (int8_t)((pc - S1_PLUGIN_ARENA_VA) / S1_PLUGIN_SLOT_SIZE);
    return (int8_t)s_loading_owner;
}

static int append_node_to_site(int site_idx, void *replacement, S1HookId *out_id, void **next_fn_slot) {
    int nidx = alloc_node();
    if (nidx < 0) return S1_HOOK_ERR_FULL;

    S1HookSite *s = &s_sites[site_idx];
    S1HookNode *n = &s_nodes[nidx];
    int16_t old_tail = s->tail_node;

    n->in_use       = 1u;
    n->owner_slot   = resolve_owner(replacement);
    n->site_idx     = (int16_t)site_idx;
    n->prev_node    = old_tail;
    n->next_node    = -1;
    n->replacement  = replacement;
    n->next_fn_slot = next_fn_slot;

    write_next_slot(next_fn_slot, (void *)(uintptr_t)s->orig_callable);
    if (old_tail >= 0) {
        s_nodes[old_tail].next_node = (int16_t)nidx;
        write_next_slot(s_nodes[old_tail].next_fn_slot, replacement);
    } else {
        s->head_node = (int16_t)nidx;
    }
    s->tail_node = (int16_t)nidx;

    *out_id = (S1HookId)nidx;
    return S1_HOOK_OK;
}

static int hook_bl_unlocked(uint32_t callsite_addr, void *replacement, S1HookId *out_id, void **next_fn_slot) {
    if (!replacement || !out_id || !next_fn_slot) return S1_HOOK_ERR_INVAL;
    if ((callsite_addr & 3u) != 0u) return S1_HOOK_ERR_UNALIGNED;
    if (addr_is_protected(callsite_addr, 4u)) return S1_HOOK_ERR_PROTECTED;
    if (has_partial_overlap(callsite_addr, 4u)) return S1_HOOK_ERR_CONFLICT;

    int existing = find_site_exact(callsite_addr);
    if (existing >= 0) {
        if (s_sites[existing].kind != S1_HOOK_KIND_BL) return S1_HOOK_ERR_CONFLICT;
        return append_node_to_site(existing, replacement, out_id, next_fn_slot);
    }

    int sidx = alloc_site();
    int nidx = alloc_node();
    if (sidx < 0 || nidx < 0) return S1_HOOK_ERR_FULL;

    S1HookSite *s = &s_sites[sidx];
#ifdef S1_HOST_TEST
    uint16_t hw1 = 0u, hw2 = 0u;
    if (encode_thumb_branch24(callsite_addr, 0x00E00101u, 0xD000u, &hw1, &hw2) != S1_HOOK_OK)
        return S1_HOOK_ERR_RANGE;
    if (!is_thumb_bl(hw1, hw2) || decode_thumb_bl(callsite_addr, hw1, hw2) != 0x00E00101u)
        return S1_HOOK_ERR_INVAL;
    s->in_use = 1u; s->kind = S1_HOOK_KIND_BL; s->patch_len = 4u;
    s->tramp_idx = -1; s->tramp_addr = 0u;
    s->target_addr = callsite_addr;
    s->orig_word = ((uint32_t)hw2 << 16) | (uint32_t)hw1;
    s->orig_callable = (uintptr_t)(*next_fn_slot);
    s->head_node = (int16_t)nidx; s->tail_node = (int16_t)nidx;
#else
    uint32_t orig_w = *(const volatile uint32_t *)(uintptr_t)callsite_addr;
    uint16_t orig1 = (uint16_t)(orig_w & 0xFFFFu);
    uint16_t orig2 = (uint16_t)(orig_w >> 16);
    if (!is_thumb_bl(orig1, orig2)) return S1_HOOK_ERR_NOT_BL;

    s->in_use        = 1u;
    s->kind          = S1_HOOK_KIND_BL;
    s->patch_len     = 4u;
    s->tramp_idx     = -1;
    s->tramp_addr    = 0u;
    s->target_addr   = callsite_addr;
    s->orig_word     = orig_w;
    s->orig_callable = decode_thumb_bl(callsite_addr, orig1, orig2);
    s->head_node     = (int16_t)nidx;
    s->tail_node     = (int16_t)nidx;
#endif

    S1HookNode *n = &s_nodes[nidx];
    n->in_use       = 1u;
    n->owner_slot   = resolve_owner(replacement);
    n->site_idx     = (int16_t)sidx;
    n->prev_node    = -1;
    n->next_node    = -1;
    n->replacement  = replacement;
    n->next_fn_slot = next_fn_slot;
    write_next_slot(next_fn_slot, (void *)(uintptr_t)s->orig_callable);

    int rc = site_retarget_head(s, replacement);
    if (rc != S1_HOOK_OK) { s->in_use = 0u; n->in_use = 0u; return rc; }

    *out_id = (S1HookId)nidx;
    return S1_HOOK_OK;
}

int s1_hook_bl(uint32_t callsite_addr, void *replacement, S1HookId *out_id, void **next_fn_slot) {
    uint32_t f = lock_acquire();
    int rc = hook_bl_unlocked(callsite_addr, replacement, out_id, next_fn_slot);
    lock_release(f);
    return rc;
}

static int hook_inline_unlocked(uint32_t func_addr, void *replacement, S1HookId *out_id, void **next_fn_slot) {
    uint32_t target = func_addr & ~1u;
    if (!replacement || !out_id || !next_fn_slot || target == 0u) return S1_HOOK_ERR_INVAL;
    if ((target & 3u) != 0u) return S1_HOOK_ERR_UNALIGNED;
    if (addr_is_protected(target, 4u)) return S1_HOOK_ERR_PROTECTED;
    if (has_partial_overlap(target, 4u)) return S1_HOOK_ERR_CONFLICT;

    int existing = find_site_exact(target);
    if (existing >= 0) {
        if (s_sites[existing].kind != S1_HOOK_KIND_INLINE) return S1_HOOK_ERR_CONFLICT;
        return append_node_to_site(existing, replacement, out_id, next_fn_slot);
    }

    int sidx = alloc_site();
    int nidx = alloc_node();
    if (sidx < 0 || nidx < 0) return S1_HOOK_ERR_FULL;

    S1HookSite *s = &s_sites[sidx];
#ifdef S1_HOST_TEST
    int16_t tidx = -1;
    uint32_t tva = 0u;
    int arc = alloc_tramp_slot(&tidx, &tva);
    if (arc != S1_HOOK_OK) return arc;
    emit_abs_thumb_jump_aligned(tramp_words(tidx, tva), target + 4u);
    s->in_use = 1u; s->kind = S1_HOOK_KIND_INLINE; s->patch_len = 4u;
    s->tramp_idx = tidx; s->tramp_addr = tva;
    s->target_addr = target;
    s->orig_word = 0x41F0E92Du;
    s->orig_callable = (uintptr_t)(*next_fn_slot);
    s->head_node = (int16_t)nidx; s->tail_node = (int16_t)nidx;
#else
    uint32_t orig_w = *(const volatile uint32_t *)(uintptr_t)target;
    uint16_t hw1 = (uint16_t)(orig_w & 0xFFFFu);
    uint16_t hw2 = (uint16_t)(orig_w >> 16);
    int safe = is_thumb32_first_hw(hw1)
                   ? thumb32_is_reloc_safe(hw1, hw2)
                   : (thumb16_is_reloc_safe(hw1) && thumb16_is_reloc_safe(hw2));
    if (!safe)
        return S1_HOOK_ERR_UNSAFE_PROLOGUE;

    int16_t tidx = -1;
    uint32_t tva = 0u;
    int arc = alloc_tramp_slot(&tidx, &tva);
    if (arc != S1_HOOK_OK) return arc;

    volatile uint32_t *tw = tramp_words(tidx, tva);
    tw[0] = 0xBF00BF00u;
    tw[1] = 0xBF00BF00u;
    tw[2] = orig_w;
    emit_abs_thumb_jump_aligned(&tw[3], target + 4u);
    sync_code_va(tva, S1_TRAMP_SLOT_BYTES);

    s->in_use        = 1u;
    s->kind          = S1_HOOK_KIND_INLINE;
    s->patch_len     = 4u;
    s->tramp_idx     = tidx;
    s->tramp_addr    = tva;
    s->target_addr   = target;
    s->orig_word     = orig_w;
    s->orig_callable = (tva + 8u) | 1u;
    s->head_node     = (int16_t)nidx;
    s->tail_node     = (int16_t)nidx;
#endif

    S1HookNode *n = &s_nodes[nidx];
    n->in_use       = 1u;
    n->owner_slot   = resolve_owner(replacement);
    n->site_idx     = (int16_t)sidx;
    n->prev_node    = -1;
    n->next_node    = -1;
    n->replacement  = replacement;
    n->next_fn_slot = next_fn_slot;
    write_next_slot(next_fn_slot, (void *)(uintptr_t)s->orig_callable);

    int rc = site_retarget_head(s, replacement);
    if (rc != S1_HOOK_OK) { s->in_use = 0u; n->in_use = 0u; return rc; }

    *out_id = (S1HookId)nidx;
    return S1_HOOK_OK;
}

int s1_hook_inline(uint32_t func_addr, void *replacement, S1HookId *out_id, void **next_fn_slot) {
    uint32_t f = lock_acquire();
    int rc = hook_inline_unlocked(func_addr, replacement, out_id, next_fn_slot);
    lock_release(f);
    return rc;
}

static int hook_remove_unlocked(S1HookId id) {
    if (id < 0 || id >= (S1HookId)S1_HOOK_MAX_NODES || !s_nodes[id].in_use)
        return S1_HOOK_ERR_INVAL;

    S1HookNode *n = &s_nodes[id];
    S1HookSite *s = &s_sites[n->site_idx];
    int16_t prev = n->prev_node;
    int16_t next = n->next_node;
    void *after_target = (next >= 0) ? s_nodes[next].replacement : (void *)(uintptr_t)s->orig_callable;

    if (prev >= 0) {
        s_nodes[prev].next_node = next;
        write_next_slot(s_nodes[prev].next_fn_slot, after_target);
    } else {
        if (next >= 0) {
            int rrc = site_retarget_head(s, s_nodes[next].replacement);
            if (rrc != S1_HOOK_OK) return rrc;
        }
        s->head_node = next;
    }

    if (next >= 0) s_nodes[next].prev_node = prev;
    else s->tail_node = prev;

    n->in_use = 0u;
    if (s->head_node < 0) {
#ifndef S1_HOST_TEST
        int domain_live = 0;
        if (s->target_addr < 0x00F50000u) {
            domain_live = 1;
        } else if (s->target_addr < 0x013F0000u) {
            domain_live = (*(const volatile uint32_t *)(uintptr_t)S1_DOMAIN_PB1_BASE == S1_DOMAIN_PB1_MAGIC);
        } else {
            domain_live = (*(const volatile uint32_t *)(uintptr_t)S1_DOMAIN_PB3_BASE == S1_DOMAIN_PB3_MAGIC);
        }
        if (domain_live) {
            *(volatile uint32_t *)(uintptr_t)s->target_addr = s->orig_word;
            sync_code_va(s->target_addr, 4u);
        }
#endif
        s->in_use = 0u;
    }
    return S1_HOOK_OK;
}

int s1_hook_remove(S1HookId id) {
    uint32_t f = lock_acquire();
    int rc = hook_remove_unlocked(id);
    lock_release(f);
    return rc;
}

uint32_t s1_hook_remove_owner(int32_t owner_slot) {
    uint32_t f = lock_acquire();
    uint32_t removed = 0u;
    for (uint32_t i = 0u; i < S1_HOOK_MAX_NODES; ++i) {
        if (s_nodes[i].in_use && s_nodes[i].owner_slot == (int8_t)owner_slot) {
            if (hook_remove_unlocked((S1HookId)i) == S1_HOOK_OK)
                removed++;
        }
    }
    lock_release(f);
    return removed;
}

void s1_hook_remove_all(void) {
    uint32_t f = lock_acquire();
    for (uint32_t i = 0u; i < S1_HOOK_MAX_NODES; ++i)
        if (s_nodes[i].in_use)
            (void)hook_remove_unlocked((S1HookId)i);
    lock_release(f);
}

uint32_t s1_hook_active_count(void) {
    uint32_t f = lock_acquire();
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < S1_HOOK_MAX_NODES; ++i)
        if (s_nodes[i].in_use) n++;
    lock_release(f);
    return n;
}

uint32_t s1_hook_site_count(void) {
    uint32_t f = lock_acquire();
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < S1_HOOK_MAX_SITES; ++i)
        if (s_sites[i].in_use) n++;
    lock_release(f);
    return n;
}
