/* Pure-RAM One-Shot Linux 3.18.18 Bootstrap Stub for DC-S1 V2.40.
 *
 * Linked at permanent zero-padding cave 0xC0498900 (inside _etext, never freed).
 * Hooked transiently on run_timer_softirq (0xC005BD20):
 *   1. On first hit (~10 ms), immediately restores 0xC005BD20 = 0xE92D43F7
 *      and flushes I-cache via v7_coherent_kern_range (100% self-unhooking).
 *   2. Queues s1_kworker onto system_wq via queue_work_on(0, *system_wq, &s_work).
 *   3. Executes original prologue + jumps to 0xC005BD24.
 *
 * s1_kworker runs in normal kworker process context:
 *   1. __arm_ioremap(0x8105F000, 0x41000, 0) to read S1ElfStageHdr + S1_WEB.ELF.
 *   2. Writes /tmp/s1_web (mode 0755) via filp_open + kernel_write + filp_close.
 *   3. Launches /tmp/s1_web via call_usermodehelper(..., UMH_WAIT_EXEC).
 *   4. Unmaps ioremap and logs result via printk.
 */
#include <stdint.h>
#include "s1_linux_bridge_abi.h"

/* Verified DC-S1 V2.40 Linux 3.18.18 kernel virtual addresses */
#define K_RUN_TIMER_SOFTIRQ     0xC005BD20u
#define K_RUN_TIMER_ORIG_INSN   0xE92D43F7u /* push {r0,r1,r2,r4,r5,r6,r7,r8,r9,lr} */
#define K_SYSTEM_WQ_PTR         0xC04DC4B0u
#define K_QUEUE_WORK_ON         0xC002D224u
#define K_CALL_USERMODEHELPER   0xC002BA5Cu
#define K_FILP_OPEN             0xC00B9A3Cu
#define K_FILP_CLOSE            0xC00B86C8u
#define K_KERNEL_WRITE          0xC00DD510u
#define K_ARM_IOREMAP           0xC0016188u
#define K_ARM_IOUNMAP           0xC0016144u
#define K_V7_COHERENT_RANGE     0xC00182E0u
#define K_V7_DMA_FLUSH_RANGE    0xC0018408u
#define K_ALLOC_PAGES_EXACT     0xC0084BE4u
#define K_PRINTK                0xC037505Cu
#define K_MSLEEP                0xC005BCD4u

#define K_GFP_KERNEL            0x000000D0u
#define K_O_WRONLY_CREAT_TRUNC  0x00000241 /* O_WRONLY|O_CREAT|O_TRUNC */
#define K_MODE_0755             0x000001ED /* 0755 */
#define K_UMH_WAIT_EXEC         1
#define K_ETXTBSY               (-26)

typedef struct k_work_struct {
    uint32_t data;
    uint32_t next;
    uint32_t prev;
    void   (*func)(struct k_work_struct *);
} k_work_struct;

typedef int   (*k_queue_work_on_fn)(int cpu, void *wq, k_work_struct *work);
typedef void  (*k_coherent_fn)(uint32_t start, uint32_t end);
typedef void *(*k_ioremap_fn)(uint64_t phys, uint32_t size, uint32_t mtype);
typedef void  (*k_iounmap_fn)(volatile void *addr);
typedef void *(*k_filp_open_fn)(const char *path, int flags, uint32_t mode);
typedef int   (*k_filp_close_fn)(void *filp, void *id);
typedef int   (*k_kernel_write_fn)(void *filp, const char *buf, uint32_t count, uint64_t pos);
typedef int   (*k_umh_fn)(const char *path, char **argv, char **envp, int wait);
typedef int   (*k_printk_fn)(const char *fmt, ...);
typedef void  (*k_msleep_fn)(unsigned int msecs);
typedef void *(*k_alloc_exact_fn)(uint32_t size, uint32_t gfp);
typedef void  (*k_dma_flush_fn)(uint32_t start, uint32_t end);

static void s1_kworker(k_work_struct *w);

static k_work_struct s_work = {
    .data = 0u,
    .next = 0u,
    .prev = 0u,
    .func = s1_kworker,
};

