/* DC-S1 V2.40. Per-shot timing in the ThreadX millisecond clock domain.
 * This observer never reads external hardware from an interrupt, changes
 * an exposure or substitutes completion or light output for a timestamp. */
#ifndef S1_FLASH_TTL_H
#define S1_FLASH_TTL_H

#define FLASH_SITE_METER  0x002DE728u
#define FLASH_SITE_AE     0x002DCB98u
#define FLASH_PHASE       0x026E1044u
#define FLASH_ROUTE       0x028DA368u

enum { TTL_OFF, TTL_TIMING, TTL_PRIORITY };
enum { POS_UNKNOWN, POS_DIRECT, POS_BOUNCE, POS_REMOTE };
enum { T_RECORDED=1, T_READY=2, T_SINGLE=4, T_NORMAL=8,
       T_CONVERGED=16, T_SUBMITTED=32, T_LOST=64, T_PRIORITY=128,
       T_AMBIENT=256, T_FIRST=512, T_SECOND=1024, T_JOINED=2048 };

typedef union {
    struct {
        uint32_t magic, seq, flags, position, mode;
        uint32_t start, entry, first, last, finish;
        uint32_t turns, wait1, wait2, errors, profile, observed;
    };
    uint32_t words[16]; /* Atomic word copies for the cross-task ring. */
} FlashTiming;
_Static_assert(sizeof(FlashTiming)==64 && offsetof(FlashTiming,observed)==60, "TTL1 record");
typedef struct {
    uint32_t id, ms, session, errors, flags, position, mode, profile;
} FlashTrigger;
static int32_t ttl_mode, position;
static S1KeyHandle trigger_key = S1_KEY_INVALID_HANDLE;
static S1HookId meter_id = S1_HOOK_INVALID_ID, ae_id = S1_HOOK_INVALID_ID;
static unsigned (*next_meter)(uintptr_t);
static unsigned (*next_ae)(uintptr_t, uint16_t *);
static FlashTrigger trigger;
static FlashTiming active_shot, last_shot;
static uint32_t pending_key, quiet_key, published;
static uintptr_t owner_frame, settings;
static uint32_t owner_session, owner_epoch;
static int observed_ae;

static uint16_t rd16(uintptr_t a) { return *(volatile const uint16_t *)a; }
static uint32_t now_ms(void) { return rd32(S1_VA_RTOS_TICK_MS); }

#include "flash_ae.h"
#include "flash_history.h"

static int normal_digital(void) {
    return rd8(FLASH_SESSION)==2 && (rd8(FLASH_STATUS+0x25)>>5)==0 &&
           rd8(FLASH_APP+0x26f)==0 && rd8(FLASH_APP+0x26e)!=0x7f;
}

static int single_drive(void) {
    return ((rd32(S1_VA_HW_PKT_MIRROR+0x30)>>4)&15)==2 &&
        !rd8(S1_VA_AF_STATUS_BASE+S1_AF_OFF_LOG_DRIVE_U8) &&
        !rd32(S1_RAM_REC_STATE) && !rd32(S1_RAM_REC_FLAG_A) && !rd32(S1_RAM_REC_FLAG_B);
}

/* A coarse exclusion list for reducing our own overlay work only. Several
 * factory requests map to one delivered code. Never use this alone to
 * classify an exposure as standard forced flash or to move a capture. */
static int ordinary_display(void) {
    unsigned cmd=rd8(S1_RAM_STILL_RX+4);
    return cmd!=4 && cmd!=5 && cmd==rd8(S1_RAM_STILL_FLASH_CMD) &&
        !rd8(S1_RAM_STILL_RX+3) && !rd8(S1_RAM_STILL_RX+0xc2) &&
        !rd8(S1_RAM_STILL_RX+0xd4) && rd8(S1_RAM_STILL_RX+0xbc)!=2 &&
        !(rd32(0x029041dcu)&0x02000000u) && rd16(S1_RAM_STILL_TV_Q8)!=0x4000;
}

