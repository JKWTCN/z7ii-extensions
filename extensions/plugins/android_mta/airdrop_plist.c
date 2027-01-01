/* SPDX-License-Identifier: MIT */
#include "send_scan.h"
#include <string.h>

enum { MAX_BYTES=65535, MAX_OBJECTS=128, MAX_FIELDS=32 };
struct item {
    const unsigned char *data;
    unsigned short count;
    unsigned char tag,width;
};

/* Every length, offset and object index must fit inside the bounded reply. */
static u32 integer(const unsigned char *data,u32 bytes)
{
    u32 value=0;
    while (bytes--) {
        if (value>255u) return MAX_BYTES+1u;
        value=(value<<8)|*data++;
    }
    return value;
}

static int unpack(struct item *item,const unsigned char *p,u32 size,u32 ref,u32 objects)
{
    const u32 tag=*p++,kind=tag>>4;
    --size;
    *item=(struct item){.tag=tag};
    if (tag==0 || tag==8 || tag==9) return !size;
    if (kind==1) return (tag&15u)<=4 && size==(1u<<(tag&15u));
    if (kind==8) return size==(tag&15u)+1;
    if (tag==0x22 || tag==0x23 || tag==0x33) return size==(tag==0x22 ? 4u : 8u);
    u32 count=tag&15u;
    if (count==15u) {
        if (!size || *p<0x10 || *p>0x13) return 0;
        const u32 bytes=1u<<(*p++&15u);
        if (bytes>=size) return 0;
        count=integer(p,bytes);
        p+=bytes;
        size-=bytes+1;
    }
    if (count>MAX_BYTES) return 0;
    item->data=p;
    item->count=(unsigned short)count;
    if (kind==4) return size==count;
    if (kind==5 || kind==6) {
        item->width=kind-4;
        return size==count*item->width;
    }
    if ((kind!=10 && kind!=12 && kind!=13) || size!=count*ref*(kind==13 ? 2u : 1u)) return 0;
    for (u32 i=0;i<size;i+=ref) if (integer(p+i,ref)>=objects) return 0;
    return 1;
}

static u32 unit(const struct item *s,u32 i)
{
    return integer(s->data+i*s->width,s->width);
}

static int equal(const struct item *a,const struct item *b)
{
    if (a->count!=b->count) return 0;
    for (u32 i=0;i<a->count;++i) if (unit(a,i)!=unit(b,i)) return 0;
    return 1;
}

static int display_name(const struct item *s,char *name)
{
    if (!s || !s->width || s->count>256u) return 0;
    char out[MTA_PEER_NAME_BYTES+1]={0};
    u32 used=0,visible=0;
    for (u32 i=0;i<s->count;++i) {
        u32 c=unit(s,i);
        if (s->width==1 && c>127u) return 0;
        if (c>=0xd800u && c<=0xdfffu) {
            if (c>=0xdc00u || ++i==s->count) return 0;
            const u32 low=unit(s,i);
            if (low<0xdc00u || low>0xdfffu) return 0;
            c=0x10000u+((c-0xd800u)<<10)+(low-0xdc00u);
        }
        if (c<32u || (c>=127u && c<=159u) || (c>=0x2028u && c<=0x202eu) ||
            (c>=0x2066u && c<=0x2069u) || c==0xfeffu) return 0;
        const u32 bytes=c<128u ? 1u : c<2048u ? 2u : c<65536u ? 3u : 4u;
        /* Validate the entire value even when only its prefix will fit. */
        if (used+bytes<=MTA_PEER_NAME_BYTES) {
            static const unsigned char prefix[]={0,0,0xc0,0xe0,0xf0};
            if (c!=32u && c!=160u && c!=0x3000u && (c<0x2000u || c>0x200fu)) visible=1;
            out[used]=(char)(prefix[bytes]|(c>>(6u*(bytes-1))));
            for (u32 j=1;j<bytes;++j) out[used+j]=(char)(0x80u|((c>>(6u*(bytes-1-j)))&63u));
        }
        used+=bytes;
    }
    if (!visible) return 0;
    memcpy(name,out,sizeof(out));
    return 1;
}

int airdrop_receiver_name(const unsigned char *data,u32 bytes,char name[MTA_PEER_NAME_BYTES+1])
{
    if (!data || !name || bytes<42u || bytes>MAX_BYTES || memcmp(data,"bplist00",8)) return 0;
    const unsigned char *trailer=data+bytes-32u;
    const u32 width=trailer[6],ref=trailer[7],count=integer(trailer+8,8);
    const u32 root=integer(trailer+16,8),table=integer(trailer+24,8);
    if (!width || width>8 || !ref || ref>8 || count>MAX_OBJECTS || root>=count ||
        table<9u || table+count*width!=bytes-32u || (width==1 && table>255u)) return 0;
    /* Accept densely packed objects in index order. Check every extent
     * before following top-level references. Never recurse. */
    struct item objects[MAX_OBJECTS];
    u32 at=integer(data+table,width);
    if (at!=8u) return 0;
    for (u32 i=0;i<count;++i) {
        const u32 end=i+1==count ? table : integer(data+table+(i+1)*width,width);
        if (end<=at || end>table || !unpack(&objects[i],data+at,end-at,ref,count)) return 0;
        at=end;
    }
    const struct item *dict=&objects[root],*receiver=0;
    if ((dict->tag>>4)!=13 || dict->count>MAX_FIELDS) return 0;
    static const struct item computer={(const unsigned char *)"ReceiverComputerName",20,0,1};
    static const struct item available={(const unsigned char *)"IsAirDropable",13,0,1};
    for (u32 i=0;i<dict->count;++i) {
        const struct item *key=&objects[integer(dict->data+i*ref,ref)];
        const struct item *value=&objects[integer(dict->data+(dict->count+i)*ref,ref)];
        if (!key->width || !key->count || key->count>64 || value==dict) return 0;
        for (u32 j=0;j<key->count;++j) {
            const u32 c=unit(key,j);
            if (c<32u || c>126u) return 0;
        }
        for (u32 j=0;j<i;++j) if (equal(key,&objects[integer(dict->data+j*ref,ref)])) return 0;
        if (equal(key,&computer)) receiver=value;
        if (equal(key,&available) && value->tag!=9) return 0;
    }
    return display_name(receiver,name);
}
