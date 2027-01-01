/* SPDX-License-Identifier: MIT */
#include "awdl_sync.h"
#include <string.h>

/* Vendor action and TLV layouts, including the optional initial version:
 * https://github.com/t4t5/owly/blob/main/docs/SPEC.md (section 3)
 * https://github.com/TurcanS/samara/blob/main/docs/PROTOCOL.md (section 3.2)
 * All multibyte fields except the DNS pointer are little endian. */
enum { HEADER=16, MAX_BODY=2304, TU=1024, SLOTS=16, SLOT_TU=64 };
enum { SYNC=4, ELECTION=5, SERVICE=6, HT=7, PATH=12, ARPA=16, CHANNELS=18, VERSION=21, V2=24 };
static const unsigned char prefix[]={0x7f,0,0x17,0xf2,8,0x10};

static u32 le16(const unsigned char *p) { return p[0]|((u32)p[1]<<8); }
static u32 le32(const unsigned char *p) { return le16(p)|(le16(p+2)<<16); }
static void put16(unsigned char *p,u32 v) { p[0]=v; p[1]=v>>8; }
static void put32(unsigned char *p,u32 v) { put16(p,v); put16(p+2,v>>16); }

static int address(const unsigned char *p)
{
    static const unsigned char zero[6]={0};
    return !(p[0]&1) && memcmp(p,zero,6);
}

static u32 social_map(const unsigned char *channels)
{
    u32 map=0;
    for (u32 i=0;i<SLOTS;++i) {
        if (channels[i]==6) map|=1;
        if (channels[i]==44) map|=2;
        if (channels[i]==149) map|=4;
    }
    return map;
}

static int read_channels(const unsigned char *p,u32 n,unsigned char *channels)
{
    if (n<6 || p[0]!=SLOTS-1 || p[2] || p[3]!=3 || le16(p+4)!=0xffff) return 0;
    const u32 encoding=p[1],width=encoding ? 2 : 1;
    if ((encoding!=0 && encoding!=1 && encoding!=3) || n<6+SLOTS*width) return 0;
    /* Simple, legacy flags/channel, or modern channel/operating class.
     * Do not mistake a 6 GHz operating class for the same channel on 5 GHz. */
    for (u32 i=0;i<SLOTS;++i) {
        const unsigned char *slot=p+6+i*width;
        if (encoding==3 && slot[0] && slot[1]>=131 && slot[1]<=137) return 0;
        channels[i]=slot[encoding==1];
    }
    return social_map(channels)!=0;
}

int awdl_sync_parse(const unsigned char *body,u32 size,struct awdl_sync *out)
{
    if (!body || !out || size<HEADER || size>MAX_BODY || memcmp(body,prefix,sizeof(prefix)) ||
        (body[6]!=0 && body[6]!=3) || body[7]) return 0;

    struct awdl_sync s={.subtype=body[6],.tx_time_us=le32(body+8)};
    const u32 required=(1u<<SYNC)|(1u<<CHANNELS)|(1u<<V2);
    u32 seen=0,at=HEADER;
    while (size-at>=3) {
        const u32 type=body[at],n=le16(body+at+1);
        at+=3;
        if (n>size-at) return 0;
        const unsigned char *p=body+at;
        at+=n;
        /* Ignore v1 in favor of v2 regardless of order. Some iPhones send
         * just two bytes of Service Parameters, without an indicator. */
        if (type==SERVICE && n<5) continue;
        if (type!=SYNC && type!=CHANNELS && type!=V2 && type!=VERSION && type!=SERVICE) continue;
        if (seen&(1u<<type)) return 0;
        seen|=1u<<type;
        if (type==SYNC) {
            /* Only the independent Channel Sequence attribute is normative. */
            if (n<31 || le16(p+5)!=16 || p[27]!=4) return 0;
            const u32 down=le16(p+1);
            if (!down || down>SLOT_TU) return 0;
            s.next_aw_us=down*TU;
            s.aw_counter=le16(p+29);
        } else if (type==SERVICE) {
            s.sui=le16(p+3);
            s.has_sui=1;
        } else if (type==CHANNELS) {
            if (!read_channels(p,n,s.channels)) return 0;
        } else if (type==V2) {
            if (n<40 || !address(p) || !address(p+6)) return 0;
            memcpy(s.master,p,6);
            memcpy(s.sync,p+6,6);
            s.counter=le32(p+12);
            s.height=le32(p+16);
            s.metric=le32(p+20);
            s.own_metric=le32(p+24);
            s.own_counter=le32(p+36);
        } else {
            if (n!=2 || !p[0] || !p[1]) return 0;
            s.version=p[0];
            s.device_class=p[1];
        }
    }
    /* Some MIFs end with one or two zero bytes. */
    while (at<size) if (body[at++]) return 0;
    if ((seen&required)!=required) return 0;
    *out=s;
    return 1;
}

/* Build the 16-slot operating-class representation used in both TLVs.
 * Limit announcements to 2.4 GHz and the 5 GHz 80 MHz channel groups. */
