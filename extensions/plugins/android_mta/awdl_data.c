/* SPDX-License-Identifier: MIT */
#include "awdl_data.h"
#include <string.h>

/* Payload format: https://github.com/t4t5/owly/blob/main/docs/SPEC.md
 * AWDL-13 and NET-1. SNAP protocol and EtherType use network order.
 * The intervening AWDL header and its sequence use little endian. macOS 27
 * puts the traffic class in the top four bits. Best effort is zero. */
static const unsigned char header[AWDL_DATA_HEADER]={
    0xaa,0xaa,3,0,0x17,0xf2,8,0, 3,4,0,0,0,0,0x86,0xdd
};
static const unsigned char group[16]={0xff,2,[15]=0xfb};
enum { IPV6=40, UDP=17, MDNS=5353, DNS_MIN=12 };

static u32 be16(const unsigned char *p) { return ((u32)p[0]<<8)|p[1]; }
static void put16(unsigned char *p,u32 value) { p[0]=value>>8; p[1]=value; }

void awdl_link_local(const unsigned char mac[6],unsigned char ip[16])
{
    const unsigned char address[16]={0xfe,0x80,[8]=mac[0]^2,mac[1],mac[2],0xff,0xfe,mac[3],mac[4],mac[5]};
    memcpy(ip,address,sizeof(address));
}

static int unicast(const unsigned char *address)
{
    static const unsigned char prefix[16]={0xfe,0x80};
    return !memcmp(address,prefix,8) && memcmp(address+8,prefix+8,8);
}

static int ipv6(const unsigned char *ip,u32 bytes)
{
    return ip && bytes>=IPV6 && bytes<=AWDL_IPV6_MTU && (ip[0]>>4)==6 &&
        be16(ip+4)==bytes-IPV6 && ip[7] && unicast(ip+8) &&
        (unicast(ip+24) || !memcmp(ip+24,group,16));
}

u32 awdl_data_encode(unsigned char *out,u32 capacity,u32 seq,const unsigned char *ip,u32 bytes)
{
    if (!out || !ipv6(ip,bytes) || capacity<AWDL_DATA_HEADER+bytes) return 0;
    if (out+AWDL_DATA_HEADER!=ip) memmove(out+AWDL_DATA_HEADER,ip,bytes);
    memcpy(out,header,sizeof(header));
    out[10]=seq;
    out[11]=(seq>>8)&15;
    return bytes+AWDL_DATA_HEADER;
}

int awdl_data_parse(const unsigned char *data,u32 bytes,u32 *seq,const unsigned char **ip,u32 *ip_bytes)
{
    if (!data || !seq || !ip || !ip_bytes || bytes<AWDL_DATA_HEADER ||
        memcmp(data,header,10) || memcmp(data+12,header+12,4) ||
        !ipv6(data+AWDL_DATA_HEADER,bytes-AWDL_DATA_HEADER)) return 0;
    *seq=data[10]|((u32)data[11]<<8);
    *ip=data+AWDL_DATA_HEADER;
    *ip_bytes=bytes-AWDL_DATA_HEADER;
    return 1;
}

/* RFC 8200 §8.1. With no extension headers the addresses and UDP datagram
 * are contiguous. Add the length and protocol for the IPv6 pseudo-header. */
static u32 udp_sum(const unsigned char *ip,u32 bytes)
{
    u32 sum=bytes-IPV6+UDP;
    for (u32 i=8;i+1<bytes;i+=2) sum+=be16(ip+i);
    if (bytes&1u) sum+=(u32)ip[bytes-1]<<8;
    while (sum>>16) sum=(sum&0xffffu)+(sum>>16);
    return sum;
}

u32 awdl_mdns_encode(unsigned char *ip,u32 capacity,const unsigned char src[16],
                     const unsigned char *dns,u32 dns_bytes)
{
    if (!ip || !src || !unicast(src) || !dns || dns_bytes<DNS_MIN ||
        dns_bytes>AWDL_IPV6_MTU-AWDL_MDNS_HEADER || capacity<AWDL_MDNS_HEADER+dns_bytes) return 0;
    const u32 bytes=AWDL_MDNS_HEADER+dns_bytes;
    if (ip+AWDL_MDNS_HEADER!=dns) memmove(ip+AWDL_MDNS_HEADER,dns,dns_bytes);
    memmove(ip+8,src,16);
    memcpy(ip+24,group,16);
    ip[0]=0x60;
    ip[1]=ip[2]=ip[3]=0;
    put16(ip+4,bytes-IPV6);
    ip[6]=UDP;
    ip[7]=255;
    put16(ip+40,MDNS);
    put16(ip+42,MDNS);
    put16(ip+44,bytes-IPV6);
    put16(ip+46,0);
    const u32 check=udp_sum(ip,bytes)^0xffffu;
    put16(ip+46,check ? check : 0xffffu);
    return bytes;
}

int awdl_mdns_parse(const unsigned char *ip,u32 bytes,const unsigned char local[16],
                    const unsigned char **dns,u32 *dns_bytes)
{
    if (!local || !unicast(local) || !dns || !dns_bytes || bytes<AWDL_MDNS_HEADER+DNS_MIN ||
        !ipv6(ip,bytes) || ip[6]!=UDP || (memcmp(ip+24,group,16) && memcmp(ip+24,local,16)) ||
        be16(ip+40)!=MDNS || be16(ip+42)!=MDNS || be16(ip+44)!=bytes-IPV6 ||
        !be16(ip+46) || udp_sum(ip,bytes)!=0xffffu) return 0;
    *dns=ip+AWDL_MDNS_HEADER;
    *dns_bytes=bytes-AWDL_MDNS_HEADER;
    return 1;
}
