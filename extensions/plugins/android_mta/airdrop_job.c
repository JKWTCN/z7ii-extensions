/* SPDX-License-Identifier: MIT */
/* The AirDrop job on the wireless processor. send_aux.c starts it in place of
 * the Android one. */
#include "airdrop.h"

#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

extern volatile struct mta_send_request mta_sender_request;
extern volatile struct mta_send_report mta_sender_report;
extern struct mta_send_data mta_sender_data;

static _Alignas(8) unsigned char stack[16384];
static const struct airdrop_link *link;
static u32 stream_start;
static u32 held; /* Slots that were read and are not encrypted yet. */

static u32 tick(void) { return *(const volatile u32 *)0xb1201de0u; }
/* Keep preceding stores ahead of the publication word. */
static void publish_barrier(void) { __asm__ volatile("" ::: "memory"); }

static void progress(u32 phase)
{
    if (phase==SEND_STREAMING) stream_start=tick();
    publish_barrier();
    mta_sender_report.phase=phase;
}

int airdrop_job_active(void)
{
    const u32 command=mta_sender_request.command;
    return command==SEND_SCAN || command==SEND_SELECTED;
}

static int active(void *context)
{
    (void)context;
    return airdrop_job_active();
}

static void delay(void) { CALL(0xb10a5f68u,u32,u32)(10u); }
static int mta_entropy_active(void) { return airdrop_job_active(); }
#include "entropy.h"

int airdrop_job_random(unsigned char *out,u32 bytes) { return mta_get_entropy(out,bytes); }

static int entropy(void *context,unsigned char *buffer,u32 bytes)
{
    (void)context;
    return airdrop_radio_random(buffer,bytes);
}

static const void *read_photo(void *context,const u32 **checks)
{
    (void)context;
    const u32 next=mta_sender_report.consumed+held;
    const u32 start=tick();
    const void *photo=0;
    while (airdrop_job_active() && !mta_sender_request.read_failed && tick()-start<10000u) {
        if (mta_sender_request.produced>next) {
            publish_barrier();
            ++held;
            *checks=mta_sender_data.jpeg_crc[next%MTA_SEND_SLOTS];
            photo=mta_sender_data.jpeg[next%MTA_SEND_SLOTS];
            break;
        }
        if (!airdrop_service()) break;
    }
    mta_sender_report.job.source_wait_ms+=tick()-start;
    return photo;
}

static void consume_photo(void *context,u32 bytes)
{
    (void)context;
    mta_sender_report.streamed_bytes+=bytes;
    mta_sender_report.stream_ms=tick()-stream_start;
    publish_barrier();
    ++mta_sender_report.consumed;
    --held;
}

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

static u32 send_files(void)
{
    struct mta_send_job job={
        .read_photo=read_photo,.consume_photo=consume_photo,.active=active,.entropy=entropy,.progress=progress
    };
    held=0;
    job.batch.count=mta_sender_request.file_count;
    if (!job.batch.count || job.batch.count>MTA_SEND_FILES) return SEND_ERR_PHOTO;
    for (u32 i=0;i<job.batch.count;++i) job.batch.files[i]=mta_sender_request.files[i];
    return airdrop_run(link,&job,&mta_sender_report.job,&mta_sender_data.records,choose_receiver);
}

/* Keep the link running for a fixed time, without a receiver or a file. */
static u32 test_radio(void)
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

static void worker(void *argument)
{
    (void)argument;
    const u32 kind=mta_sender_request.airdrop;
    u32 result=SEND_ERR_AWDL;
    link=airdrop_radio_open(mta_sender_request.channel,kind==AIRDROP_LISTEN);
    if (link) result=kind==AIRDROP_SEND ? send_files() : test_radio();
    struct airdrop_radio_report radio;
    airdrop_radio_details(&radio);
    mta_sender_report.radio=radio;
    mta_sender_report.outcome=result;
    progress(SEND_DONE);
    CALL(0xb10a74c4u,void,void)();
    for (;;) delay();
}

int airdrop_job_start(void)
{
    const struct {
        unsigned short attributes,pad0;
        u32 argument,entry;
        unsigned short priority,pad1;
        u32 stack_bytes,stack;
    } task={2,0,0,(u32)worker,10,0,sizeof(stack),(u32)stack};
    return CALL(0xb10a6d40u,int,const void *)(&task)>0;
}
