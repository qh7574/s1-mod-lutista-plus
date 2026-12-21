/* Lutista+ (DC-S1 V2.40) Unified Dynamic DRAM Heap Service ABI.
 *
 * Uses the verified 3.06 MiB free tail RAM in 07_postboot3.bin
 * (0x018B0000..0x01BC0000) once PB3 is live, with 64-byte D-Cache alignment.
 */
#ifndef S1_HEAP_ABI_H
#define S1_HEAP_ABI_H

#include <stdint.h>

#define S1_HEAP_MIN_ALIGN  64u

typedef struct S1HeapStats {
    uint32_t pool_base;
    uint32_t pool_size;
    uint32_t used_bytes;
    uint32_t free_bytes;
    uint32_t largest_free;
    uint32_t peak_used_bytes;
    uint32_t alloc_count;
} S1HeapStats;

void  s1_heap_init(void);
void *s1_heap_alloc(uint32_t size, uint32_t align);
void  s1_heap_free(void *ptr);
void  s1_heap_get_stats(S1HeapStats *out_stats);

#endif /* S1_HEAP_ABI_H */
