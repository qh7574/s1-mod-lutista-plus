/* Lutista+ (DC-S1 V2.40) RTOS <-> Linux Shared Memory Bridge ABI (v2).
 *
 * Lives in the verified unused tail slack of slram1 (0x81060000..0x810F0FFF, 580 KiB):
 *   - slram1 spans 0x80700000..0x810FFFFF (10 MiB = 0x00A00000)
 *   - 31_rootfs2.bin SquashFS bytes_used = 0x00952B68 -> ends at 0x81052B68
 *   - 0x81060000 leaves >53 KiB safety margin ABOVE SquashFS end and >60 KiB BELOW slram1 end
 *   - RTOS maps 0x81000000..0x810FFFFF 1:1 Non-Cacheable (L1 attr 0x00011C02)
 *   - Linux userspace maps 0x81060000 via /dev/mem (O_RDWR | O_SYNC)
 */
#ifndef S1_LINUX_BRIDGE_ABI_H
#define S1_LINUX_BRIDGE_ABI_H

#include <stdint.h>

#define S1_BRIDGE_CTRL_PA       0x81060000u /*   4 KiB control & RPC mailbox */
#define S1_BRIDGE_DATA_PA       0x81070000u /* 256 KiB fallback RPC window */
#define S1_BRIDGE_DATA_SIZE     0x00040000u
#define S1_FAST_BUF_MAX_SIZE    0x00080000u /* 512 KiB Normal-Non-Cacheable RAM buffer */
#define S1_BRIDGE_MAP_SIZE      0x00050000u /* 320 KiB total mmap (0x81060000..0x810AFFFF) */

#define S1_ELF_STAGE_HDR_PA     0x810B0000u /*   4 KiB ELF staging header */
#define S1_ELF_STAGE_BUF_PA     0x810B1000u /* 256 KiB staged S1_WEB.ELF (0x810B1000..0x810F0FFF) */
#define S1_ELF_STAGE_MAX_SIZE   0x00040000u

#define S1_BRIDGE_MAGIC         0x52423153u /* "S1BR" */
#define S1_BRIDGE_VERSION       15u
#define S1_ELF_STAGE_MAGIC      0x4C453153u /* "S1EL" */

#define S1_WEB_HTTP_PORT        8080u

/* Wi-Fi control commands (RTOS -> Linux via want_wifi) */
#define S1_WIFI_CMD_IDLE        0u
#define S1_WIFI_CMD_START_AP    1u
#define S1_WIFI_CMD_START_STA   2u
#define S1_WIFI_CMD_STOP        3u

/* Wi-Fi live states (Linux -> RTOS via wifi_state) */
#define S1_WIFI_ST_OFF          0u
#define S1_WIFI_ST_STARTING     1u
#define S1_WIFI_ST_AP_UP        2u
#define S1_WIFI_ST_STA_UP       3u
#define S1_WIFI_ST_ERR          4u

/* RPC Commands (Linux -> RTOS) */
#define S1_BR_CMD_NONE          0u
#define S1_BR_CMD_PING          1u /* Health check */
#define S1_BR_CMD_LS            2u /* Lists directory path -> JSON array in data_buf */
#define S1_BR_CMD_READ_FILE     3u /* Reads up to arg1 bytes at offset arg0 from path */
#define S1_BR_CMD_WRITE_FILE    4u /* Writes data_len bytes at offset arg0 (0=create) to path */
#define S1_BR_CMD_DELETE_FILE   5u /* Deletes file at path */
#define S1_BR_CMD_MKDIR         6u /* Creates directory at path */
#define S1_BR_CMD_KV_FLUSH      7u /* Flushes Lutista+ KV config */
#define S1_BR_CMD_UI_TREE       8u /* Exports full Lutista+ UI JSON tree into data_buf */
#define S1_BR_CMD_UI_SET        9u /* Invokes ui_remote_invoke(arg0=plugin, path, arg1=val) */
#define S1_BR_CMD_WIFI_SAVE    10u /* Persists ap/sta SSID & pass from ctrl into KV */
#define S1_BR_CMD_UI_TEXT      11u /* Submits remote text input: arg0=ok(0/1), path=text */
#define S1_BR_CMD_SET_RATING   12u /* In-place 1-byte XMP <xmp:Rating> update: arg0=0..5, path=file */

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

    /* Wi-Fi AP / 5G STA control & live status */
    uint32_t want_wifi;
    uint32_t wifi_state;
    char     ap_ssid[32];
    char     ap_pass[32];
    char     sta_ssid[32];
    char     sta_pass[32];
    char     ip_str[24];

    /* RPC Mailbox (Linux writes req fields then bumps req_seq;
     * RTOS executes, writes status/data_len/arg1 then sets ack_seq = req_seq) */
    uint32_t fast_buf_pa;   /* 0x82xxxxxx Normal-NC RAM buffer allocated by Linux (pfn_valid=1!) */
    uint32_t fast_buf_size; /* 512 KiB or 256 KiB (0 -> fallback S1_BRIDGE_DATA_PA) */
    uint32_t req_seq;
    uint32_t ack_seq;
    uint32_t cmd;
    int32_t  status;
    uint32_t arg0;     /* offset (read/write) or plugin_idx (UI_SET) */
    uint32_t arg1;     /* max_len / total_size (read) or val (UI_SET) */
    uint32_t data_len; /* bytes in active data buffer */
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
    uint32_t fast_buf_pa;  /* Persisted across upgrades so we allocate once */
    uint32_t fast_buf_size;
} S1ElfStageHdr;

#endif /* S1_LINUX_BRIDGE_ABI_H */
