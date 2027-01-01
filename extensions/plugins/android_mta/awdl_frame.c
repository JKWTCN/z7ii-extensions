/* SPDX-License-Identifier: MIT */
#include "awdl_frame.h"
#include <string.h>

/* https://github.com/t4t5/owly/blob/main/docs/SPEC.md §3.1, §3.2 and §3.5.
 * Three MAC addresses without a distribution system.
 * Only the retry flag may be set. No fragments, encryption or HT control. */
enum { ACTION=0xd0, DATA=0x08, QOS=0x88, RETRY=8, AMSDU=0x80, MAX_MPDU=11454-4 };
static const unsigned char bssid[6]={0,0x25,0,0xff,0x94,0x73};
static const unsigned char broadcast[6]={255,255,255,255,255,255};
static const unsigned char mdns[6]={0x33,0x33,0,0,0,0xfb};

static int station(const unsigned char *mac)
{
    static const unsigned char zero[6]={0};
    return mac && !(mac[0]&1) && memcmp(mac,zero,6) && memcmp(mac,bssid,6);
}

static int action_body(const unsigned char *body,u32 n)
{
    static const unsigned char prefix[]={0x7f,0,0x17,0xf2,8,0x10};
    return n>=16 && n<=2304 && !memcmp(body,prefix,sizeof(prefix)) &&
        (body[6]==AWDL_PSF || body[6]==AWDL_MIF) && !body[7];
}

static int data_body(const unsigned char *body,u32 n)
{
    const unsigned char *ip;
    u32 seq,bytes;
    return awdl_data_parse(body,n,&seq,&ip,&bytes);
}

int awdl_frame_parse(const unsigned char *raw,u32 n,const unsigned char local[6],struct awdl_frame *out)
{
    if (!raw || !out || n<AWDL_ACTION_HEADER || n>MAX_MPDU || !station(local) ||
        (raw[1]&~RETRY) || (raw[22]&15) || memcmp(raw+16,bssid,6)) return 0;
    const unsigned char *dst=raw+4,*src=raw+10;
    const int action=raw[0]==ACTION,qos=raw[0]==QOS;
    const u32 header=qos ? AWDL_QOS_HEADER : AWDL_ACTION_HEADER;
    if ((!action && !qos && raw[0]!=DATA) || n<header ||
        !station(src) || !memcmp(src,local,6) ||
        (memcmp(dst,local,6) && memcmp(dst,action ? broadcast : mdns,6))) return 0;

    const int aggregate=qos && (raw[24]&AMSDU);
    const unsigned char *body=raw+header;
    n-=header;
    if (aggregate) {
        /* Check the first LLC payload. awdl_data_rx validates all subframe
         * addresses, padding, lengths and the 16-subframe bound. */
        if (n<14) return 0;
        const u32 first=((u32)body[12]<<8)|body[13];
        if (first>n-14 || !data_body(body+14,first)) return 0;
    } else if (!(action ? action_body(body,n) : data_body(body,n))) return 0;
    *out=(struct awdl_frame){src,dst,body,n,action,aggregate};
    return 1;
}

int awdl_rx_accept(const struct awdl_rx *rx,const struct awdl_rx_window *window,
                   struct awdl_frame *frame,struct awdl_sync *schedule)
{
    if (frame) memset(frame,0,sizeof(*frame));
    if (schedule) memset(schedule,0,sizeof(*schedule));
    if (!rx || !window || !frame || !schedule ||
        (window->channel!=6 && window->channel!=44 && window->channel!=149) ||
        rx->channel!=window->channel || window->now-rx->micros>=AWDL_SLOT ||
        rx->micros-window->last>=0x80000000u) return 0;
    struct awdl_frame f;
    if (!awdl_frame_parse(rx->frame,rx->bytes,window->local,&f)) return 0;
    /* Only publish an action's borrowed slices once its schedule is usable.
     * A valid partial announcement can lack the Version attribute. */
    if (f.action && !awdl_sync_parse(f.body,f.bytes,schedule)) return 0;
    *frame=f;
    return 1;
}

static void header(unsigned char *raw,u32 type,u32 seq,const unsigned char *src,const unsigned char *dst)
{
    raw[0]=type;
    raw[1]=raw[2]=raw[3]=0;
    if (raw+4!=dst) memcpy(raw+4,dst,6);
    memcpy(raw+10,src,6);
    memcpy(raw+16,bssid,6);
    raw[22]=seq<<4;
    raw[23]=seq>>4;
}

u32 awdl_frame_action(const struct awdl_session *s,u32 seq,unsigned char *raw,u32 capacity,u32 body_bytes)
{
    if (!s || !station(s->address) || !raw || body_bytes>AWDL_FRAME_MAX-AWDL_ACTION_HEADER ||
        capacity<AWDL_ACTION_HEADER+body_bytes || !action_body(raw+AWDL_ACTION_HEADER,body_bytes)) return 0;
    header(raw,ACTION,seq,s->address,broadcast);
    return AWDL_ACTION_HEADER+body_bytes;
}

u32 awdl_frame_data(const struct awdl_session *s,u32 seq,const unsigned char dst[6],
                    unsigned char *raw,u32 capacity,u32 body_bytes)
{
    if (!s || !station(s->address) || !dst || !memcmp(s->address,dst,6) ||
        (!station(dst) && memcmp(dst,mdns,6)) || !raw || body_bytes>AWDL_FRAME_MAX-AWDL_QOS_HEADER ||
        capacity<AWDL_QOS_HEADER+body_bytes || !data_body(raw+AWDL_QOS_HEADER,body_bytes)) return 0;
    header(raw,QOS,seq,s->address,dst);
    raw[24]=raw[25]=0; /* Best effort, no aggregation. */
    return AWDL_QOS_HEADER+body_bytes;
}
