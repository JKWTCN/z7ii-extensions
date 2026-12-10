/* SPDX-License-Identifier: MIT */
#include "subject_af_peer.h"
#include "host_version.h"
#include "slave_peer.h"
#include "subject_af.h"

typedef z72_u32 u32;
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

/* The subject worker accepts snapshots up to 125 ms old and its tracking
 * handoff rejects results older than 650 ms. Leave room for that handoff. */
enum { PEER_WAIT_MS=500, PEER_POLL_MS=5 };
enum peer_result { PEER_LOCAL,PEER_MISS,PEER_HIT,PEER_TIMEOUT,PEER_CANCELLED };
/* The subject AF worker is the only request producer. */
static struct z72_subject_af_mailbox *mailbox;
static int host_r5;
static u32 sequence,peer_version,bird_peer_ready;

int z72_subject_af_bird_peer_ready(void)
{
    return __atomic_load_n(&bird_peer_ready,__ATOMIC_ACQUIRE);
}

static struct z72_subject_af_mailbox *connect_peer(void)
{
    if (!host_r5) host_r5=z72_host_detect()==Z72_HOST_R5 ? 1 : -1;
    if (host_r5!=1) return 0;
    const volatile struct z72_slave_peer_header *header=z72_slave_peer_image();
    if (!header) return 0;
    z72_slave_peer_invalidate(header,sizeof(*header));
    u32 version=header->version;
    if (header->protocol!=Z72_SUBJECT_AF_PEER_PROTOCOL ||
        (version!=Z72_SUBJECT_AF_PEER_VERSION && version!=Z72_SUBJECT_AF_PEER_BIRD_V1) ||
        header->bytes!=sizeof(struct z72_subject_af_mailbox)) return 0;
    struct z72_subject_af_mailbox *candidate=z72_slave_peer_alias((u32)header->mailbox,sizeof(*candidate));
    u32 offset=(u32)candidate-(u32)header;
    if (!candidate || offset<64u || offset>Z72_SLAVE_MAX_IMAGE-sizeof(*candidate)) return 0;
    peer_version=version;
    __atomic_store_n(&bird_peer_ready,1,__ATOMIC_RELEASE);
    return candidate;
}

static enum peer_result peer_detect(enum z72_subject_af_model model,const unsigned char *frame,
                                   const struct z72_subject_af_roi *roi,u32 epoch,struct z72_subject_af_hit *hit)
{
    if (!mailbox) mailbox=connect_peer();
    if (!mailbox || (peer_version==Z72_SUBJECT_AF_PEER_BIRD_V1 && model!=Z72_SUBJECT_AF_BIRD))
        return PEER_LOCAL;

    volatile struct z72_subject_af_peer_reply *reply=&mailbox->reply;
    z72_slave_peer_invalidate(reply,sizeof(*reply));
    /* A timed-out or cancelled request can still own the remote pixels. */
    if (reply->sequence!=sequence) return PEER_LOCAL;
    if (!++sequence) ++sequence;
    u32 start=z72_subject_af_tick();
    CALL(0x10360f44u,void,void *,const void *,u32)(mailbox->pixels,frame,sizeof(mailbox->pixels));
    z72_slave_peer_clean(mailbox->pixels,sizeof(mailbox->pixels));
    mailbox->request.roi=*roi;
    mailbox->request.model=model;
    __asm__ volatile("dmb sy" ::: "memory");
    mailbox->request.sequence=sequence;
    z72_slave_peer_clean(&mailbox->request,sizeof(mailbox->request));

    for (;;) {
        z72_slave_peer_invalidate(reply,sizeof(*reply));
        if (!z72_subject_af_current(epoch)) return PEER_CANCELLED;
        if (z72_subject_af_tick()-start>=PEER_WAIT_MS) return PEER_TIMEOUT;
        if (reply->sequence==sequence) {
            __asm__ volatile("dmb sy" ::: "memory");
            if (!reply->found) return PEER_MISS;
            *hit=reply->hit;
            return PEER_HIT;
        }
        CALL(0x103dc539u,void,u32)(PEER_POLL_MS);
    }
}

int z72_subject_af_run_detector(const struct z72_subject_af_detector *detector,const unsigned char *frame,
                                const struct z72_subject_af_roi *roi,u32 epoch,struct z72_subject_af_hit *hit)
{
    enum z72_subject_af_model model=detector->peer_model;
    if (!model) return detector->detect(frame,roi,epoch,hit);
    enum peer_result result=peer_detect(model,frame,roi,epoch,hit);
    if (result==PEER_LOCAL) return detector->detect(frame,roi,epoch,hit);
    return result==PEER_HIT;
}
