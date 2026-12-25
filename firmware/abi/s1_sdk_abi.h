/* Lutista+ (DC-S1 V2.40) Stage-2 Core & .S1P Plugin SDK ABI (v2.3).
 *
 * 100% backward-compatible with v2.0/v2.1/v2.2 plugins:
 *   - All v2.0/v2.1/v2.2 S1SdkApi fields preserve their exact order & offsets.
 *   - v2.3 strictly tail-appends deinit_register + unified uiTSK s1_sched APIs.
 *   - Plugins using v2.3 APIs should check:
 *       api->abi_major == 2 && api->abi_minor >= 3
 */
#ifndef S1_SDK_ABI_H
#define S1_SDK_ABI_H

#include <stdint.h>
#include "s1_stage1_abi.h"
#include "s1_kv_abi.h"
#include "s1_key_abi.h"
#include "s1_ui_abi.h"
#include "s1_fs_abi.h"
#include "s1_heap_abi.h"
#include "s1_style_abi.h"
#include "s1_photo_abi.h"
#include "s1_sched_abi.h"

#define S1_SDK_ABI_MAJOR        2u
#define S1_SDK_ABI_MINOR        5u

#define S1_CORE_STATE_MAGIC     0x53433153u /* "S1CS" */
#define S1_PLUGIN_HDR_MAGIC     0x4C503153u /* "S1PL" */

/* Memory Map inside verified RWX tail cave (0x00E00000..0x00F50000) */
#define S1_CORE_STATE_VA        0x00E41000u /*  4 KiB Core telemetry & ring log */
#define S1_CORE_STATE_SIZE      0x00001000u
#define S1_LOW_TRAMP_POOL_SIZE  0x00002000u /*  8 KiB @ 0x00E42000 (256 x 32B slots) */

/* 16 x 64 KiB RWX Plugin Slots: 0x00E50000..0x00F50000 (1,024 KiB total) */
#define S1_PLUGIN_ARENA_VA      0x00E50000u
#define S1_PLUGIN_SLOT_SIZE     0x00010000u
#define S1_PLUGIN_MAX_SLOTS     16u
#define S1_PLUGIN_SLOT_VA(slot) (S1_PLUGIN_ARENA_VA + ((uint32_t)(slot) * S1_PLUGIN_SLOT_SIZE))

/* Legacy v2.0 site & RAM macros preserved for compatibility */
#define S1_SITE_UI_KEY_AUX_A    0x00403D74u
#define S1_SITE_UI_KEY_FILT_B   0x004044F4u
#define S1_SITE_UI_KEY_POST_B   0x0040450Cu
#define S1_RAM_UI_TICK_VA       0x026D6E2Cu
#define S1_RAM_UI_ROUTE_VA      0x026C6ABCu
#define S1_RAM_UI_SELECTOR_VA   0x026C6A8Cu
#define S1_RAM_UI_MODAL_VA      0x026C6A94u

/* Hook engine error codes & limits */
#define S1_HOOK_MAX_SITES            64u
#define S1_HOOK_MAX_NODES           128u
#define S1_HOOK_INVALID_ID          (-1)

#define S1_HOOK_OK                  (0)
#define S1_HOOK_ERR_INVAL           (-1)
#define S1_HOOK_ERR_PROTECTED       (-2)
#define S1_HOOK_ERR_NOT_BL          (-3)
#define S1_HOOK_ERR_RANGE           (-4)
#define S1_HOOK_ERR_UNSAFE_PROLOGUE (-5)
#define S1_HOOK_ERR_FULL            (-6)
#define S1_HOOK_ERR_CONFLICT        (-7)
#define S1_HOOK_ERR_UNALIGNED       (-8)

typedef int32_t S1HookId;

typedef struct __attribute__((packed)) S1PluginHeader {
    uint32_t magic;
    uint16_t abi_major;
    uint16_t abi_minor;
    uint32_t load_addr;
    uint32_t entry_addr;
    uint32_t payload_size;
    uint32_t bss_size;
    uint32_t crc32;
    uint32_t flags;
    uint8_t  sha256[32];
} S1PluginHeader;

typedef struct S1PluginSlotInfo {
    uint8_t  loaded;
    uint8_t  slot;
    uint8_t  init_rc;
    uint8_t  reserved;
    uint32_t load_addr;
    uint32_t payload_size;
    uint32_t crc32;
    uint32_t hooks_installed;
    char     name[16];
} S1PluginSlotInfo;

