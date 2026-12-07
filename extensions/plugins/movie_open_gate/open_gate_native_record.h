/* SPDX-License-Identifier: MIT */
#include "movie_raster.h"

enum {
    OG_RECORD_SLOTS=10u, OG_RECORD_MIN_SLOTS=2u, OG_RECORD_NO_SLOT=OG_RECORD_SLOTS,
    OG_RECORD_QUEUE=0xb1f58e04u,
    OG_RECORD_MUTEX=0xb1811778u, OG_RECORD_LAST=0xb1d41ca0u,
    OG_RECORD_BATCH=LIVE_CODEC_STATE+0x40u, OG_RECORD_QUEUE_SLOTS=60u,
    OG_RECORD_EVENTS=0xb1f58dd8u, OG_RECORD_DRIVER=LIVE_CODEC_STATE+0x34u,
    OG_RECORD_NOTICE=0x104a22f5u, OG_RECORD_MODE=LIVE_CODEC_PARAMS+0x10u,
    OG_RECORD_LANE=0xb1d41f08u, OG_RECORD_TASK_SLOT=0xb1f58dfcu,
    OG_RECORD_TASK_NATIVE=0x10485e77u, OG_RECORD_ARGS=0xb1f58e50u, OG_RECORD_GROUP=3u
};
static struct {u32 owner,y,uses,pending,repeated;} og_record_frames[OG_RECORD_SLOTS];
static u32 og_record_count,og_record_timeout,og_record_busy,og_record_latest;
static u32 og_record_last_request,og_record_notice_slot,og_record_mode,og_record_mode_changed;
static u32 og_record_drain_pending;
/* A preview job borrows one already-copied recorder input until its read ends. */
static u32 og_full_pin;
static void og_full_offer(u32 slot);

static void og_record_discard(void)
{
    for (u32 i=0;i<og_record_count;++i) {
        if (i+1u==og_record_timeout) continue;
        CALL(0x1034fe7fu,void,u32)(og_record_frames[i].owner);
    }
    og_record_count=0;
}

static void og_record_neutral(u32 y)
{
    for (u32 a=y;a<y+NATIVE_2K_UV;a+=4u) WORD(a)=0x10101010u;
    for (u32 a=y+NATIVE_2K_UV;a<y+NATIVE_2K_SLOT;a+=4u) WORD(a)=0x80808080u;
    CALL(0x1034fa5du,void,u32,u32)(y,NATIVE_2K_SLOT);
}

static int og_record_prepare(void)
{
    while (og_record_count<OG_RECORD_SLOTS) {
        const u32 i=og_record_count;
        const u32 y=live_alloc(NATIVE_2K_SLOT,512u,&og_record_frames[i].owner);
        if (!y) break;
        og_record_frames[i].y=y;
        og_record_neutral(y);
        ++og_record_count;
    }
    return og_record_count>=OG_RECORD_MIN_SLOTS;
}

static void og_record_reset_inputs(void)
{
    og_record_latest=0;
    og_record_last_request=0;
    og_record_drain_pending=0;
    for (u32 i=0;i<og_record_count;++i) {
        og_record_frames[i].uses=0;
        store(&og_record_frames[i].pending,0u);
        store(&og_record_frames[i].repeated,0u);
    }
}

static int og_record_ready(void)
{
    if (og_record_count<OG_RECORD_MIN_SLOTS || !raster_ready() ||
        !load(&native_pool_ready) || WORD(PENDING_STOP)) return 0;
    const u32 arena=native_encoder_arena(WORD(NATIVE_A8_HANDLE));
    if (!arena || WORD(arena+4u)!=NATIVE_REGION_BASE || WORD(arena+8u)!=NATIVE_REGION_MIN ||
        WORD(arena+0xcu)!=NATIVE_2K_SLOT || WORD(NATIVE_POOL_TABLE+0x34u) ||
        WORD(NATIVE_POOL_TABLE+0x30u)!=NATIVE_REGION_BASE+NATIVE_REGION_MIN) return 0;

    /* The original arena still owns the entire range. Native frame lookup
     * wraps at the reduced slot count and cannot reach this codec workspace. */
    const u32 slots=WORD(arena+0x10u);
    if (slots!=(NATIVE_REGION_MIN-LIVE_WORK_BYTES)/NATIVE_2K_SLOT) return 0;
    const u32 workspace=NATIVE_REGION_BASE+slots*NATIVE_2K_SLOT;
    if (!z72_raw_identity_span(workspace,LIVE_WORK_BYTES)) return 0;
    live_workspace=workspace;
    return 1;
}

