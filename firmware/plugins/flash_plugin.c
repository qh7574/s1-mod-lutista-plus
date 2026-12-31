/* DC-S1 MC892 V2.40. Optional Slot 7. Observe the camera's digital lamp
 * session, never transmit to the shoe or mark an exposure as complete. */
#include "s1_ui_skin_abi.h"
#include "s1_fw_syms.h"

#define FLASH_SITE_ATTACH   0x002DF844u
#define FLASH_SITE_SAMPLE   0x002DFC54u
#define FLASH_FW_PUBLISH    0x00386ECEu
#define FLASH_SESSION       0x026E6439u
#define FLASH_ERROR_COUNTS  0x026E6444u
#define FLASH_REPORT        0x026E64C4u
#define FLASH_STATUS        0x02C1AB08u
#define FLASH_APP           0x0278AEA4u
#define FLASH_FRESH_MS      320u /* display expiry, not a flash recharge time */

static const S1SdkApi *sdk;
static S1KvHandle kv;
static int32_t show_status;
static uint32_t listening, report_tag, report_errors, session_id;
static S1HookId attach_id = S1_HOOK_INVALID_ID, sample_id = S1_HOOK_INVALID_ID;
static void (*next_attach)(void);
static unsigned (*next_sample)(unsigned);

static inline uint32_t rd32(uintptr_t a) { return *(volatile const uint32_t *)a; }
static inline uint8_t rd8(uintptr_t a) { return *(volatile const uint8_t *)a; }
static inline int shutting_down(void) {
    return rd32(S1_VA_LOW_BATT_FLAG_U32) || rd32(S1_VA_POFF_REASON_U32);
}

static void clear_sample(void) {
    __atomic_store_n(&report_tag, 0, __ATOMIC_RELEASE);
}

static void observe_attach(void) {
    __atomic_add_fetch(&session_id, 1, __ATOMIC_ACQ_REL);
    clear_sample(); /* old report must not survive an accessory change */
    next_attach();
}

/* Executed after the native checksum and length checks, including replies
 * with unchanged status. Never allocate, draw or queue storage work here. */
static unsigned observe_sample(unsigned bit) {
    unsigned ret = next_sample(bit);
    if (__atomic_load_n(&listening, __ATOMIC_ACQUIRE)) {
        if (bit < 2 && rd8(FLASH_SESSION) == 2 && rd32(FLASH_REPORT) == bit + 1 &&
            (rd8(FLASH_STATUS + 0x22) & 1u) == bit) {
            __atomic_store_n(&report_errors, rd32(FLASH_ERROR_COUNTS), __ATOMIC_RELAXED);
            /* The bottom two bits encode the native 1/2 report. Round the
             * timestamp down. A zero stamp remains distinguishable. */
            uint32_t value = (rd32(S1_VA_RTOS_TICK_MS) & ~3u) | (bit + 1);
            __atomic_store_n(&report_tag, value, __ATOMIC_RELEASE);
        } else clear_sample();
    }
    return ret;
}

static int listen(void) {
    if (sample_id != S1_HOOK_INVALID_ID) return 1;
    if (!sdk->hook_bl || !sdk->hook_remove ||
        rd32(FLASH_SITE_SAMPLE) != 0xF93BF0A7u ||
        rd32(FLASH_SITE_SAMPLE - 4) != 0x0001F000u ||
        rd32(0x002DFC0Cu) != 0xFCBFF7FFu ||
        rd32(FLASH_FW_PUBLISH + 2) != 0xD0022801u) return 0;
    if (attach_id == S1_HOOK_INVALID_ID &&
        (rd32(FLASH_SITE_ATTACH) != 0xF984F0A7u ||
         sdk->hook_bl(FLASH_SITE_ATTACH, (void *)observe_attach,
                      &attach_id, (void **)&next_attach) != S1_HOOK_OK)) return 0;
    return sdk->hook_bl(FLASH_SITE_SAMPLE, (void *)observe_sample,
                        &sample_id, (void **)&next_sample) == S1_HOOK_OK;
}

