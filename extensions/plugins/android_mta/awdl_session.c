/* SPDX-License-Identifier: MIT */
#include "awdl_session.h"
#include <string.h>

/* Single-radio sender. See Owly SPEC.md §3.3–4. Keep local and remote
 * timelines separate: hearing a node need not mean our clocks agree. */
enum { LOCAL_METRIC=60, PSF_INTERVAL=110*AWDL_TU, MAX_HEIGHT=8 };
_Static_assert(AWDL_EXPIRY<=64*PSF_INTERVAL,"PSF skip range");
static const unsigned char multicast[6]={0x33,0x33,0,0,0,0xfb};

static int station(const unsigned char *address)
{
    static const unsigned char zero[6]={0};
    return address && !(address[0]&1) && memcmp(address,zero,sizeof(zero));
}

int awdl_begin(struct awdl_session *s,const unsigned char address[6],u32 channel,u32 now)
{
    if (!s || !station(address) || (channel!=6 && channel!=44 && channel!=149)) return 0;
    memset(s,0,sizeof(*s));
    s->channel=channel;
    memcpy(s->address,address,6);
    awdl_link_local(address,s->ip);
    s->origin=now;
    s->last_mif=s->last_query=now-AWDL_SLOT;
    s->last_psf=s->psf_anchor=now-PSF_INTERVAL;
    s->master=AWDL_NEIGHBORS;
    return 1;
}

/* Prefer the best advertised master, then its counter and address. For
 * multiple paths to the same master choose the shortest deterministic path.
 * Never synchronize to a node that already depends on us. */
static void elect(struct awdl_session *s)
{
    u32 winner=AWDL_NEIGHBORS,metric=LOCAL_METRIC,counter=0,height=0;
    const unsigned char *master=s->address;
    for (u32 i=0;i<AWDL_NEIGHBORS;++i) {
        const struct awdl_neighbor *p=&s->peers[i];
        const struct awdl_sync *a=&p->schedule;
        if (!p->valid || a->height>=MAX_HEIGHT || !memcmp(a->master,s->address,6) ||
            !memcmp(a->sync,s->address,6)) continue;
        if (a->metric!=metric) {
            if (a->metric<metric) continue;
        } else if (a->counter!=counter) {
            if (a->counter<counter) continue;
        } else {
            const int diff=memcmp(a->master,master,6);
            if (diff<0 || (!diff && a->height>=height)) continue;
        }
        winner=i;
        master=a->master;
        metric=a->metric;
        counter=a->counter;
        height=a->height;
    }
    s->master=winner;
    if (winner<AWDL_NEIGHBORS) s->origin=s->peers[winner].origin;
}

void awdl_expire(struct awdl_session *s,u32 now)
{
    for (u32 i=0;i<AWDL_NEIGHBORS;++i) {
        struct awdl_neighbor *p=&s->peers[i];
        if (p->valid && now-p->last_seen>=AWDL_EXPIRY) memset(p,0,sizeof(*p));
        struct awdl_pending *q=&s->pending[i];
        if ((q->mif || q->version) && now-q->last_seen>=AWDL_EXPIRY) memset(q,0,sizeof(*q));
    }
    elect(s);
}

static struct awdl_neighbor *lookup(struct awdl_session *s,const unsigned char from[6])
{
    for (u32 i=0;i<AWDL_NEIGHBORS;++i)
        if (s->peers[i].valid && !memcmp(s->peers[i].address,from,6)) return s->peers+i;
    return 0;
}

u32 awdl_generation(const struct awdl_session *s,const unsigned char ip[16],u32 now)
{
    for (u32 i=0;i<AWDL_NEIGHBORS;++i) {
        const struct awdl_neighbor *p=s->peers+i;
        if (p->valid && now-p->last_seen<AWDL_EXPIRY && !memcmp(p->ip,ip,16)) return p->generation;
    }
    return 0;
}

int awdl_has_neighbor(const struct awdl_session *s,const unsigned char ip[16],u32 now)
{
    return awdl_generation(s,ip,now)!=0;
}

/* A lone iPhone can emit a MIF before it starts including Version (Samara
 * PROTOCOL.md §3.2). Join observations by source only, using the most
 * recent schedule. An incomplete observation can replace only another
 * pending entry, never a qualified peer. */
