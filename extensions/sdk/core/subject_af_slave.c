/* SPDX-License-Identifier: MIT */
#include "slave.h"
#include "slave_peer.h"
#include "subject_af_peer.h"

typedef z72_slave_u32 u32;
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

static struct z72_subject_af_mailbox mailbox;
#ifdef Z72_BIRD_S4
const struct z72_subject_af_peer_request *z72_subject_af_request(void)
{
    return &mailbox.request;
}

void z72_subject_af_report_work(const struct z72_subject_af_work *work)
{
    mailbox.reply.work=*work;
}

void z72_subject_af_report_eye(const struct z72_subject_af_peer_eye *eye)
{
    mailbox.reply.eye=*eye;
}
#endif
#ifdef Z72_ISP_SLAVE_SERVICE
#include "../../plugins/live_lut/isp_peer.h"
#include "../../plugins/live_lut/lut_peer.h"
#include "../../plugins/diagnostics/exception.h"
#ifdef Z72_PIXEL_MERGE_PEER
#include "../../plugins/pixel_merge/peer.h"
#endif
#ifdef Z72_MTA_TLS_SLAVE
#include "../../plugins/android_mta/send_peer.h"
#endif
__attribute__((used,section(".z72_peer"))) static struct {
    struct z72_isp_peer_directory base;
#ifdef Z72_PIXEL_MERGE_PEER
    struct z72_pixel_merge_peer_extension pixel_merge;
#elif defined(Z72_MTA_TLS_SLAVE)
    unsigned char pixel_merge_reserved[12];
#endif
#ifdef Z72_MTA_TLS_SLAVE
    struct z72_slave_peer_header mta_tls;
#endif
} peer={
    .base={
        .subject_af={Z72_SUBJECT_AF_PEER_PROTOCOL,Z72_SUBJECT_AF_PEER_VERSION,sizeof(mailbox),&mailbox},
        .marker=ISP_PEER_DIRECTORY_MAGIC,
        .isp={ISP_PEER_PROTOCOL,ISP_PEER_VERSION,sizeof(z72_isp_slave_mailbox),&z72_isp_slave_mailbox},
        .jpeg={LUT_PEER_PROTOCOL,LUT_PEER_VERSION,sizeof(z72_jpeg_mailbox),&z72_jpeg_mailbox},
        .exception_magic=EXCEPTION_MAGIC,.exception=exception_snapshot
    },
#ifdef Z72_MTA_TLS_SLAVE
    .mta_tls={MTA_TLS_PEER_MAGIC,MTA_TLS_PEER_VERSION,sizeof(mta_tls_slave_mailbox),&mta_tls_slave_mailbox}
#endif
};
#ifdef Z72_MTA_TLS_SLAVE
_Static_assert(__builtin_offsetof(__typeof__(peer),mta_tls)==MTA_TLS_PEER_OFFSET,"MTA peer offset");
#endif

enum { CARD_SERVICE_RING_SLOT=0xc144f5a4u, CARD_SERVICE_RING=0xc14873d8u,
       CARD_SERVICE_CALLBACK=CARD_SERVICE_RING+0xc638u, CARD_SERVICE_NATIVE=0x100b5d23u,
       PEER_PACKET_EVENT=0x42070001u };
static int worker_id;
static u32 wake_enabled;

static void receive_wake(u32 event,const u32 *packet)
{
    if (event==PEER_PACKET_EVENT && packet && packet[0]==Z72_SLAVE_WAKE_COMMAND &&
        (packet[1]&0xffff00ffu)==8u) {
        /* The RTOS retains an early wake until the worker calls tk_slp_tsk. */
        if (CALL(0x1003f000u,int,int)(worker_id)>=0)
            __atomic_store_n(&wake_enabled,1,__ATOMIC_RELEASE);
        return;
    }
    CALL(CARD_SERVICE_NATIVE,void,u32,const u32 *)(event,packet);
}

static void install_wake(int id)
{
    if (*(const volatile u32 *)CARD_SERVICE_RING_SLOT!=CARD_SERVICE_RING) return;
    worker_id=id;
    u32 native=CARD_SERVICE_NATIVE;
    if (__atomic_compare_exchange_n((u32 *)CARD_SERVICE_CALLBACK,&native,(u32)receive_wake,0,
                                    __ATOMIC_RELEASE,__ATOMIC_RELAXED))
        peer.base.wake_command=Z72_SLAVE_WAKE_COMMAND;
}
#else
__attribute__((used,section(".z72_peer"))) static const struct z72_slave_peer_header peer={
    Z72_SUBJECT_AF_PEER_PROTOCOL,Z72_SUBJECT_AF_PEER_VERSION,sizeof(mailbox),&mailbox
};
#endif

