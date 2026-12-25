/* Lutista+ (DC-S1 V2.40) RTOS <-> Linux Shared Memory Bridge ABI (v1).
 *
 * Lives in the verified unused tail slack of slram1 (0x81000000..0x8109FFFF, 640 KiB):
 *   - 31_rootfs2.bin SquashFS uses 0x80700000..0x81052B67 (actual bytes_used = 0x952B68)
 *   - 0x81000000..0x810FFFFF is outside both SquashFS data and Linux buddy allocator
 *   - RTOS maps 0x81000000 1:1 Non-Cacheable (L1 attr 0x00011C02)
 *   - Linux userspace maps 0x81000000 via /dev/mem (O_RDWR | O_SYNC)
 */
#ifndef S1_LINUX_BRIDGE_ABI_H
#define S1_LINUX_BRIDGE_ABI_H

#include <stdint.h>

#define S1_BRIDGE_CTRL_PA       0x81000000u /*   4 KiB control & RPC mailbox */
#define S1_BRIDGE_DATA_PA       0x81010000u /* 256 KiB RPC file/JSON data window */
#define S1_BRIDGE_DATA_SIZE     0x00040000u
#define S1_BRIDGE_MAP_SIZE      0x00050000u /* 320 KiB total mmap for s1_web */

#define S1_ELF_STAGE_HDR_PA     0x8105F000u /*   4 KiB ELF staging header */
#define S1_ELF_STAGE_BUF_PA     0x81060000u /* 256 KiB staged S1_WEB.ELF payload */
#define S1_ELF_STAGE_MAX_SIZE   0x00040000u

#define S1_BRIDGE_MAGIC         0x52423153u /* "S1BR" */
#define S1_BRIDGE_VERSION       1u
#define S1_ELF_STAGE_MAGIC      0x4C453153u /* "S1EL" */

#define S1_WEB_HTTP_PORT        8080u

/* RPC Commands (Linux -> RTOS) */
#define S1_BR_CMD_NONE          0u
#define S1_BR_CMD_PING          1u /* Returns JSON status in data_buf */
#define S1_BR_CMD_LS            2u /* Lists directory path -> JSON array in data_buf */
#define S1_BR_CMD_READ_FILE     3u /* Reads up to arg1 bytes at offset arg0 from path */
#define S1_BR_CMD_WRITE_FILE    4u /* Writes data_len bytes at offset arg0 (0=create) to path */
#define S1_BR_CMD_DELETE_FILE   5u /* Deletes file at path */
#define S1_BR_CMD_MKDIR         6u /* Creates directory at path */
#define S1_BR_CMD_KV_FLUSH      7u /* Flushes Lutista+ KV config */

/* RPC Status codes */
#define S1_BR_OK                0
#define S1_BR_ERR_INVAL        (-1)
#define S1_BR_ERR_OPEN         (-2)
#define S1_BR_ERR_IO           (-3)
#define S1_BR_ERR_UNSUP        (-4)
#define S1_BR_ERR_OVERFLOW     (-5)

typedef struct S1BridgeCtrl {
    uint32_t magic;
    uint32_t version;

    /* RTOS-owned telemetry */
    uint32_t rtos_ready;
    uint32_t rtos_heartbeat;
    uint32_t rtos_drive_char;  /* 'A' or 'B' */
    uint32_t rtos_plugins;
    uint32_t rtos_hooks;
    uint32_t rtos_reserved;

    /* Linux-owned telemetry */
    uint32_t linux_ready;
    uint32_t linux_pid;
    uint32_t linux_heartbeat;
    uint32_t linux_port;
    uint32_t linux_req_count;
    int32_t  linux_last_err;

    /* One-click Wi-Fi AP control (RTOS sets want_ap: 0=idle, 1=start, 2=stop;
     * Linux updates ap_state: 0=off, 1=starting, 2=up, 3=err) */
    uint32_t want_ap;
    uint32_t ap_state;

    /* RPC Mailbox (Linux writes req fields then bumps req_seq;
     * RTOS executes, writes status/data_len/arg1 then sets ack_seq = req_seq) */
    uint32_t req_seq;
    uint32_t ack_seq;
    uint32_t cmd;
    int32_t  status;
    uint32_t arg0;     /* offset (read/write) */
    uint32_t arg1;     /* max_len (read) / total file size returned (read) */
    uint32_t data_len; /* bytes in S1_BRIDGE_DATA_PA */
    uint32_t flags;
    char     path[128];
} S1BridgeCtrl;

typedef struct S1ElfStageHdr {
    uint32_t magic;
    uint32_t elf_size;
    uint32_t elf_crc32;
    uint32_t launch_state; /* 0=staged, 1=worker_running, 2=done, 3=error */
    int32_t  launch_rc;
    uint32_t kworker_hits;
} S1ElfStageHdr;

#endif /* S1_LINUX_BRIDGE_ABI_H */
