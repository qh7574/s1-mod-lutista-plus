/* Same scene is used with the original and candidate packaged ARM binaries. */
enum { FLASH_RIGHT=2, FLASH_DOWN=8, FLASH_SET=16, FLASH_BACK=128,
       FLASH_HALF=256, FLASH_FULL=512, FLASH_FN1=1u<<19 };

static void flash_tap(unsigned key) { scene_key(0,key); }

static void flash_edge(const char *label, unsigned held, unsigned press, unsigned release)
{
    uint32_t pkt[22] = {held, press, 0, release};
    unsigned opens = kv_creates, written = kv_writes;
    LINK(S1_SITE_KEY_FILTER_A,void (*)(void *))(pkt);
    REQUIRE(pkt[0] == held && pkt[1] == press && !pkt[2] && pkt[3] == release);
    out("forwarded "); out(label); out("\n");
    metric("  held=",pkt[0]); metric("  press=",pkt[1]); metric("  release=",pkt[3]);
    metric("  KV opens on edge=",kv_creates-opens);
    metric("  KV writes on edge=",kv_writes-written);
}

static void flash_edit(unsigned value)
{
    scene_open();
    if (host->state->active_tab != 2) {
        REQUIRE(host->state->active_tab == 0);
        flash_tap(FLASH_RIGHT); flash_tap(FLASH_RIGHT); flash_tap(FLASH_SET);
    }
    REQUIRE(host->state->active_tab == 2);
    const S1UiItem *items[64];
    for (unsigned i=0; i<64; ++i) {
        unsigned count=host->items(items,64), cursor=host->cursor();
        REQUIRE(count && count<=64 && cursor<count);
        const S1UiItem *it=items[cursor];
        if (it->type == S1_UI_SUBPAGE && eq(it->label,"构图辅助|Composition Guides")) {
            flash_tap(FLASH_SET);
            continue;
        }
        if (it->persist_id == 6) { /* Same switch in the baseline root and the new page. */
            REQUIRE(it->type == S1_UI_TOGGLE);
            if ((unsigned)*it->u.toggle.val != value) flash_tap(FLASH_SET);
            REQUIRE((unsigned)*it->u.toggle.val == value);
            if (host->state->nav_depth) flash_tap(FLASH_BACK);
            return;
        }
        flash_tap(FLASH_DOWN);
    }
    fail(__LINE__,"composition guide control missing");
}

static void flash_open_float(void)
{
    uint32_t pkt[22] = {FLASH_FN1,FLASH_FN1};
    LINK(S1_SITE_KEY_FILTER_A,void (*)(void *))(pkt);
    scene_turn(40);
    memset(pkt,0,sizeof pkt);
    pkt[3]=FLASH_FN1;
    LINK(S1_SITE_KEY_FILTER_A,void (*)(void *))(pkt);
    REQUIRE(host->state->mode == S1_UI_MODE_FLOAT);
}

static void run_scene(void)
{
    scene_frame("live",main_swap,0);
    flash_open_float();
    const S1UiItem *items[32];
    unsigned n=host->items(items,32), cur=host->cursor();
    REQUIRE(n && cur<n && eq(items[cur]->label,"LUT开关|LUT") &&
            items[cur]->type == S1_UI_TOGGLE && !*items[cur]->u.toggle.val);
    flash_tap(FLASH_DOWN); flash_tap(FLASH_SET);
    REQUIRE(*items[cur]->u.toggle.val);
    scene_frame("float",main_swap,0);
    flash_edge("float-half",FLASH_HALF,FLASH_HALF,0);
    REQUIRE(host->state->mode == S1_UI_MODE_CLOSED);
    flash_edge("float-half-up",0,0,FLASH_HALF);
    scene_frame("after-float",main_swap,0);
    metric("fixture FS RPC ready=",W(S1_FW_STORAGE_RPC_READY_VA));
    scene_turn(70);
    metric("KV after half-only quiet=",kv_writes);

    flash_edit(1);
    scene_frame("menu",alt_swap,0);
    flash_edge("half-down", FLASH_HALF, FLASH_HALF,0);
    REQUIRE(host->state->mode == S1_UI_MODE_CLOSED);
    scene_turn(70);
    flash_edge("full-down", FLASH_HALF|FLASH_FULL,FLASH_FULL,0);
    flash_edge("full-up", FLASH_HALF,0,FLASH_FULL);
    scene_turn(70);
    flash_edge("half-up",0,0,FLASH_HALF);
    scene_frame("after-half-full",main_swap,0);
    metric("KV after half-full=",kv_writes);
    scene_turn(120);
    metric("KV after half-full quiet=",kv_writes);
    flash_edit(0);
    flash_edge("direct-full",FLASH_FULL,FLASH_FULL,0);
    REQUIRE(host->state->mode == S1_UI_MODE_CLOSED);
    flash_edge("direct-full-up",0,0,FLASH_FULL);
    scene_frame("after-direct-full",main_swap,0);
    flash_edit(0);
    flash_tap(FLASH_BACK);
    REQUIRE(host->state->mode == S1_UI_MODE_CLOSED);
    metric("KV after manual close=",kv_writes);
}