/* C 1.70 shares a 48 MHz physical counter between the two slave cores.
 * Only core 0 advertises the frequency in CNTFRQ. The AF worker prefers
 * core 1, which the on-camera dual-E6 CoreMark run measured at 48 MHz. */
static int inference_clock_ready(void)
{
    u32 mode,midr;
    __asm__ volatile("mrs %0, cpsr" : "=r"(mode));
    mode&=31u;
    if (mode!=0x13u && mode!=0x1fu) return 0;
    __asm__ volatile("mrc p15,0,%0,c0,c0,0" : "=r"(midr));
    return (midr&0xff00fff0u)==0x4100c070u;
}

static u32 inference_counter(void)
{
    u32 low,high;
    __asm__ volatile("isb\n\tmrrc p15,0,%0,%1,c14" : "=&r"(low),"=&r"(high) :: "memory");
    return low;
}

static void process_frame(void)
{
    z72_slave_peer_invalidate(&mailbox.request,sizeof(mailbox.request));
    u32 sequence=mailbox.request.sequence;
    if (!sequence || sequence==mailbox.reply.sequence) return;
    u32 model=mailbox.request.model;
    struct z72_subject_af_roi roi=mailbox.request.roi;
    struct z72_subject_af_hit hit={0};
    z72_subject_af_infer *infer=model<Z72_SUBJECT_AF_MODEL_COUNT ? z72_subject_af_slave_models[model] : 0;
    int found=0;
    int timed_model=z72_subject_af_has_inference_timing(model);
    mailbox.reply.inference_ticks=0;
    mailbox.reply.inference_tag=timed_model ? Z72_SUBJECT_AF_TIMING_TAG : 0;
#ifdef Z72_BIRD_S4
    mailbox.reply.work.tag=0;
    mailbox.reply.eye.tag=0;
#endif
    if (infer && roi.left<roi.right && roi.top<roi.bottom &&
        roi.right<=Z72_SUBJECT_AF_WIDTH && roi.bottom<=Z72_SUBJECT_AF_HEIGHT) {
        u32 bytes=sizeof(mailbox.pixels);
#ifdef Z72_BIRD_S4
        if (z72_people_eye_request(model,mailbox.request.source_tick)) bytes=sizeof(struct z72_people_eye_input);
#endif
        z72_slave_peer_invalidate(mailbox.pixels,bytes);
        int timed=timed_model && inference_clock_ready();
        u32 start=timed ? inference_counter() : 0;
        found=(*infer)(mailbox.pixels,&roi,&hit);
        if (timed) mailbox.reply.inference_ticks=inference_counter()-start;
    }
    mailbox.reply.hit=hit;
    mailbox.reply.found=found;
    __asm__ volatile("dmb sy" ::: "memory");
    mailbox.reply.sequence=sequence;
    z72_slave_peer_clean(&mailbox.reply,sizeof(mailbox.reply));
}

static void worker(void)
{
    for (;;) {
        process_frame();
#ifdef Z72_ISP_SLAVE_SERVICE
        z72_jpeg_reserve();
#ifdef Z72_MTA_TLS_SLAVE
        if (mta_tls_slave_service()) {
            CALL(0x10036009u,int,u32)(1u);
            continue;
        }
#endif
        if (__atomic_load_n(&wake_enabled,__ATOMIC_ACQUIRE) &&
            CALL(0x1003edd0u,int,int)(-1)>=0) continue;
#endif
        CALL(0x10036009u,int,u32)(5u);
    }
}

#ifdef Z72_BIRD_S4
#include "subject_af_slave_task.h"
#include "subject_af_slave_parallel.h"
static const struct z72_af_slave_task task=Z72_AF_SLAVE_TASK(worker,2);
static const struct z72_af_slave_task unbound_task=Z72_AF_SLAVE_TASK(worker,0);

enum { PAR_IDLE, PAR_READY, PAR_RUNNING, PAR_SPIN=4096u, PAR_WAIT_MS=32u };
static _Alignas(64) union {
    struct {
        unsigned state;
        int id;
        const void *owner;
        z72_slave_half_fn fn;
        void *ctx;
    } s;
    unsigned char line[64];
} slave_par;
_Static_assert(sizeof(slave_par)==64,"slave_par must fill one cache line");