static void og_record_task(u32 events)
{
    const int trace=(events&0x1f87u) && load(&og_record_trace[OG_REC_START_US]) &&
        !load(&og_record_trace[OG_REC_FINISH_US]);
    if (trace) {
        __atomic_fetch_or(&og_record_trace[OG_REC_TASK_EVENTS],events,__ATOMIC_RELAXED);
        if ((events&0x86u) && !load(&og_record_trace[OG_REC_FIRST_STOP_EVENTS])) {
            store(&og_record_trace[OG_REC_FIRST_STOP_EVENTS],events);
            og_trace_record_time(OG_REC_STOP_US);
        }
    }
    /* 0x104862aa copies these private arguments. 0x10485cb4 consumes
     * the same copy for both MOV_CDC configuration and recorder dispatch. */
    if ((events&7u)==1u && load(&state)==WIDE && load(&raw_kept) &&
        !load(&return_stopped) && !load(&og_record_mode_changed) &&
        !BYTE(RAW_ENCODER_PHASE) && !WORD(PENDING_STOP) && !BYTE(OG_RECORD_ARGS+0x58u) &&
        !BYTE(OG_RECORD_ARGS+0x64u) && BYTE(OG_RECORD_ARGS+0x65u)==1u &&
        BYTE(OG_RECORD_ARGS+0x66u)==1u && BYTE(OG_RECORD_ARGS+0x67u)==3u &&
        !WORD(OG_RECORD_ARGS+0x70u) && og_record_ready()) {
        BYTE(OG_RECORD_ARGS+0x65u)=0;
        store(&og_record_mode_changed,1u);
    }
    CALL(OG_RECORD_TASK_NATIVE,void,u32)(events);
    if (trace) {
        /* 0x10485e76 latches the native reason in these two bytes. */
        const u32 a=BYTE(RAW_ENCODER_PHASE+1u), b=BYTE(RAW_ENCODER_PHASE+2u);
        if (a) store(&og_record_trace[OG_REC_ENCODER_DETAIL_A],a);
        if (b) store(&og_record_trace[OG_REC_ENCODER_DETAIL_B],b);
        if ((events&4u) && !BYTE(RAW_ENCODER_PHASE)) og_trace_record_time(OG_REC_FINISH_US);
    }
}

static int og_record_try_lock(u32 mutex)
{
    const int id=(int)WORD(mutex);
    return id>0 && CALL(0x101046f8u,int,u32,u32)((u32)id,0u)==0;
}

static int og_record_batch_valid(u32 batch)
{
    return known_ram(batch,0x52u) && WORD(batch)==OG_RECORD_GROUP && HALF(batch+0x50u)==NATIVE_2K_PITCH;
}

static int og_record_batch_owns(u32 batch,u32 y)
{
    if (!batch) return 0;
    if (!og_record_batch_valid(batch)) return 1;
    for (u32 i=0;i<OG_RECORD_GROUP;++i) if (WORD(batch+8u+12u*i)==y) return 1;
    return 0;
}

static int og_record_phase_matches(u32 mode)
{
    const u32 phase=BYTE(LIVE_CODEC_STATE);
    return (mode==0u && phase==2u) || (mode==1u && phase==4u);
}