static unsigned status(void) {
    if (!__atomic_load_n(&listening, __ATOMIC_ACQUIRE) || shutting_down()) return S1_SHOE_HIDDEN;
    unsigned session = rd8(FLASH_SESSION);
    if (session != 2) return session == 1 ? S1_SHOE_WAIT : S1_SHOE_HIDDEN;
    uint32_t v = __atomic_load_n(&report_tag, __ATOMIC_ACQUIRE);
    if (!v || rd32(S1_VA_RTOS_TICK_MS) - (v & ~3u) >= FLASH_FRESH_MS ||
        rd32(FLASH_ERROR_COUNTS) != __atomic_load_n(&report_errors, __ATOMIC_RELAXED) ||
        rd32(FLASH_REPORT) != (v & 3u) || (rd8(FLASH_STATUS + 0x22) & 1u) + 1u != (v & 3u) ||
        v != __atomic_load_n(&report_tag, __ATOMIC_ACQUIRE) || rd8(FLASH_SESSION) != 2)
        return S1_SHOE_WAIT;
    return (v & 3u) == 2 ? S1_SHOE_READY : S1_SHOE_NOT_READY;
}

#include "flash_ttl.h"

static unsigned badge(void) {
    if (quiet()) return S1_SHOE_PRIORITY;
    unsigned code=show_status ? status() : S1_SHOE_HIDDEN;
    return (code && position==POS_REMOTE) ? code|S1_SHOE_REMOTE : code;
}

static void copy_text(char *out, uint32_t cap, const char *text) {
    if (!cap) return;
    while (--cap && *text) *out++ = *text++;
    *out = 0;
}

static void summary(char *out, uint32_t cap) {
    static const char *const values[] = {"未建立通信|No link", "未就绪|Not ready",
                                          "已就绪|Ready", "待回报|Waiting"};
    copy_text(out, cap, show_status || ttl_mode ? values[status()] : "关闭|Off");
}

static void flash_mode(char *out, uint32_t cap) {
    unsigned report = status();
    const char *msg = "待回报|Waiting";
    if (report == S1_SHOE_READY || report == S1_SHOE_NOT_READY) {
        unsigned raw = rd8(FLASH_STATUS + 0x25) >> 5;
        unsigned effective = rd8(FLASH_APP + 0x26f);
        msg = raw != effective ? "机身接管|Body override" :
              raw == 0 ? "TTL 类|TTL class" :
              raw == 3 ? "手动类|Manual" :
              raw == 4 || raw == 5 ? "高速同步类|FP / HSS" : "未知|Unknown";
    }
    copy_text(out, cap, show_status || ttl_mode ? msg : "关闭|Off");
}

static void persist(const char *key, int32_t val) {
    /* Cache only. Leave normal config flush scheduling to the core. */
    if ((kv < 0 || !sdk->kv_set_i32 || sdk->kv_set_i32(kv, key, val) != S1_KV_OK) &&
        sdk->ui_show_toast)
        sdk->ui_show_toast("本次有效，配置未保存|Session only", S1_UI_TOAST_WARN);
}

static void set_enabled(int enabled, int save) {
    if (enabled && !listen()) {
        enabled = 0;
        if (sdk->ui_show_toast)
            sdk->ui_show_toast("无法读取闪灯回报|No flash reports", S1_UI_TOAST_WARN);
    }
    clear_sample();
    show_status = enabled;
    __atomic_store_n(&listening, enabled || ttl_mode, __ATOMIC_RELEASE);
    if (save) persist("show", enabled);
}
static void change_enabled(int32_t value) { set_enabled(value == 1, 1); }

static void change_position(int32_t value) {
    position=value>=POS_UNKNOWN && value<=POS_REMOTE ? value : POS_UNKNOWN;
    __atomic_store_n(&quiet_key,0,__ATOMIC_RELEASE);
    persist("position",position);
}

static void change_mode(int32_t value) {
    if (value && !ttl_enable()) {
        value=0;
        if (sdk->ui_show_toast) sdk->ui_show_toast("计时不可用，保留原厂|Timing unavailable",S1_UI_TOAST_WARN);
    }
    if (!value) ttl_disable();
    ttl_mode=value;
    __atomic_store_n(&listening,show_status || ttl_mode,__ATOMIC_RELEASE);
    persist("timing",value);
}

