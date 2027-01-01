/* SPDX-License-Identifier: MIT */
#include "send_gatt.h"
#include "send_ipc.h"
#include "send_job.h"
#ifdef Z72_EXPERIMENTAL_AIRDROP
#include "airdrop.h"
#endif

#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

_Alignas(64) volatile struct mta_send_request mta_sender_request;
_Alignas(64) volatile struct mta_send_report mta_sender_report;
struct mta_send_data mta_sender_data;
#ifdef Z72_EXPERIMENTAL_AIRDROP
__attribute__((section(".bss.private"))) /* See private_data.h. */
#endif
static _Alignas(8) unsigned char stack[16384];
static u32 stream_start;

static u32 tick(void) { return *(const volatile u32 *)0xb1201de0u; }
static void delay(void) { CALL(0xb10a5f68u,u32,u32)(10u); }
static int mta_entropy_active(void)
{
#ifdef Z72_EXPERIMENTAL_AIRDROP
    /* AirDrop already uses the radio while it looks for receivers. */
    if (mta_sender_request.airdrop && mta_sender_request.command==SEND_SCAN) return 1;
#endif
    return mta_sender_request.command==SEND_SELECTED;
}
#include "entropy.h"

static void publish_barrier(void)
{
    /* The auxiliary MMU maps the shared area uncached and unbuffered.
     * Keep preceding stores ahead of the publication word in user mode. */
    __asm__ volatile("" ::: "memory");
}

static void progress(u32 phase)
{
    if (phase==SEND_STREAMING) stream_start=tick();
    publish_barrier();
    mta_sender_report.phase=phase;
}

static int active(void *context)
{
    (void)context;
    return mta_entropy_active();
}

static int entropy(void *context,unsigned char *buffer,u32 bytes)
{
    (void)context;
#ifdef Z72_EXPERIMENTAL_AIRDROP
    /* The patched Wi-Fi image has a random source, with Bluetooth on or off. */
    if (mta_sender_request.airdrop) return airdrop_radio_random(buffer,bytes);
#endif
    return mta_get_entropy(buffer,bytes);
}

#ifdef Z72_EXPERIMENTAL_AIRDROP
static u32 jpeg_held; /* AirDrop reads a slot before it is done with the last. */
#else
enum { jpeg_held=0 };
#endif

static const void *read_jpeg(void *context,const u32 **checks)
{
    (void)context;
    const u32 consumed=mta_sender_report.consumed+jpeg_held;
    const u32 start=tick();
    while (mta_entropy_active() && !mta_sender_request.read_failed && tick()-start<10000u) {
        if (mta_sender_request.produced>consumed) {
            publish_barrier();
            mta_sender_report.job.source_wait_ms+=tick()-start;
#ifdef Z72_EXPERIMENTAL_AIRDROP
            ++jpeg_held;
#endif
            *checks=mta_sender_data.jpeg_crc[consumed%MTA_SEND_SLOTS];
            return mta_sender_data.jpeg[consumed%MTA_SEND_SLOTS];
        }
#ifdef Z72_EXPERIMENTAL_AIRDROP
        if (mta_sender_request.airdrop) {
            if (!airdrop_service()) break;
            continue;
        }
#endif
        CALL(0xb10a5f68u,u32,u32)(SEND_STREAM_POLL_MS);
    }
    mta_sender_report.job.source_wait_ms+=tick()-start;
    return 0;
}

static void consume_jpeg(void *context,u32 bytes)
{
    (void)context;
    mta_sender_report.streamed_bytes+=bytes;
    mta_sender_report.stream_ms=tick()-stream_start;
    publish_barrier();
    ++mta_sender_report.consumed;
#ifdef Z72_EXPERIMENTAL_AIRDROP
    --jpeg_held;
#endif
}

static int close_link(void *context)
{
    (void)context;
    return mta_send_gatt_close(&mta_sender_report.gatt);
}

#ifdef Z72_EXPERIMENTAL_AIRDROP
static const struct airdrop_link *airdrop_link;

int airdrop_job_active(void) { return mta_entropy_active(); }

/* The menu shows names. The index picks the exact address and certificate
 * that answered under that name. */
static u32 choose_receiver(const struct airdrop_receiver *found,u32 count)
{
    if (!count || count>MTA_SEND_PEERS) return count;
    for (u32 i=0;i<count;++i) {
        struct mta_send_peer choice={.address={found[i].pin[0],found[i].pin[1],i}};
        for (u32 j=0;j<MTA_PEER_NAME_BYTES && found[i].name[j];++j) choice.name[j]=found[i].name[j];
        mta_sender_report.peers[i]=choice;
    }
    mta_sender_report.peer_count=count;
    progress(SEND_PICK);
    const u32 start=tick();
    while (mta_sender_request.command==SEND_SCAN && tick()-start<45000u) {
        if (!airdrop_service()) return count;
    }
    return mta_sender_request.command==SEND_SELECTED ? mta_sender_request.address[2] : count;
}
#endif

