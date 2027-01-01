/* SPDX-License-Identifier: MIT */
#include "airdrop.h"
#include "airdrop_wire.h"
#include <string.h>

/* One wireless worker. Keep both the peer list and the packet scratch off
 * its stack. An endpoint is never selected just because it answered first. */
enum { MAX_RECEIVERS=6, MAX_REPLIES=48 };
static struct airdrop_receiver peers[MAX_RECEIVERS];
static struct mta_sender_tls_identity identity;
static const struct airdrop_link *current_link;

int airdrop_service(void)
{
    if (!current_link) return 0;
    const int sending=airdrop_tls_service();
    return sending<0 ? !current_link->service || current_link->service() : sending;
}

static void identifiers(unsigned char bytes[22],char sender[13],char transfer[37])
{
    static const char hex[]="0123456789abcdef",upper[]="0123456789ABCDEF";
    for (u32 i=0;i<6;++i) {
        sender[2*i]=hex[bytes[i]>>4];
        sender[2*i+1]=hex[bytes[i]&15];
    }
    sender[12]=0;
    bytes[12]=(bytes[12]&15)|0x40;
    bytes[14]=(bytes[14]&63)|0x80;
    for (u32 i=0;i<16;++i) {
        if (i==4 || i==6 || i==8 || i==10) *transfer++='-';
        *transfer++=upper[bytes[i+6]>>4];
        *transfer++=upper[bytes[i+6]&15];
    }
    *transfer=0;
}

u32 airdrop_ble_wake(unsigned char *out,u32 capacity,const unsigned char tag[3])
{
    if (!out || capacity<AIRDROP_WAKE_BYTES || !tag) return 0;
    /* Flags followed by Apple manufacturer data, AirDrop type 5, version 3.
     * Leave the four contact fields and reserved bytes zero (Owly BLE-2/3). */
    const unsigned char wake[AIRDROP_WAKE_BYTES]={
        2,1,0x1a,23,0xff,0x4c,0,5,18,0x40,tag[0],tag[1],tag[2],[17]=3
    };
    memcpy(out,wake,sizeof(wake));
    return sizeof(wake);
}

/* Keep a receiver as long as its device is in range, even when that device
 * starts or stops other services. The Bluetooth message alone makes a Mac do
 * that. /Ask only accepts the certificate that answered /Discover. */
static u32 current_receivers(const struct airdrop_link *link,u32 count)
{
    const u32 now=link->micros();
    u32 kept=0;
    for (u32 i=0;i<count;++i) {
        if (!awdl_has_neighbor(link->session,peers[i].endpoint.address,now)) continue;
        if (kept!=i) peers[kept]=peers[i];
        ++kept;
    }
    return kept;
}

static u32 browse(const struct airdrop_link *link,const struct mta_send_job *job,const unsigned char tag[3])
{
    unsigned char wake[AIRDROP_WAKE_BYTES];
    const u32 size=airdrop_ble_wake(wake,sizeof(wake),tag);
    if (!link->session || !size || !link->start(wake,size)) return 0;
    u32 count=0;
    for (u32 n=0;n<MAX_REPLIES && count<MAX_RECEIVERS && job->active(job->context);++n) {
        struct airdrop_mdns_peer endpoint;
        const int rc=link->next(&endpoint);
        if (rc<0) return 0;
        if (!rc) break;
        count=current_receivers(link,count);
        struct airdrop_receiver *peer=&peers[count];
        peer->endpoint=endpoint;
        const unsigned char *source=peer->endpoint.address;
        u32 i=0;
        while (i<count && memcmp(source,peers[i].endpoint.address,16)) ++i;
        if (i<count || !link->connect(&peer->endpoint,AIRDROP_DISCOVER)) continue;
        br_sslio_context *io=airdrop_tls_connect(link,job,&identity,peer->pin,0,0);
        if (io && airdrop_discover(io,peer->name)) ++count;
        airdrop_tls_clear();
        link->disconnect();
    }
    return current_receivers(link,count);
}

/* When a transfer ends early, macOS does not only end the connection. It also
 * reports the error in a request of its own. Do the same, so that no receiver
 * keeps waiting for the rest. */
static void call_off(const struct airdrop_link *link,const struct mta_send_job *job,
                     volatile struct mta_send_job_report *report,struct airdrop_receiver *peer,const char *transfer)
{
    report->stage=7;
    if (!link->connect(&peer->endpoint,AIRDROP_FAREWELL)) return;
    br_sslio_context *io=airdrop_tls_connect(link,job,&identity,peer->pin,1,0);
    if (io && airdrop_cancel(io,transfer)) report->stage=8;
    airdrop_tls_clear();
    link->disconnect();
}

u32 airdrop_run(const struct airdrop_link *link,const struct mta_send_job *job,
                volatile struct mta_send_job_report *report,struct airdrop_records *records,airdrop_choose choose)
{
    unsigned char seed[MTA_ENTROPY_BYTES];
    char sender[13],transfer[37];
    report->stage=1;
    u32 result=SEND_ERR_PHOTO;
    if (!airdrop_archive_bytes(job->batch.files,job->batch.count)) goto stop;
    result=MTA_SEND_ENTROPY_FAILED;
    if (!job->entropy(job->context,seed,sizeof(seed)) || !mta_sender_certificate(&identity,seed) ||
        !job->entropy(job->context,seed,25)) goto stop;
    identifiers(seed,sender,transfer);
    report->stage=2;
    current_link=link;
    const u32 count=browse(link,job,seed+22);
    mta_wipe(seed,sizeof(seed));
    result=SEND_ERR_EMPTY;
    if (!count || !job->active(job->context)) goto stop;
    report->stage=3;
    const u32 index=choose(peers,count);
    result=SEND_ERR_EXPIRED;
    if (index>=count || !job->active(job->context)) goto stop;
    struct airdrop_receiver *peer=&peers[index];
    if (!awdl_has_neighbor(link->session,peer->endpoint.address,link->micros())) goto stop;
    /* Open a fresh connection to the exact receiver selected on camera.
     * Discover sockets can be half-closed by the phone. */
    job->progress(SEND_LINKING);
    result=MTA_SEND_INVITE_FAILED;
    report->stage=4;
    if (!link->connect(&peer->endpoint,AIRDROP_UPLOAD)) goto stop;
    br_sslio_context *io=airdrop_tls_connect(link,job,&identity,peer->pin,1,records);
    if (io) result=airdrop_offer(io,job,sender,transfer,report,link);
    airdrop_tls_report(report);
    airdrop_tls_clear();
    link->disconnect();
    /* A stop can come at the moment the receiver accepts. */
    if (result==MTA_SEND_DOWNLOAD_FAILED || (report->stage==5 && !job->active(job->context)))
        call_off(link,job,report,peer,transfer);
stop:
    current_link=0;
    mta_wipe(seed,sizeof(seed));
    mta_wipe(&identity,sizeof(identity));
    mta_wipe(peers,sizeof(peers));
    const u32 failure=link->error ? link->error() : 0;
    if (failure) result=failure;
    if (!link->stop()) return MTA_SEND_STOP_FAILED;
    return job->active(job->context) ? result : MTA_SEND_CANCELLED;
}
