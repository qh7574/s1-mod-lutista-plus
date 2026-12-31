/* Two independent inputs: factory application events and a digital UART
 * accessory. This is a reduced capture scheduler, not a complete camera.
 * Use --lv-exposure --hotshoe ttl-one/ttl-two with the matching release. */
#include "ttl_input.h"
#ifndef SHOT_MODE
#define SHOT_MODE 2
#endif
#ifndef SHOT_POSITION
#define SHOT_POSITION 1
#endif
#ifndef SHOT_LIGHT
#define SHOT_LIGHT(i) (100u+(i)*10u)
#endif
enum { R=2, D=8, OK=16, HALF=256, FULL=512 };
static void tap(unsigned k) { scene_key(0,k); }

static const S1UiItem *find_key(const char *name)
{
    for (unsigned j=0;j<32;++j) {
        const S1UiItem *items[40];
        unsigned n=host->items(items,40), p=host->cursor();
        REQUIRE(p<n && n<=40);
        if (eq(items[p]->label,name)) return items[p];
        tap(D);
    }
    fail(__LINE__,name);
    return 0;
}
static void pick(const char *name, unsigned index)
{
    const S1UiItem *item=find_key(name);
    REQUIRE(item->type==S1_UI_ENUM && !*item->u.enm.val);
    tap(OK);
    for (unsigned k=0;k<index;++k) tap(D);
    tap(OK);
    REQUIRE(*item->u.enm.val==(int)index);
}
#ifdef SHOT_WALLPAPER
/* Actual image uploads on six independent swaps. A real display can
 * choose a smaller batch when a clock tick interrupts an upload. */
static void menu_photo(char prefix)
{
    REQUIRE(EXPECT_SKIN);
    scene_turn(4);
    unsigned fileio=fs_ops;
    for (int i=1;i<=6;++i) {
        char id[]="a-0";
        id[0]=prefix; id[2]='0'+i;
        scene_frame(id,main_swap,0);
        scene_turn(1);
    }
    REQUIRE(fs_ops==fileio);
}
#endif
static void configure(void)
{
    scene_open(); tap(R); tap(R); tap(OK);
    if (EXPECT_SKIN) tap(OK);
#ifdef SHOT_GUIDES
    REQUIRE(!EXPECT_SKIN);
    find_key("构图辅助|Composition Guides");
    tap(OK);
    pick("画幅线|Frame Lines",1);
    pick("构图网格|Guides",7);
    pick("安全区|Safe Areas",1);
    find_key("启用构图辅助|Enable Guides");
    tap(OK);
    tap(128);
#endif
#ifdef SHOT_WALLPAPER
    menu_photo('a');
    unsigned fileio=fs_ops;
    scene_frame("exposure",main_swap,0);
    find_key("流畅取景|Smooth Live View"); tap(OK);
    pick("环境光预览|Ambient preview", 1);
    scene_frame("smooth-setting",alt_swap,0);
    tap(128);
    REQUIRE(!host->state->nav_depth);
#endif
    find_key("闪光灯设置|Flash Settings");
#ifdef SHOT_WALLPAPER
    scene_frame("flash-row",main_swap,0);
    REQUIRE(fs_ops==fileio);
#endif
    tap(OK);
    const S1UiItem *on=find_key("回电提示|Ready indicator");
    REQUIRE(!*on->u.toggle.val);
    tap(OK);
    REQUIRE(*on->u.toggle.val);
    pick("TTL 单拍|TTL single",SHOT_MODE);
    pick("灯位标注|Flash setup",SHOT_POSITION);
    scene_frame("selected",alt_swap,0);
    REQUIRE(lv_key_packet(HALF,HALF,0)==HALF && host->state->mode==S1_UI_MODE_CLOSED);
    lv_key_packet(0,0,HALF);
    lv_turn(8);
}

static void ttl_start(void)
{
    lv_start(); lv_body(18,1,1);
#ifdef SHOT_WALLPAPER
    lv_dials(0,1024,5);
#else
    lv_dials(512,1024,5);
#endif
    lv_light(5*256,1);
    lv_turn(10);
}

static void ttl_press(const char *standby, const char *pressed)
{
    lamp_wait(2,2);
    /* Let the post-handshake publisher run, then stop on the same idle
     * transport edge as the camera's capture request. */
    for (unsigned i=0; i<5 || B(TTL_L); ++i) {
        REQUIRE(i<60);
        lamp_step();
    }
    scene_frame(standby,main_swap,0);
#ifdef SHOT_WALLPAPER
    lv_light(5*256,2);
    lv_turn(14);
    scene_frame("ambient-hold",main_swap,0);
#endif
    REQUIRE(lv_key_packet(HALF,HALF,0)==HALF);
#ifdef SHOT_WALLPAPER
    lv_turn(6);
    scene_frame("half",main_swap,0);
    for (unsigned i=0; i<6 || B(TTL_L); ++i) {
        REQUIRE(i<60);
        lamp_step();
    }
#endif
    ttl_ingress(0);
    unsigned full=lv_key_packet(HALF|FULL,FULL,0);
    REQUIRE(full==FULL);
    lv_expose();
    scene_frame(pressed,main_swap,0);
    ttl_context((full&FULL)!=0);
    ttl_observe();
    ttl_ingress(2);
    V0(0x00383932);
    REQUIRE(W(TTL_J+4));
    for(unsigned i=0;i<136u;++i) {
        ttl_tick_irq();
        ttl_sensor(SHOT_LIGHT(i));
        scene_turn(1);
        ttl_ae_turn();
        ttl_observe();
        if (W(TTL_G+0x278) || !W(TTL_G+0x280)) break;
    }
    for(unsigned i=0;i<4 && B(TTL_L)==2;++i) ttl_tick_irq();
}

static void ttl_report(void)
{
#ifdef TTL_LAST_ADDRESS
    for (unsigned i=0; i<16; ++i) metric("shoe record=", W(TTL_LAST_ADDRESS+4*i));
    metric("shoe errors-end=",W(0x026e6444));
#endif
}

#ifndef TTL_HISTORY_SCENE
static void run_scene(void)
{
    ttl_start();
    lamp_begin();
    V0(0x0051dbdc);
    ttl_sensor(100);
    configure();
    ttl_press("standby","full-press");
    lv_key_packet(0,0,HALF|FULL);
    ttl_ingress(0);
    lv_turn(6);
    scene_frame("release",main_swap,0);
    ttl_report();
    scene_open();
    REQUIRE(host->state->nav_depth==1);
#ifdef SHOT_WALLPAPER
    menu_photo('b');
#endif
    find_key("单拍状态|Single shot");
    scene_frame("outcome",alt_swap,0);
    find_key("末次取样到提交|Sample to submit");
    scene_frame("times",alt_swap,0);
    REQUIRE(!kv_creates && !kv_writes);
#ifdef KEEP_SHOT
    find_key("保留本次计时|Keep last timing");
    tap(OK);
    REQUIRE(!kv_creates && !kv_writes);
    for (unsigned i=0;host->state->mode==S1_UI_MODE_MENU;++i) {
        REQUIRE(i<6);
        tap(128);
    }
    REQUIRE(kv_creates==1 && kv_writes==1);
#endif
}
#endif
