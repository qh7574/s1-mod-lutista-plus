/* Lutista+ (DC-S1 V2.40) Stage-2 Core Runtime (A:\S1_DK.BIN @ 0x00E00000, ABI 2.3).
 *
 * 100% compatible with the already-flashed Stage-1 bootloader (S1___V24.bin).
 * Wires: s1_hook + s1_kv + s1_key + s1_ui_mgr + s1_ui_render + s1_sched + .S1P slot loader.
 */
#include <stdint.h>
#include "s1_sdk_abi.h"
#include "s1_fw_syms.h"
#include "s1_hook.h"
#include "s1_ui_skin.h"

extern int  s1_ui_init(void);
extern void s1_ui_set_loading_owner(int32_t slot, const char *file_name);
extern int  s1_ui_render_init(void);
extern void s1_photo_shutdown(void);
extern void s1_kv_shutdown(void);

typedef int32_t (*fw_vfs_open64_fn)(void *handle_28b, const char *path, uint32_t disp, uint32_t mode);
typedef int32_t (*fw_vfs_read64_fn)(void *handle_28b, void *buf, uint32_t len);
typedef int32_t (*fw_vfs_write64_fn)(void *handle_28b, const void *buf, uint32_t len);
typedef int32_t (*fw_vfs_close64_fn)(void *handle_28b);

#ifdef S1_HOST_TEST
/* Test adapter supplies ordinary storage and a native C entry, never ARM code. */
static S1CoreState s_host_state;
static uint8_t s_host_slot[S1_PLUGIN_SLOT_SIZE];
static s1_plugin_init_fn s_host_entry;
static fw_vfs_open64_fn FW_VFS_OPEN64;
static fw_vfs_read64_fn FW_VFS_READ64;
static fw_vfs_write64_fn FW_VFS_WRITE64;
static fw_vfs_close64_fn FW_VFS_CLOSE64;
#define CORE_STATE (&s_host_state)
#else
#define CORE_STATE ((volatile S1CoreState *)(uintptr_t)S1_CORE_STATE_VA)
#define FW_VFS_OPEN64  ((fw_vfs_open64_fn)(uintptr_t)(S1_FW_VFS_OPEN64 | 1u))
#define FW_VFS_READ64  ((fw_vfs_read64_fn)(uintptr_t)(S1_FW_VFS_READ64 | 1u))
#define FW_VFS_WRITE64 ((fw_vfs_write64_fn)(uintptr_t)(S1_FW_VFS_WRITE64 | 1u))
#define FW_VFS_CLOSE64 ((fw_vfs_close64_fn)(uintptr_t)(S1_FW_VFS_CLOSE64 | 1u))
#endif

static S1UiSkinSdk g_sdk;
#define g_sdk_api (g_sdk.base)
static int core_reserve_pose_ink(int enable) {
    return s1_ui_reserve_lv_pose_v3(enable, s1_heap_alloc, s1_heap_free);
}
static volatile S1BootstrapEnv *g_boot_env = 0;
static uint8_t s_list_buf[512];

typedef uint32_t (*s1_get_core_id_fn)(void);
static S1HookId          s_hk_dram_sleep   = S1_HOOK_INVALID_ID;
static s1_get_core_id_fn s_next_dram_sleep = 0;
static volatile uint32_t s_shutting_down   = 0u;

/* Universal dram_sleep / power-off pre-teardown hook @ 0x00384BC4 (%4 == 0 BL 0x0038730C).
 * On DC-S1, normal power-switch OFF/ON enters LPDDR4 self-refresh (dram_sleep), keeping
 * 0x00130000..0x00F50000 resident while crt0 wipes stock .bss, ThreadX TCBs, DRAM pools,
 * and reloads 05_postboot1 / 07_postboot3. Restoring ALL hooks & clearing env->loaded here
 * guarantees every warm wake reloads S1_DK.BIN + .S1P cleanly (and works pure stock if card
 * was removed!), eliminating stale TCB/heap pointers without ever needing a battery pull! */