typedef struct S1KeyEvent {
    uint32_t seq;
    uint32_t tick;
    uint32_t word0_edge;
    uint32_t word1_edge;
    uint32_t route;
    uint32_t selector;
    uint32_t modal;
} S1KeyEvent;

#define S1_KEY_RING_SIZE 16u
#define S1_LOG_BUF_SIZE  1024u

typedef struct S1CoreState {
    uint32_t magic;
    uint16_t abi_major;
    uint16_t abi_minor;
    uint32_t struct_size;
    uint32_t active_hooks;
    uint32_t active_sites;
    uint32_t plugins_loaded;
    uint32_t plugins_failed;
    uint32_t keymon_disp_calls;
    uint32_t chain_disp_calls;
    uint32_t keymon_post_calls;
    uint32_t key_press_count;
    uint32_t fn1_toggles;
    uint32_t remap_armed;
    uint32_t reserved_flag;
    uint32_t last_route;
    uint32_t last_selector;
    uint32_t last_modal;
    uint32_t last_tick;
    uint32_t key_ring_head;
    S1KeyEvent key_ring[S1_KEY_RING_SIZE];
    S1PluginSlotInfo slots[S1_PLUGIN_MAX_SLOTS];
    uint32_t log_head;
    char     log_buf[S1_LOG_BUF_SIZE];
} S1CoreState;

