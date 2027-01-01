/* SPDX-License-Identifier: MIT */
#include "airdrop.h"
#include "airdrop_wire.h"
#include <string.h>

/* Half-duplex HTTP over one BearSSL buffer. Only small replies live here,
 * never the photo or archive. Discovery and consent replies may be chunked. */
enum { LINE=512, HEADERS=32, CHUNKS=128, REPLY=8192 };
static unsigned char body[REPLY];
_Static_assert((int)REPLY>=(int)AIRDROP_ASK_BYTES,"plist buffer");

static int text(br_sslio_context *io,const char *s) { return !br_sslio_write_all(io,s,strlen(s)); }
static int number(br_sslio_context *io,u32 value)
{
    char digits[10];
    u32 i=sizeof(digits);
    do { digits[--i]=(char)('0'+value%10); value/=10; } while (value);
    return !br_sslio_write_all(io,digits+i,sizeof(digits)-i);
}

static int line(br_sslio_context *io,char out[LINE])
{
    for (u32 i=0;i<LINE;++i) {
        unsigned char c;
        if (br_sslio_read_all(io,&c,1)) break;
        if (c=='\r') {
            out[i]=0;
            return !br_sslio_read_all(io,&c,1) && c=='\n';
        }
        if (c<32 || c>126) break;
        out[i]=(char)c;
    }
    return 0;
}

static int length(const char *s,u32 base,u32 *out)
{
    if (!*s) return 0;
    u32 n=0;
    while (*s) {
        const char c=*s++;
        u32 digit;
        if (c>='0' && c<='9') digit=c-'0';
        else if (c>='a' && c<='f') digit=c-'a'+10;
        else if (c>='A' && c<='F') digit=c-'A'+10;
        else return 0;
        if (digit>=base || n*base+digit>REPLY) return 0;
        n=n*base+digit;
    }
    *out=n;
    return 1;
}

static int equal(const char *s,const char *lower)
{
    for (;*s && *lower;++s,++lower) {
        char c=*s;
        if (c>='A' && c<='Z') c+=32;
        if (c!=*lower) return 0;
    }
    return !*s && !*lower;
}

static int response(br_sslio_context *io,u32 *bytes)
{
    char s[LINE];
    if (!line(io,s) || strlen(s)<12 || memcmp(s,"HTTP/1.1 200",12) || (s[12] && s[12]!=' ')) return 0;
    int fixed=0,chunked=0;
    *bytes=0;
    for (u32 i=0;i<HEADERS;++i) {
        if (!line(io,s)) return 0;
        if (!s[0]) {
            if (fixed) return !br_sslio_read_all(io,body,*bytes);
            if (!chunked) return 0;
            for (u32 j=0;j<CHUNKS;++j) {
                u32 n;
                if (!line(io,s) || !length(s,16,&n) || n>REPLY-*bytes) return 0;
                if (!n) return line(io,s) && !s[0];
                if (br_sslio_read_all(io,body+*bytes,n) || !line(io,s) || s[0]) return 0;
                *bytes+=n;
            }
            return 0;
        }
        char *v=s;
        while (*v && *v!=':' && *v!=' ') ++v;
        if (v==s || *v!=':') return 0;
        *v++=0;
        while (*v==' ') ++v;
        if (equal(s,"content-length")) {
            if (fixed || chunked || !length(v,10,bytes)) return 0;
            fixed=1;
        } else if (equal(s,"transfer-encoding")) {
            if (fixed || chunked || !equal(v,"chunked")) return 0;
            chunked=1;
        }
    }
    return 0;
}