static volatile uint32_t s_fired = 0u;

static void s1_kworker(k_work_struct *w) {
    (void)w;
    k_ioremap_fn      fn_ioremap = (k_ioremap_fn)K_ARM_IOREMAP;
    k_iounmap_fn      fn_iounmap = (k_iounmap_fn)K_ARM_IOUNMAP;
    k_filp_open_fn    fn_open    = (k_filp_open_fn)K_FILP_OPEN;
    k_filp_close_fn   fn_close   = (k_filp_close_fn)K_FILP_CLOSE;
    k_kernel_write_fn fn_write   = (k_kernel_write_fn)K_KERNEL_WRITE;
    k_umh_fn          fn_umh     = (k_umh_fn)K_CALL_USERMODEHELPER;
    k_printk_fn       fn_printk  = (k_printk_fn)K_PRINTK;

    volatile uint8_t *base = (volatile uint8_t *)fn_ioremap(
        (uint64_t)S1_ELF_STAGE_HDR_PA,
        0x00001000u + S1_ELF_STAGE_MAX_SIZE,
        0u /* MT_DEVICE */
    );
    if (!base) {
        fn_printk("[s1_web] ioremap failed\n");
        return;
    }

    volatile S1ElfStageHdr *hdr = (volatile S1ElfStageHdr *)base;
    hdr->kworker_hits++;
    hdr->launch_state = 1u;

    /* Allocate one persistent 512 KiB (or 256 KiB fallback) Normal RAM buffer inside
     * 0x82000000..0x83FFFFFF so /dev/mem O_SYNC maps it as Normal-Non-Cacheable (AttrIndx=1)
     * instead of Strongly-Ordered Device memory (AttrIndx=0) -> 10x faster streaming! */
    if (hdr->fast_buf_pa == 0u) {
        k_alloc_exact_fn fn_alloc = (k_alloc_exact_fn)K_ALLOC_PAGES_EXACT;
        uint32_t fsz = S1_FAST_BUF_MAX_SIZE;
        void *fva = fn_alloc(fsz, K_GFP_KERNEL);
        if (!fva) {
            fsz = S1_BRIDGE_DATA_SIZE;
            fva = fn_alloc(fsz, K_GFP_KERNEL);
        }
        if (fva && (uintptr_t)fva >= 0xC0000000u && (uintptr_t)fva + fsz <= 0xC2000000u) {
            ((k_dma_flush_fn)K_V7_DMA_FLUSH_RANGE)((uint32_t)(uintptr_t)fva, (uint32_t)(uintptr_t)fva + fsz);
            hdr->fast_buf_pa   = (uint32_t)(uintptr_t)fva - 0xC0000000u + 0x82000000u;
            hdr->fast_buf_size = fsz;
            fn_printk("[s1_web] fast_buf pa=0x%x sz=%u\n", hdr->fast_buf_pa, fsz);
        }
    }

    uint32_t magic = hdr->magic;
    uint32_t sz    = hdr->elf_size;
    if (magic != S1_ELF_STAGE_MAGIC || sz == 0u || sz > S1_ELF_STAGE_MAX_SIZE) {
        hdr->launch_state = 3u;
        hdr->launch_rc    = -10;
        fn_printk("[s1_web] bad stage hdr magic=0x%x sz=%u\n", magic, sz);
        fn_iounmap(base);
        return;
    }

    /* Use rotating /tmp/s1_web_0..7 path so upgrading across dram_sleep never hits
     * -ETXTBSY against a still-running older /tmp/s1_web process! */
    char k_path[16];
    k_path[0]  = '/'; k_path[1]  = 't'; k_path[2]  = 'm'; k_path[3]  = 'p';
    k_path[4]  = '/'; k_path[5]  = 's'; k_path[6]  = '1'; k_path[7]  = '_';
    k_path[8]  = 'w'; k_path[9]  = 'e'; k_path[10] = 'b'; k_path[11] = '_';
    k_path[12] = (char)('0' + (hdr->kworker_hits & 7u));
    k_path[13] = '\0';
    void *filp = fn_open(k_path, K_O_WRONLY_CREAT_TRUNC, K_MODE_0755);
    if ((uintptr_t)filp >= 0xFFFFF000u) {
        hdr->launch_state = 3u;
        hdr->launch_rc    = (int32_t)(uintptr_t)filp;
        fn_printk("[s1_web] filp_open err=%d\n", hdr->launch_rc);
        fn_iounmap(base);
        return;
    }

    /* Copy via small stack buffer so kernel_write reads normal kernel RAM, not MMIO */
    uint8_t chunk[512];
    const volatile uint8_t *src = base + 0x1000u;
    uint32_t off = 0u;
    int wr_err = 0;
    while (off < sz) {
        uint32_t n = sz - off;
        if (n > sizeof(chunk)) n = sizeof(chunk);
        for (uint32_t i = 0u; i < n; ++i) chunk[i] = src[off + i];
        int wrc = fn_write(filp, (const char *)chunk, n, (uint64_t)off);
        if (wrc != (int)n) {
            wr_err = (wrc < 0) ? wrc : -11;
            break;
        }
        off += n;
    }
    fn_close(filp, 0);

    if (wr_err != 0) {
        hdr->launch_state = 3u;
        hdr->launch_rc    = wr_err;
        fn_printk("[s1_web] write err=%d at off=%u\n", wr_err, off);
        fn_iounmap(base);
        return;
    }

    char *argv[2];
    argv[0] = (char *)k_path;
    argv[1] = 0;
    char *envp[3];
    envp[0] = (char *)"HOME=/tmp";
    envp[1] = (char *)"PATH=/sbin:/bin:/usr/sbin:/usr/bin";
    envp[2] = 0;

    /* Linux 3.18 filp_close() from a kthread defers final fput() to delayed_fput_work;
     * wait briefly so i_writecount drops to 0 before execve (avoids -ETXTBSY / -26). */
    k_msleep_fn fn_msleep = (k_msleep_fn)K_MSLEEP;
    int rc = K_ETXTBSY;
    for (int tries = 0; tries < 5 && rc == K_ETXTBSY; ++tries) {
        fn_msleep(100u);
        rc = fn_umh(k_path, argv, envp, K_UMH_WAIT_EXEC);
    }
    hdr->launch_rc    = rc;
    hdr->launch_state = (rc == 0) ? 2u : 3u;
    fn_printk("[s1_web] launched size=%u rc=%d\n", sz, rc);
    fn_iounmap(base);
}

