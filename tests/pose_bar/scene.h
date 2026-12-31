/* MC892 release guest. Read menu descriptors for assertions only. All
 * mutations enter through the manual, hardware filter or touch message. */
enum { LEFT=1, RIGHT=2, UP=4, DOWN=8, SET=16, DISP=64, BACK=128, HALF=256, FULL=512,
       FN2=1u<<20, WB=1u<<24, EV=1u<<25 };
static void tap(unsigned bit) { scene_key(0, bit); }
static void frame(const char *name) { scene_frame(name, main_swap, 0); }

static const S1UiItem *row(const char *name)
{
    const S1UiItem *rows[32], *path[S1_UI_NAV_DEPTH];
    for (unsigned i=0; i<32; ++i) {
        unsigned n=host->items(rows,32), p=host->cursor();
        REQUIRE(p<n && host->state->mode==S1_UI_MODE_MENU);
        if (!host->menu_path(path) && eq(rows[p]->label,name)) return rows[p];
        tap(DOWN);
    }
    fail(__LINE__,name);
}

static void pick(const S1UiItem *it, unsigned target)
{
    tap(SET);
    uint16_t pos;
    for (unsigned i=0;;++i) {
        REQUIRE(i<host->count(it) && host->picker(&pos)==it);
        if (pos==target) break;
        tap(pos<target ? DOWN : UP);
    }
    tap(SET);
}

static void packet(uint32_t *p)
{
    unsigned io=fs_ops;
    LINK(S1_SITE_KEY_FILTER_A,void (*)(void *))(p);
    REQUIRE(fs_ops==io && !kv_creates && !kv_writes);
}

static void hold(unsigned bit, unsigned ticks, int bound, int poll)
{
    unsigned io=fs_ops;
    uint32_t p[22]={bit,bit};
    packet(p);
    REQUIRE(p[0]==p[1] && p[1]==(bound ? 0 : bit));
    scene_turn(ticks);
    if (poll) {
        memset(p,0,sizeof p); p[0]=bit; packet(p);
        REQUIRE(!p[0] && !p[1]);
    }
    memset(p,0,sizeof p); p[3]=bit; packet(p);
    REQUIRE(p[0]==p[1] && p[1]==(bound && ticks<40 ? bit : 0));
    REQUIRE(p[3]==(bound ? 0 : bit) && fs_ops==io);
    metric("pose hold mask=",bit);
    metric("pose hold ticks=",ticks);
    metric("pose short delivered=",p[1]);
}

/* The last packet can arrive after a complete shutter cycle. */
static void shutter_during_hold(void)
{
    uint32_t p[22]={FN2,FN2}; packet(p);
    REQUIRE(!p[0] && !p[1]);
    scene_turn(25);
    memset(p,0,sizeof p); p[0]=FN2|FULL; p[1]=FULL; packet(p);
    REQUIRE(p[1]==FULL && p[0]==FULL && host->state->mode==S1_UI_MODE_CLOSED);
    memset(p,0,sizeof p); p[0]=FN2; p[3]=FULL; packet(p);
    REQUIRE(p[3]==FULL);
    scene_turn(17);
    memset(p,0,sizeof p); p[3]=FN2; packet(p);
    metric("mode after overlapping release=",host->state->mode);
    REQUIRE(!p[1] && host->state->mode==S1_UI_MODE_CLOSED);
}

static void shutter(unsigned mask)
{
    uint32_t p[22]={mask,mask};
    packet(p);
    REQUIRE(p[0]==mask && p[1]==mask && host->state->mode==S1_UI_MODE_CLOSED);
    metric("pose shutter delivered=",p[1]);
    memset(p,0,sizeof p); p[3]=mask; packet(p);
    REQUIRE(p[3]==mask);
}

static void touch(unsigned x, unsigned y, unsigned phase, int captured)
{
    unsigned io=fs_ops;
    H(S1_RAM_TOUCH_PKT)=x*640/1024; H(S1_RAM_TOUCH_PKT+2)=y*480/682;
    H(S1_RAM_TOUCH_PKT+8)=phase; H(S1_RAM_TOUCH_PKT+18)=0;
    LINK(S1_SITE_TOUCH_MSG_FREE,void (*)(void *))(0);
    REQUIRE(H(S1_RAM_TOUCH_PKT+8)==(captured ? 0 : phase) && fs_ops==io);
}

static void click(unsigned x, unsigned y) { touch(x,y,1,1); touch(x,y,2,1); }