static int post(br_sslio_context *io,const char *path,const unsigned char *plist,u32 bytes,char *name)
{
    u32 received;
    const int ok=bytes && text(io,"POST /") && text(io,path) &&
        text(io," HTTP/1.1\r\nUser-Agent: AirDrop/1.0\r\nConnection: keep-alive\r\n"
                "Content-Type: application/octet-stream\r\nContent-Length: ") &&
        number(io,bytes) && text(io,"\r\n\r\n") && !br_sslio_write_all(io,plist,bytes) &&
        !br_sslio_flush(io) && response(io,&received) && (!name || airdrop_receiver_name(body,received,name));
    /* Responses can contain receiver identifiers beyond the display name. */
    mta_wipe(body,sizeof(body));
    return ok;
}

int airdrop_discover(br_sslio_context *io,char name[MTA_PEER_NAME_BYTES+1])
{
    /* bplist00 { DeviceSupportFlags = 0x8a } (discovery, DVZip, mixed files) */
    static const unsigned char discover[69]={
        'b','p','l','i','s','t','0','0',0xd1,1,2,0x5f,0x10,18,
        'D','e','v','i','c','e','S','u','p','p','o','r','t','F','l','a','g','s',0x10,0x8a,
        8,11,32,[43]=1,1,[52]=3,[68]=34
    };
    return post(io,"Discover",discover,sizeof(discover),name);
}

int airdrop_cancel(br_sslio_context *io,const char *transfer_id)
{
    const u32 bytes=airdrop_cancelled(transfer_id,body,sizeof(body));
    return post(io,"Error",body,bytes,0);
}

static int write_metadata(void *ctx,const void *data,u32 bytes)
{
    const struct mta_send_job *job=ctx;
    return job->active(job->context) && airdrop_tls_write(data,bytes);
}
static int write_media(void *ctx,const void *data,u32 bytes,const u32 *checks)
{
    const struct mta_send_job *job=ctx;
    return job->active(job->context) && airdrop_tls_photo(data,bytes,checks);
}
static const void *read_media(void *ctx,const u32 **checks)
{
    const struct mta_send_job *job=ctx;
    return job->active(job->context) ? job->read_photo(job->context,checks) : 0;
}

u32 airdrop_offer(br_sslio_context *io,const struct mta_send_job *job,const char *sender_id,
                  const char *transfer_id,volatile struct mta_send_job_report *report,
                  const struct airdrop_link *link)
{
    const struct mta_send_file *files=job->batch.files;
    const u32 count=job->batch.count,archive=airdrop_archive_bytes(files,count);
    const u32 ask=airdrop_ask(files,count,sender_id,transfer_id,body,sizeof(body));
    char receiver[MTA_PEER_NAME_BYTES+1];
    if (!ask || !archive) return SEND_ERR_PHOTO;
    report->stage=5;
    job->progress(SEND_WAIT_PHONE);
    if (!job->active(job->context) || !post(io,"Ask",body,ask,receiver) || !job->active(job->context))
        return MTA_SEND_INVITE_FAILED;
    u32 total=0;
    for (u32 i=0;i<count;++i) total+=files[i].bytes;
    report->stage=6;
    job->progress(SEND_STREAMING);
    const struct airdrop_stream stream={(void *)job,write_metadata,write_media,read_media};
    const u32 start=link->now();
    const int sent=text(io,"POST /Upload HTTP/1.1\r\nUser-Agent: AirDrop/1.0\r\nConnection: keep-alive\r\n"
                           "Content-Type: application/x-dvzip\r\nTransferID: ") && text(io,transfer_id) &&
        text(io,"\r\nTotalBytes: ") && number(io,total) &&
        text(io,"\r\nContent-Length: ") && number(io,archive) && text(io,"\r\n\r\n") &&
        airdrop_archive(files,count,&stream) && !br_sslio_flush(io) && airdrop_tls_drain();
    report->download_ms=link->now()-start;
    u32 reply;
    const int confirmed=sent && response(io,&reply) && !reply;
    mta_wipe(body,sizeof(body));
    if (!sent) return MTA_SEND_DOWNLOAD_FAILED;
    return confirmed ? MTA_SEND_OK : MTA_SEND_NO_CONFIRMATION;
}