static void slave_parallel_helper(void)
{
    for (;;) {
        if (CALL(0x1003edd0u,int,int)(-1)<0) {
            CALL(0x10036009u,int,u32)(5u);
            continue;
        }
        unsigned expected=PAR_READY;
        if (!__atomic_compare_exchange_n(&slave_par.s.state,&expected,PAR_RUNNING,0,
                                         __ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) continue;
        z72_slave_half_fn fn=slave_par.s.fn;
        void *ctx=slave_par.s.ctx;
        fn(ctx,1u);
        __atomic_store_n(&slave_par.s.state,PAR_IDLE,__ATOMIC_RELEASE);
    }
}

__attribute__((visibility("hidden"))) int z72_slave_parallel_begin(
    const void *owner,int *dual_ready,struct z72_slave_parallel_stats *stats)
{
    static const struct z72_af_slave_task helper_task=Z72_AF_SLAVE_TASK(slave_parallel_helper,1);
    if (stats) {
        stats->rows=0u;
        stats->assisted=0u;
        stats->core_mask=2u;
    }
    if (__atomic_load_n(&slave_par.s.state,__ATOMIC_ACQUIRE)!=PAR_IDLE) {
        if (slave_par.s.owner==owner) {
            if (dual_ready) *dual_ready=0;
            return 0;
        }
        if (dual_ready) *dual_ready=0;
        return 1;
    }
    if (!slave_par.s.id) {
        int id=CALL(0x1003bc3cu,int,const void *)(&helper_task);
        slave_par.s.id=id>0 && CALL(0x1003c2f0u,int,int,u32)(id,0)>=0 ? id : -1;
    }
    if (dual_ready) *dual_ready=slave_par.s.id>0;
    return 1;
}

__attribute__((visibility("hidden"))) int z72_slave_parallel_split(
    const void *owner,z72_slave_half_fn fn,void *ctx,unsigned stage_rows,
    struct z72_slave_parallel_stats *stats)
{
    int use_helper=slave_par.s.id>0 &&
        __atomic_load_n(&slave_par.s.state,__ATOMIC_ACQUIRE)==PAR_IDLE;
    if (use_helper) {
        slave_par.s.owner=owner;
        slave_par.s.fn=fn;
        slave_par.s.ctx=ctx;
        __atomic_store_n(&slave_par.s.state,PAR_READY,__ATOMIC_RELEASE);
        CALL(0x1003f000u,int,int)(slave_par.s.id);
    }
    fn(ctx,0u);
    if (!use_helper) {
        fn(ctx,1u);
        if (stats) stats->rows+=stage_rows;
        return 1;
    }
    unsigned expected=PAR_READY;
    if (__atomic_compare_exchange_n(&slave_par.s.state,&expected,PAR_IDLE,0,
                                    __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
        fn(ctx,1u);
        if (stats) stats->rows+=stage_rows;
        return 1;
    }
    if (expected==PAR_IDLE) goto assisted;
    for (unsigned spin=0; spin<PAR_SPIN; ++spin) {
        if (__atomic_load_n(&slave_par.s.state,__ATOMIC_ACQUIRE)==PAR_IDLE) goto assisted;
    }
    for (unsigned n=0; __atomic_load_n(&slave_par.s.state,__ATOMIC_ACQUIRE)!=PAR_IDLE; ++n) {
        if (n==PAR_WAIT_MS) {
            slave_par.s.id=-1;
            return 0;
        }
        CALL(0x10036009u,int,u32)(1u);
    }
assisted:
    if (stats) {
        stats->rows+=stage_rows;
        stats->assisted+=stage_rows>>1u;
        stats->core_mask|=1u;
    }
    return 1;
}
#else
static const struct {
    u32 exinf,attributes;
    void (*entry)(void);
    u32 priority,stack_size,rest[7];
} task={.attributes=0x41,.entry=worker,.priority=80,.stack_size=8192};
#endif

u32 z72_main(const struct z72_slave_api *api)
{
    if (api->abi!=Z72_SLAVE_ABI || api->size<sizeof(*api) || api->target!=Z72_SLAVE_TARGET) return 1;
    z72_slave_peer_clean(&mailbox,sizeof(mailbox));
#ifdef Z72_ISP_SLAVE_SERVICE
    publish_exception();
    z72_isp_slave_start();
    z72_jpeg_start();
#ifdef Z72_MTA_TLS_SLAVE
    mta_tls_slave_init();
#endif
#endif
    int id=CALL(0x1003bc3cu,int,const void *)(&task);
#ifdef Z72_BIRD_S4
    if (id<0) id=CALL(0x1003bc3cu,int,const void *)(&unbound_task);
#endif
    if (id<=0 || CALL(0x1003c2f0u,int,int,u32)(id,0)<0) return 1;
#ifdef Z72_ISP_SLAVE_SERVICE
    install_wake(id);
#ifdef Z72_PIXEL_MERGE_PEER
    peer.pixel_merge.control=z72_pixel_merge_peer_start();
    if (peer.pixel_merge.control) {
        peer.pixel_merge.protocol=Z72_PIXEL_MERGE_PEER_PROTOCOL;
        peer.pixel_merge.check=~(uint32_t)Z72_PIXEL_MERGE_PEER_PROTOCOL;
    }
#endif
#endif
    z72_slave_peer_clean(&peer,sizeof(peer));
    return 0;
}
