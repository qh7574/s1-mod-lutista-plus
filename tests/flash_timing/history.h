/* MC892 V2.40, ttl-one. Build with the multi-shot UART/zone receipt.
 * All menu changes and shutter edges go through the installed key filter. */
#define TTL_HISTORY_SCENE
#define SHOT_MODE 1
#define SHOT_POSITION 2
#ifdef MC892_REPLAY_TEST_KV
#define HISTORY_SHOTS 1u
#elif !defined(HISTORY_SHOTS)
#define HISTORY_SHOTS 2u
#endif
static unsigned shot;
#define SHOT_LIGHT(i) (100u+40u*shot+10u*(i))
#include "ttl.h"

/* The single-shot fixture stops at submission. Supply the next sensor
 * frame and event to the original consumers before asking for another.
 * 0x52fbae, not the test, retires the previous result. */
static void retire_frame(void)
{
    static uint32_t capture[256], result[256], aux[256];
    uint32_t next[64]={0}, observer[2]={0};
    uintptr_t args[]={(uintptr_t)capture,(uintptr_t)result,(uintptr_t)observer};
    struct ttl_meta meta={.packed=0x09210000u,.width=16,.height=16,
                          .count=144,.cols=12,.rows=12,.line_stride_64=3};
    capture[3]=LV_RX;
    memcpy(&capture[4],&meta,sizeof meta);
    capture[0xa4/4]=(uintptr_t)aux;
    REQUIRE(W(TTL_G+0x278)==1 && H(0x0052fa18)==0xb5f0);
    V1(0x0052fa18,(uintptr_t)args);
    next[2]=5;
    next[43]=lv_ae_input[0x58/4];
    V2(0x00523838,TTL_A,(uintptr_t)next);
    V1(0x00383a64,TTL_A);
    ttl_ingress(0);
    ttl_context(0);
    REQUIRE(!W(TTL_J+8) && !W(TTL_G+0x278) && !W(TTL_G+0x280));
}

/* Read-only check of RAM KV, independent of the final virtual FAT export. */
static void check_staged(unsigned total)
{
    uint32_t words[194], len=0;
    for (int h=0; h<(int)S1_KV_MAX_MODS; ++h) {
        const char *name=api->kv_mod_name(h);
        if (!name || !eq(name,"flash")) continue;
        int rc=api->kv_get_blob(h,"ttl_history",words,sizeof words,&len);
        if (!total) REQUIRE(rc==S1_KV_ERR_NOT_FOUND);
        else {
            REQUIRE(rc==S1_KV_OK && len==776 && words[0]==0x31485454);
            REQUIRE((words[1]&65535u)==(total<12?total:12) && words[1]>>16==total%12);
            for (unsigned n=total;n && n+12>total;--n)
                REQUIRE(words[3+16*((n-1)%12)]==n);
        }
        metric("history staged through=",total);
        return;
    }
    fail(__LINE__,"missing FLASH namespace");
}

static void change_choice(const char *name, unsigned key, int want)
{
    const S1UiItem *item=find_key(name);
    REQUIRE(item->type==S1_UI_ENUM);
    tap(OK); tap(key); tap(OK);
    REQUIRE(*item->u.enm.val==want);
}

static char *frame_id(char name[16])
{
    REQUIRE(shot<13);
    if (shot) {
        char *p=name;
        while (*p) ++p;
        *p++='-';
        if (shot>=9) *p++='1';
        *p++='0'+(shot+1)%10;
        *p=0;
    }
    return name;
}

static void run_scene(void)
{
    ttl_start();
#ifdef MC892_REPLAY_TEST_KV
    /* On restart FLASH has already installed its observation callbacks. */
    REQUIRE(bl_target(0x002dfc54u)!=0x00386ecfu);
    hotshoe_isolated_init();
    const unsigned prior=2;
    scene_open(); tap(R); tap(R); tap(OK);
    find_key("闪光灯设置|Flash Settings"); tap(OK);
    REQUIRE(*find_key("TTL 单拍|TTL single")->u.enm.val==2);
    REQUIRE(*find_key("灯位标注|Flash setup")->u.enm.val==1);
    find_key("最近 12 拍|Last 12 shots");
    scene_frame("restored",main_swap,0);
    REQUIRE(lv_key_packet(HALF,HALF,0)==HALF);
    lv_key_packet(0,0,HALF);
#else
    const unsigned prior=0;
    lamp_begin();
    configure();
#endif
    V0(0x0051dbdc);
    ttl_sensor(100);
    check_staged(prior);
    unsigned io=fs_ops;
    for (shot=0; shot<HISTORY_SHOTS; ++shot) {
        char ready[16]="standby", down[16]="full-press", timing[16]="times";
        ttl_press(frame_id(ready),frame_id(down));
        if (shot+1==HISTORY_SHOTS) {
            /* Hold each level past the delay; then require a full quiet
             * window (57*13 < 750 < 59*13) before staging the series. */
            scene_turn(64);
            lv_key_packet(HALF,0,FULL);
            scene_turn(64);
            lv_key_packet(0,0,HALF);
        } else lv_key_packet(0,0,HALF|FULL);
        ttl_ingress(0);
        retire_frame();
        ttl_report();
        if (shot+1==HISTORY_SHOTS) {
            scene_frame("release",main_swap,0);
            scene_turn(57); check_staged(prior);
            scene_turn(2); check_staged(prior+HISTORY_SHOTS);
            scene_turn(100);
        } else lv_turn(6);
        REQUIRE(fs_ops==io && !kv_creates && !kv_writes);
        scene_open();
        find_key("末次取样到提交|Sample to submit");
        scene_frame(frame_id(timing),alt_swap,0);
        if (shot+1==HISTORY_SHOTS) break;
        if (!shot) {
#ifdef KEEP_FIRST
            find_key("保留本次计时|Keep last timing"); tap(OK);
            scene_turn(80);
#endif
            change_choice("TTL 单拍|TTL single",D,2);
            change_choice("灯位标注|Flash setup",4,1);
        }
        REQUIRE(lv_key_packet(HALF,HALF,0)==HALF);
        lv_key_packet(0,0,HALF);
        lv_turn(8);
    }
    REQUIRE(fs_ops==io && !kv_creates && !kv_writes);
    for (unsigned i=0; host->state->mode==S1_UI_MODE_MENU; ++i) {
        REQUIRE(i<6);
        tap(128);
    }
    scene_turn(120);
    REQUIRE(kv_creates==1 && kv_writes==1);
    scene_open();
    find_key("闪光灯设置|Flash Settings"); tap(OK);
    find_key("最近 12 拍|Last 12 shots");
    scene_frame("saved",alt_swap,0);
}