static int on_full(const S1KeyEventInfo *ev, void *ctx) {
    (void)ctx;
    __atomic_store_n(&quiet_key,0,__ATOMIC_RELEASE);
    if (ev->ev_type!=S1_KEY_EV_PRESS) return S1_KEY_PASS;
    __atomic_store_n(&pending_key,0,__ATOMIC_RELEASE);
    __atomic_store_n(&published,0,__ATOMIC_RELEASE);
    if (!ttl_mode || ev->screen!=S1_KEY_SCOPE_LIVEVIEW || shutting_down() ||
        !sdk->key_is_phys_held(S1_KEY_ID_SHUTTER_FULL) || rd8(FLASH_SESSION)!=2)
        return S1_KEY_PASS;
    uint32_t id=trigger.id+1u;
    trigger.id=id ? id : 1u;
    trigger.ms=now_ms();
    trigger.session=__atomic_load_n(&session_id,__ATOMIC_ACQUIRE);
    trigger.errors=rd32(FLASH_ERROR_COUNTS);
    trigger.position=position;
    trigger.mode=ttl_mode;
    trigger.profile=rd8(S1_RAM_STILL_RX+4) | ((uint32_t)rd8(FLASH_APP+0x26f)<<8)
        | ((uint32_t)rd8(S1_RAM_STILL_RX+0xbc)<<16) | ((uint32_t)rd8(S1_RAM_STILL_RX+3)<<24);
    trigger.flags=T_RECORDED;
    if (status()==S1_SHOE_READY) trigger.flags|=T_READY;
    if (single_drive()) trigger.flags|=T_SINGLE;
    if (normal_digital() && ordinary_display()) trigger.flags|=T_NORMAL;
    if (ttl_mode==TTL_PRIORITY && position==POS_DIRECT &&
        trigger.flags==(T_RECORDED|T_READY|T_SINGLE|T_NORMAL)) {
        trigger.flags |= T_PRIORITY;
        __atomic_store_n(&quiet_key,trigger.id,__ATOMIC_RELEASE);
    }
    __atomic_store_n(&pending_key,trigger.id,__ATOMIC_RELEASE);
    return S1_KEY_PASS;
}

static int quiet(void) {
    uint32_t id=__atomic_load_n(&quiet_key,__ATOMIC_ACQUIRE);
    return id && id==trigger.id && sdk->key_is_phys_held(S1_KEY_ID_SHUTTER_FULL) &&
        trigger.session==__atomic_load_n(&session_id,__ATOMIC_ACQUIRE) &&
        now_ms()-trigger.ms<1000u && normal_digital() && !shutting_down();
}

static unsigned observe_ae(uintptr_t frame, uint16_t *v) {
    unsigned ok=next_ae(frame,v);
    if (owner_frame==frame && frame && owner_epoch==__atomic_load_n(&pending_key,__ATOMIC_ACQUIRE)) {
        sample_ae(frame,ok);
        if (ok==1) observed_ae=1;
    }
    return ok;
}

static void begin_shot(uintptr_t frame, uint32_t id) {
    active_shot.magic=0x314c5454u;
    active_shot.seq=id;
    active_shot.flags=trigger.flags;
    active_shot.position=trigger.position;
    active_shot.mode=trigger.mode;
    active_shot.start=trigger.ms;
    active_shot.entry=now_ms();
    active_shot.errors=trigger.errors;
    active_shot.profile=trigger.profile;
    active_shot.first=active_shot.last=active_shot.finish=0;
    active_shot.turns=active_shot.wait1=active_shot.wait2=active_shot.observed=0;
    settings=rd32(frame+0x278);
    ae_log.total=0;
    owner_session=trigger.session;
    owner_epoch=id;
    observed_ae=0;
}

static void finish_shot(uint32_t end) {
    active_shot.finish=end;
    unsigned polls=(rd16(FLASH_ERROR_COUNTS+2)-(active_shot.errors>>16))&0xffffu;
    active_shot.errors=(active_shot.errors&0xffffu)|(polls<<16);
    if (__atomic_load_n(&pending_key,__ATOMIC_ACQUIRE)==owner_epoch) {
        last_shot=active_shot;
        /* Publish the ring before dropping pending_key: an early release
         * must see either a pending meter or a new history revision. */
        history_append(&active_shot);
        __atomic_store_n(&published,owner_epoch,__ATOMIC_RELEASE);
        uint32_t expected=owner_epoch;
        (void)__atomic_compare_exchange_n(&pending_key,&expected,0,0,__ATOMIC_RELEASE,__ATOMIC_RELAXED);
    }
    owner_frame=0;
}

/* A timing experiment can be linked only by the isolated QEMU harness.
 * The release observer has one native dispatch, with no scheduling change. */
#ifdef MC892_LAB_DISPATCH
#include MC892_LAB_DISPATCH
#endif

