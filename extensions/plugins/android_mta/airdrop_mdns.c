/* SPDX-License-Identifier: MIT */
#include "airdrop_mdns.h"
#include <string.h>

enum { HEADER=12, PTR=12, AAAA=28, SRV=33, NAME_BYTES=256 };
enum { HAVE_PTR=1, HAVE_SRV=2, HAVE_AAAA=4, COMPLETE=7, ASKED=8, SECOND=1000000 };
static const unsigned char service[]="\010_airdrop\004_tcp\005local";
static const unsigned char local[]="\005local";

static u32 question(unsigned char *out,u32 capacity,u32 type,const char *label,
                    const unsigned char *domain,u32 length)
{
    const u32 n=label ? strlen(label) : 0;
    const u32 size=HEADER+(n ? n+1 : 0)+length+4;
    if (!out || capacity<size) return 0;
    memset(out,0,size);
    out[5]=1;
    if (n) {
        out[HEADER]=n;
        memcpy(out+HEADER+1,label,n);
    }
    memcpy(out+size-4-length,domain,length);
    out[size-3]=type;
    /* Ask for a unicast reply (RFC 6762 §5.4). A Mac sends its multicast on
     * channel 6 only, whichever channel the question came on. */
    out[size-2]=0x80;
    out[size-1]=1;
    return size;
}

u32 airdrop_mdns_query(unsigned char *out,u32 capacity)
{
    _Static_assert(HEADER+sizeof(service)+4==AIRDROP_MDNS_QUERY_BYTES,"AirDrop PTR query size");
    return question(out,capacity,PTR,0,service,sizeof(service));
}

static int active(struct airdrop_mdns_cache *cache,u32 now)
{
    if (!cache || !cache->records) return 0;
    if (now-cache->since<cache->lifetime_us) return 1;
    cache->records=0;
    return 0;
}

/* RFC 6763 §12. Additional records are optional. Ask for the missing
 * instance SRV, then the address of its target, once per second at most. */
u32 airdrop_mdns_followup(struct airdrop_mdns_cache *cache,u32 now,unsigned char *out,u32 capacity)
{
    if (!active(cache,now) || !(cache->records&HAVE_PTR) ||
        ((cache->records&ASKED) && now-cache->asked<SECOND)) return 0;
    const u32 size=(cache->records&HAVE_SRV) ?
        question(out,capacity,AAAA,cache->host,local,sizeof(local)) :
        question(out,capacity,SRV,cache->peer.instance,service,sizeof(service));
    if (size) {
        cache->records|=ASKED;
        cache->asked=now;
    }
    return size;
}

static u32 be16(const unsigned char *p) { return ((u32)p[0]<<8)|p[1]; }

struct message {
    const unsigned char *data;
    unsigned char labels[AIRDROP_MDNS_MAX_BYTES/8];
};

/* Retain the label lengths. A literal dot inside an instance is data.
 * Accept compression only to a known boundary in an earlier name. */
static int decode(struct message *m,u32 *offset,u32 end,unsigned char out[NAME_BYTES])
{
    u32 at=*offset,start=at,used=0,jumps=0;
    while (at<end) {
        m->labels[at>>3]|=1u<<(at&7u);
        const u32 n=m->data[at++];
        if (n>=192u) {
            if (at==end || jumps>=16u) return 0;
            const u32 target=((n&63u)<<8)|m->data[at++];
            if (target>=start || !(m->labels[target>>3]&(1u<<(target&7u)))) return 0;
            if (!jumps) *offset=at;
            ++jumps;
            end=start;
            at=start=target;
            continue;
        }
        if (n>63u || n>end-at || used+n>=NAME_BYTES) return 0;
        out[used++]=(unsigned char)n;
        if (!n) {
            if (!jumps) *offset=at;
            return 1;
        }
        for (u32 i=0;i<n;++i) {
            const unsigned char c=m->data[at++];
            if (c<32u || c==127u) return 0;
            out[used++]=c;
        }
    }
    return 0;
}

static unsigned char lower(unsigned char c) { return c>='A' && c<='Z' ? c+32 : c; }

static int same(const unsigned char *a,const unsigned char *b)
{
    while (*a && lower(*a)==lower(*b)) { ++a; ++b; }
    return !*a && !*b;
}

static int label_under(const unsigned char *name,const unsigned char *domain)
{
    return *name && same(name+1+*name,domain);
}

/* Each AWDL response must describe one unambiguous AirDrop endpoint.
 * PTR, SRV and AAAA can arrive in any order within the datagram. */
static int remember(char saved[64],const unsigned char *name)
{
    const u32 n=*name++;
    if (*saved) {
        if (strlen(saved)!=n) return 0;
        for (u32 i=0;i<n;++i) if (lower(saved[i])!=lower(name[i])) return 0;
    }
    memcpy(saved,name,n);
    saved[n]=0;
    return 1;
}

