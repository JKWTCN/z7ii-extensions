/* SPDX-License-Identifier: MIT */
#ifndef Z72_BA2_BIRD_LIVE_H
#define Z72_BA2_BIRD_LIVE_H

#include "code_copy.h"

enum {
    FD_WORKER=0x10243c6fu, FD_DISPATCH=0x10243d8du, FD_COPY=0x10243c6cu, FD_SIZE=0x1ecu,
    SERVICES_0=0xb1807c58u, SERVICES_1=0xb1807cdcu, FD_MESSAGE=0x42030001u,
    DSP_REPLY=0x1024476du, DSP_REPLY_SLOT=0xb1800a34u, ACTIVE=0xb1808c64u,
    READY=0xb1808c70u, RESOURCE_BASE_SLOT=0xb1808ca4u, COMMAND=0x2c0u,
    POOL_START=0xb0100000u, POOL_END=0xb0900000u, BLOCK=0x80000u,
    RESOURCE_ROM=0x1087a92cu, RESOURCE=0xb096e000u, TABLE6=0xbd78u, TABLE4=0x22bc8u,
    TABLE_RECORDS=2048u, WEIGHT_CODE=5u, HARDWARE_RECORD_BYTES=8u,
    SCRATCH_OFFSET=0xe0u, SCRATCH_BYTES=0x28000u, HARDWARE_OFFSET=0x300u,
    FRAME_OFFSET=0x29000u, FRAME_BYTES=FACE_WIDTH*FACE_HEIGHT, PITCH=FACE_WIDTH,
    MODEL_OFFSET=FRAME_OFFSET+FRAME_BYTES, MODEL_BYTES=10u*TABLE_RECORDS,
    FEATURE_HIT_LIMIT=768u,
    ALLOCATION=MODEL_OFFSET+2u*MODEL_BYTES,
    SCAN_WIDTH=288u, SCAN_HEIGHT=208u,
    CANDIDATE_LIMIT=16u, SCAN_TIMEOUT=100u
};
_Static_assert(ALLOCATION<=BLOCK,"Live BA2 buffers must fit the native pool block");
_Static_assert(HARDWARE_OFFSET+FEATURE_HIT_LIMIT*(HARDWARE_RECORD_BYTES+2u*76u)<SCRATCH_OFFSET+SCRATCH_BYTES,
               "Hit list and merger records must fit the DSP scratch region");

#include "ba2_bird_model.h"
#include "ba2_cub_heatmap.h"
#include "ba2_owl_head.h"
#include "bird_eye_refine.h"

enum { DSP_IDLE, DSP_QUEUED, DSP_RUNNING, DSP_DONE };
enum { MODEL_IDLE, MODEL_WRITING, MODEL_APPLIED, MODEL_RESTORING, MODEL_RESTORED, MODEL_FAILED };
enum { MODEL_PRIVATE=1u, MODEL_STOCK_0=2u, MODEL_STOCK_1=4u };
static _Alignas(64) unsigned char fd_code[FD_SIZE+6u*8u];
static _Alignas(64) unsigned char fd_candidates[CANDIDATE_LIMIT*18u];
static u32 ba2_memory,ba2_fault,ba2_variant;
static u32 ba2_dispatch_state,ba2_dispatch_result,ba2_generation,ba2_abort;
static u32 ba2_owner,ba2_model_phase,ba2_envelope[7];
static u32 ba2_record,ba2_reply,ba2_stopped,ba2_cancel,ba2_confirmed;

static void ba2_copy(void *out,const void *input,u32 length)
{
    NATIVE(0x10360f44u,void,void *,const void *,u32)(out,input,length);
}

static int ba2_tables_match(int replacement)
{
    const u32 *nodes=(const void *)(replacement ? ba2_memory+MODEL_OFFSET+ba2_variant*MODEL_BYTES : RESOURCE_ROM+TABLE6);
    const u32 *comparisons=(const void *)(replacement ? ba2_memory+MODEL_OFFSET+ba2_variant*MODEL_BYTES+6u*TABLE_RECORDS : RESOURCE_ROM+TABLE4);
    for (u32 i=0;i<6u*TABLE_RECORDS/4u;++i)
        if (nodes[i]!=WORD(RESOURCE+TABLE6+4u*i)) return 0;
    for (u32 i=0;i<TABLE_RECORDS;++i)
        if (comparisons[i]!=WORD(RESOURCE+TABLE4+4u*i)) return 0;
    return 1;
}