static uint32_t hook_dram_sleep_teardown(void) {
    s1_get_core_id_fn next = s_next_dram_sleep;
    if (__sync_lock_test_and_set(&s_shutting_down, 1u) == 0u) {
        s1_deinit_run_all(S1_DEINIT_POWER_OFF);
        s1_avio_shutdown();
        s1_sched_shutdown();
        s1_photo_shutdown();
        s1_kv_shutdown();
        s1_hook_remove_all();
        if (g_boot_env && g_boot_env->magic == S1_DK_ENV_MAGIC) {
            g_boot_env->loaded          = 0u;
            g_boot_env->probe_attempts  = 0u;
            g_boot_env->load_err        = S1_LOAD_OK;
            g_boot_env->last_probe_tick = 0u;
            if (g_boot_env->dcache_clean)
                g_boot_env->dcache_clean(S1_BOOT_ENV_VA, (uint32_t)sizeof(S1BootstrapEnv));
        }
        volatile S1CoreState *cs = CORE_STATE;
        cs->magic = 0u;
        if (g_boot_env && g_boot_env->dcache_clean)
            g_boot_env->dcache_clean(S1_CORE_STATE_VA, (uint32_t)sizeof(S1CoreState));
    }
    return next ? next() : 0u;
}

static void core_copy_bytes(uint8_t *dst, const uint8_t *src, uint32_t n) {
    for (uint32_t i = 0u; i < n; ++i) dst[i] = src[i];
}
static void core_zero_bytes(uint8_t *dst, uint32_t n) {
    for (uint32_t i = 0u; i < n; ++i) dst[i] = 0u;
}
static int core_mem_eq32(const uint8_t a[32], const uint8_t b[32]) {
    uint32_t diff = 0u;
    for (uint32_t i = 0u; i < 32u; ++i) diff |= (uint32_t)(a[i] ^ b[i]);
    return diff == 0u;
}

static void core_log_str(const char *msg) {
    if (!msg) return;
    volatile S1CoreState *cs = CORE_STATE;
    uint32_t h = cs->log_head;
    while (*msg) { cs->log_buf[h % S1_LOG_BUF_SIZE] = *msg++; h++; }
    cs->log_buf[h % S1_LOG_BUF_SIZE] = '\n';
    h++;
    cs->log_head = h;
    if (g_boot_env && g_boot_env->dcache_clean)
        g_boot_env->dcache_clean(S1_CORE_STATE_VA, (uint32_t)sizeof(S1CoreState));
}

static int32_t core_read_dma(void *handle_28b, uint8_t *io, uint32_t len) {
    if (g_boot_env && g_boot_env->dcache_clean_inv)
        g_boot_env->dcache_clean_inv((uint32_t)(uintptr_t)io, len);
    int32_t n = FW_VFS_READ64(handle_28b, io, len);
    if (g_boot_env && g_boot_env->dcache_clean_inv)
        g_boot_env->dcache_clean_inv((uint32_t)(uintptr_t)io, len);
    return n;
}

static void core_build_path(char *dst, uint32_t cap, char drive_letter,
                            const char *subdir, const char *rel_name) {
    uint32_t pos = 0u;
    if (cap < 4u) {
        if (cap) dst[0] = '\0';
        return;
    }
    dst[pos++] = drive_letter;
    dst[pos++] = ':';
    dst[pos++] = '\\';
    if (subdir) {
        for (uint32_t i = 0u; subdir[i] && pos + 2u < cap; ++i)
            dst[pos++] = subdir[i];
        if (pos + 1u < cap) dst[pos++] = '\\';
    }
    if (rel_name) {
        for (uint32_t i = 0u; rel_name[i] && pos + 1u < cap; ++i)
            dst[pos++] = rel_name[i];
    }
    dst[pos] = '\0';
}

static const char *core_basename(const char *path) {
    const char *base = path;
    for (const char *p = path; p && *p; ++p) {
        if (*p == '\\' || *p == '/' || *p == ':')
            base = p + 1;
    }
    return base;
}

