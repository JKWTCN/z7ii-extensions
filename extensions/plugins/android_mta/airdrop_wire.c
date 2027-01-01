/* SPDX-License-Identifier: MIT */
#include "airdrop_wire.h"
#include <string.h>

/* Everyone-mode wire formats
 * https://github.com/t4t5/owly/blob/main/docs/SPEC.md (sections 6.4-6.6)
 * https://github.com/TurcanS/samara/blob/main/docs/PROTOCOL.md (sections 9-10) */
enum { ODC=76, DVZIP=4, BLOCK=2*MTA_SEND_CHUNK, PATH_BYTES=MTA_SEND_NAME_BYTES+3 };

static char lower(char c) { return c>='A' && c<='Z' ? (char)(c+32) : c; }

static int same_name(const char *a,const char *b)
{
    while (*a && lower(*a)==lower(*b)) { ++a; ++b; }
    return !*a && !*b;
}

/* Accept only ASCII camera basenames. A flat archive has no way to
 * distinguish two card slots with the same case-insensitive name. */
static const char *media_type(const char *name)
{
    u32 end=0;
    while (end<=MTA_SEND_NAME_BYTES && name[end]) ++end;
    if (end<5u || end>MTA_SEND_NAME_BYTES) return 0;
    for (u32 i=0;i<end;++i) {
        const char c=lower(name[i]);
        if (c=='.' && i) {
            const char *ext=name+i+1;
            if (same_name(ext,"jpg") || same_name(ext,"jpeg")) return "public.jpeg";
            if (same_name(ext,"nef")) return "com.nikon.raw-image";
            if (same_name(ext,"mov")) return "com.apple.quicktime-movie";
            if (same_name(ext,"mp4")) return "public.mpeg-4";
            return 0;
        }
        if ((c<'a' || c>'z') && (c<'0' || c>'9') && c!='_' && c!='-') return 0;
    }
    return 0;
}

static void file_path(char path[PATH_BYTES],const char *name)
{
    path[0]='.';
    path[1]='/';
    memcpy(path+2,name,strlen(name)+1u);
}

u32 airdrop_archive_bytes(const struct mta_send_file *files,u32 count)
{
    if (!files || !count || count>MTA_SEND_FILES) return 0;
    u32 total=2u*(DVZIP+ODC)+sizeof(".")+sizeof("TRAILER!!!");
    for (u32 i=0;i<count;++i) {
        const u32 bytes=files[i].bytes;
        if (!bytes || !media_type(files[i].name)) return 0;
        for (u32 j=0;j<i;++j) if (same_name(files[i].name,files[j].name)) return 0;
        const u32 blocks=1u+(bytes-1u)/BLOCK;
        const u32 extra=DVZIP+ODC+3u+(u32)strlen(files[i].name)+blocks*DVZIP;
        if (total>~0u-extra || bytes>~0u-extra-total) return 0;
        total+=extra+bytes;
    }
    return total;
}

static void big32(unsigned char *p,u32 value)
{
    p[0]=value>>24;
    p[1]=value>>16;
    p[2]=value>>8;
    p[3]=value;
}

/* All references fit one byte. Lengths >=15 use an embedded integer.
 * Object offsets are relative to the start of bplist00. */
struct plist {
    unsigned char *out;
    u32 used,capacity,count;
    unsigned short offsets[32+5*MTA_SEND_FILES];
};

static unsigned char object(struct plist *p,unsigned char marker,const void *data,u32 bytes)
{
    const u32 length=marker==0xd0 ? bytes/2u : bytes;
    const u32 needed=bytes+(length<15u ? 1u : 3u);
    if (p->count>=sizeof(p->offsets)/sizeof(p->offsets[0]) || needed>p->capacity-p->used) {
        p->capacity=p->used; /* Latch failure, including at finalization. */
        return 0;
    }
    const unsigned char ref=p->count++;
    p->offsets[ref]=p->used;
    unsigned char *dst=p->out+p->used;
    if (marker==0x50 || marker==0xa0 || marker==0xd0) marker|=length<15u ? length : 15u;
    *dst++=marker;
    if (length>=15u) { *dst++=0x10; *dst++=length; }
    if (bytes) memcpy(dst,data,bytes);
    p->used+=needed;
    return ref;
}

static unsigned char string(struct plist *p,const char *text)
{
    return object(p,0x50,text,(u32)strlen(text));
}

static u32 finish(struct plist *p,unsigned char root)
{
    if (2u*p->count+32u>p->capacity-p->used) return 0;
    const u32 table=p->used;
    for (u32 i=0;i<p->count;++i) {
        p->out[p->used++]=p->offsets[i]>>8;
        p->out[p->used++]=p->offsets[i];
    }
    unsigned char *trailer=p->out+p->used;
    memset(trailer,0,32);
    trailer[6]=2; /* offset size */
    trailer[7]=1; /* reference size */
    big32(trailer+12,p->count);
    big32(trailer+20,root);
    big32(trailer+28,table);
    return p->used+32u;
}

static int valid_id(const char *text,int uuid)
{
    const u32 length=uuid ? 36u : 12u;
    if (!text) return 0;
    for (u32 i=0;i<length;++i) {
        const char c=uuid ? lower(text[i]) : text[i];
        if (uuid && (i==8u || i==13u || i==18u || i==23u)) {
            if (c!='-') return 0;
        } else if ((c<'0' || c>'9') && (c<'a' || c>'f')) return 0;
    }
    return !text[length];
}