static unsigned observe_meter(uintptr_t frame) {
    uint32_t id=__atomic_load_n(&pending_key,__ATOMIC_ACQUIRE);
    if (!id || !ttl_mode || !frame || shutting_down()) return next_meter(frame);
    unsigned out=rd32(FLASH_PHASE+68), sub=rd8(FLASH_PHASE);
    if (owner_epoch!=id) {
        if (out || sub || rd32(FLASH_APP+0x278) || now_ms()-trigger.ms>=3000u ||
            trigger.id!=id || rd32(frame+0x260)!=1) return next_meter(frame);
        begin_shot(frame,id);
    }
    /* The application rotates three input buffers during one exposure.
     * Bind to the physical press and session. Use frame only for the
     * synchronous native check, never as a cross-frame shot identifier. */
    if (!settings || rd32(frame+0x278)!=settings || rd32(frame+0x260)!=1 ||
        rd8(settings+4)!=(active_shot.profile&255u)) {
        active_shot.flags|=T_LOST;
        finish_shot(now_ms());
        return next_meter(frame);
    }
    owner_frame=frame;
    unsigned result=next_meter(frame);
    owner_frame=0;
    uint32_t tick=now_ms();
    if (rd16(FLASH_ROUTE)!=11 || owner_session!=__atomic_load_n(&session_id,__ATOMIC_ACQUIRE) ||
        /* Lower half counts bad checksums. The upper half includes ordinary
         * pending UART polls made before the first IRQ (0x2df278). */
        (uint16_t)active_shot.errors!=rd16(FLASH_ERROR_COUNTS) || rd8(FLASH_SESSION)!=2 ||
        !rd32(FLASH_APP+0x280) || tick-active_shot.start>=5000u) {
        active_shot.flags|=T_LOST;
        finish_shot(tick);
        return result;
    }
    ++active_shot.turns;
    if (out==1 && sub==0) ++active_shot.wait1;
    if (out==1 && sub==5) ++active_shot.wait2;
    if (observed_ae) active_shot.flags|=T_CONVERGED;
    if (out==1 && sub==2) active_shot.flags|=T_AMBIENT;
    if (out==1 && sub==3) {
        active_shot.first=active_shot.last=tick;
        active_shot.flags|=T_FIRST;
    }
    if (out==2) {
        active_shot.last=tick;
        active_shot.flags|=T_SECOND;
    }
#ifdef MC892_LAB_DISPATCH
    if (!result && ttl_lab_tail_eligible(frame, out, sub)) {
        active_shot.flags|=T_JOINED;
        result=next_meter(frame);
        tick=now_ms();
    }
#endif
    if (result) {
        active_shot.observed=rd16(FLASH_APP+0x26a);
        if ((active_shot.flags&(T_FIRST|T_AMBIENT))==(T_FIRST|T_AMBIENT) &&
            rd32(FLASH_APP+0x278)==1)
            active_shot.flags|=T_SUBMITTED;
        else active_shot.flags|=T_LOST;
        finish_shot(tick);
    }
    return result;
}

static int ttl_enable(void) {
    if (!sdk->key_register || !sdk->key_unregister || !sdk->key_is_phys_held || !listen()) return 0;
    if (ae_id==S1_HOOK_INVALID_ID &&
        (rd32(FLASH_SITE_AE)!=0xfce2f043u || rd32(0x002dcc98u)!=0xfdc4f01cu ||
         sdk->hook_bl(FLASH_SITE_AE,(void *)observe_ae,&ae_id,(void **)&next_ae)!=S1_HOOK_OK)) return 0;
    if (meter_id==S1_HOOK_INVALID_ID &&
        (rd32(FLASH_SITE_METER)!=0xfc46f000u || rd32(0x002defb8)!=0xb09fb530u ||
         rd32(0x002dd528)!=0x626af8a9u ||
         sdk->hook_bl(FLASH_SITE_METER,(void *)observe_meter,&meter_id,(void **)&next_meter)!=S1_HOOK_OK))
        return 0;
    if (trigger_key==S1_KEY_INVALID_HANDLE) {
        S1KeyHookSpec key={S1_KEY_ID_SHUTTER_FULL,S1_KEY_EV_PRESS|S1_KEY_EV_RELEASE,
            S1_KEY_SCOPE_ALL,0,252,0,on_full,0};
        trigger_key=sdk->key_register(&key);
    }
    return trigger_key!=S1_KEY_INVALID_HANDLE;
}

static void ttl_disable(void) {
    __atomic_store_n(&quiet_key,0,__ATOMIC_RELEASE);
    __atomic_store_n(&pending_key,0,__ATOMIC_RELEASE);
    if (trigger_key!=S1_KEY_INVALID_HANDLE) {
        (void)sdk->key_unregister(trigger_key);
        trigger_key=S1_KEY_INVALID_HANDLE;
    }
}

static void ttl_release(void) {
    ttl_disable();
    if (meter_id!=S1_HOOK_INVALID_ID) (void)sdk->hook_remove(meter_id);
    if (ae_id!=S1_HOOK_INVALID_ID) (void)sdk->hook_remove(ae_id);
    meter_id=ae_id=S1_HOOK_INVALID_ID;
}
#endif