static int qualify(struct awdl_session *s,u32 now,const unsigned char from[6],struct awdl_sync *a)
{
    int mif=a->subtype==AWDL_MIF;
    if (!mif && !a->version) return 0;
    struct awdl_pending *slot=s->pending;
    u32 oldest=0;
    for (u32 i=0;i<AWDL_NEIGHBORS;++i) {
        struct awdl_pending *p=&s->pending[i];
        if (!memcmp(p->address,from,6)) {
            mif|=p->mif;
            if (!a->version) {
                a->version=p->version;
                a->device_class=p->device_class;
            }
            if (!a->has_sui) {
                a->has_sui=p->has_sui;
                a->sui=p->sui;
            }
            memset(p,0,sizeof(*p));
            slot=p;
            break;
        }
        const u32 age=(p->mif || p->version) ? now-p->last_seen : AWDL_EXPIRY;
        if (age>oldest) { oldest=age; slot=p; }
    }
    if (mif && a->version) return 1;
    memcpy(slot->address,from,6);
    slot->last_seen=now;
    slot->mif=mif;
    slot->version=a->version;
    slot->device_class=a->device_class;
    slot->has_sui=a->has_sui;
    slot->sui=a->sui;
    return 0;
}

int awdl_action_rx(struct awdl_session *s,u32 now,const unsigned char from[6],
                   const unsigned char *body,u32 bytes)
{
    struct awdl_sync a;
    return awdl_sync_parse(body,bytes,&a) && awdl_action_decoded(s,now,from,&a);
}

int awdl_action_decoded(struct awdl_session *s,u32 now,const unsigned char from[6],
                        const struct awdl_sync *schedule)
{
    if (!s || !schedule || !station(from) || !memcmp(from,s->address,6) ||
        !schedule->next_aw_us || schedule->next_aw_us>AWDL_SLOT) return 0;
    struct awdl_sync a=*schedule;
    awdl_expire(s,now);
    struct awdl_neighbor *p=lookup(s,from);
    if (!p) {
        for (u32 i=0;i<AWDL_NEIGHBORS;++i)
            if (!s->peers[i].valid) { p=s->peers+i; break; }
        if (!p || !qualify(s,now,from,&a)) return 0;
        memcpy(p->address,from,6);
        awdl_link_local(from,p->ip);
        p->valid=1;
    } else {
        if (!a.version) {
            a.version=p->schedule.version;
            a.device_class=p->schedule.device_class;
        }
        /* Only an observed change invalidates this peer's partial DNS-SD
         * records. An absent or short Service Parameters TLV is not a reset. */
        if (!a.has_sui) {
            a.has_sui=p->schedule.has_sui;
            a.sui=p->schedule.sui;
        } else if (p->schedule.has_sui && a.sui!=p->schedule.sui) {
            memset(&p->mdns,0,sizeof(p->mdns));
            p->generation=0;
        }
    }
    if (!p->generation) {
        if (!++s->generation) ++s->generation;
        p->generation=s->generation;
    }
    p->last_seen=now;
    p->schedule=a;
    /* A slot starts every four AWs. The transmitter's clock has its own
     * epoch, so anchor the remaining interval at our receive timestamp. */
    p->origin=now+a.next_aw_us-AWDL_SLOT-(a.aw_counter>>2)*AWDL_SLOT;
    ++s->actions;
    elect(s);
    return 1;
}

/* Wakeups can land a few ms late. Compare the last successful send with
 * the elected slot boundary, and prevent bursts on a master change or stall. */
static int new_slot(const struct awdl_session *s,u32 now,u32 last)
{
    const u32 age=now-last;
    return age>=AWDL_SLOT/2 && age>((now-s->origin)&(AWDL_SLOT-1));
}