static int read_shot(FlashTiming *out) {
    uint32_t seq=__atomic_load_n(&published,__ATOMIC_ACQUIRE);
    if (!seq || seq!=trigger.id) return 0;
    *out=last_shot;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return out->seq==seq && __atomic_load_n(&published,__ATOMIC_RELAXED)==seq;
}

static void fmt_time(char *out, uint32_t cap, unsigned part) {
    FlashTiming shot;
    if (!read_shot(&shot) || !(shot.flags&T_SUBMITTED) || (shot.flags&T_LOST)) {
        copy_text(out,cap,ttl_mode ? "暂无有效记录|No valid shot" : "关闭|Off");
        return;
    }
    uint32_t duration=part==0 ? shot.entry-shot.start :
                      part==1 ? shot.last-shot.entry : shot.finish-shot.last;
    if (duration>=5000 || cap<12) { copy_text(out,cap,"未知|Unknown"); return; }
    if (!duration) { copy_text(out,cap,"<1 ms"); return; }
    unsigned n=0;
    for (unsigned d=1000; d; d/=10)
        if (n || duration>=d) out[n++]='0'+(duration/d)%10;
    copy_text(out+n,cap-n," ms");
}

static void time_press(char *out,uint32_t cap) { fmt_time(out,cap,0); }
static void time_meter(char *out,uint32_t cap) { fmt_time(out,cap,1); }
static void time_end(char *out,uint32_t cap) { fmt_time(out,cap,2); }
static void timing_note(char *out,uint32_t cap) {
    FlashTiming shot;
    const char *msg="仅记录机内流程|Camera stages only";
    if (read_shot(&shot)) {
        /* The native match below covers the first group only. */
        msg=!(shot.flags&T_SUBMITTED) || (shot.flags&T_LOST) ? "原厂中断或未匹配|Incomplete" :
            shot.flags&T_JOINED ? "仅供试验|Lab only" :
            !(shot.flags&T_CONVERGED) ? "未确认曝光收敛|AE unconfirmed" :
            shot.flags&T_SECOND ? "第二组曝光未确认|2nd AE unconfirmed" : "机内计时有效|Timing valid";
    } else if (ttl_mode==TTL_PRIORITY)
        msg=position==POS_DIRECT ? "全按时暂停辅助图层|Pause overlays at full" : "仅机顶直闪减负|Direct only";
    copy_text(out,cap,msg);
}

static void history_note(char *out,uint32_t cap) {
    unsigned n=__atomic_load_n(&history.count,__ATOMIC_ACQUIRE);
    int full=__atomic_load_n(&history_full,__ATOMIC_ACQUIRE);
    if (!history_enabled || full || !n) {
        copy_text(out,cap,!history_enabled ? "不可用|Unavailable" :
                  full ? "空间不足|No space" : ttl_mode ? "暂无记录|Empty" : "关闭|Off");
        return;
    }
    int saved=__atomic_load_n(&history_saved,__ATOMIC_ACQUIRE)==
              __atomic_load_n(&history_rev,__ATOMIC_ACQUIRE);
    const char *text=saved ? "# 拍 · 已保存|# saved" : "# 拍 · BACK 保存|# · Save with BACK";
    while (*text && cap>1) {
        if (*text=='#' && n>=10) { *out++='1'; --cap; }
        if (cap<=1) break;
        *out++=*text=='#' ? '0'+n%10 : *text;
        --cap;
        ++text;
    }
    if (cap) *out=0;
}

static int save_record(void *unused) {
    (void)unused;
    FlashTiming shot;
    const char *msg=0;
    if (!read_shot(&shot)) msg="请先完成一次闪光测光|No TTL record";
    else if (shutting_down() || sdk->key_is_phys_held(S1_KEY_ID_SHUTTER_HALF) ||
             sdk->key_is_phys_held(S1_KEY_ID_SHUTTER_FULL)) msg="请松开快门再试|Release shutter";
    else if (kv<0 || !sdk->kv_set_blob ||
             sdk->kv_set_blob(kv,"last_ttl",&shot,sizeof shot)!=S1_KV_OK)
        msg="计时缓存不可用|No space for timing";
    else if (!save_ae(&shot))
        msg="已留计时，曝光明细未保存|Timing only. AE log full";
    if (sdk->ui_show_toast) sdk->ui_show_toast(msg ? msg :
        "已暂存，随配置保存|Queued with settings",msg ? S1_UI_TOAST_WARN : S1_UI_TOAST_OK);
    return msg ? -1 : 0;
}
static const char *const positions[]={"未标注|Unspecified","机顶直闪|Direct",
                                      "机顶跳闪|Bounce","离机引闪|Off-camera"};
