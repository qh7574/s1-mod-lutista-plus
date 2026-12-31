/* A single producer (native meter) and a non-waiting uiTSK reader.
 * Keep TTL1 byte-for-byte; the separately retained AET1 is never part of
 * the ring. All KV operations here are RAM-only. */
#ifndef S1_FLASH_HISTORY_H
#define S1_FLASH_HISTORY_H

#define HISTORY_MAGIC 0x31485454u /* TTH1 */
#define HISTORY_KEY "ttl_history"
#define HISTORY_CAP 12u

typedef struct {
    uint32_t magic;
    uint16_t count, next;
    FlashTiming shots[HISTORY_CAP];
} FlashHistory;

_Static_assert(sizeof(FlashHistory)==776 && sizeof(FlashHistory)<=S1_KV_MAX_VAL_BYTES,
               "TTH1 layout and single-value limit");
_Static_assert(sizeof(FlashHistory)+sizeof(FlashTiming)+sizeof(FlashAeHistory)+
               3*sizeof(int32_t)<=S1_KV_MOD_QUOTA, "flash KV quota including all settings");

static FlashHistory history, history_copy;
static uint32_t history_rev, history_staged, history_saved;
static int history_enabled, history_full;

static int history_record_ok(const FlashTiming *s) {
    unsigned f=s->flags;
    if (s->magic!=0x314c5454u || !s->seq || !(f&T_RECORDED) || s->position>POS_REMOTE ||
        !s->mode || s->mode>TTL_PRIORITY || s->wait1>s->turns || s->wait2>s->turns-s->wait1)
        return 0;
    if (f&T_LOST) return !(f&T_SUBMITTED);
    return (f&(T_SUBMITTED|T_FIRST|T_AMBIENT))==(T_SUBMITTED|T_FIRST|T_AMBIENT) &&
        s->entry-s->start<5000u && s->first-s->entry<=s->last-s->entry &&
        s->last-s->entry<5000u && s->finish-s->last<5000u;
}

/* Called once before enabling the observer. Never publish a restored row as
 * the current shot or silently overwrite a different format. */
static int history_restore(void) {
    uint32_t len=0;
    if (kv<0 || !sdk->kv_get_blob || !sdk->kv_set_blob) return 0;
    int rc=sdk->kv_get_blob(kv,HISTORY_KEY,&history,sizeof history,&len);
    if (rc==S1_KV_ERR_NOT_FOUND) {
        history.magic=HISTORY_MAGIC;
        return 1;
    }
    if (rc!=S1_KV_OK || len!=sizeof history || history.magic!=HISTORY_MAGIC ||
        !history.count || history.count>HISTORY_CAP || history.next>=HISTORY_CAP ||
        (history.count<HISTORY_CAP && history.next!=history.count)) return 0;
    uint32_t previous=0;
    unsigned slot=history.count==HISTORY_CAP ? history.next : 0;
    for (unsigned i=0;i<history.count;++i) {
        const FlashTiming *s=&history.shots[slot];
        if (!history_record_ok(s) || (i && (int32_t)(s->seq-previous)<=0)) return 0;
        previous=s->seq;
        if (++slot==HISTORY_CAP) slot=0;
    }
    trigger.id=previous;
    return 1;
}

static void history_append(const FlashTiming *s) {
    if (!history_enabled) return;
    uint32_t rev=__atomic_load_n(&history_rev,__ATOMIC_RELAXED);
    __atomic_store_n(&history_rev,rev+1u,__ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    unsigned slot=__atomic_load_n(&history.next,__ATOMIC_RELAXED);
    unsigned n=__atomic_load_n(&history.count,__ATOMIC_RELAXED);
    for (unsigned i=0;i<16;++i)
        __atomic_store_n(&history.shots[slot].words[i],s->words[i],__ATOMIC_RELAXED);
    __atomic_store_n(&history.next,slot+1u==HISTORY_CAP ? 0 : slot+1u,__ATOMIC_RELAXED);
    if (n<HISTORY_CAP) __atomic_store_n(&history.count,n+1u,__ATOMIC_RELAXED);
    __atomic_store_n(&history_rev,rev+2u,__ATOMIC_RELEASE);
}

static int history_service(unsigned event) {
    if (event==S1_FLASH_LOG_SAVED) {
        __atomic_store_n(&history_saved,history_staged,__ATOMIC_RELEASE);
        return S1_KV_OK;
    }
    if (event==S1_FLASH_LOG_PENDING && !ttl_mode) return 0;
    /* Release can precede the last native meter turn. Match the trigger
     * acceptance window in observe_meter; never poll for a missing shot. */
    int pending=__atomic_load_n(&pending_key,__ATOMIC_ACQUIRE) && now_ms()-trigger.ms<3000u;
    uint32_t rev=__atomic_load_n(&history_rev,__ATOMIC_ACQUIRE);
    if (event==S1_FLASH_LOG_PENDING) return pending || rev!=history_staged;
    /* The V2.40 dispatcher raises +0x24 at 0x383a5e and clears it at
     * 0x383a9e. This is a busy veto, not permission to write to storage. */
    if (pending || (rev&1u) || shutting_down() || (ttl_mode && rd32(FLASH_APP+0x24)))
        return S1_KV_ERR_IO;
    if (rev==history_staged) return S1_KV_OK;
    history_copy.magic=HISTORY_MAGIC;
    history_copy.next=__atomic_load_n(&history.next,__ATOMIC_RELAXED);
    history_copy.count=__atomic_load_n(&history.count,__ATOMIC_RELAXED);
    for (unsigned i=0;i<history_copy.count;++i)
        for (unsigned j=0;j<16;++j)
            history_copy.shots[i].words[j]=__atomic_load_n(&history.shots[i].words[j],__ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&history_rev,__ATOMIC_RELAXED)!=rev) return S1_KV_ERR_IO;
    int rc=sdk->kv_set_blob(kv,HISTORY_KEY,&history_copy,sizeof history_copy);
    __atomic_store_n(&history_full,rc!=S1_KV_OK,__ATOMIC_RELEASE);
    if (rc==S1_KV_OK) history_staged=rev;
    return rc;
}
#endif