u32 awdl_action_due(struct awdl_session *s,u32 now,unsigned char *body,u32 capacity)
{
    awdl_expire(s,now);
    const int mif=new_slot(s,now,s->last_mif);
    if (!mif && (now-s->psf_anchor<PSF_INTERVAL || now-s->last_psf<PSF_INTERVAL/2)) return 0;
    const u32 elapsed=now-s->origin;
    struct awdl_sync a={
        .subtype=mif ? AWDL_MIF : AWDL_PSF,.tx_time_us=now,
        .next_aw_us=AWDL_SLOT-(elapsed&(AWDL_SLOT-1)),.aw_counter=(elapsed>>14)&65535u,
        .metric=LOCAL_METRIC,.own_metric=LOCAL_METRIC,
        .version=AWDL_LOCAL_VERSION,.device_class=AWDL_LOCAL_DEVICE_CLASS
    };
    memset(a.channels,s->channel,sizeof(a.channels));
    if (s->master<AWDL_NEIGHBORS) {
        const struct awdl_neighbor *p=s->peers+s->master;
        a.metric=p->schedule.metric;
        a.counter=p->schedule.counter;
        a.height=p->schedule.height+1;
        memcpy(a.master,p->schedule.master,6);
        memcpy(a.sync,p->address,6);
    } else {
        memcpy(a.master,s->address,6);
        memcpy(a.sync,s->address,6);
    }
    const u32 bytes=awdl_sync_encode(body,capacity,&a);
    if (bytes) {
        if (mif) s->last_mif=now;
        else {
            /* Skip missed periods without moving phase on every poll.
             * Fewer than 64 fit before expiry. A descending step avoids
             * linking a division helper on ARM926. */
            s->last_psf=now;
            if (now-s->psf_anchor>=AWDL_EXPIRY) s->psf_anchor=now;
            else for (u32 step=32*PSF_INTERVAL;step>=PSF_INTERVAL;step>>=1)
                if (now-s->psf_anchor>=step) s->psf_anchor+=step;
        }
    }
    return bytes;
}

/* We never leave the channel, so only the peer's schedule counts. Slots in a
 * row are one visit. It is only uncertain when the peer arrives and leaves. */
u32 awdl_window_remaining(const struct awdl_session *s,const struct awdl_neighbor *p,u32 now)
{
    const u32 elapsed=now-p->origin,age=now-p->last_seen;
    const u32 slot=elapsed>>16,offset=elapsed&(AWDL_SLOT-1);
    const unsigned char *channels=p->schedule.channels;
    if (!p->valid || age>=AWDL_EXPIRY || channels[slot&15u]!=s->channel ||
        (offset<AWDL_GUARD && channels[(slot-1u)&15u]!=s->channel)) return 0;
    u32 left=AWDL_SLOT-offset;
    for (u32 i=1;i<16u && channels[(slot+i)&15u]==s->channel;++i) left+=AWDL_SLOT;
    left=left>AWDL_GUARD ? left-AWDL_GUARD : 0;
    return left<AWDL_EXPIRY-age ? left : AWDL_EXPIRY-age;
}

int awdl_window(const struct awdl_session *s,const struct awdl_neighbor *p,u32 now)
{
    return awdl_window_remaining(s,p,now)!=0;
}

/* A multicast query needs at least one peer in a shared slot. */
static const unsigned char *destination(const struct awdl_session *s,u32 now,const unsigned char *target)
{
    for (u32 i=0;i<AWDL_NEIGHBORS;++i) {
        const struct awdl_neighbor *p=&s->peers[i];
        if ((!target || !memcmp(target,p->ip,16)) && awdl_window(s,p,now))
            return target ? p->address : multicast;
    }
    return 0;
}

static u32 encode(struct awdl_session *s,const unsigned char *address,const unsigned char *ip,
                  u32 bytes,unsigned char dst[6],unsigned char *out,u32 capacity)
{
    const u32 n=awdl_data_encode(out,capacity,s->seq,ip,bytes);
    if (n) {
        memcpy(dst,address,6);
        ++s->seq;
    }
    return n;
}

u32 awdl_ipv6_tx(struct awdl_session *s,u32 now,const unsigned char *ip,u32 bytes,
                 unsigned char dst[6],unsigned char *out,u32 capacity)
{
    if (!ip || !dst || bytes<40 || memcmp(ip+8,s->ip,16)) return 0;
    awdl_expire(s,now);
    /* The IPv6 encoder permits only ff02::fb as a multicast destination. */
    const unsigned char *address=destination(s,now,ip[24]==0xff ? 0 : ip+24);
    return address ? encode(s,address,ip,bytes,dst,out,capacity) : 0;
}

