/* Only placement, ink and float settings persist. Template selection and
 * pack loading are session-only; the core copies the selected geometry. */
#ifndef TOOLS_PORTRAIT_H
#define TOOLS_PORTRAIT_H

#include "tools_portrait_shapes.h"
#include "tools_portrait_pack.h"
#include "s1_heap_abi.h"

#define POSE_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define FIT_ASSERT(a) \
    _Static_assert(POSE_LEN(a) <= S1_LV_POSE_MAX_POINTS && POSE_LEN(a##_v2) <= S1_LV_POSE_V2_MAX_POINTS, \
                   #a " exceeds path budget")
FIT_ASSERT(k_pose_stand);
FIT_ASSERT(k_pose_hair);
FIT_ASSERT(k_pose_folded);
FIT_ASSERT(k_pose_seated);
FIT_ASSERT(k_pose_stretch);
#undef FIT_ASSERT

static const struct {
    const int8_t (*xy)[2];
    const int16_t (*xy_v2)[2];
    uint8_t count, count_v2, detail_at;
} k_pose_shapes[] = {
    {0, 0, 0, 0, 0},
#define SHAPE(a, split) {a, a##_v2, POSE_LEN(a), POSE_LEN(a##_v2), split}
    SHAPE(k_pose_stand, POSE_STAND_DETAIL_AT),
    SHAPE(k_pose_hair, POSE_HAIR_DETAIL_AT),
    SHAPE(k_pose_folded, POSE_FOLDED_DETAIL_AT),
    SHAPE(k_pose_seated, POSE_SEATED_DETAIL_AT),
    SHAPE(k_pose_stretch, POSE_STRETCH_DETAIL_AT),
#undef SHAPE
};
static const char *const k_pose_opts[] = {
    "关闭|Off", "自然站姿|Standing", "举手扶发|Hand in Hair",
    "半身抱臂|Folded Arms", "侧身坐姿|Seated", "侧坐伸展|Seated Reach",
};
_Static_assert(POSE_LEN(k_pose_shapes) == POSE_LEN(k_pose_opts), "pose options mismatch");
static const char *const k_pose_turn_opts[] = {
    "横拍·直立|Upright", "竖拍·左转|Left 90", "竖拍·右转|Right 90",
};

static int32_t s_pose_template, s_pose_custom, s_pose_float_template, s_pose_mirror, s_pose_x, s_pose_y;
static int32_t s_pose_size = 84, s_pose_turn, s_pose_float;
static int s_pose_ready;
static char s_pose_title[POSE_PACK_TITLE]; /* Copy the selected name, never a pack pointer. */

enum {
    POSE_CARD_IDLE = 0, POSE_CARD_MISSING = -2, POSE_CARD_IO = -3,
    POSE_CARD_INVALID = -4, POSE_CARD_VERSION = -5, POSE_CARD_BUSY = -6, POSE_CARD_STOPPED = -7,
    POSE_CARD_NO_MEM = -8, POSE_CARD_REMOVED = -9, POSE_CARD_PICKER = -10,
};
enum { POSE_REQUEST_NONE, POSE_REQUEST_QUEUED, POSE_REQUEST_READING };
/* One active pack and at most one candidate. All borrows stay inside the
 * lock; Core copies just the selected pose and never borrows the card bytes. */
typedef struct {
    uint32_t count, version;
    uint8_t bytes[] __attribute__((aligned(S1_HEAP_MIN_ALIGN)));
} PoseCardPack;

static int32_t s_pose_card;
static PoseCardPack *s_pose_pack;
static uint32_t s_pose_pack_lock;
static uint32_t s_pose_request_id, s_pose_request_menu;
static uint8_t s_pose_pending;

static void tools_sync_pose_float_visibility(void);

static uint32_t pose_card_lock(void) {
    for (;;) {
        uint32_t cpsr = 0;
#ifndef S1_HOST_TEST
        __asm__ volatile("mrs %0, cpsr\n\tcpsid i" : "=r"(cpsr) :: "memory");
#endif
        if (!__sync_lock_test_and_set(&s_pose_pack_lock, 1u)) return cpsr;
#ifndef S1_HOST_TEST
        __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
#endif
    }
}

static void pose_card_unlock(uint32_t cpsr) {
    __sync_lock_release(&s_pose_pack_lock);
#ifndef S1_HOST_TEST
    __asm__ volatile("msr cpsr_c, %0" :: "r"(cpsr) : "memory");
#else
    (void)cpsr;
#endif
}

static unsigned pose_custom_count(void) {
    uint32_t cpsr = pose_card_lock();
    unsigned count = s_pose_pack ? s_pose_pack->count : 0u;
    pose_card_unlock(cpsr);
    return count;
}

static const uint8_t *pose_custom_record(const PoseCardPack *pack, unsigned i) {
    if (!pack || !i || i > pack->count) return 0;
    return pack->bytes + POSE_PACK_HEADER + (i - 1u) * pose_pack_record_bytes(pack->version);
}

static int pose_sdk_has_v2(const S1SdkApi *api) {
    return S1_SKIN_SDK_HAS(api, ui_set_lv_pose_v2) && ((const S1UiSkinSdk *)api)->ui_set_lv_pose_v2;
}

static int pose_sdk_has_v3(const S1SdkApi *api) {
    const S1UiSkinSdk *sdk = (const S1UiSkinSdk *)api;
    return S1_SKIN_SDK_HAS(api, ui_set_lv_pose_v3) && sdk->ui_set_lv_pose_v3 && sdk->ui_reserve_lv_pose_v3;
}

/* Called under the pose lock: bounded geometry copy, no allocation or VFS.
 * A rejected application has not changed the Core's active geometry. */
static int pose_apply(const PoseCardPack *pack, unsigned id, unsigned builtin) {
    const S1UiSkinSdk *sdk = (const S1UiSkinSdk *)s_tools_api;
    const uint8_t *custom = pose_custom_record(pack, id);
    if (!builtin && !custom) return sdk->ui_set_lv_pose(0, 0);
    S1UiLvPoseV2 pose = {
        .base = {
            .x = (int8_t)s_pose_x, .y = (int8_t)s_pose_y,
            .quarter_turn = (int8_t)(s_pose_turn == 1 ? -1 : s_pose_turn == 2 ? 1 : 0),
            .mirror = (uint8_t)s_pose_mirror, .scale = (uint8_t)s_pose_size,
            .count = custom ? 0u : k_pose_shapes[builtin].count,
        },
    };
    int has_v2 = pose_sdk_has_v2(s_tools_api);
    if (custom && pack->version == 3u) {
        S1UiLvPoseV3 ink = {
            .base = pose.base,
            .count = (uint16_t)pose_pack_count(custom, 3u),
            .detail_at = (uint16_t)pose_pack_detail(custom, 3u),
        };
        return sdk->ui_set_lv_pose_v3(&ink, custom + POSE_PACK_POINTS);
    } else if (custom && pack->version == 2u) {
        pose.base.count = custom[POSE_PACK_TITLE];
        pose.detail_at = custom[POSE_PACK_TITLE + 1u];
        return sdk->ui_set_lv_pose_v2(&pose, custom + POSE_PACK_POINTS);
    } else if (!custom && has_v2) {
        pose.base.count = k_pose_shapes[builtin].count_v2;
        pose.detail_at = k_pose_shapes[builtin].detail_at;
        return sdk->ui_set_lv_pose_v2(&pose, k_pose_shapes[builtin].xy_v2);
    } else {
        const int8_t (*xy)[2] = custom ? (const int8_t (*)[2])(custom + POSE_PACK_POINTS) :
                                       k_pose_shapes[builtin].xy;
        if (custom) pose.base.count = custom[POSE_PACK_TITLE];
        return sdk->ui_set_lv_pose(&pose.base, xy);
    }
}

static void pose_push(void) {
    uint32_t cpsr = pose_card_lock();
    int rc = s_pose_ready ? pose_apply(s_pose_pack, (unsigned)s_pose_custom, (unsigned)s_pose_template) : 0;
    pose_card_unlock(cpsr);
    if (rc < 0 && s_tools_api->ui_show_toast)
        s_tools_api->ui_show_toast("模板未切换，请重试|Pose Not Applied; Retry", S1_UI_TOAST_WARN);
}

static void pose_sync_selection(void) {
    s_pose_float_template = s_pose_custom ? (int32_t)POSE_LEN(k_pose_opts) + s_pose_custom - 1 : s_pose_template;
    tools_sync_pose_float_visibility();
}

static void pose_selection_changed(void) {
    pose_sync_selection();
    pose_push();
}

static void on_pose_template(int32_t unused) {
    (void)unused;
    s_pose_custom = 0;
    pose_selection_changed();
}

static void on_pose_custom(int32_t id) {
    uint32_t cpsr = pose_card_lock();
    const uint8_t *record = pose_custom_record(s_pose_pack, (unsigned)id);
    if (record) {
        gd_app(s_pose_title, 0, sizeof(s_pose_title), (const char *)record);
        s_pose_template = 0;
    }
    s_pose_custom = record ? id : 0;
    pose_card_unlock(cpsr);
    pose_selection_changed();
}

static void on_pose_float_template(int32_t id) {
    if (id >= (int32_t)POSE_LEN(k_pose_opts)) {
        on_pose_custom(id - (int32_t)POSE_LEN(k_pose_opts) + 1);
    } else {
        s_pose_template = id;
        on_pose_template(id);
    }
}

static void on_pose_adjust(int32_t unused) {
    (void)unused;
    if (s_pose_template || s_pose_custom) pose_push();
}

static void on_pose_float(int32_t unused) {
    (void)unused;
    tools_sync_pose_float_visibility();
}

static int pose_center(void *unused) {
    (void)unused;
    s_pose_x = s_pose_y = 0;
    s_pose_size = 84;
    on_pose_adjust(0);
    return 0;
}

static void pose_summary(char *buf, uint32_t cap) {
    uint32_t cpsr = pose_card_lock();
    const uint8_t *custom = pose_custom_record(s_pose_pack, (unsigned)s_pose_custom);
    (void)gd_app(buf, 0, cap, custom ? (const char *)custom : k_pose_opts[s_pose_template]);
    pose_card_unlock(cpsr);
}

static void pose_reset_session(void) {
    s_pose_ready = 0;
    s_pose_template = s_pose_mirror = s_pose_x = s_pose_y = s_pose_turn = s_pose_float = 0;
    s_pose_custom = s_pose_float_template = 0;
    s_pose_size = 84;
    s_pose_card = POSE_CARD_IDLE;
    s_pose_pending = POSE_REQUEST_NONE;
}

static void pose_deinit(void) {
    uint32_t cpsr = pose_card_lock();
    s_pose_card = POSE_CARD_STOPPED;
    s_pose_pending = POSE_REQUEST_NONE;
    PoseCardPack *pack = s_pose_pack;
    s_pose_pack = 0;
    int ready = s_pose_ready;
    s_pose_ready = 0;
    s_pose_template = s_pose_custom = s_pose_float_template = 0;
    pose_card_unlock(cpsr);
    if (ready) {
        const S1UiSkinSdk *sdk = (const S1UiSkinSdk *)s_tools_api;
        if (pose_sdk_has_v3(s_tools_api)) (void)sdk->ui_reserve_lv_pose_v3(0);
        (void)sdk->ui_set_lv_pose(0, 0);
    }
    if (pack) s_tools_api->heap_free(pack);
}

static uint16_t pose_card_options(void *unused) {
    (void)unused;
    return (uint16_t)(1u + pose_custom_count());
}

static void pose_card_label(uint16_t i, char *buf, uint32_t cap, void *unused) {
    (void)unused;
    uint32_t cpsr = pose_card_lock();
    const uint8_t *custom = pose_custom_record(s_pose_pack, i);
    (void)gd_app(buf, 0, cap, custom ? (const char *)custom : "关闭自定义|Custom Off");
    pose_card_unlock(cpsr);
}

static uint16_t pose_float_options(void *unused) {
    (void)unused;
    return (uint16_t)(POSE_LEN(k_pose_opts) + pose_custom_count());
}

static void pose_float_label(uint16_t i, char *buf, uint32_t cap, void *unused) {
    if (i < POSE_LEN(k_pose_opts)) (void)gd_app(buf, 0, cap, k_pose_opts[i]);
    else pose_card_label((uint16_t)(i - POSE_LEN(k_pose_opts) + 1u), buf, cap, unused);
}

static void pose_card_summary(char *buf, uint32_t cap) {
    uint32_t cpsr = pose_card_lock();
    const PoseCardPack *pack = s_pose_pack;
    const uint8_t *custom = pose_custom_record(pack, (unsigned)s_pose_custom);
    (void)gd_app(buf, 0, cap, custom ? (const char *)custom :
        (pack ? "已载入|Loaded" : "未载入|Not Loaded"));
    pose_card_unlock(cpsr);
}

static void pose_card_status(char *buf, uint32_t cap) {
    uint32_t cpsr = pose_card_lock();
    int32_t status = s_pose_card;
    unsigned version = s_pose_pack ? s_pose_pack->version : 0u;
    int pending = s_pose_pending != POSE_REQUEST_NONE;
    pose_card_unlock(cpsr);
    const char *text;
    if (pending) text = version ? "等待重新载入|Reload Queued" : "等待载入|Load Queued";
    else switch (status) {
        case POSE_CARD_MISSING: text = "未找到 POSE.S1G|POSE.S1G Not Found"; break;
        case POSE_CARD_IO:      text = "无法读取模板文件|Cannot Read Pose File"; break;
        case POSE_CARD_INVALID: text = "模板文件损坏|Invalid Pose File"; break;
        case POSE_CARD_VERSION: text = "模板版本不支持|Unsupported Pose Version"; break;
        case POSE_CARD_BUSY:    text = "系统忙，请重试|Busy; Retry"; break;
        case POSE_CARD_NO_MEM:  text = "模板空间不足|Not Enough Pose Memory"; break;
        case POSE_CARD_REMOVED: text = "原模板不在，已停用|Pose Missing; Guide Off"; break;
        case POSE_CARD_PICKER:  text = "请关闭选择列表后重试|Close Picker; Retry"; break;
        default: text = !version ? "尚未载入|Not Loaded" :
                   version == 3u ? "已载入 v3|v3 Loaded" : "已载入|Loaded"; break;
    }
    if (!pending && version && status < 0 && status != POSE_CARD_REMOVED && status != POSE_CARD_PICKER)
        text = "重载失败，保留旧包|Reload Failed; Old Pack Kept";
    (void)gd_app(buf, 0, cap, text);
}

static int pose_card_read(const S1SdkApi *api, PoseCardPack **out) {
    if (!api->boot_env || !api->vfs_open64 || !api->vfs_close64 || !api->vfs_read64 ||
        !api->vfs_size64 || !api->dcache_clean_inv || !api->crc32) return POSE_CARD_IO;
    if (!api->heap_alloc || !api->heap_free) return POSE_CARD_NO_MEM;
    unsigned drive = api->boot_env->drive_idx;
    if (drive > 1u) return POSE_CARD_IO; /* A/B only; no fallback or alternate scans. */
    const char *path = drive == 0u ? "A:\\LUTISTA\\POSE.S1G" : "B:\\LUTISTA\\POSE.S1G";
    uint32_t handle[8];
    int rc = api->vfs_open64(handle, path, S1_VFS_DISP_OPEN_EXISTING, S1_VFS_MODE_READ_ONLY);
    if (rc) return (uint32_t)rc == 0x8000000Fu ? POSE_CARD_MISSING : POSE_CARD_IO;
    int64_t size = api->vfs_size64(handle);
    PoseCardPack *pack = 0;
    int result = size < 0 ? POSE_CARD_IO : POSE_CARD_INVALID;
    if (size >= POSE_PACK_HEADER && size <= POSE_PACK_BYTES) {
        /* Read once, with room to detect growth beyond the reported size.
         * The DMA region never shares a cache line with pack metadata. */
        unsigned cap = ((unsigned)size + S1_HEAP_MIN_ALIGN) & ~(S1_HEAP_MIN_ALIGN - 1u);
        pack = api->heap_alloc(sizeof(*pack) + cap, S1_HEAP_MIN_ALIGN);
        result = POSE_CARD_NO_MEM;
        if (pack) {
            api->dcache_clean_inv((uint32_t)(uintptr_t)pack->bytes, cap);
            int32_t got = api->vfs_read64(handle, pack->bytes, cap);
            api->dcache_clean_inv((uint32_t)(uintptr_t)pack->bytes, cap);
            result = got == size ? 0 : POSE_CARD_IO;
        }
    }
    if (api->vfs_close64(handle)) result = POSE_CARD_IO;
    if (!result) {
        int n = pose_pack_validate(pack->bytes, (uint32_t)size, api->crc32);
        unsigned v = pack->bytes[4];
        if (n > 0 && ((v == 2u && !pose_sdk_has_v2(api)) || (v == 3u && !pose_sdk_has_v3(api))))
            n = POSE_PACK_VERSION;
        result = n > 0 ? n : n == POSE_PACK_VERSION ? POSE_CARD_VERSION : POSE_CARD_INVALID;
        if (result > 0) {
            pack->count = (unsigned)result;
            pack->version = v;
        }
    }
    if (result > 0) *out = pack;
    else if (pack) api->heap_free(pack);
    return result;
}

static const S1UiSkinHost *pose_card_host(void) {
    const S1UiSkinSdk *sdk = (const S1UiSkinSdk *)s_tools_api;
    return sdk->ui_skin_host ? sdk->ui_skin_host() : 0;
}

static int pose_menu_current(const S1UiRuntimeState *menu, uint32_t epoch) {
    /* Reopening the menu before uiTSK dispatch does not revive an old request. */
    return menu && __atomic_load_n(&menu->mode, __ATOMIC_RELAXED) == S1_UI_MODE_MENU &&
           __atomic_load_n(&menu->open_menu_cnt, __ATOMIC_RELAXED) == epoch;
}

static void pose_load_job(void *ctx) {
    uint32_t id = (uint32_t)(uintptr_t)ctx;
    const S1UiSkinSdk *sdk = (const S1UiSkinSdk *)s_tools_api;
    const S1UiSkinHost *host = pose_card_host();
    const S1UiRuntimeState *menu = host ? host->state : 0;
    uint32_t cpsr = pose_card_lock();
    if (s_pose_request_id != id || s_pose_pending != POSE_REQUEST_QUEUED) {
        pose_card_unlock(cpsr);
        return;
    }
    uint32_t epoch = s_pose_request_menu;
    if (!pose_menu_current(menu, epoch)) {
        s_pose_pending = POSE_REQUEST_NONE;
        pose_card_unlock(cpsr);
        return;
    }
    s_pose_pending = POSE_REQUEST_READING;
    int old_ink = s_pose_pack && s_pose_pack->version == 3u;
    pose_card_unlock(cpsr);

    PoseCardPack *pack = 0;
    int result = pose_card_read(s_tools_api, &pack), release_ink = 0;
    if (result > 0 && pack->version == 3u && !old_ink) {
        cpsr = pose_card_lock();
        int live = s_pose_pending == POSE_REQUEST_READING && s_pose_request_id == id &&
                   pose_menu_current(menu, epoch);
        pose_card_unlock(cpsr);
        if (live) {
            release_ink = sdk->ui_reserve_lv_pose_v3(1) == 0;
            if (!release_ink) result = POSE_CARD_NO_MEM;
        } else result = POSE_CARD_IDLE;
    }

    cpsr = pose_card_lock();
    int current = s_pose_pending == POSE_REQUEST_READING && s_pose_request_id == id &&
                  pose_menu_current(menu, epoch);
    if (current) {
        if (result > 0) {
            const S1UiItem *picker = host->picker ? host->picker(0) : 0;
            /* The Core picker cursor is an ordinal. Do not replace the list
             * behind an open card picker, even when the count is unchanged. */
            if (s_pose_pack && picker && picker->type == S1_UI_PICKER && picker->u.picker.val == &s_pose_custom)
                result = POSE_CARD_PICKER;
            else {
                unsigned selected = 0;
                const uint8_t *title = pose_custom_record(s_pose_pack, (unsigned)s_pose_custom);
                for (unsigned i = 1; title && i <= pack->count; ++i) {
                    if (pose_pack_same_title(title, pose_custom_record(pack, i))) {
                        selected = i;
                        break;
                    }
                }
                if (s_pose_custom && pose_apply(pack, selected, 0) < 0) result = POSE_CARD_BUSY;
                else {
                    release_ink = old_ink && pack->version != 3u;
                    PoseCardPack *old = s_pose_pack;
                    s_pose_pack = pack;
                    pack = old;
                    if (s_pose_custom && !selected) result = POSE_CARD_REMOVED;
                    s_pose_custom = (int32_t)selected;
                    pose_sync_selection();
                }
            }
        }
        s_pose_card = result;
    }
    pose_card_unlock(cpsr);
    if (release_ink) (void)sdk->ui_reserve_lv_pose_v3(0);
    if (pack) s_tools_api->heap_free(pack);

    /* Keep the reader slot occupied through retirement: no third pack or
     * overlapping reservation can be started by another press. */
    cpsr = pose_card_lock();
    if (s_pose_pending == POSE_REQUEST_READING && s_pose_request_id == id)
        s_pose_pending = POSE_REQUEST_NONE;
    pose_card_unlock(cpsr);
    if (current && pose_menu_current(menu, epoch) && s_tools_api->ui_invalidate) s_tools_api->ui_invalidate();
}

static int pose_load_action(void *reload) {
    const S1UiSkinHost *host = pose_card_host();
    const S1UiRuntimeState *menu = host ? host->state : 0;
    uint32_t cpsr = pose_card_lock();
    uint32_t epoch = menu ? __atomic_load_n(&menu->open_menu_cnt, __ATOMIC_RELAXED) : 0;
    if (!s_pose_ready || !pose_menu_current(menu, epoch) || (!reload && s_pose_pack) ||
        s_pose_pending == POSE_REQUEST_READING ||
        (s_pose_pending == POSE_REQUEST_QUEUED && s_pose_request_menu == epoch)) {
        pose_card_unlock(cpsr);
        return 0;
    }
    uint32_t id = ++s_pose_request_id;
    s_pose_request_menu = epoch;
    s_pose_pending = POSE_REQUEST_QUEUED;
    pose_card_unlock(cpsr);
    if (!s_tools_api->sched_post_deferred ||
        s_tools_api->sched_post_deferred(0, pose_load_job, (void *)(uintptr_t)id) < 0) {
        cpsr = pose_card_lock();
        if (s_pose_request_id == id && s_pose_pending == POSE_REQUEST_QUEUED) {
            if (pose_menu_current(menu, epoch)) s_pose_card = POSE_CARD_BUSY;
            s_pose_pending = POSE_REQUEST_NONE;
        }
        pose_card_unlock(cpsr);
        return -1;
    }
    return 0;
}

#include "tools_pose_bar.h"

#define POSE_TEMPLATE(flags_) { .label = "内置模板|Built-in Pose", .type = S1_UI_ENUM, .flags = flags_, \
    .u.enm = { &s_pose_template, k_pose_opts, POSE_LEN(k_pose_opts), on_pose_template } }
enum {
    POSE_KV_FLOAT = 20u, POSE_KV_MIRROR = 21u, POSE_KV_TURN = 22u,
    POSE_KV_X = 23u, POSE_KV_Y = 24u, POSE_KV_SIZE = 25u,
    POSE_KV_SHORTCUT = 28u, POSE_KV_COLOR = 29u,
};

#define POSE_MIRROR(flags_, id_) { .label = "姿态镜像|Pose Mirror", .type = S1_UI_TOGGLE, \
    .flags = flags_, .persist_id = id_, \
    .u.toggle = { &s_pose_mirror, on_pose_adjust } }