static int join(char name[64],const char old[64])
{
    if (!*name) memcpy(name,old,64);
    return !*old || same((const unsigned char *)name,(const unsigned char *)old);
}

int airdrop_mdns_collect(struct airdrop_mdns_cache *cache,u32 now,const unsigned char *packet,
                         u32 bytes,const unsigned char source[16],struct airdrop_mdns_peer *peer)
{
    static const unsigned char prefix[16]={0xfe,0x80};
    /* Only a complete standard response without an error, from a
     * link-local unicast source with a nonzero interface identifier. */
    if (!peer || !source || !packet || bytes<HEADER || bytes>AIRDROP_MDNS_MAX_BYTES ||
        memcmp(source,prefix,8) || !memcmp(source+8,prefix+8,8) ||
        (be16(packet+2)&0xfa0fu)!=0x8000u) return 0;
    const u32 questions=be16(packet+4),answers=be16(packet+6),count=answers+be16(packet+10);
    if (!answers || be16(packet+8) || questions>16u || count>64u) return 0;
    struct message m={.data=packet};
    /* Parse transactionally. A malformed trailing record must never commit
     * any of the preceding names or change an existing pending chain. */
    struct airdrop_mdns_cache r={.since=now,.lifetime_us=5*SECOND};
    unsigned char owner[NAME_BYTES],target[NAME_BYTES];
    u32 at=HEADER;
    for (u32 i=0;i<questions;++i) {
        if (!decode(&m,&at,bytes,owner) || bytes-at<4u) return 0;
        at+=4u;
    }
    for (u32 i=0;i<count;++i) {
        if (!decode(&m,&at,bytes,owner) || bytes-at<10u) return 0;
        const u32 type=be16(packet+at),length=be16(packet+at+8);
        const int internet=(be16(packet+at+2)&0x7fffu)==1u;
        const u32 ttl=(be16(packet+at+4)<<16)|be16(packet+at+6);
        u32 kind=0;
        at+=10u;
        if (length>bytes-at) return 0;
        const u32 end=at+length;
        if (type==PTR || type==SRV) {
            const u32 skip=type==SRV ? 6u : 0u;
            u32 pos=at+skip;
            if (!decode(&m,&pos,end,target) || pos!=end) return 0;
            if (type==PTR && same(owner,service)) {
                if (!label_under(target,service) || !remember(r.peer.instance,target)) return 0;
                kind=HAVE_PTR;
            } else if (type==SRV && label_under(owner,service)) {
                const u32 port=be16(packet+at+4);
                if (!port || (r.peer.port && r.peer.port!=port) ||
                    !remember(r.peer.instance,owner) || !label_under(target,local) || !remember(r.host,target))
                    return 0;
                r.peer.port=port;
                kind=HAVE_SRV;
            }
        } else if (type==AAAA) {
            if (length!=16u || memcmp(packet+at,source,16) ||
                !label_under(owner,local) || !remember(r.host,owner)) return 0;
            kind=HAVE_AAAA;
        }
        if (kind) {
            if (!internet) return 0;
            r.records|=kind;
            if (ttl<5 && ttl*SECOND<r.lifetime_us) r.lifetime_us=ttl*SECOND;
        }
        at=end;
    }
    if (at!=bytes || !r.records) return 0;
    memcpy(r.peer.address,source,16);
    if (active(cache,now)) {
        const struct airdrop_mdns_peer *old=&cache->peer;
        if (memcmp(old->address,source,16)) return 0;
        if (r.records!=COMPLETE || !r.lifetime_us) {
            if (!join(r.peer.instance,old->instance) || !join(r.host,cache->host) ||
                (old->port && r.peer.port && old->port!=r.peer.port)) return 0;
            if (!r.peer.port) r.peer.port=old->port;
            /* Repeated partial replies cannot extend the first record's
             * lease. Only an SRV changes the next question from SRV to AAAA. */
            const u32 left=cache->lifetime_us-(now-cache->since);
            if (left<r.lifetime_us) r.lifetime_us=left;
            if (!(r.records&~cache->records&HAVE_SRV)) {
                r.records|=cache->records&ASKED;
                r.asked=cache->asked;
            }
            r.records|=cache->records&COMPLETE;
        }
    }
    if (!r.lifetime_us) { /* Matching goodbye. */
        if (cache) cache->records=0;
        return 0;
    }
    if ((r.records&COMPLETE)!=COMPLETE) {
        if (cache) *cache=r;
        return 0;
    }
    if (cache) cache->records=0;
    *peer=r.peer;
    return 1;
}

int airdrop_mdns_parse(const unsigned char *packet,u32 bytes,const unsigned char source[16],
                       struct airdrop_mdns_peer *peer)
{
    return airdrop_mdns_collect(0,0,packet,bytes,source,peer);
}
