/* Lutista+ (DC-S1 V2.40) A/B Ping-Pong Key-Value Persistence Service ABI.
 *
 * Strictly FAT32 8.3 compliant storage on active card slot (A: or B:):
 *   <DRV>:\S1_UD_A.BIN  &  <DRV>:\S1_UD_B.BIN
 *
 * Guarantees:
 *   - Namespaced by normalized plugin name (lowercase stem without .s1p) + "__core__"
 *   - Monotonic generation counter + IEEE 802.3 CRC32 + byte-wise LE wire format
 *   - Synchronous A/B ping-pong writes (battery pull mid-write falls back to prior slot)
 *   - Zero malloc, zero unaligned access, static .bss pool inside S1_DK.BIN
 *   - Disabled plugin namespaces are preserved across reboots
 */
#ifndef S1_KV_ABI_H
#define S1_KV_ABI_H

#include <stdint.h>

#define S1_KV_FILE_MAGIC       0x564B3153u /* "S1KV" */
#define S1_KV_STATE_MAGIC      0x5453564Bu /* "KVST" */
#define S1_KV_FORMAT_VERSION   1u

#define S1_KV_SYS_MOD_NAME     "__core__"
#define S1_KV_MOD_FLAG_SYSTEM  0x01u

#define S1_KV_NAME_MAX         24u         /* max 23 chars + NUL */
#define S1_KV_KEY_MAX          24u         /* max 23 chars + NUL */
#define S1_KV_MAX_MODS         20u         /* 16 plugins + __core__ + headroom */
#define S1_KV_MAX_ENTRIES      192u        /* total KV entries across all mods */
#define S1_KV_POOL_BYTES       20480u      /* 20 KiB static value pool */
#define S1_KV_MOD_QUOTA        4096u       /* 4 KiB per-plugin quota (fits 16 LUT presets + config) */
#define S1_KV_MAX_VAL_BYTES    1024u       /* max single value length (wire-compatible u16 len) */
#define S1_KV_WIRE_BUF_BYTES   24576u      /* 24 KiB 64B-aligned wire/DMA staging buffer */

typedef int32_t S1KvHandle;
#define S1_KV_INVALID_HANDLE   ((S1KvHandle)-1)

typedef enum {
    S1_KV_NONE = 0u,
    S1_KV_I32  = 1u,
    S1_KV_U32  = 2u,
    S1_KV_STR  = 3u,
    S1_KV_BLOB = 4u,
} S1KvType;

#define S1_KV_OK               (0)
#define S1_KV_ERR_INVAL        (-1)
#define S1_KV_ERR_NOT_FOUND    (-2)
#define S1_KV_ERR_TYPE         (-3)
#define S1_KV_ERR_FULL         (-4)
#define S1_KV_ERR_BUF_SMALL    (-5)
#define S1_KV_ERR_IO           (-6)
#define S1_KV_ERR_PERM         (-7)

typedef struct S1KvRuntimeState {
    uint32_t magic;
    uint8_t  initialized;
    uint8_t  drive_idx;        /* 0='A', 1='B', 2='C' */
    uint8_t  active_slot;      /* 0=none, 1=A, 2=B */
    uint8_t  dirty;
    uint32_t generation;
    uint32_t mod_count;
    uint32_t entry_count;
    uint32_t pool_used_bytes;
    uint32_t load_ok_slots;    /* bit0=slotA valid, bit1=slotB valid */
    uint32_t flush_count;
    uint32_t last_io_err;
} S1KvRuntimeState;

/* Core lifecycle API */
void       s1_kv_init(uint8_t drive_idx);
void       s1_kv_set_loading_owner(const char *raw_plugin_name);
void       s1_kv_normalize_mod_name(const char *raw, char *out, uint32_t cap);
S1KvHandle s1_kv_open_internal(const char *raw_or_norm_name, uint8_t is_system);
const S1KvRuntimeState *s1_kv_get_state(void);

/* Public plugin-facing KV API */
S1KvHandle  s1_kv_open_self(void);
const char *s1_kv_mod_name(S1KvHandle h);
int         s1_kv_get_i32(S1KvHandle h, const char *key, int32_t *out_val);
int         s1_kv_set_i32(S1KvHandle h, const char *key, int32_t val);
int         s1_kv_get_u32(S1KvHandle h, const char *key, uint32_t *out_val);
int         s1_kv_set_u32(S1KvHandle h, const char *key, uint32_t val);
int         s1_kv_get_str(S1KvHandle h, const char *key, char *dst, uint32_t cap, uint32_t *out_len);
int         s1_kv_set_str(S1KvHandle h, const char *key, const char *str);
int         s1_kv_get_blob(S1KvHandle h, const char *key, void *dst, uint32_t cap, uint32_t *out_len);
int         s1_kv_set_blob(S1KvHandle h, const char *key, const void *src, uint32_t len);
int         s1_kv_exists(S1KvHandle h, const char *key, uint8_t *out_type, uint32_t *out_len);
int         s1_kv_del(S1KvHandle h, const char *key);
int         s1_kv_clear_self(S1KvHandle h);
int         s1_kv_flush(void);

#endif /* S1_KV_ABI_H */
