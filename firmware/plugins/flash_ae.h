/* MC892 V2.40, first native AE check only. An opt-in timing record is
 * bounded by a single 1024-byte KV value. No memory addresses on disk. */
#ifndef S1_FLASH_AE_H
#define S1_FLASH_AE_H
#define AE_LIMIT 21u
#define AE_REQUEST 0x0276a56cu
#define AE_SOURCE  0x02c1adc0u

typedef struct {
    uint16_t dt;
    uint8_t accepted, phase;
    uint32_t issued_key, request_key, frame_key, source_key;
    int16_t request[3], published[3], upstream[3];
    uint16_t detail, source_detail;
    uint8_t source_phase, consistent;
} FlashAeRow;
typedef struct {
    FlashTiming parent;
    uint32_t magic, total;
    FlashAeRow rows[AE_LIMIT];
} FlashAeHistory;
_Static_assert(sizeof(FlashAeRow)==44 && sizeof(FlashAeHistory)<=S1_KV_MAX_VAL_BYTES,
               "bounded AET1 record");
static FlashAeHistory ae_log;

static void sample_ae(uintptr_t a, unsigned accepted) {
    /* Capture only in the explicit timing mode. The priority path does no
     * diagnostic copying. A changed source is not a coherent observation. */
    if (active_shot.mode!=TTL_TIMING || ae_log.total==0xffffffffu) return;
    uint32_t n=ae_log.total++;
    FlashAeRow *r=&ae_log.rows[n<AE_LIMIT?n:AE_LIMIT-1u];
    uint32_t age=now_ms()-active_shot.start;
    r->dt=(uint16_t)(age>65535 ? 65535 : age);
    r->accepted=(accepted==1);
    r->phase=rd8(a+0xc2c);
    r->detail=rd16(a+0xc2e);
    r->issued_key=rd32(a+0x1e4);
    r->request_key=rd32(AE_REQUEST+8);
    r->frame_key=rd32(a+0xbb0);
    r->source_key=rd32(AE_SOURCE+0x120);
    r->source_phase=rd8(AE_SOURCE+0x18e);
    r->source_detail=rd16(AE_SOURCE+0x190);
    for (unsigned j=0;j<3;++j) r->request[j]=(int16_t)rd16(AE_REQUEST+2*j);
    r->published[0]=(int16_t)rd16(FLASH_APP+0x60a);
    r->published[1]=(int16_t)rd16(FLASH_APP+0x60e);
    r->published[2]=(int16_t)rd16(FLASH_APP+0x610);
    r->upstream[0]=(int16_t)rd16(AE_SOURCE+0x1e);
    r->upstream[1]=(int16_t)rd16(AE_SOURCE+0x18c);
    r->upstream[2]=(int16_t)rd16(AE_SOURCE+0x22);
    r->consistent=r->phase==r->source_phase && r->detail==r->source_detail &&
        r->frame_key==r->source_key && r->source_key==rd32(AE_SOURCE+0x120) &&
        r->source_phase==rd8(AE_SOURCE+0x18e) && r->source_detail==rd16(AE_SOURCE+0x190);
}

static int save_ae(const FlashTiming *parent) {
    if (parent->mode!=TTL_TIMING || !ae_log.total) {
        if (sdk->kv_del) (void)sdk->kv_del(kv,"ae_first");
        return 1;
    }
    unsigned n=ae_log.total<AE_LIMIT ? ae_log.total : AE_LIMIT;
    ae_log.parent=*parent;
    ae_log.magic=0x31544541; /* AET1 */
    return sdk->kv_set_blob(kv,"ae_first",&ae_log,
        offsetof(FlashAeHistory,rows)+n*sizeof(FlashAeRow))==S1_KV_OK;
}
#endif