u32 awdl_query_due(struct awdl_session *s,u32 now,unsigned char dst[6],unsigned char *out,u32 capacity)
{
    if (!out || !dst ||
        capacity<AWDL_DATA_HEADER+AWDL_MDNS_HEADER+AIRDROP_MDNS_QUERY_BYTES) return 0;
    awdl_expire(s,now);
    if (!new_slot(s,now,s->last_query)) return 0;
    unsigned char *ip=out+AWDL_DATA_HEADER,*dns=ip+AWDL_MDNS_HEADER;
    /* Give pending resolutions a turn in the target's own shared slot.
     * Follow-ups share the same one-question budget as browsing. */
    const u32 room=capacity-AWDL_DATA_HEADER-AWDL_MDNS_HEADER;
    u32 query=0,shared=0,i=s->query_cursor;
    for (u32 n=0;n<AWDL_NEIGHBORS;++n) {
        struct awdl_neighbor *p=s->peers+i;
        if (++i==AWDL_NEIGHBORS) i=0;
        if (!awdl_window(s,p,now)) continue;
        shared=1;
        query=airdrop_mdns_followup(&p->mdns,now,dns,room);
        if (query) { s->query_cursor=i; break; }
    }
    if (!shared) return 0;
    if (!query) {
        /* First wait for peers that arrive with this slot. */
        if (((now-s->origin)&(AWDL_SLOT-1))<AWDL_GUARD) return 0;
        query=airdrop_mdns_query(dns,room);
    }
    const u32 bytes=awdl_mdns_encode(ip,capacity-AWDL_DATA_HEADER,s->ip,dns,query);
    const u32 size=encode(s,multicast,ip,bytes,dst,out,capacity);
    if (size) s->last_query=now;
    return size;
}

static u32 receive(struct awdl_session *s,struct awdl_neighbor *p,u32 now,
                   const unsigned char *body,u32 bytes,awdl_deliver deliver,void *context)
{
    const unsigned char *ip;
    u32 n,seq;
    /* Do not judge a packet by its sequence number. A Mac counts all its
     * Wi-Fi traffic in it, so the gaps between packets for one peer are
     * arbitrary. TCP and DNS-SD both accept a repeated packet. */
    if (!awdl_data_parse(body,bytes,&seq,&ip,&n) || memcmp(ip+8,p->ip,16) ||
        (ip[24]!=0xff && memcmp(ip+24,s->ip,16))) return 0;
    p->last_seen=now;
    ++s->packets;
    return !!deliver(context,ip,n);
}

u32 awdl_data_rx(struct awdl_session *s,u32 now,const unsigned char from[6],
                 const unsigned char *body,u32 bytes,int aggregate,awdl_deliver deliver,void *context)
{
    if (!body || !from || !deliver) return 0;
    awdl_expire(s,now);
    struct awdl_neighbor *p=lookup(s,from);
    if (!p) return 0;
    if (!aggregate) return receive(s,p,now,body,bytes,deliver,context);

    /* Validate the complete A-MSDU layout before dispatching anything. */
    u32 offsets[AWDL_MAX_AGGREGATE],sizes[AWDL_MAX_AGGREGATE],count=0,accepted=0;
    for (u32 at=0;at<bytes;) {
        const unsigned char *part=body+at;
        if (count==AWDL_MAX_AGGREGATE || bytes-at<14 || memcmp(part+6,from,6) ||
            (memcmp(part,s->address,6) && memcmp(part,multicast,6))) return 0;
        const u32 n=((u32)part[12]<<8)|part[13];
        at+=14;
        if (n<AWDL_DATA_HEADER+40 || n>AWDL_DATA_HEADER+AWDL_IPV6_MTU || n>bytes-at) return 0;
        offsets[count]=at;
        sizes[count++]=n;
        at+=n;
        if (at==bytes) break;
        at=(at+3u)&~3u;
        if (at>=bytes) return 0;
    }
    for (u32 i=0;i<count;++i)
        accepted+=receive(s,p,now,body+offsets[i],sizes[i],deliver,context);
    return accepted;
}

int awdl_service_rx(struct awdl_session *s,const unsigned char *ip,u32 bytes,
                    struct airdrop_mdns_peer *service)
{
    const unsigned char *dns;
    u32 n;
    if (!awdl_mdns_parse(ip,bytes,s->ip,&dns,&n)) return 0;
    for (u32 i=0;i<AWDL_NEIGHBORS;++i) {
        struct awdl_neighbor *p=s->peers+i;
        if (p->valid && !memcmp(p->ip,ip+8,16))
            return airdrop_mdns_collect(&p->mdns,p->last_seen,dns,n,p->ip,service);
    }
    return 0;
}