static int core_load_one_plugin(char drive_letter, const char *rel_name) {
    volatile S1CoreState *cs = CORE_STATE;
    const char *owner_name = core_basename(rel_name);
    int has_sep = (owner_name != rel_name) ? 1 : 0;

    char full_path[48];
    uint32_t handle[8];
    int opened = 0;
    if (!has_sep) {
        /* Prefer new LUTISTA\ path first; fall back to legacy card root */
        core_build_path(full_path, sizeof(full_path), drive_letter, "LUTISTA", rel_name);
        if (FW_VFS_OPEN64(handle, full_path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) == 0)
            opened = 1;
    }
    if (!opened) {
        core_build_path(full_path, sizeof(full_path), drive_letter, 0, rel_name);
        if (FW_VFS_OPEN64(handle, full_path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0) {
            core_log_str("PLUG_OPEN_FAIL");
            return -1;
        }
    }

    uint8_t *io = (uint8_t *)g_boot_env->dma_bounce_buf;
    uint32_t io_sz = g_boot_env->dma_bounce_size;
    int32_t got = core_read_dma(handle, io, (uint32_t)sizeof(S1PluginHeader));
    if (got != (int32_t)sizeof(S1PluginHeader)) {
        FW_VFS_CLOSE64(handle);
        core_log_str("PLUG_HDR_IO");
        return -2;
    }

    S1PluginHeader hdr;
    core_copy_bytes((uint8_t *)&hdr, io, (uint32_t)sizeof(S1PluginHeader));

    uint32_t arena_end = S1_PLUGIN_ARENA_VA + (S1_PLUGIN_MAX_SLOTS * S1_PLUGIN_SLOT_SIZE);
    if (hdr.magic != S1_PLUGIN_HDR_MAGIC ||
        hdr.abi_major != S1_SDK_ABI_MAJOR ||
        hdr.load_addr < S1_PLUGIN_ARENA_VA ||
        hdr.load_addr >= arena_end ||
        ((hdr.load_addr - S1_PLUGIN_ARENA_VA) % S1_PLUGIN_SLOT_SIZE) != 0u ||
        hdr.payload_size == 0u ||
        hdr.payload_size > S1_PLUGIN_SLOT_SIZE ||
        hdr.bss_size > S1_PLUGIN_SLOT_SIZE - hdr.payload_size ||
        hdr.entry_addr < hdr.load_addr ||
        hdr.entry_addr >= hdr.load_addr + hdr.payload_size ||
        !(hdr.entry_addr & 1u)) {
        FW_VFS_CLOSE64(handle);
        core_log_str("PLUG_BAD_HDR");
        return -3;
    }

    uint8_t slot = (uint8_t)((hdr.load_addr - S1_PLUGIN_ARENA_VA) / S1_PLUGIN_SLOT_SIZE);
    uint32_t slot_va = hdr.load_addr;
    volatile S1PluginSlotInfo *info = &cs->slots[slot];
    if (info->loaded) {
        FW_VFS_CLOSE64(handle);
        core_log_str("PLUG_SLOT_BUSY");
        return -7;
    }

    for (uint32_t i = 0u; i < sizeof(info->name); ++i) info->name[i] = '\0';
    for (uint32_t i = 0u; i < sizeof(info->name) - 1u && owner_name[i]; ++i) info->name[i] = owner_name[i];
    info->slot = slot;

#ifdef S1_HOST_TEST
    uint8_t *dst = s_host_slot;
#else
    uint8_t *dst = (uint8_t *)(uintptr_t)slot_va;
#endif
    uint32_t rem = hdr.payload_size;
    uint32_t off = 0u;
    while (rem > 0u) {
        uint32_t chunk = (rem > io_sz) ? io_sz : rem;
        int32_t n = core_read_dma(handle, io, chunk);
        if (n <= 0 || (uint32_t)n > chunk) break;
        core_copy_bytes(dst + off, io, (uint32_t)n);
        off += (uint32_t)n;
        rem -= (uint32_t)n;
    }
    FW_VFS_CLOSE64(handle);

    if (off != hdr.payload_size) {
        core_log_str("PLUG_READ_IO");
        return -4;
    }

    uint32_t crc = g_boot_env->crc32(dst, hdr.payload_size);
    uint8_t sha[32];
    if (crc != hdr.crc32 || !g_boot_env->sha256 ||
        g_boot_env->sha256(dst, hdr.payload_size, sha) != 0 ||
        !core_mem_eq32(sha, hdr.sha256)) {
        core_log_str("PLUG_BAD_HASH");
        return -5;
    }

    core_zero_bytes(dst + hdr.payload_size, hdr.bss_size);
    g_boot_env->icache_sync_smp(slot_va, hdr.payload_size + hdr.bss_size);

    uint32_t before_hooks = s1_hook_active_count();
    s1_hook_set_loading_owner((int32_t)slot);
    s1_kv_set_loading_owner(owner_name);
    s1_key_set_loading_owner((int32_t)slot);
    s1_ui_set_loading_owner((int32_t)slot, owner_name);
    s1_photo_set_loading_owner((int32_t)slot);
    s1_sched_set_loading_owner((int32_t)slot);
    s1_deinit_set_loading_owner((int32_t)slot);
    s1_avio_set_loading_owner((int32_t)slot);

#ifdef S1_HOST_TEST
    s1_plugin_init_fn entry = s_host_entry;
#else
    s1_plugin_init_fn entry = (s1_plugin_init_fn)(uintptr_t)hdr.entry_addr;
#endif
    ui_skin_set_image_size(off); /* Bytes copied into the slot, excluding .bss. */
    int rc = entry(&g_sdk_api);
    ui_skin_set_image_size(0u);

    s1_hook_set_loading_owner(-1);
    s1_kv_set_loading_owner(0);
    s1_key_set_loading_owner(-1);
    s1_ui_set_loading_owner(-1, 0);
    s1_photo_set_loading_owner(-1);
    s1_sched_set_loading_owner(-1);
    s1_deinit_set_loading_owner(-1);
    s1_avio_set_loading_owner(-1);

    if (rc != 0) {
        s1_deinit_run_owner((int32_t)slot, S1_DEINIT_ROLLBACK);
        s1_avio_remove_owner((int32_t)slot);
        s1_sched_remove_owner((int32_t)slot);
        (void)s1_hook_remove_owner((int32_t)slot);
        (void)s1_key_remove_owner((int32_t)slot);
        s1_photo_remove_owner((int32_t)slot);
        info->init_rc = (uint8_t)(rc & 0xFF);
        core_log_str("PLUG_INIT_FAIL");
        return -6;
    }

    uint32_t after_hooks = s1_hook_active_count();
    info->loaded          = 1u;
    info->init_rc         = 0u;
    info->load_addr       = slot_va;
    info->payload_size    = hdr.payload_size;
    info->crc32           = crc;
    info->hooks_installed = (after_hooks >= before_hooks) ? (after_hooks - before_hooks) : 0u;
    core_log_str(owner_name);
    return 0;
}

static void core_load_plugins_from_list(char drive_letter) {
    volatile S1CoreState *cs = CORE_STATE;
    char list_path[32];
    uint32_t handle[8];

    /* Prefer new LUTISTA\S1_PLUG.LST first; fall back to legacy root S1_PLUG.LST */
    core_build_path(list_path, sizeof(list_path), drive_letter, "LUTISTA", "S1_PLUG.LST");
    if (FW_VFS_OPEN64(handle, list_path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0) {
        core_build_path(list_path, sizeof(list_path), drive_letter, 0, "S1_PLUG.LST");
        if (FW_VFS_OPEN64(handle, list_path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY) != 0) {
            core_log_str("NO_PLUG_LST");
            return;
        }
    }

    uint8_t *io = (uint8_t *)g_boot_env->dma_bounce_buf;
    int32_t n = core_read_dma(handle, io, (uint32_t)(sizeof(s_list_buf) - 1u));
    FW_VFS_CLOSE64(handle);
    if (n <= 0 || (uint32_t)n >= sizeof(s_list_buf)) return;

    core_copy_bytes(s_list_buf, io, (uint32_t)n);
    s_list_buf[n] = '\0';

    uint32_t entries = 0u;
    uint32_t i = 0u;
    while (i < (uint32_t)n && entries < S1_PLUGIN_MAX_SLOTS) {
        while (i < (uint32_t)n && (s_list_buf[i] == ' ' || s_list_buf[i] == '\t' ||
                                   s_list_buf[i] == '\r' || s_list_buf[i] == '\n')) i++;
        if (i >= (uint32_t)n) break;
        if (s_list_buf[i] == '#') {
            while (i < (uint32_t)n && s_list_buf[i] != '\n') i++;
            continue;
        }
        char entry_name[32];
        uint32_t elen = 0u;
        while (i < (uint32_t)n && s_list_buf[i] != '\r' && s_list_buf[i] != '\n' &&
               s_list_buf[i] != '#' && elen < sizeof(entry_name) - 1u) {
            char c = (char)s_list_buf[i++];
            if (c != ' ' && c != '\t') entry_name[elen++] = c;
        }
        while (i < (uint32_t)n && s_list_buf[i] != '\n') i++;
        entry_name[elen] = '\0';
        if (elen == 0u) continue;

        entries++;
        if (core_load_one_plugin(drive_letter, entry_name) == 0) cs->plugins_loaded++;
        else cs->plugins_failed++;
    }
}

__attribute__((section(".text.s1_core_main")))
int s1_core_main(volatile S1BootstrapEnv *env) {
    if (!env || env->magic != S1_DK_ENV_MAGIC) return -1;
    g_boot_env = env;

    volatile S1CoreState *cs = CORE_STATE;
    volatile uint8_t *cp = (volatile uint8_t *)cs;
    for (uint32_t i = 0u; i < sizeof(S1CoreState); ++i) cp[i] = 0u;
    cs->abi_major   = S1_SDK_ABI_MAJOR;
    cs->abi_minor   = S1_SDK_ABI_MINOR;
    cs->struct_size = (uint32_t)sizeof(S1CoreState);

    s1_hook_init(env);
    s1_deinit_init();
    (void)s1_sched_init();
    s1_heap_init();
    s1_kv_init(env->drive_idx);
    (void)s1_key_init();
    (void)s1_ui_init();
    (void)s1_ui_render_init();
    (void)s1_photo_init();
    (void)s1_avio_init();
    s1_style_init();

    /* Populate v2.0 + v2.1 SDK API table */
    g_sdk_api.abi_major            = S1_SDK_ABI_MAJOR;
    g_sdk_api.abi_minor            = S1_SDK_ABI_MINOR;
    g_sdk_api.struct_size          = (uint32_t)sizeof(g_sdk);
    g_sdk_api.boot_env             = env;
    g_sdk_api.core_state           = cs;
    g_sdk_api.hook_bl              = s1_hook_bl;
    g_sdk_api.hook_inline          = s1_hook_inline;
    g_sdk_api.hook_remove          = s1_hook_remove;
    g_sdk_api.hook_active_count    = s1_hook_active_count;
    g_sdk_api.hook_site_count      = s1_hook_site_count;
    g_sdk_api.dcache_clean         = env->dcache_clean;
    g_sdk_api.dcache_clean_inv     = env->dcache_clean_inv;
    g_sdk_api.icache_sync_smp      = env->icache_sync_smp;
    g_sdk_api.crc32                = env->crc32;
    g_sdk_api.sha256               = env->sha256;
    g_sdk_api.vfs_open64           = FW_VFS_OPEN64;
    g_sdk_api.vfs_read64           = FW_VFS_READ64;
    g_sdk_api.vfs_close64          = FW_VFS_CLOSE64;
    g_sdk_api.log_str              = core_log_str;

    g_sdk_api.vfs_write64          = FW_VFS_WRITE64;
    g_sdk_api.kv_open_self         = s1_kv_open_self;
    g_sdk_api.kv_mod_name          = s1_kv_mod_name;
    g_sdk_api.kv_get_i32           = s1_kv_get_i32;
    g_sdk_api.kv_set_i32           = s1_kv_set_i32;
    g_sdk_api.kv_get_u32           = s1_kv_get_u32;
    g_sdk_api.kv_set_u32           = s1_kv_set_u32;
    g_sdk_api.kv_get_str           = s1_kv_get_str;
    g_sdk_api.kv_set_str           = s1_kv_set_str;
    g_sdk_api.kv_get_blob          = s1_kv_get_blob;
    g_sdk_api.kv_set_blob          = s1_kv_set_blob;
    g_sdk_api.kv_del               = s1_kv_del;
    g_sdk_api.kv_flush             = s1_kv_flush;
    g_sdk_api.key_register         = s1_key_register;
    g_sdk_api.key_unregister       = s1_key_unregister;
    g_sdk_api.key_get_screen_state = s1_key_get_screen_state;
    g_sdk_api.ui_register_plugin   = s1_ui_register_plugin;
    g_sdk_api.ui_show_toast        = s1_ui_show_toast;
    g_sdk_api.ui_invalidate        = s1_ui_invalidate;

    /* v2.2 Lutista+ LUT & Photo Pipeline extensions */
    g_sdk_api.fs_dir_list          = s1_fs_dir_list;
    g_sdk_api.fs_mkdir             = s1_fs_mkdir;
    g_sdk_api.fs_file_exists       = s1_fs_file_exists;
    g_sdk_api.fs_dir_exists        = s1_fs_dir_exists;
    g_sdk_api.fs_unlink            = s1_fs_unlink;
    g_sdk_api.vfs_seek64           = s1_fs_vfs_seek64;
    g_sdk_api.vfs_size64           = s1_fs_vfs_size64;
    g_sdk_api.heap_alloc           = s1_heap_alloc;
    g_sdk_api.heap_free            = s1_heap_free;
    g_sdk_api.heap_get_stats       = s1_heap_get_stats;
    g_sdk_api.style_get_fw_raw     = s1_style_get_fw_raw;
    g_sdk_api.style_from_fw_raw    = s1_style_from_fw_raw;
    g_sdk_api.style_to_fw_raw      = s1_style_to_fw_raw;
    g_sdk_api.style_parse_tag      = s1_style_parse_tag;
    g_sdk_api.style_label          = s1_style_label;
    g_sdk_api.style_short_tag      = s1_style_short_tag;
    g_sdk_api.style_apply_safe     = s1_style_apply_safe;
    g_sdk_api.ui_open_text_input   = s1_ui_open_text_input;
    g_sdk_api.photo_register       = s1_photo_register;
    g_sdk_api.photo_unregister     = s1_photo_unregister;
    g_sdk_api.photo_set_active     = s1_photo_set_active;
    g_sdk_api.photo_bump_cfg_gen   = s1_photo_bump_cfg_gen;
    g_sdk_api.photo_get_stats      = s1_photo_get_stats;
    g_sdk_api.yield_ms             = s1_photo_yield_ms;
    g_sdk_api.ui_set_progress      = s1_ui_set_progress;

    /* v2.3 Unified uiTSK Scheduler & Lifecycle Deinit extensions */
    g_sdk_api.deinit_register      = s1_deinit_register;
    g_sdk_api.sched_add_timer      = s1_sched_add_timer;
    g_sdk_api.sched_del_timer      = s1_sched_del_timer;
    g_sdk_api.sched_post_deferred  = s1_sched_post_deferred;

    /* v2.4 Virtual Key Injection & Live View HUD Overlay extensions */
    g_sdk_api.key_set_virtual      = s1_key_set_virtual;
    g_sdk_api.key_is_phys_held     = s1_key_is_phys_held;
    g_sdk_api.ui_register_lv_hud   = s1_ui_register_lv_hud;

    /* v2.5 Remote UI Tree Reflection extensions */
    g_sdk_api.ui_export_tree_json   = s1_ui_export_tree_json;
    g_sdk_api.ui_remote_invoke      = s1_ui_remote_invoke;
    g_sdk_api.ui_remote_text_query  = s1_ui_remote_text_query;
    g_sdk_api.ui_remote_text_submit = s1_ui_remote_text_submit;

    g_sdk.ui_skin_host              = ui_skin_host;
    g_sdk.ui_register_skin          = ui_register_skin;
    g_sdk.ui_set_lv_guides          = s1_ui_set_lv_guides;
    g_sdk.ui_set_lv_monitor_bar     = s1_ui_set_lv_monitor_bar;
    g_sdk.avio_register             = s1_avio_register;
    g_sdk.avio_unregister           = s1_avio_unregister;
    g_sdk.avio_set_layer            = s1_avio_set_layer;
    g_sdk.avio_get_lower_table      = s1_avio_get_lower_table;
    g_sdk.ui_set_lv_pose             = s1_ui_set_lv_pose;
    g_sdk.ui_set_lv_pose_v2          = s1_ui_set_lv_pose_v2;
    g_sdk.ui_reserve_lv_pose_v3      = core_reserve_pose_ink;
    g_sdk.ui_set_lv_pose_v3          = s1_ui_set_lv_pose_v3;

    core_log_str("LUTISTA_CORE_2_5");

    char drv = (env->drive_idx == 1u) ? 'B' : ((env->drive_idx == 2u) ? 'C' : 'A');
    core_load_plugins_from_list(drv);

    /* Arm Core-owned dram_sleep power-off teardown hook so power-switch OFF/ON warm wake
     * always starts from pure stock .text + fresh Stage-2/plugin reload (no battery pull!). */
    s_shutting_down = 0u;
    s1_hook_set_loading_owner(-1);
    (void)s1_hook_bl(S1_SITE_DRAM_SLEEP_PRE, (void *)hook_dram_sleep_teardown,
                     &s_hk_dram_sleep, (void **)&s_next_dram_sleep);

    cs->active_hooks = s1_hook_active_count();
    cs->active_sites = s1_hook_site_count();
#ifndef S1_HOST_TEST
    __asm__ volatile("dmb sy" ::: "memory");
#endif
    cs->magic = S1_CORE_STATE_MAGIC;

    env->stage2_proof_magic = S1_STAGE2_PROOF_MAGIC;
    env->stage2_runs++;

    if (env->dcache_clean) {
        env->dcache_clean(S1_CORE_STATE_VA, (uint32_t)sizeof(S1CoreState));
        env->dcache_clean(S1_BOOT_ENV_VA, (uint32_t)sizeof(S1BootstrapEnv));
    }
    return 0;
}