static void run_scene(void)
{
    const char *shortcut="姿态浮窗快捷键|Pose Float Hotkey";
    const char *quick="浮窗呼出快捷键|Float Hotkey";
    hold(FN2,41,0,0);
    frame("default-off");
    scene_open();
    if (EXPECT_SKIN) {
        tap(RIGHT); tap(RIGHT); tap(SET); tap(UP); tap(SET); /* TOOLS / Hotkeys */
    } else {
        tap(SET);
        pick(row(quick),4); /* Bind LUT to WB through the ordinary picker. */
        scene_key(1,2); scene_key(1,2);
        row("快速浮窗呼出开关|Live View Quick Float"); tap(SET);
    }
    REQUIRE(host->state->active_tab==2);
    const S1UiItem *direct=row(shortcut);
    REQUIRE(direct->type==S1_UI_PICKER && !*direct->u.picker.val && direct->persist_id==28);
    frame("hotkeys");
    pick(direct,2);
    REQUIRE(*direct->u.picker.val==2);
    frame("bound");
    if (!EXPECT_SKIN) {
        pick(direct,6); /* An occupied key must not clear the valid Fn2 binding. */
        REQUIRE(*direct->u.picker.val==2);
        frame("busy"); scene_turn(80);
    } else {
        tap(BACK); tap(DOWN); tap(DOWN); tap(SET); /* same value under composition */
    }
    row("姿态引导|Pose Guide"); tap(SET);
    const S1UiItem *bind=row(shortcut);
    REQUIRE(bind->type==S1_UI_ENUM && bind->u.enm.val==direct->u.picker.val && *bind->u.enm.val==2);
    scene_frame("assigned",alt_swap,0);
    shutter(FULL);
    hold(FN2,39,1,1);
    frame("short");
    hold(FN2,40,1,1);
    REQUIRE(host->state->mode==S1_UI_MODE_FLOAT && host->state->active_float_idx==2);
    frame("entered");
    touch(512,341,1,0); touch(512,341,2,0); /* Native Touch AF/AE. */
    touch(950,26,1,1); touch(512,341,3,1); touch(950,26,2,1); /* Cancel drag. */
    tap(RIGHT); frame("next");
    tap(LEFT); frame("previous");
    if (EXPECT_SKIN) {
        click(760,26); frame("single-library");
        tap(BACK); scene_open();
        row("自定义模板|Custom Templates"); tap(SET);
        row("载入自定义|Load Custom"); tap(SET); scene_turn(1);
        REQUIRE(host->count(row("外置模板|Card Pose"))==13);
        shutter(FULL);
        hold(FN2,41,1,0); frame("two-libraries");
        scene_key(1,2); scene_key(1,2); tap(SET); frame("card");
        scene_key(2,2); frame("card-next");
        click(64,26); frame("card-prev");
        shutter(HALF|FULL); frame("card-hidden");
        hold(FN2,40,1,0); click(760,26); frame("builtin");
        click(950,26); frame("cleared");
    } else {
        tap(LEFT); frame("wrap");
        tap(DOWN); frame("focus-move");
        tap(RIGHT); frame("focus-mirror");
        tap(SET); frame("key-mirror");
        scene_key(1,4); frame("unmirror");
        scene_key(2,2); frame("focus-turn");
        scene_key(1,8); frame("dial-turn");
        scene_key(1,4);
        click(95,651); frame("moving");
        touch(512,341,1,1); touch(572,301,3,1); touch(572,301,2,1);
        frame("dragged");
        touch(572,301,1,1); touch(512,341,3,1); touch(512,341,2,1);
        tap(SET); frame("placed");
        click(982,651); frame("larger");
        click(916,651); frame("percent");
        click(838,651); frame("smaller");
        touch(512,341,1,0); touch(512,341,2,0);
        click(310,651); frame("touch-mirror");
        click(580,26); frame("mirror");
        click(712,651); frame("amber");
        click(521,651); click(840,651); frame("adjusted");
        tap(DISP); frame("peek"); tap(DISP);
        shutter(HALF); frame("half");
        hold(FN2,41,1,0); frame("reopened");
        hold(FN2,40,1,0); frame("toggled");
        hold(FN2,40,1,0); tap(RIGHT); frame("moved");
        shutter(FULL); frame("full");
        hold(FN2,40,1,0); shutter_during_hold(); frame("overlap");
        hold(FN2,40,1,0); hold(WB,39,1,1); hold(WB,40,1,0);
        REQUIRE(host->state->mode==S1_UI_MODE_FLOAT && host->state->active_float_idx==0);
        frame("lut-wb");
        hold(FN2,41,1,0); frame("swap-back");
        scene_key(1,2); scene_key(1,2); tap(SET); frame("cleared");
        hold(EV,40,1,0); frame("tools-ev"); shutter(FULL);
        scene_open(); row("加入快捷浮窗|Show in Quick Float"); tap(SET); tap(BACK);
        pick(row(quick),1); /* An ordinary binding added later must also win. */
        REQUIRE(!*bind->u.enm.val);
        shutter(FULL); scene_turn(80);
        hold(FN2,40,1,0); frame("tools-fn2");
        tap(DOWN); tap(RIGHT); shutter(FULL); frame("legacy-kept");
    }
    REQUIRE(host->state->mode==S1_UI_MODE_CLOSED && !kv_creates && !kv_writes);
}
