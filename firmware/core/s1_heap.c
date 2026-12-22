/* Lutista+ (DC-S1 V2.40) Unified Dynamic DRAM Heap Service (s1_heap.c).
 *
 * Allocates 64-byte cache-line aligned blocks from the verified 3.06 MiB
 * free tail RAM of 07_postboot3.bin (0x018B0000..0x01BC0000) once PB3's
 * "LOAD" magic is live at 0x013F0000, with lazy initialization and spinlock
 * protection. Falls back to stock s1_fw_dram_alloc (0x005E96E0) if PB3 is
 * not yet loaded at call time.
 */
#include <stdint.h>
#include "s1_heap_abi.h"
#include "s1_fw_syms.h"

#define S1_HEAP_MAX_ALLOCS  64u
#define S1_HEAP_MAX_FREE    (S1_HEAP_MAX_ALLOCS + 1u)

typedef struct {
    uintptr_t base;
    uint32_t  size;
    uint8_t   used;
    uint8_t   pad[3];
} S1HeapSpan;

typedef struct {
    uintptr_t base;
    uint32_t  size;
    uintptr_t user_ptr;
    uint8_t   used;
    uint8_t   pad[3];
} S1HeapAllocRec;

#ifdef S1_HOST_TEST
static uint8_t s_host_heap_mem[2u * 1024u * 1024u] __attribute__((aligned(64)));
#endif

static S1HeapSpan     s_free_spans[S1_HEAP_MAX_FREE];
static S1HeapAllocRec s_allocs[S1_HEAP_MAX_ALLOCS];
static S1HeapStats    s_stats;
static uint8_t        s_pool_ready = 0u;
static volatile uint32_t s_heap_spin = 0u;

static void heap_lock(void) {
#ifndef S1_HOST_TEST
    while (__sync_lock_test_and_set(&s_heap_spin, 1u) != 0u)
        __asm__ volatile("yield" ::: "memory");
#else
    s_heap_spin = 1u;
#endif
}

static void heap_unlock(void) {
#ifndef S1_HOST_TEST
    __sync_lock_release(&s_heap_spin);
#else
    s_heap_spin = 0u;
#endif
}

static void heap_reset_pool(uintptr_t base, uint32_t size) {
    for (uint32_t i = 0u; i < S1_HEAP_MAX_FREE; ++i) {
        s_free_spans[i].base = 0u;
        s_free_spans[i].size = 0u;
        s_free_spans[i].used = 0u;
    }
    for (uint32_t i = 0u; i < S1_HEAP_MAX_ALLOCS; ++i) {
        s_allocs[i].base = 0u;
        s_allocs[i].size = 0u;
        s_allocs[i].user_ptr = 0u;
        s_allocs[i].used = 0u;
    }
    uintptr_t ab = (base + (S1_HEAP_MIN_ALIGN - 1u)) & ~(uintptr_t)(S1_HEAP_MIN_ALIGN - 1u);
    uint32_t lost = (uint32_t)(ab - base);
    uint32_t asz = (size > lost) ? ((size - lost) & ~(S1_HEAP_MIN_ALIGN - 1u)) : 0u;
    if (asz >= S1_HEAP_MIN_ALIGN) {
        s_free_spans[0].base = ab;
        s_free_spans[0].size = asz;
        s_free_spans[0].used = 1u;
        s_pool_ready = 1u;
    } else {
        s_pool_ready = 0u;
    }
    s_stats.pool_base       = (uint32_t)ab;
    s_stats.pool_size       = asz;
    s_stats.used_bytes      = 0u;
    s_stats.free_bytes      = asz;
    s_stats.largest_free    = asz;
    s_stats.peak_used_bytes = 0u;
    s_stats.alloc_count     = 0u;
}

static void heap_recalc_stats(void) {
    uint32_t free_b = 0u, max_f = 0u, used_b = 0u, cnt = 0u;
    for (uint32_t i = 0u; i < S1_HEAP_MAX_FREE; ++i) {
        if (s_free_spans[i].used) {
            free_b += s_free_spans[i].size;
            if (s_free_spans[i].size > max_f) max_f = s_free_spans[i].size;
        }
    }
    for (uint32_t i = 0u; i < S1_HEAP_MAX_ALLOCS; ++i) {
        if (s_allocs[i].used) {
            used_b += s_allocs[i].size;
            cnt++;
        }
    }
    s_stats.used_bytes   = used_b;
    s_stats.free_bytes   = free_b;
    s_stats.largest_free = max_f;
    s_stats.alloc_count  = cnt;
    if (used_b > s_stats.peak_used_bytes) s_stats.peak_used_bytes = used_b;
}