static int make_channels(unsigned char seq[38],const unsigned char *channels)
{
    static const unsigned char header[]={15,3,0,3,0xff,0xff};
    memcpy(seq,header,sizeof(header));
    for (u32 i=0;i<SLOTS;++i) {
        u32 ch=channels[i],op;
        if (!ch) op=0;
        else if (ch<=13) op=81;
        else if (((ch>=36 && ch<=64) || (ch>=100 && ch<=144)) && !(ch&3)) op=128;
        else if (ch>=149 && ch<=161 && (ch&3)==1) op=128;
        else return 0;
        seq[6+i*2]=ch;
        seq[7+i*2]=op;
    }
    return 1;
}

/* Fixed-size attributes. Reserve the entire body before writing anything. */
enum { SYNC_LEN=33+38+2, ELECTION_LEN=21, SEQ_LEN=38+3, V2_LEN=40,
       SERVICE_LEN=9, HT_LEN=8, PATH_LEN=7, VERSION_LEN=2 };
static const unsigned char host[]="Nikon-Z7II";
enum { ARPA_LEN=4+sizeof(host)-1, PSF_LEN=HEADER+8*3+SYNC_LEN+ELECTION_LEN+
       SEQ_LEN+V2_LEN+SERVICE_LEN+HT_LEN+PATH_LEN+VERSION_LEN, MIF_LEN=PSF_LEN+3+ARPA_LEN };
_Static_assert(MIF_LEN<=AWDL_SYNC_BYTES,"AWDL action buffer size");

static unsigned char *attribute(unsigned char **at,u32 type,u32 len)
{
    unsigned char *p=*at;
    p[0]=type;
    put16(p+1,len);
    *at=p+3+len;
    return p+3;
}

u32 awdl_sync_encode(unsigned char *body,u32 capacity,const struct awdl_sync *s)
{
    if (!body || !s || (s->subtype!=0 && s->subtype!=3) || !s->next_aw_us ||
        s->next_aw_us>SLOT_TU*TU || s->aw_counter>65535 || s->height>255 ||
        !s->version || s->version>255 || !s->device_class || s->device_class>255 ||
        !address(s->master) || !address(s->sync)) return 0;
    const u32 bytes=s->subtype ? MIF_LEN : PSF_LEN;
    const u32 map=social_map(s->channels),down=(s->next_aw_us+TU-1)/TU;
    unsigned char seq[38];
    if (capacity<bytes || !map || !make_channels(seq,s->channels)) return 0;
    memset(body,0,bytes);
    memcpy(body,prefix,sizeof(prefix));
    body[6]=s->subtype;
    put32(body+8,s->tx_time_us);
    put32(body+12,s->tx_time_us);

    unsigned char *at=body+HEADER;
    unsigned char *p=attribute(&at,SYNC,SYNC_LEN);
    p[0]=s->channels[(s->aw_counter/4)%SLOTS];
    put16(p+1,down);
    p[3]=(map&1) ? 6 : (map&2) ? 44 : 149;
    put16(p+5,16);
    put16(p+7,110);
    put16(p+9,0x1800);
    put16(p+11,16);
    put16(p+13,16);
    put16(p+15,down>48 ? down-48 : 0); /* Time left in common AW. */
    memset(p+17,3,4);
    memcpy(p+21,s->master,6);
    p[27]=4;
    put16(p+29,s->aw_counter);
    put16(p+31,s->aw_counter);
    memcpy(p+33,seq,sizeof(seq));

    p=attribute(&at,ELECTION,ELECTION_LEN);
    p[3]=s->height;
    memcpy(p+5,s->master,6);
    put32(p+11,s->metric);
    put32(p+15,s->own_metric);
    memcpy(attribute(&at,CHANNELS,SEQ_LEN),seq,sizeof(seq));
    p=attribute(&at,V2,V2_LEN);
    memcpy(p,s->master,6);
    memcpy(p+6,s->sync,6);
    put32(p+12,s->counter);
    put32(p+16,s->height);
    put32(p+20,s->metric);
    put32(p+24,s->own_metric);
    put32(p+36,s->own_counter);

    p=attribute(&at,SERVICE,SERVICE_LEN);
    if (s->has_sui) put16(p+3,s->sui);
    /* macOS sends no unicast to a peer without 802.11n capabilities. Two
     * reserved bytes, then the start of the HT Capabilities element. Claim
     * 20 MHz, no spatial multiplexing power save and MCS 0 to 7 only. */
    p=attribute(&at,HT,HT_LEN);
    p[2]=0x0c;
    p[5]=0xff;
    if (s->subtype) {
        p=attribute(&at,ARPA,ARPA_LEN);
        p[0]=3;
        p[1]=sizeof(host)-1;
        memcpy(p+2,host,sizeof(host)-1);
        p[ARPA_LEN-2]=0xc0;
        p[ARPA_LEN-1]=0x0c;
    }
    /* Announce only actual social channels.
     * macOS 27 reads the country code whatever the flags say, and ignores
     * every frame of a peer without one. X0 names no country, as in OWL. */
    p=attribute(&at,PATH,PATH_LEN);
    put16(p,0x0300);
    p[2]='X';
    p[3]='0';
    put16(p+5,map);
    p=attribute(&at,VERSION,VERSION_LEN);
    p[0]=s->version;
    p[1]=s->device_class;
    return bytes;
}