__attribute__((used))
static void s1_hook_dispatch(void) {
    /* 1. Immediately restore run_timer_softirq first instruction */
    *(volatile uint32_t *)K_RUN_TIMER_SOFTIRQ = K_RUN_TIMER_ORIG_INSN;
    ((k_coherent_fn)K_V7_COHERENT_RANGE)(K_RUN_TIMER_SOFTIRQ, K_RUN_TIMER_SOFTIRQ + 4u);

    /* 2. Queue one-shot work onto system_wq */
    if (s_fired == 0u) {
        s_fired = 1u;
        s_work.data = 0u;
        s_work.next = (uint32_t)(uintptr_t)&s_work.next;
        s_work.prev = (uint32_t)(uintptr_t)&s_work.next;
        s_work.func = s1_kworker;
        void *wq = *(void *volatile *)K_SYSTEM_WQ_PTR;
        if (wq) {
            ((k_queue_work_on_fn)K_QUEUE_WORK_ON)(0, wq, &s_work);
        }
    }
}

/* Entry point @ 0xC0498900: called via `b 0xC0498900` from run_timer_softirq (0xC005BD20).
 * Preserves ALL registers, runs s1_hook_dispatch(), executes original prologue, returns to 0xC005BD24. */
__attribute__((naked, section(".text.entry")))
void s1_kstub_entry(void) {
    __asm__ volatile(
        "push {r0-r3, r12, lr}\n\t"
        "bl   s1_hook_dispatch\n\t"
        "pop  {r0-r3, r12, lr}\n\t"
        "push {r0, r1, r2, r4, r5, r6, r7, r8, r9, lr}\n\t"
        "ldr  pc, =0xC005BD24\n\t"
    );
}