static int ba2_write_model(int replacement)
{
    u32 nodes=replacement ? ba2_memory+MODEL_OFFSET+ba2_variant*MODEL_BYTES : RESOURCE_ROM+TABLE6;
    u32 comparisons=replacement ? nodes+6u*TABLE_RECORDS : RESOURCE_ROM+TABLE4;
    ba2_copy((void *)(RESOURCE+TABLE6),(const void *)nodes,6u*TABLE_RECORDS);
    ba2_copy((void *)(RESOURCE+TABLE4),(const void *)comparisons,4u*TABLE_RECORDS);
    __asm__ volatile("dsb sy" ::: "memory");
    return ba2_tables_match(replacement);
}

static void ba2_restore(void)
{
    u32 expected=MODEL_APPLIED;
    if (!__atomic_compare_exchange_n(&ba2_model_phase,&expected,MODEL_RESTORING,0,
                                    __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return;
    if (ba2_write_model(0)) {
        STORE(ba2_model_phase,MODEL_RESTORED);
        STORE(ba2_owner,0);
    } else {
        STORE(ba2_fault,1);
        STORE(ba2_model_phase,MODEL_FAILED);
    }
}

static int ba2_current(void)
{
    return !LOAD(ba2_abort) && !LOAD(ba2_fault) && LOAD(ba2_generation)==LOAD(generation) && bird_mode();
}

static void ba2_finish_empty(u32 service,u32 message,u32 envelope)
{
    /* Same completion as the original worker's resource-not-ready branch. */
    WORD(WORD(envelope+0x0cu)+0x6cu)=0;
    NATIVE(WORD(message+0x0cu),void,u32,u32)(WORD(service+0x48u),WORD(message+0x18u));
}

static void ba2_note_reply(u32 code)
{
    u32 request=LOAD(ba2_record);
    if (request && WORD(request)==COMMAND && WORD(request+0x0cu)==ba2_memory) {
        if ((code==0 || code==0x1000u) && WORD(ACTIVE+4u*(code>>12))==request &&
            !!WORD(request+8u)==(code>>12))
            STORE(ba2_reply,1);
        else if (code==0x11u && (WORD(ACTIVE)==request || WORD(ACTIVE+4u)==request))
            STORE(ba2_stopped,1);
    }
    NATIVE(DSP_REPLY,void,u32)(code);
}

static u32 ba2_submit(u32 kind,u32 request)
{
    ba2_cancel=WORD(request+0x10u);
    STORE(ba2_record,request);
    return NATIVE(0x1024483bu,u32,u32,u32)(kind,request);
}

static u32 ba2_first_wait(u32 event,u32 mask,u32 output,u32 timeout)
{
    u32 signaled=NATIVE(0x10361137u,u32,u32,u32,u32,u32)(event,mask,output,timeout);
    u32 request=LOAD(ba2_record);
    int confirmed=request && signaled && LOAD(ba2_reply) && !LOAD(ba2_stopped) &&
        (ba2_cancel || !WORD(request+0x10u));
    STORE(ba2_record,0);
    if (confirmed) ba2_restore();
    STORE(ba2_confirmed,confirmed);
    return signaled;
}

static void ba2_private_worker(u32 service,u32 message,u32 envelope)
{
    u32 owner=0;
    if (!ba2_current() || !__atomic_compare_exchange_n(&ba2_owner,&owner,MODEL_PRIVATE,0,
                                                      __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
        ba2_finish_empty(service,message,envelope);
        return;
    }
    if (WORD(ACTIVE) || WORD(ACTIVE+4u) || WORD(READY)!=1u ||
        WORD(RESOURCE_BASE_SLOT)!=RESOURCE-0x6e000u || !ba2_tables_match(0)) {
        STORE(ba2_owner,0);
        ba2_finish_empty(service,message,envelope);
        return;
    }
    STORE(ba2_model_phase,MODEL_WRITING);
    int applied=ba2_write_model(1);
    STORE(ba2_model_phase,MODEL_APPLIED);
    if (!applied || !ba2_current()) {
        ba2_restore();
        ba2_finish_empty(service,message,envelope);
        return;
    }
    NATIVE((u32)fd_code+(FD_WORKER-FD_COPY),void,u32,u32)(service,message);
    ba2_restore();
}

static void ba2_observe(u32 service,u32 message)
{
    if ((service==SERVICES_0 || service==SERVICES_1) && WORD(message+0x10u)==FD_MESSAGE) {
        u32 envelope=WORD(message+0x14u);
        if (envelope && WORD(envelope+8u)==COMMAND) {
            if (envelope==(u32)ba2_envelope) {
                if (service==SERVICES_0 && LOAD(ba2_dispatch_state)==DSP_RUNNING)
                    ba2_private_worker(service,message,envelope);
                else ba2_finish_empty(service,message,envelope);
                return;
            }
            /* Reserve stock #4 on either original service before entering its worker. */
            u32 stock=service==SERVICES_0 ? MODEL_STOCK_0 : MODEL_STOCK_1;
            for (u32 attempt=0;attempt<6u;++attempt) {
                u32 owner=LOAD(ba2_owner);
                if (!(owner&MODEL_PRIVATE) &&
                    __atomic_compare_exchange_n(&ba2_owner,&owner,owner|stock,0,
                                                __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
                    NATIVE(FD_WORKER,void,u32,u32)(service,message);
                    __atomic_fetch_and(&ba2_owner,~stock,__ATOMIC_RELEASE);
                    return;
                }
                if (LOAD(ba2_model_phase)==MODEL_FAILED) break;
                NATIVE(0x103dc539u,void,u32)(5u);
            }
            ba2_finish_empty(service,message,envelope);
            return;
        }
    }
    NATIVE(FD_WORKER,void,u32,u32)(service,message);
}

static void ba2_dispatcher(void *unused)
{
    (void)unused;
    for (;;) {
        u32 expected=DSP_QUEUED;
        if (__atomic_compare_exchange_n(&ba2_dispatch_state,&expected,DSP_RUNNING,0,
                                        __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
            ba2_dispatch_result=NATIVE(FD_DISPATCH,u32,u32,u32,u32 *,u32)
                (SERVICES_0,FD_MESSAGE,ba2_envelope,SCAN_TIMEOUT);
            STORE(ba2_dispatch_state,DSP_DONE);
        }
        NATIVE(0x103dc539u,void,u32)(5u);
    }
}

static int ba2_hooks_owned(void)
{
    return WORD(SERVICES_0+0x24u)==(u32)ba2_observe && WORD(SERVICES_1+0x24u)==(u32)ba2_observe &&
        WORD(DSP_REPLY_SLOT)==(u32)ba2_note_reply;
}

static void ba2_prepare_models(unsigned char *nodes)
{
    static const signed char alternate[]={-16,-1,8,-2,32,-4};
    static const unsigned short tail[]={13,29,6};
    enum { FIRST_TAIL=TABLE_RECORDS-14u };
    build_bird_prefix(nodes,FIRST_TAIL);
    u32 record=FIRST_TAIL;
    for (u32 tree=0;tree<3;++tree)
        for (u32 pair=0;pair<(1u<<tree);++pair) {
            encode_tail_pair(nodes,record,tail[tree],0);
            record+=2u;
        }
    unsigned char *other=nodes+MODEL_BYTES, *comparisons=other+6u*TABLE_RECORDS;
    ba2_copy(other,nodes,MODEL_BYTES);
    record=0;
    for (u32 tree=0;tree<TREES;++tree) {
        int weight=alternate[tree];
        u32 pairs=(u32)(weight<0 ? -weight : weight);
        for (u32 i=0;i<2u*pairs;++i)
            encode_stage(other,comparisons,record++,trees[tree].nodes,trees[tree].comparison,
                         weight<0,WEIGHT_CODE);
    }
}

static int ba2_install(void)
{
    if (LOAD(ba2_fault)) return 0;
    if (ba2_hooks_owned()) return ba2_memory!=0;
    if (WORD(FD_WORKER-1u)!=0x47f0e92du || WORD(FD_DISPATCH-1u)!=0x41f0e92du ||
        WORD(0x103a354eu)!=0x46022901u || WORD(0x103a356au)!=0x7c01b570u ||
        WORD(DSP_REPLY-1u)!=0xf04f2813u || WORD(SERVICES_0+0x24u)!=FD_WORKER ||
        WORD(SERVICES_1+0x24u)!=FD_WORKER || WORD(DSP_REPLY_SLOT)!=DSP_REPLY ||
        copy_code(fd_code,FD_COPY,FD_SIZE,0x838cc309u)) return 0;
    u32 handle=NATIVE(0x103a354fu,u32,u32,u32)(ALLOCATION,1u);
    if (!handle) return 0;
    u32 memory=WORD(handle);
    if (memory<POOL_START || memory>POOL_END-BLOCK || (memory&(BLOCK-1u)) ||
        WORD(handle+4u)!=BLOCK || BYTE(handle+0x10u)!=1u) {
        NATIVE(0x103a356bu,void,u32)(handle);
        return 0;
    }
    ba2_memory=memory;
    ba2_prepare_models((void *)(memory+MODEL_OFFSET));
    const u32 calls[][2]={
        {0x020u,0x1024482fu},{0x050u,(u32)ba2_submit},{0x060u,(u32)ba2_first_wait},
        {0x07eu,0x1024483bu},{0x08cu,0x10361137u},{0x096u,0x103610d3u}
    };
    for (u32 i=0;i<sizeof(calls)/sizeof(calls[0]);++i)
        write_call((u32)fd_code+calls[i][0],(u32)fd_code+FD_SIZE+i*8u,calls[i][1]);
    clean_code(fd_code,sizeof(fd_code));
    sync_code();
    STORE(WORD(SERVICES_0+0x24u),(u32)ba2_observe);
    STORE(WORD(SERVICES_1+0x24u),(u32)ba2_observe);
    STORE(WORD(DSP_REPLY_SLOT),(u32)ba2_note_reply);
    return 1;
}

static int ba2_scan(u32 memory,u32 variant,struct bird_crop crop)
{
    if (!ba2_current()) return 0;
    NATIVE(0x10361035u,void,void *,u32)((void *)memory,SCRATCH_OFFSET+SCRATCH_BYTES);
    WORD(memory+4u)=memory+FRAME_OFFSET+crop.x+FACE_WIDTH*crop.y;
    WORD(memory+0x10u)=FACE_WIDTH;
    WORD(memory+0x18u)=SCAN_HEIGHT;
    WORD(memory+0x1cu)=SCAN_WIDTH;
    WORD(memory+0x20u)=SCAN_HEIGHT;
    WORD(memory+0x48u)=1u;
    WORD(memory+0x4cu)=20u;
    WORD(memory+0x50u)=SCAN_HEIGHT;
    WORD(memory+0x54u)=FEATURE_HIT_LIMIT;
    WORD(memory+0x58u)=CANDIDATE_LIMIT;
    WORD(memory+0x60u)=3u;
    WORD(memory+0x64u)=(crop.x+SCAN_WIDTH/2u)|((crop.y+SCAN_HEIGHT/2u)<<16);
    WORD(memory+0x74u)=SCAN_TIMEOUT;
    WORD(memory+0xc0u)=memory+SCRATCH_OFFSET;
    WORD(memory+0xc4u)=SCRATCH_BYTES;
    ba2_envelope[0]=ba2_envelope[1]=ba2_envelope[5]=0;
    ba2_envelope[2]=COMMAND;
    ba2_envelope[3]=memory;
    ba2_envelope[4]=SCAN_TIMEOUT;
    ba2_envelope[6]=(u32)fd_candidates;
    ba2_confirmed=ba2_stopped=ba2_reply=ba2_record=0;
    ba2_variant=variant;
    STORE(ba2_model_phase,MODEL_IDLE);
    STORE(ba2_dispatch_state,DSP_QUEUED);
    for (u32 i=0;i<50u && LOAD(ba2_dispatch_state)!=DSP_DONE;++i)
        NATIVE(0x103dc539u,void,u32)(5u);
    if (LOAD(ba2_dispatch_state)!=DSP_DONE) {
        STORE(ba2_abort,1);
        u32 expected=DSP_QUEUED;
        if (!__atomic_compare_exchange_n(&ba2_dispatch_state,&expected,DSP_IDLE,0,
                                        __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
            /* A late worker may still own the private block. Keep it until reboot. */
            STORE(ba2_fault,1);
        }
        return 0;
    }
    if (ba2_dispatch_result!=1u || !LOAD(ba2_confirmed) || LOAD(ba2_model_phase)!=MODEL_RESTORED ||
        WORD(memory+0x68u)!=1u || WORD(memory+0x88u)!=memory+HARDWARE_OFFSET ||
        WORD(memory+0x84u)>FEATURE_HIT_LIMIT || !ba2_current()) return 0;
    return 1;
}

static int ba2_detect(u32 epoch,const struct bird_roi *roi,struct bird_crop crop,u32 profile,struct bird_hit *hit)
{
    u32 memory=ba2_memory;
    if (!memory || !ba2_hooks_owned() || LOAD(ba2_fault) || epoch!=LOAD(generation) ||
        (LOAD(ba2_owner)&MODEL_PRIVATE) || LOAD(ba2_dispatch_state)==DSP_QUEUED ||
        LOAD(ba2_dispatch_state)==DSP_RUNNING) return -1;
    STORE(ba2_generation,epoch);
    STORE(ba2_abort,0);
    ba2_copy((void *)(memory+FRAME_OFFSET),snapshot,sizeof(snapshot));
    zero(cub_heat_seen,sizeof(cub_heat_seen));
    zero(cub_heat_required[3],sizeof(cub_heat_required[3]));
    struct cub_heat_result rank={0};
    for (u32 variant=0;variant<2;++variant) {
        if (!ba2_scan(memory,variant,crop)) return -1;
        u32 count=WORD(memory+0x84u);
        rank.candidates+=cub_heat_collect(cub_heat_candidates+rank.candidates,
                                          (const void *)(memory+HARDWARE_OFFSET),count,roi,crop);
    }
    struct owl_head_hit owl={0};
    const struct cub_heat_model *model=&cub_heat_models[profile];
    if (rank.candidates) {
        struct cub_heat_list list={0};
        u32 mean=cub_heat_prepare_list(snapshot,crop,rank.candidates,&list,model);
        cub_heat_rank(snapshot,&list,&rank,crop,model);
        if (!profile && !rank.accepted && mean<=OWL_HEAD_MAX_LUMA)
            owl=owl_head_find(snapshot,roi,crop,rank.candidates);
    }
    if (!ba2_current()) return -1;
    if (!rank.accepted && !owl.accepted) return 0;
    u32 x=owl.x,y=owl.y,side=OWL_HEAD_SIDE;
    if (rank.accepted) side=cub_heat_window(rank.position,&x,&y,crop);
    bird_eye_refine(snapshot,roi,side,&x,&y);
    if (!ba2_current()) return -1;
    /* The ranked window includes eye context. Use a smaller AF target. */
    hit->x=bird_div((x<<16)+FACE_WIDTH-1u,FACE_WIDTH);
    hit->y=bird_div((y<<16)+FACE_HEIGHT-1u,FACE_HEIGHT);
    hit->width=bird_div((side<<15)+FACE_WIDTH-1u,FACE_WIDTH);
    hit->height=bird_div((side<<15)+FACE_HEIGHT-1u,FACE_HEIGHT);
    return 1;
}
#endif