typedef struct S1SdkApi {
    /* --- v2.0 frozen prefix (DO NOT REORDER) --- */
    uint16_t abi_major;
    uint16_t abi_minor;
    uint32_t struct_size;
    volatile S1BootstrapEnv *boot_env;
    volatile S1CoreState    *core_state;

    int      (*hook_bl)(uint32_t callsite_addr, void *replacement, S1HookId *out_id, void **next_fn_slot);
    int      (*hook_inline)(uint32_t func_addr, void *replacement, S1HookId *out_id, void **next_fn_slot);
    int      (*hook_remove)(S1HookId id);
    uint32_t (*hook_active_count)(void);
    uint32_t (*hook_site_count)(void);

    void     (*dcache_clean)(uint32_t addr, uint32_t bytes);
    void     (*dcache_clean_inv)(uint32_t addr, uint32_t bytes);
    void     (*icache_sync_smp)(uint32_t addr, uint32_t bytes);
    uint32_t (*crc32)(const uint8_t *buf, uint32_t len);
    int32_t  (*sha256)(const void *data, uint32_t len, uint8_t out[32]);

    int32_t  (*vfs_open64)(void *handle_28b, const char *path, uint32_t disp, uint32_t mode);
    int32_t  (*vfs_read64)(void *handle_28b, void *buf, uint32_t len);
    int32_t  (*vfs_close64)(void *handle_28b);

    void     (*log_str)(const char *msg);

    /* --- v2.1 Lutista+ foundation extensions --- */
    int32_t  (*vfs_write64)(void *handle_28b, const void *buf, uint32_t len);

    /* A/B Ping-Pong KV Persistence */
    S1KvHandle  (*kv_open_self)(void);
    const char *(*kv_mod_name)(S1KvHandle h);
    int         (*kv_get_i32)(S1KvHandle h, const char *key, int32_t *out_val);
    int         (*kv_set_i32)(S1KvHandle h, const char *key, int32_t val);
    int         (*kv_get_u32)(S1KvHandle h, const char *key, uint32_t *out_val);
    int         (*kv_set_u32)(S1KvHandle h, const char *key, uint32_t val);
    int         (*kv_get_str)(S1KvHandle h, const char *key, char *dst, uint32_t cap, uint32_t *out_len);
    int         (*kv_set_str)(S1KvHandle h, const char *key, const char *str);
    int         (*kv_get_blob)(S1KvHandle h, const char *key, void *dst, uint32_t cap, uint32_t *out_len);
    int         (*kv_set_blob)(S1KvHandle h, const char *key, const void *src, uint32_t len);
    int         (*kv_del)(S1KvHandle h, const char *key);
    int         (*kv_flush)(void);

    /* Unified Physical Key / Dial / Long-Press / Screen State */
    S1KeyHandle (*key_register)(const S1KeyHookSpec *spec);
    int         (*key_unregister)(S1KeyHandle h);
    uint8_t     (*key_get_screen_state)(void);

    /* Lutista+ Cine Rail Menu Panel & 2-Row Live View Float */
    int         (*ui_register_plugin)(const S1UiPluginDesc *desc);
    void        (*ui_show_toast)(const char *msg, uint8_t kind);
    void        (*ui_invalidate)(void);

    /* --- v2.2 Lutista+ LUT & Photo Pipeline extensions (strictly tail-appended) --- */
    int         (*fs_dir_list)(const char *dir_path, s1_dir_cb_fn cb, void *ctx);
    int         (*fs_mkdir)(const char *dir_path);
    int         (*fs_file_exists)(const char *path);
    int         (*fs_dir_exists)(const char *dir_path);
    int         (*fs_unlink)(const char *path);
    int64_t     (*vfs_seek64)(void *handle_28b, int64_t offset, uint32_t whence);
    int64_t     (*vfs_size64)(void *handle_28b);

    void       *(*heap_alloc)(uint32_t size, uint32_t align);
    void        (*heap_free)(void *ptr);
    void        (*heap_get_stats)(S1HeapStats *out_stats);

    uint8_t     (*style_get_fw_raw)(void);
    uint8_t     (*style_from_fw_raw)(uint8_t fw_raw);
    int         (*style_to_fw_raw)(uint8_t style_id);
    uint8_t     (*style_parse_tag)(const char *tag);
    const char *(*style_label)(uint8_t style_id);
    const char *(*style_short_tag)(uint8_t style_id);
    int         (*style_apply_safe)(uint8_t style_id);

    int         (*ui_open_text_input)(const char *title, const char *initial, uint8_t max_len,
                                      s1_ui_text_cb_fn on_done, void *ctx);

    /* Core Photo Pipeline Service (CDU JPEG + Still-DAG + RTOS Yield) */
    S1PhotoHandle (*photo_register)(const S1PhotoEffectSpec *spec);
    int           (*photo_unregister)(S1PhotoHandle h);
    int           (*photo_set_active)(S1PhotoHandle h, int active);
    void          (*photo_bump_cfg_gen)(void);
    void          (*photo_get_stats)(S1PhotoStats *out);
    void          (*yield_ms)(uint32_t ms);
    void          (*ui_set_progress)(int active, uint16_t cur, uint16_t total, uint8_t pct,
                                     const char *title, const char *detail);

    /* --- v2.3 Unified uiTSK Scheduler & Lifecycle Deinit (strictly tail-appended) --- */
    int           (*deinit_register)(s1_deinit_cb_fn cb, void *ctx);
    S1SchedId     (*sched_add_timer)(uint32_t period_ms, s1_sched_cb_fn cb, void *ctx);
    int           (*sched_del_timer)(S1SchedId id);
    int           (*sched_post_deferred)(uint32_t delay_ms, s1_sched_cb_fn cb, void *ctx);

    /* --- v2.4 Virtual Key Injection & Live View HUD Overlay (strictly tail-appended) --- */
    int           (*key_set_virtual)(uint16_t key_id, int pressed);
    int           (*key_is_phys_held)(uint16_t key_id);
    int           (*ui_register_lv_hud)(s1_ui_lv_hud_cb_fn cb, void *ctx);

    /* --- v2.5 Remote UI Tree Reflection (strictly tail-appended) --- */
    uint32_t      (*ui_export_tree_json)(char *buf, uint32_t cap);
    int           (*ui_remote_invoke)(uint32_t plugin_idx, const char *path, int32_t val);
    uint32_t      (*ui_remote_text_query)(char *buf, uint32_t cap);
    int           (*ui_remote_text_submit)(int ok, const char *text);
} S1SdkApi;

typedef int (*s1_plugin_init_fn)(const S1SdkApi *api);

_Static_assert(sizeof(S1PluginHeader) == 64u, "S1PluginHeader must be 64 bytes");
_Static_assert(sizeof(S1CoreState) <= S1_CORE_STATE_SIZE, "S1CoreState exceeds 4 KiB region");
_Static_assert(S1_CORE_STATE_VA + S1_CORE_STATE_SIZE <= S1_LOW_TRAMP_POOL_VA, "CoreState overlaps TrampPool");
_Static_assert(S1_LOW_TRAMP_POOL_VA + S1_LOW_TRAMP_POOL_SIZE <= S1_PLUGIN_ARENA_VA, "TrampPool overlaps PluginArena");
_Static_assert(S1_PLUGIN_SLOT_VA(S1_PLUGIN_MAX_SLOTS) <= S1_CAVE_END_VA, "PluginArena exceeds 03_program tail cave");

#endif /* S1_SDK_ABI_H */