#define POSE_X(flags_, id_) { .label = "水平位置|Horizontal", .type = S1_UI_INT, \
    .flags = flags_, .persist_id = id_, \
    .u.num = { &s_pose_x, -100, 100, 5, 4, 0, "%", on_pose_adjust } }
#define POSE_Y(flags_, id_) { .label = "垂直位置|Vertical", .type = S1_UI_INT, \
    .flags = flags_, .persist_id = id_, \
    .u.num = { &s_pose_y, -100, 100, 5, 4, 0, "%", on_pose_adjust } }
#define POSE_SIZE(flags_, id_) { .label = "等比大小|Pose Scale", .type = S1_UI_INT, \
    .flags = flags_, .persist_id = id_, \
    .u.num = { &s_pose_size, 40, 100, 4, 4, 0, "%", on_pose_adjust } }
#define POSE_FLOAT_TEMPLATE(flags_) { .label = "姿态模板|Pose Template", .type = S1_UI_PICKER, .flags = flags_, \
    .u.picker = { &s_pose_float_template, 0, 0, pose_float_options, pose_float_label, 0, on_pose_float_template } }

static const S1UiItem s_pose_card_items[] = {
    { .label = "载入自定义|Load Custom", .type = S1_UI_ACTION,
      .u.action = { "载入|Load", pose_load_action, 0 } },
    { .label = "模板文件|Template File", .type = S1_UI_INFO,
      .u.info = { 0, pose_card_status } },
    { .label = "外置模板|Card Pose", .type = S1_UI_PICKER,
      .u.picker = { &s_pose_custom, 0, 0, pose_card_options, pose_card_label, 0, on_pose_custom } },
    { .label = "重新载入|Reload Custom", .type = S1_UI_ACTION,
      .u.action = { "刷新|Reload", pose_load_action, (void *)1 } },
};
static const S1UiPage s_pose_card_page = {
    .title = "自定义模板|Custom Templates", .items = s_pose_card_items, .count = POSE_LEN(s_pose_card_items),
};