static void heap_ensure_pool_unlocked(void) {
    if (s_pool_ready) return;
#ifdef S1_HOST_TEST
    heap_reset_pool((uintptr_t)s_host_heap_mem, (uint32_t)sizeof(s_host_heap_mem));
#else
    if (*(const volatile uint32_t *)(uintptr_t)S1_DOMAIN_PB3_BASE == S1_DOMAIN_PB3_MAGIC &&
        *(const volatile uint32_t *)(uintptr_t)S1_PB3_DATA_VMA_CHECK == S1_PB3_DATA_VMA_MAGIC) {
        heap_reset_pool((uintptr_t)S1_PB3_HEAP_BASE, S1_PB3_HEAP_SIZE);
        return;
    }
    /* Fallback: allocate a 2 MiB wholesale slab from stock RTOS DRAM pool.
     * Verified 03_program.bin @ 0x002949D0 / 0x00295D50 / 0x00D18358:
     *   - flags = 0x0400u selects Pool 3 (id=0x07, DMA 0x86100000..0x960FFFFF ->
     *     Cached Bank-0 CPU VA 0x06100000..0x160FFFFF, 256 MiB!) first, with automatic
     *     fallback to Pool 1/2 if full.
     *   - Using flags = 0u would land in Uncached Pool 1 (VA 0x16100000..), crippling
     *     y17_hot / comp_ycbcr / bounce[3] / smp_stk performance (~6x slower!). */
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
    static const uint32_t k_try_flags[2] = { 0x0400u, 0u };
    for (uint32_t ti = 0u; ti < 2u; ++ti) {
        uint32_t h = fn_alloc(2u * 1024u * 1024u, 1u, k_try_flags[ti]);
        if (h < 0xFFFF0000u) {
            uint32_t dma = fn_addr(h);
            uint32_t va  = fn_tova(dma);
            uint32_t sz  = fn_size(h);
            int va_ok = ((va >= 0x02000000u && va < 0x70000000u) ||
                         (va >= 0x82000000u && va < 0xF0000000u));
            if (va_ok && sz >= 512u * 1024u) {
                heap_reset_pool((uintptr_t)va, sz);
                return;
            }
            fn_free(h);
        }
    }
#endif
}

static void heap_insert_free_coalesced(uintptr_t base, uint32_t size) {
    if (size == 0u) return;
    /* Merge repeatedly with any adjacent span */
    int merged;
    do {
        merged = 0;
        for (uint32_t i = 0u; i < S1_HEAP_MAX_FREE; ++i) {
            if (!s_free_spans[i].used) continue;
            if (s_free_spans[i].base + s_free_spans[i].size == base) {
                base = s_free_spans[i].base;
                size += s_free_spans[i].size;
                s_free_spans[i].used = 0u;
                merged = 1;
            } else if (base + size == s_free_spans[i].base) {
                size += s_free_spans[i].size;
                s_free_spans[i].used = 0u;
                merged = 1;
            }
        }
    } while (merged);

    for (uint32_t i = 0u; i < S1_HEAP_MAX_FREE; ++i) {
        if (!s_free_spans[i].used) {
            s_free_spans[i].base = base;
            s_free_spans[i].size = size;
            s_free_spans[i].used = 1u;
            return;
        }
    }
}

void s1_heap_init(void) {
    heap_lock();
    s_pool_ready = 0u;
    heap_ensure_pool_unlocked();
    heap_unlock();
}

void *s1_heap_alloc(uint32_t size, uint32_t align) {
    if (size == 0u) return 0;
    if (align < S1_HEAP_MIN_ALIGN) align = S1_HEAP_MIN_ALIGN;
    if ((align & (align - 1u)) != 0u) return 0; /* power of two required */

    uint32_t need = (size + (S1_HEAP_MIN_ALIGN - 1u)) & ~(S1_HEAP_MIN_ALIGN - 1u);
    if (need < size) return 0;

    heap_lock();
    heap_ensure_pool_unlocked();
    if (!s_pool_ready) { heap_unlock(); return 0; }

    int rec_idx = -1;
    for (uint32_t i = 0u; i < S1_HEAP_MAX_ALLOCS; ++i) {
        if (!s_allocs[i].used) { rec_idx = (int)i; break; }
    }
    if (rec_idx < 0) { heap_unlock(); return 0; }

    /* Best-fit search */
    int best_span = -1;
    uint32_t best_size = 0xFFFFFFFFu;
    uintptr_t best_user = 0u;
    uint32_t best_total = 0u;

    for (uint32_t i = 0u; i < S1_HEAP_MAX_FREE; ++i) {
        if (!s_free_spans[i].used) continue;
        uintptr_t sb = s_free_spans[i].base;
        uint32_t  ss = s_free_spans[i].size;
        uintptr_t up = (sb + (uintptr_t)(align - 1u)) & ~(uintptr_t)(align - 1u);
        uint32_t  pad = (uint32_t)(up - sb);
        if (pad > ss || need > ss - pad) continue;
        uint32_t tot = pad + need;
        if (ss < best_size) {
            best_size  = ss;
            best_span  = (int)i;
            best_user  = up;
            best_total = tot;
        }
    }

    if (best_span < 0) { heap_unlock(); return 0; }

    uintptr_t raw_base = s_free_spans[best_span].base;
    uint32_t  rem      = s_free_spans[best_span].size - best_total;
    if (rem > 0u) {
        s_free_spans[best_span].base = raw_base + best_total;
        s_free_spans[best_span].size = rem;
    } else {
        s_free_spans[best_span].used = 0u;
    }

    s_allocs[rec_idx].base     = raw_base;
    s_allocs[rec_idx].size     = best_total;
    s_allocs[rec_idx].user_ptr = best_user;
    s_allocs[rec_idx].used     = 1u;
    heap_recalc_stats();
    heap_unlock();

    uint8_t *p = (uint8_t *)best_user;
    for (uint32_t i = 0u; i < size; ++i) p[i] = 0u;
    return (void *)best_user;
}

void s1_heap_free(void *ptr) {
    if (!ptr) return;
    uintptr_t up = (uintptr_t)ptr;
    heap_lock();
    for (uint32_t i = 0u; i < S1_HEAP_MAX_ALLOCS; ++i) {
        if (s_allocs[i].used && s_allocs[i].user_ptr == up) {
            uintptr_t rb = s_allocs[i].base;
            uint32_t  rs = s_allocs[i].size;
            s_allocs[i].used = 0u;
            heap_insert_free_coalesced(rb, rs);
            heap_recalc_stats();
            break;
        }
    }
    heap_unlock();
}

void s1_heap_get_stats(S1HeapStats *out_stats) {
    if (!out_stats) return;
    heap_lock();
    heap_ensure_pool_unlocked();
    *out_stats = s_stats;
    heap_unlock();
}