static void og_record_ack(u32 batch,u32 mode)
{
    if (!og_record_batch_valid(batch)) return;
    /* Mode 1 can fill missing entries from the last source. Credit at most
     * one use for each address and keep the group-tail address leased. */
    const u32 fallback=mode ? WORD(batch+32u) : 0u;
    for (u32 i=0;i<og_record_count;++i) {
        const u32 y=og_record_frames[i].y;
        if (y==fallback || (mode && load(&og_record_frames[i].repeated))) continue;
        u32 matches=0;
        for (u32 frame=0;frame<OG_RECORD_GROUP;++frame) {
            const u32 planes=batch+8u+12u*frame;
            if (WORD(planes)==y && WORD(planes+4u)==y+NATIVE_2K_UV) ++matches;
        }
        const u32 consumed=mode && matches ? 1u : matches;
        u32 *const pending=&og_record_frames[i].pending;
        u32 left=load(pending);
        if (consumed && consumed<=left)
            __atomic_compare_exchange_n(pending,&left,left-consumed,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
    }
}

static u32 og_record_notice(u32 device,u32 notice)
{
    if (load(&og_record_notice_slot)==device+4u && known_ram(notice&~3u,4u) &&
        !BYTE(OG_RECORD_LANE)) {
        const u32 mode=BYTE(OG_RECORD_MODE), type=BYTE(notice);
        if (og_record_phase_matches(mode) && (type==2u || type==3u)) {
            const u32 lane=type-2u;
            if (mode || WORD(OG_RECORD_LANE+4u+4u*lane)==1u)
                og_record_ack(WORD(OG_RECORD_BATCH+4u*lane),mode);
        }
    }
    return CALL(OG_RECORD_NOTICE,u32,u32,u32)(device,notice);
}

static void og_record_attach_notice(void)
{
    const u32 driver=WORD(OG_RECORD_DRIVER);
    og_record_mode=BYTE(OG_RECORD_MODE);
    if (!known_ram(driver,0x44u) || og_record_mode>1u) return;
    if (z72_movie_hook_replace(driver+4u,OG_RECORD_NOTICE,(u32)og_record_notice)) {
        store(&og_record_notice_slot,driver+4u);
    }
}

static void og_record_detach_notice(void)
{
    const u32 slot=__atomic_exchange_n(&og_record_notice_slot,0u,__ATOMIC_ACQ_REL);
    if (!slot || slot!=WORD(OG_RECORD_DRIVER)+4u) return;
    z72_movie_hook_replace(slot,(u32)og_record_notice,OG_RECORD_NOTICE);
}

static int og_record_queue_owns(u32 entries,u32 y)
{
    for (u32 i=0;i<OG_RECORD_QUEUE_SLOTS;++i) {
        const u32 entry=entries+i*8u;
        if (!WORD(entry)) continue;
        const u32 descriptor=WORD(entry+4u);
        if (!known_ram(descriptor,32u)) return -1;
        if (WORD(descriptor+0x14u)==y) return 1;
    }
    return 0;
}

static u32 og_record_slot(void)
{
    u32 slot=OG_RECORD_NO_SLOT, early=OG_RECORD_NO_SLOT;
    if (!og_record_try_lock(OG_RECORD_MUTEX)) return slot;
    if (og_record_try_lock(OG_RECORD_QUEUE+0x20u)) {
        const u32 entries=WORD(OG_RECORD_QUEUE+0x10u);
        if (WORD(OG_RECORD_QUEUE)==2u && WORD(OG_RECORD_QUEUE+4u)==OG_RECORD_QUEUE_SLOTS &&
            WORD(OG_RECORD_QUEUE+8u)==32u && known_ram(entries,OG_RECORD_QUEUE_SLOTS*8u)) {
            const u32 hook=load(&og_record_notice_slot);
            const u32 mode=BYTE(OG_RECORD_MODE);
            const int can_reclaim=hook && hook==WORD(OG_RECORD_DRIVER)+4u &&
                WORD(hook)==(u32)og_record_notice && mode==og_record_mode &&
                og_record_phase_matches(mode);
            for (u32 i=0;i<og_record_count;++i) {
                if (i==og_record_latest) continue;
                if (load(&og_full_pin)==i+1u) continue;
                const u32 y=og_record_frames[i].y;
                if (!og_record_frames[i].uses) {
                    slot=i;
                    break;
                }
                if (WORD(OG_RECORD_LAST)==y || og_record_batch_owns(WORD(OG_RECORD_BATCH),y) ||
                    og_record_batch_owns(WORD(OG_RECORD_BATCH+4u),y)) continue;
                const int queued=og_record_queue_owns(entries,y);
                if (!queued) {
                    slot=i;
                    break;
                }
                if (queued>0 && early==OG_RECORD_NO_SLOT && can_reclaim && !load(&og_record_frames[i].pending) &&
                    (!mode || !load(&og_record_frames[i].repeated))) early=i;
            }
        }
        CALL(0x10360f13u,void,u32)(OG_RECORD_QUEUE+0x20u);
    }
    CALL(0x10360f13u,void,u32)(OG_RECORD_MUTEX);
    if (slot==OG_RECORD_NO_SLOT && early!=OG_RECORD_NO_SLOT) {
        slot=early;
    }
    return slot;
}

static u32 og_record_plane(u32 source,u32 dest,u32 rows)
{
    raster.format=1u;
    raster.src_pitch=MIPU_PITCH;
    raster.width=MIPU_WIDTH;
    raster.dst_pitch=NATIVE_2K_PITCH;
    raster.rows=(unsigned short)rows;
    raster.source=source;
    raster.dest=dest;
    CALL(0x103610d3u,void,u32 *,u32)(&raster_event,3u);
    CALL(0x10389f7du,void,void *)(&raster_message);
    return raster_wait(12u);
}

static int og_record_copy(u32 slot,u32 source)
{
    if (og_record_timeout || !raster_ready()) return 0;
    if (BYTE(RASTER_MODE)==1u) {
        if ((int)WORD(RASTER_GATE)<=0 || !CALL(0x10360f2fu,int,u32,u32)(RASTER_GATE,1u)) {
            return 0;
        }
        CALL(0x10360f13u,void,u32)(RASTER_GATE);
    }
    if (!CALL(0x10360f2fu,int,u32,u32)(RASTER_LOCK,1u)) {
        return 0;
    }
    const u32 y=og_record_frames[slot].y;
    u32 event=og_record_plane(source,y,MIPU_HEIGHT);
    if (event==1u) event=raw_capture_active() ?
        og_record_plane(source+MIPU_PITCH*MIPU_HEIGHT,y+NATIVE_2K_UV,MIPU_HEIGHT/2u) : 2u;
    CALL(0x10360f13u,void,u32)(RASTER_LOCK);
    if (!event) {
        og_record_timeout=slot+1u;
        store(&og_record_trace[OG_REC_COPY_TIMEOUT],1u);
    }
    return event==1u;
}

static u32 og_record_frame(u32 work,u32 request)
{
    if (!request || request==og_record_last_request || !raw_capture_active() || !mipu_work(work)) {
        return OG_RECORD_NO_SLOT;
    }
    const u32 desc=WORD(work+0x94u);
    if (!known_ram(desc,MIPU_PAYLOAD) || !mipu_stock_slot(desc,mipu_base)) {
        return OG_RECORD_NO_SLOT;
    }
    const u32 source=WORD(desc+0x2cu);
    if (!z72_raw_identity_span(source,3u*MIPU_PITCH*MIPU_HEIGHT/2u)) {
        return OG_RECORD_NO_SLOT;
    }
    const u32 slot=og_record_slot();
    if (slot==OG_RECORD_NO_SLOT) {
        __atomic_fetch_add(&og_record_trace[OG_REC_NO_SLOT],1u,__ATOMIC_RELAXED);
        return OG_RECORD_NO_SLOT;
    }
    if (!og_record_copy(slot,source)) {
        __atomic_fetch_add(&og_record_trace[OG_REC_COPY_FAILED],1u,__ATOMIC_RELAXED);
        return OG_RECORD_NO_SLOT;
    }
    if (!og_band_correct(og_record_frames[slot].y)) {
        __atomic_fetch_add(&og_record_trace[OG_REC_BAND_TIMEOUT],1u,__ATOMIC_RELAXED);
        return OG_RECORD_NO_SLOT;
    }
    if (!raw_capture_active() || WORD(work+8u)!=request || WORD(work+0x94u)!=desc ||
        WORD(desc+0x2cu)!=source) {
        return OG_RECORD_NO_SLOT;
    }
    store(&og_record_frames[slot].pending,0u);
    store(&og_record_frames[slot].repeated,0u);
    return slot;
}

static void og_record_enqueue(u32 slot,int fresh)
{
    const u32 y=og_record_frames[slot].y;
    const u32 image[]={2u|(NATIVE_2K_PITCH<<16),NATIVE_2K_PITCH|(NATIVE_2K_PITCH<<16),
        NATIVE_2K_ROWS|(NATIVE_2K_PITCH<<16),NATIVE_2K_ROWS,0u,y,y+NATIVE_2K_UV,0u};
    /* Same writer mutex and first-frame descriptor as 0x10486376. Record
     * the input reference before the recorder can dequeue the entry. */
    int queued=0;
    if (CALL(0x10360f19u,int,u32)(OG_RECORD_MUTEX)) {
        const u32 phase=BYTE(RAW_MOVIE_PHASE);
        if (phase && phase!=3u) {
            queued=CALL(0x10550bb3u,int,u32,u32,const u32 *)(OG_RECORD_QUEUE,0u,image);
            if (queued) {
                /* A cached repeat is indistinguishable from a genuine
                 * repeat in a mode-1 batch. Wait for retirement in that case. */
                if (!fresh) store(&og_record_frames[slot].repeated,1u);
                __atomic_add_fetch(&og_record_frames[slot].pending,1u,__ATOMIC_RELEASE);
                og_record_frames[slot].uses=1u;
                __atomic_fetch_add(&og_record_trace[fresh ? OG_REC_FRESH : OG_REC_REPEAT],1u,__ATOMIC_RELAXED);
            } else {
                __atomic_fetch_add(&og_record_trace[OG_REC_INPUT_QUEUE_FULL],1u,__ATOMIC_RELAXED);
                og_trace_record_time(OG_REC_INPUT_QUEUE_FULL_US);
                CALL(0x103606e5u,void,u32,u32)(OG_RECORD_EVENTS,0x400u);
            }
        }
        CALL(0x10360f13u,void,u32)(OG_RECORD_MUTEX);
    }
    /* MOV_CDC loads three inputs per lane. Leave steady-state completion
     * notifications active and only add a recorder wake for a full group. */
    if (queued && !BYTE(OG_RECORD_MODE) && ++og_record_drain_pending>=OG_RECORD_GROUP &&
        !WORD(PENDING_STOP) &&
        (int)WORD(OG_RECORD_EVENTS+0x20u)>0 &&
        !CALL(0x103606e5u,u32,u32,u32)(OG_RECORD_EVENTS,0x10u)) {
        og_record_drain_pending=0;
    }
}

static void og_record_upload(const u32 *request,u32 work)
{
    if (request[1]!=1u || request[2] || !known_ram(work,0x148u) ||
        request[0]!=WORD(work+0xa8u)+0x18u || __atomic_exchange_n(&og_record_busy,1u,__ATOMIC_ACQUIRE)) return;
    const u32 id=WORD(work+8u),slot=og_record_frame(work,id);
    if (slot!=OG_RECORD_NO_SLOT) {
        og_record_last_request=id;
        og_record_latest=slot;
    }
    og_record_enqueue(og_record_latest,slot!=OG_RECORD_NO_SLOT);
    if (slot!=OG_RECORD_NO_SLOT) og_full_offer(slot);
    store(&og_record_busy,0u);
}