u32 airdrop_ask(const struct mta_send_file *files,u32 count,const char *sender_id,
                const char *transfer_id,unsigned char *out,u32 capacity)
{
    if (!out || capacity<8u || !airdrop_archive_bytes(files,count) ||
        !valid_id(sender_id,0) || !valid_id(transfer_id,1)) return 0;
    memcpy(out,"bplist00",8);
    struct plist p={.out=out,.used=8,.capacity=capacity};
    const unsigned char no=object(&p,0x08,0,0);
    /* A binary plist dictionary holds all key references, then all values.
     * Reuse the same six keys and false object for every media item. */
    unsigned char item[]={
        string(&p,"FileName"),string(&p,"FileType"),string(&p,"FileSize"),
        string(&p,"FileBomPath"),string(&p,"FileIsDirectory"),string(&p,"ShouldConvertMediaFormats"),
        0,0,0,0,no,no
    };
    unsigned char entries[MTA_SEND_FILES];
    for (u32 i=0;i<count;++i) {
        char path[PATH_BYTES];
        file_path(path,files[i].name);
        unsigned char bytes[8]={0};
        big32(bytes+4,files[i].bytes);
        item[6]=string(&p,files[i].name);
        item[7]=string(&p,media_type(files[i].name));
        item[8]=object(&p,0x13,bytes,sizeof(bytes));
        item[9]=string(&p,path);
        entries[i]=object(&p,0xd0,item,sizeof(item));
    }
    const unsigned char id[]={string(&p,"id"),string(&p,transfer_id)};
    const unsigned char type[]={string(&p,"files"),object(&p,0xd0,0,0)};
    const unsigned char ask[]={
        string(&p,"TransferID"),string(&p,"TransferType"),string(&p,"SenderComputerName"),
        string(&p,"SenderModelName"),string(&p,"SenderID"),string(&p,"BundleID"),
        string(&p,"ConvertMediaFormats"),string(&p,"Items"),string(&p,"Files"),
        object(&p,0xd0,id,sizeof(id)),object(&p,0xd0,type,sizeof(type)),string(&p,"Nikon Z7II"),
        string(&p,"Nikon Z 7II"),string(&p,sender_id),string(&p,"org.z7ii.extensions"),
        no,object(&p,0xa0,0,0),object(&p,0xa0,entries,count)
    };
    const unsigned char root=object(&p,0xd0,ask,sizeof(ask));
    return finish(&p,root);
}

/* Apple's own error for a sender that cancels. */
u32 airdrop_cancelled(const char *transfer_id,unsigned char *out,u32 capacity)
{
    if (!out || capacity<8u || !valid_id(transfer_id,1)) return 0;
    memcpy(out,"bplist00",8);
    struct plist p={.out=out,.used=8,.capacity=capacity};
    const unsigned char id[]={string(&p,"id"),string(&p,transfer_id)};
    const unsigned char error[]={
        string(&p,"domain"),string(&p,"errorCode"),string(&p,"debugDescription"),
        string(&p,"Sharing.SFAirDropSend.Failure"),object(&p,0x10,"\4",1),string(&p,"cancelled")
    };
    const unsigned char message[]={
        string(&p,"TransferID"),string(&p,"Error"),
        object(&p,0xd0,id,sizeof(id)),object(&p,0xd0,error,sizeof(error))
    };
    const unsigned char root=object(&p,0xd0,message,sizeof(message));
    return finish(&p,root);
}

static void octal(unsigned char *p,u32 width,u32 value)
{
    while (width) { p[--width]=(unsigned char)('0'+(value&7u)); value>>=3; }
}

/* ODC entries have an ASCII header and a NUL-terminated pathname, with no
 * padding. Store each header in a separate, small DVZip block. */
static int member(const struct airdrop_stream *s,const char *path,u32 inode,u32 mode,u32 bytes)
{
    unsigned char block[DVZIP+ODC+PATH_BYTES];
    const u32 length=(u32)strlen(path)+1u;
    big32(block,0x80000000u|(ODC+length));
    unsigned char *h=block+DVZIP;
    memset(h,'0',ODC);
    memcpy(h,"070707",6);
    octal(h+12,6,inode);
    octal(h+18,6,mode);
    octal(h+36,6,mode==040755 ? 2u : 1u);
    octal(h+59,6,length);
    octal(h+65,11,bytes);
    memcpy(h+ODC,path,length);
    return s->write(s->ctx,block,DVZIP+ODC+length);
}

int airdrop_archive(const struct mta_send_file *files,u32 count,const struct airdrop_stream *s)
{
    if (!s || !s->write || !s->write_media || !s->read ||
        !airdrop_archive_bytes(files,count) || !member(s,".",1,040755,0)) return 0;
    for (u32 i=0;i<count;++i) {
        char path[PATH_BYTES];
        file_path(path,files[i].name);
        if (!member(s,path,i+2u,0100644,files[i].bytes)) return 0;
        /* Two full card slots per stored block keep adjacent TLS writes
         * together. Never split a slot or recompute its record checks. */
        for (u32 left=files[i].bytes;left;) {
            const u32 bytes=left<BLOCK ? left : BLOCK;
            unsigned char header[DVZIP];
            big32(header,0x80000000u|bytes);
            if (!s->write(s->ctx,header,sizeof(header))) return 0;
            for (u32 remaining=bytes;remaining;) {
                const u32 n=remaining<MTA_SEND_CHUNK ? remaining : MTA_SEND_CHUNK;
                const u32 *checks=0;
                const void *data=s->read(s->ctx,&checks);
                if (!data || !checks || !s->write_media(s->ctx,data,n,checks)) return 0;
                remaining-=n;
            }
            left-=bytes;
        }
    }
    return member(s,"TRAILER!!!",0,0,0);
}