static const char *const modes[]={"关闭|Off","仅计时|Timing only","快门优先|Shutter priority"};
static const S1UiItem rows[] = {
    { .label="回电提示|Ready indicator", .type=S1_UI_TOGGLE,
      .u.toggle={&show_status, change_enabled} },
    { .label="TTL 单拍|TTL single", .type=S1_UI_ENUM, .u.enm={&ttl_mode,modes,3,change_mode} },
    { .label="灯位标注|Flash setup", .type=S1_UI_ENUM, .u.enm={&position,positions,4,change_position} },
    { .label="灯端回报|Flash report", .type=S1_UI_INFO, .u.info={150,summary} },
    { .label="模式判断|Mode class", .type=S1_UI_INFO, .u.info={150,flash_mode} },
    { .label="单拍状态|Single shot", .type=S1_UI_INFO, .u.info={0,timing_note} },
    { .label="全按到测光|Press to meter", .type=S1_UI_INFO, .u.info={0,time_press} },
    { .label="测光到末次取样|Meter to sample", .type=S1_UI_INFO, .u.info={0,time_meter} },
    { .label="末次取样到提交|Sample to submit", .type=S1_UI_INFO, .u.info={0,time_end} },
    { .label="最近 12 拍|Last 12 shots", .type=S1_UI_INFO, .u.info={0,history_note} },
    { .label="保留本次计时|Keep last timing", .type=S1_UI_ACTION,
      .u.action={"暂存|Keep",save_record,0} },
};
static const S1UiPage page = {
    .title="闪光灯设置|Flash Settings", .items=rows, .count=sizeof(rows)/sizeof(rows[0]),
};
static const S1UiFlashPage provider = { &page, summary, badge };

static void flash_deinit(void *ctx, uint32_t reason) {
    (void)ctx; (void)reason;
    __atomic_store_n(&listening, 0, __ATOMIC_RELEASE);
    ttl_release();
    clear_sample();
    if (sample_id != S1_HOOK_INVALID_ID) (void)sdk->hook_remove(sample_id);
    if (attach_id != S1_HOOK_INVALID_ID) (void)sdk->hook_remove(attach_id);
    sample_id = attach_id = S1_HOOK_INVALID_ID;
}

__attribute__((section(".text.plugin_init"), used))
int plugin_init(const S1SdkApi *api) {
    if (!api || api->abi_major != 2 || api->abi_minor < 5 ||
        !S1_SKIN_SDK_HAS(api, ui_link_flash) || !((const S1UiSkinSdk *)api)->ui_link_flash ||
        !api->deinit_register || api->deinit_register(flash_deinit, 0) < 0) return -1;
    sdk = api;
    if (((const S1UiSkinSdk *)api)->ui_link_flash(0, &provider) < 0) return -2;
    kv = api->kv_open_self ? api->kv_open_self() : S1_KV_INVALID_HANDLE;
    const S1UiSkinSdk *ui=(const S1UiSkinSdk *)api;
    history_enabled=S1_SKIN_SDK_HAS(api,ui_link_flash_log) && ui->ui_link_flash_log &&
                    history_restore() && ui->ui_link_flash_log(history_service)==0;
    int32_t saved = 0;
    if (kv >= 0 && api->kv_get_i32 && api->kv_get_i32(kv, "show", &saved) == S1_KV_OK && saved == 1)
        set_enabled(1, 0);
    if (kv>=0 && api->kv_get_i32) {
        if (api->kv_get_i32(kv,"position",&saved)==S1_KV_OK && saved>0 && saved<=POS_REMOTE)
            position=saved;
        if (api->kv_get_i32(kv,"timing",&saved)==S1_KV_OK && saved>0 && saved<=TTL_PRIORITY &&
            ttl_enable()) {
            ttl_mode=saved;
            __atomic_store_n(&listening,1,__ATOMIC_RELEASE);
        }
    }
    return 0;
}
