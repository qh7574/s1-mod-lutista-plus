/* In-memory loader fixture. The ARMv7 binary hashes are checked separately
 * against the final card files; here the bootstrap digest callbacks are mocks. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "s1_core_main.c"
#include "ui_stock_plugin.c"

int s1_ui_render_init(void) { return 0; }

static const char list[] = "#UI_STOCK.S1P\r\nUI_STOCK.S1P\r\n";
static uint8_t bounce[512];
static int missing, fail_init, calls;
static struct {
    S1PluginHeader hdr;
    uint8_t data[4];
} file = {
    .hdr = {
        S1_PLUGIN_HDR_MAGIC, 2, 5, S1_PLUGIN_SLOT_VA(6), S1_PLUGIN_SLOT_VA(6) + 1,
        4, 4, 42, 0, {1}  /* image bytes, BSS bytes, CRC, flags, digest */
    },
    .data = {42, 1, 2, 3}
};

static int32_t open_mock(void *handle, const char *path, uint32_t disp, uint32_t mode) {
    assert(disp == S1_VFS_DISP_OPEN_EXISTING && mode == S1_VFS_MODE_READ_ONLY);
    uint32_t *h = handle;
    h[0] = !strcmp(path, "A:\\S1_PLUG.LST");
    h[1] = 0;
    assert(h[0] || !strcmp(path, "A:\\UI_STOCK.S1P"));
    return !h[0] && missing ? -1 : 0;
}

static int32_t read_mock(void *handle, void *buf, uint32_t len) {
    uint32_t *h = handle;
    const void *src = h[0] ? (const void *)list : (const void *)&file;
    uint32_t left = (h[0] ? sizeof(list) - 1 : sizeof(file)) - h[1];
    if (len > left) len = left;
    memcpy(buf, (const uint8_t *)src + h[1], len);
    h[1] += len;
    return len;
}

static int32_t close_mock(void *handle) { (void)handle; return 0; }
static uint32_t crc_mock(const uint8_t *p, uint32_t n) { assert(n == 4); return p[0]; }
static int32_t sha_mock(const void *p, uint32_t n, uint8_t out[32]) {
    assert(n == 4);
    memset(out, 0, 32);
    out[0] = ((const uint8_t *)p)[1];
    return 0;
}
static void sync_mock(uint32_t base, uint32_t n) { assert(base == S1_PLUGIN_SLOT_VA(6) && n == 8); }

static int entry(const S1SdkApi *api) {
    ++calls;
    assert(!plugin_init(api) && ui_active_skin());
    return fail_init ? -9 : 0;
}

int main(void) {
    S1BootstrapEnv env = {
        .magic = S1_DK_ENV_MAGIC, .loaded = 1, .dma_bounce_buf = bounce,
        .dma_bounce_size = sizeof(bounce), .crc32 = crc_mock, .sha256 = sha_mock,
        .icache_sync_smp = sync_mock
    };
    g_boot_env = &env;
    g_sdk_api.abi_major = 2;
    g_sdk_api.abi_minor = 5;
    g_sdk_api.struct_size = sizeof(g_sdk);
    g_sdk.ui_skin_host = ui_skin_host;
    g_sdk.ui_register_skin = ui_register_skin;
    s1_hook_init(0);
    s1_deinit_init();
    s1_kv_init(0);
    assert(!s1_key_init() && !s1_sched_init() && !s1_ui_init());
    FW_VFS_OPEN64 = open_mock;
    FW_VFS_READ64 = read_mock;
    FW_VFS_CLOSE64 = close_mock;
    s_host_entry = entry;

    missing = 1;
    core_load_plugins_from_list('A');
    assert(s_host_state.plugins_failed == 1 && !calls && !ui_active_skin());
    missing = 0;
    file.hdr.bss_size = 65536;
    assert(core_load_one_plugin('A', "UI_STOCK.S1P") == -3);
    file.hdr.bss_size = 4;
    file.data[0] ^= 1;
    assert(core_load_one_plugin('A', "UI_STOCK.S1P") == -5);
    file.data[0] ^= 1;
    file.data[1] ^= 1;
    assert(core_load_one_plugin('A', "UI_STOCK.S1P") == -5);
    file.data[1] ^= 1;
    assert(!calls && !ui_active_skin());
    puts("[PASS] test_missing_size_crc_sha_fallback");

    fail_init = 1;
    assert(core_load_one_plugin('A', "UI_STOCK.S1P") == -6);
    assert(calls == 1 && !s_host_state.slots[6].loaded && !ui_active_skin());
    fail_init = 0;
    core_load_plugins_from_list('A');
    assert(calls == 2 && s_host_state.plugins_loaded == 1 && s_host_state.slots[6].loaded);
    assert(!s_host_state.slots[5].loaded && ui_active_skin());
    assert(core_load_one_plugin('A', "UI_STOCK.S1P") == -7 && calls == 2);
    puts("[PASS] test_real_loader_rollback_reload_busy");
    assert(!hook_dram_sleep_teardown() && !env.loaded && !ui_active_skin());
    puts("[PASS] test_real_loader_dram_sleep");
    return 0;
}