static u32 send_selected(void)
{
    struct mta_send_job job={
        .pairing_ap=mta_sender_request.pairing_ap,.read_photo=read_jpeg,.consume_photo=consume_jpeg,.active=active,
        .parallel_tls=&mta_sender_request.parallel_tls,
        .entropy=entropy,.read_status=mta_send_gatt_status,
        .write_group=mta_send_gatt_group,.close_link=close_link,.progress=progress
    };
#ifdef Z72_EXPERIMENTAL_AIRDROP
    jpeg_held=0;
#endif
    unsigned char address[7];
    for (u32 i=0;i<sizeof(address);++i) address[i]=mta_sender_request.address[i];
    job.batch.count=mta_sender_request.file_count;
    if (!job.batch.count || job.batch.count>MTA_SEND_FILES) return SEND_ERR_PHOTO;
    for (u32 i=0;i<job.batch.count;++i) job.batch.files[i]=mta_sender_request.files[i];
#ifdef Z72_EXPERIMENTAL_AIRDROP
    if (mta_sender_request.airdrop)
        return airdrop_run(airdrop_link,&job,&mta_sender_report.job,&mta_sender_data.records,choose_receiver);
#endif
    progress(SEND_LINKING);
    u32 result=SEND_ERR_BLE;
    if (mta_send_gatt_open(address,active,0,&mta_sender_report.gatt)) return mta_send_run(&job,&mta_sender_report.job);
    if (!close_link(0)) return MTA_SEND_STOP_FAILED;
    return mta_entropy_active() ? result : MTA_SEND_CANCELLED;
}

#ifdef Z72_EXPERIMENTAL_AIRDROP
/* Keep the link running for a fixed time, without a receiver or a file. */
static u32 test_radio(const struct airdrop_link *link)
{
    static const unsigned char tag[3];
    unsigned char wake[AIRDROP_WAKE_BYTES];
    const u32 bytes=airdrop_ble_wake(wake,sizeof(wake),tag),limit=mta_sender_request.seconds*1000u;
    const u32 start=tick();
    u32 result=SEND_ERR_AWDL;
    if (link->start(wake,bytes)) {
        while (tick()-start<limit && link->service()) {}
        if (tick()-start>=limit) result=MTA_SEND_OK;
    }
    return link->stop() ? result : MTA_SEND_STOP_FAILED;
}

static u32 run_airdrop(void)
{
    const u32 kind=mta_sender_request.airdrop;
    u32 result=SEND_ERR_AWDL;
    airdrop_link=airdrop_radio_open(mta_sender_request.channel,kind==AIRDROP_LISTEN);
    if (airdrop_link) result=kind==AIRDROP_SEND ? send_selected() : test_radio(airdrop_link);
    struct airdrop_radio_report radio;
    airdrop_radio_details(&radio);
    mta_sender_report.radio=radio;
    return result;
}
#endif

static u32 scan_and_send(void)
{
#ifdef Z72_EXPERIMENTAL_AIRDROP
    if (mta_sender_request.airdrop) return run_airdrop();
#endif
    const u32 start=tick();
    while (mta_sender_request.command==SEND_SCAN && tick()-start<12000u) delay();
    struct mta_send_peer peers[MTA_SEND_PEERS];
    const u32 count=mta_send_scan_peers(peers);
    mta_sender_report.scan_reports=mta_send_scan_reports();
    mta_sender_report.scan_params=mta_send_scan_params();
    if (!mta_send_scan_stop()) return MTA_SEND_STOP_FAILED;
    if (mta_sender_request.command!=SEND_SCAN) return MTA_SEND_CANCELLED;
    if (!count) return SEND_ERR_EMPTY;
    for (u32 i=0;i<count;++i) mta_sender_report.peers[i]=peers[i];
    mta_sender_report.peer_count=count;
    progress(SEND_PICK);
    const u32 pick_start=tick();
    while (mta_sender_request.command==SEND_SCAN && tick()-pick_start<45000u) delay();
    if (mta_sender_request.command==SEND_SELECTED) return send_selected();
    return mta_sender_request.command==SEND_STOP ? MTA_SEND_CANCELLED : SEND_ERR_EXPIRED;
}

static void worker(void *argument)
{
    (void)argument;
    mta_sender_report.outcome=scan_and_send();
    progress(SEND_DONE);
    CALL(0xb10a74c4u,void,void)();
    for (;;) delay();
}

u32 mta_sender_scan_start(u32 event,const u32 *request)
{
    if (mta_sender_request.command!=SEND_SCAN || mta_sender_report.phase!=SEND_STARTING ||
        request[0]==MTA_PENDING)
        return CALL(0xb1070b81u,u32,u32,const u32 *)(event,request);

    const struct {
        unsigned short attributes,pad0;
        u32 argument,entry;
        unsigned short priority,pad1;
        u32 stack_bytes,stack;
    } task={2,0,0,(u32)worker,10,0,sizeof(stack),(u32)stack};
    u32 status=1;
    u32 failure=SEND_ERR_BLE;
#ifdef Z72_EXPERIMENTAL_AIRDROP
    if (mta_sender_request.airdrop) {
        progress(SEND_SCANNING);
        if (CALL(0xb10a6d40u,int,const void *)(&task)>0) status=0;
        else failure=SEND_ERR_RADIO;
    } else
#endif
    if (mta_send_scan_start()) {
        progress(SEND_SCANNING);
        if (CALL(0xb10a6d40u,int,const void *)(&task)>0) status=0;
        else failure=mta_send_scan_stop() ? SEND_ERR_RADIO : MTA_SEND_STOP_FAILED;
    }
    if (status) {
        mta_sender_report.outcome=failure;
        progress(SEND_DONE);
    }
    /* Preserve the reply used by the native 0x0A/0x05 handler. */
    const u32 response[]={(u32)&status,sizeof(status)};
    CALL(0xb1079283u,void,u32,u32,u32,const u32 *)(0x0b,5,1,response);
    return 0;
}