static const S1UiItem s_pose_items[] = {
    POSE_TEMPLATE(0),
    { .label = "自定义模板|Custom Templates", .type = S1_UI_SUBPAGE,
      .u.subpage = { .page = &s_pose_card_page, .fmt_summary = pose_card_summary } },
    POSE_MIRROR(S1_UI_FLAG_PERSIST, POSE_KV_MIRROR),
    { .label = "持机方向|Orientation", .type = S1_UI_ENUM,
      .flags = S1_UI_FLAG_PERSIST, .persist_id = POSE_KV_TURN,
      .u.enm = { &s_pose_turn, k_pose_turn_opts, POSE_LEN(k_pose_turn_opts), on_pose_adjust } },
    POSE_X(S1_UI_FLAG_PERSIST, POSE_KV_X),
    POSE_Y(S1_UI_FLAG_PERSIST, POSE_KV_Y),
    POSE_SIZE(S1_UI_FLAG_PERSIST, POSE_KV_SIZE),
    { .label = "位置与大小复位|Reset Placement", .type = S1_UI_ACTION,
      .u.action = { "恢复|Reset", pose_center, 0 } },
    { .label = "加入快捷浮窗|Show in Quick Float", .type = S1_UI_TOGGLE,
      .flags = S1_UI_FLAG_PERSIST, .persist_id = POSE_KV_FLOAT,
      .u.toggle = { &s_pose_float, on_pose_float } },
    /* Append only. Older hosts still see the original page and KV IDs. */
    { .label = "姿态浮窗快捷键|Pose Float Hotkey", .type = S1_UI_ENUM,
      .u.enm = { &s_pose_shortcut, k_pose_key_opts, POSE_LEN(k_pose_key_opts), pose_bar_configure } },
    { .label = "轮廓颜色|Outline Color", .type = S1_UI_ENUM,
      .flags = S1_UI_FLAG_PERSIST, .persist_id = POSE_KV_COLOR,
      .u.enm = { &s_pose_color, k_pose_colors, POSE_LEN(k_pose_colors), pose_bar_configure } },
};

static S1UiPage s_pose_page = {
    .title = "姿态引导|Pose Guide", .items = s_pose_items,
};

#endif
