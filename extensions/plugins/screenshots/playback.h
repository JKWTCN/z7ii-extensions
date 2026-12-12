/* SPDX-License-Identifier: MIT */
/* JPEG/Exif reuse: pixel_merge/jpeg.h and sdk/storage/exif_ifd.h (MIT).
 * DCF writer lifecycle follows pre_capture/pre_capture_store.h (MIT).
 * Independent C 1.70 allocator bindings are documented in docs/screenshots.md. */
#include "exif_ifd.h"

enum { MERGE_WIDTH=1280, MERGE_HEIGHT=960, MERGE_HEADER_BYTES=1024,
       MERGE_OUTPUT_ERROR=1, MERGE_CANCELLED=2 };
struct merge_metadata;
static u32 jpeg_status,jpeg_detail,jpeg_id,jpeg_saved,jpeg_workspace_mode,jpeg_workspace_bytes;
enum { JD_GUARD=0x1001, JD_DATE, JD_DATE_RANGE, JD_WORKSPACE, JD_ENCODE,
       JD_RESERVE, JD_ID, JD_OBJECT, JD_PATH, JD_COLLISION, JD_WRITE, JD_FINALIZE,
       JD_METADATA, JD_STORE, JD_LIMIT=0x1020 };
static char jpeg_path[32];
static _Alignas(4) unsigned char shot_date[12];
static unsigned char *jpeg_output[4];
static u32 jpeg_used[4],thumb_length;
static unsigned short *jpeg_xmap;
static u32 jpeg_notice_id,jpeg_notice_pending,jpeg_notice_payload[5],jpeg_notice_replayed;
static int shot_defer_image(u32 event,u32 argument)
{
    if (!armed || event!=0x041f0002u || !__atomic_load_n(&jpeg_notice_id,__ATOMIC_ACQUIRE) || argument<0xb0000000u ||
        argument>0xc0000000u-20 || (argument&3u) || WORD(argument)!=__atomic_load_n(&jpeg_notice_id,__ATOMIC_ACQUIRE)) return 0;
    u32 empty=0;
    if (!__atomic_compare_exchange_n(&jpeg_notice_pending,&empty,1,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) return 1;
    for (u32 i=0;i<5;++i) jpeg_notice_payload[i]=WORD(argument+4*i);
    __atomic_store_n(&jpeg_notice_pending,2,__ATOMIC_RELEASE);return 1;
}
static const struct z72_photo_capture_events shot_events={.defer_image=shot_defer_image};
enum { JPEG_LIMIT=2u*1024u*1024u, THUMB_LIMIT=32768u, SMALL_LIMIT=262144u,
       PREVIEW_LIMIT=524288u, MPF_BYTES=128u, JPEG_MAX_WIDTH=3840u };
static const u32 jpeg_limits[4]={JPEG_LIMIT,THUMB_LIMIT,SMALL_LIMIT,PREVIEW_LIMIT};
static unsigned char jpeg_mpf[MPF_BYTES];
static u32 jpeg_mpf_bytes;

/* Same bounded freestanding ratio helper as pixel_merge/output.c. */
static unsigned merge_ratio(unsigned numerator,unsigned denominator)
{
    unsigned quotient=0;
    for (unsigned bit=1u<<16;bit;bit>>=1) {
        unsigned trial=quotient|bit;
        if (trial*denominator<=numerator) quotient=trial;
    }
    return quotient;
}
static unsigned merge_abs(int value) { return value<0 ? (unsigned)-value : (unsigned)value; }
static u32 merge_tick(void) { return now(); }
static int merge_write(int stream,const void *data,unsigned count)
{
    if ((unsigned)stream>3) { jpeg_detail=JD_ENCODE;return 0; }
    u32 limit=jpeg_limits[stream];
    if (count>limit-jpeg_used[stream]) { jpeg_detail=JD_LIMIT+(u32)stream;return 0; }
    const unsigned char *source=data;
    for (u32 i=0;i<count;++i) jpeg_output[stream][jpeg_used[stream]+i]=source[i];
    jpeg_used[stream]+=count;
    return 1;
}
static unsigned exif_ascii(struct merge_tiff_ifd *ifd,const char *text)
{
    unsigned bytes=1;while (text[bytes-1]) ++bytes;
    return merge_tiff_data(ifd,(const unsigned char *)text,bytes);
}
static void shot_timestamp(char out[20])
{
    u32 parts[]={shot_date[0]|((u32)shot_date[1]<<8),shot_date[2],shot_date[3],
                 shot_date[4],shot_date[5],shot_date[6]};
    const unsigned char positions[]={0,5,8,11,14,17};
    const char format[]="0000:00:00 00:00:00";
    for (u32 i=0;i<20;++i) out[i]=format[i];
    for (u32 n=0;n<6;++n) {
        unsigned digits=n ? 2 : 4,value=parts[n];
        for (unsigned d=digits;d;--d) { out[positions[n]+d-1]=(char)('0'+value%10);value/=10; }
    }
}
static void merge_jpeg_exif(unsigned char *header,unsigned width,unsigned height,
                            unsigned orientation,const struct merge_metadata *unused)
{
    (void)unused;
    for (unsigned i=0;i<MERGE_HEADER_BYTES;++i) header[i]=0;
    z72_exif_put(header,0x002a4949u,4);z72_exif_put(header+4,8,4);
    unsigned values=640;
    struct merge_tiff_ifd image={header,8,10,&values},exif={header,224,226,&values};
    struct merge_tiff_ifd interop={header,384,386,&values},thumb={header,480,482,&values};
    char date[20];shot_timestamp(date);
    unsigned stamp=merge_tiff_data(&image,(const unsigned char *)date,sizeof(date));
    static const unsigned char resolution[]={72,0,0,0,1,0,0,0};
    unsigned dpi=merge_tiff_data(&image,resolution,sizeof(resolution));
    merge_tiff_tag(&image,0x10f,2,6,exif_ascii(&image,"NIKON"));
    merge_tiff_tag(&image,0x110,2,12,exif_ascii(&image,"NIKON Z 7_2"));
    merge_tiff_tag(&image,0x112,3,1,orientation);
    merge_tiff_tag(&image,0x11a,5,1,dpi);merge_tiff_tag(&image,0x11b,5,1,dpi);
    merge_tiff_tag(&image,0x128,3,1,2);
    merge_tiff_tag(&image,0x131,2,27,exif_ascii(&image,"z7ii-extensions screenshot"));
    merge_tiff_tag(&image,0x132,2,20,stamp);merge_tiff_tag(&image,0x213,3,1,1);
    merge_tiff_tag(&image,0x8769,4,1,exif.start);merge_tiff_finish(&image);
    merge_tiff_tag(&exif,0x9000,7,4,0x31333230u);
    merge_tiff_tag(&exif,0x9003,2,20,stamp);
    merge_tiff_tag(&exif,0x9101,7,4,0x00030201u);
    merge_tiff_tag(&exif,0xa000,7,4,0x30303130u);
    merge_tiff_tag(&exif,0xa001,3,1,1);
    merge_tiff_tag(&exif,0xa002,4,1,width);merge_tiff_tag(&exif,0xa003,4,1,height);
    merge_tiff_tag(&exif,0xa005,4,1,interop.start);merge_tiff_finish(&exif);
    merge_tiff_tag(&interop,1,2,4,0x00383952u);
    merge_tiff_tag(&interop,2,7,4,0x30303130u);merge_tiff_finish(&interop);
    if (thumb_length) {
        z72_exif_put(header+image.next,thumb.start,4);
        merge_tiff_tag(&thumb,0x103,3,1,6);merge_tiff_tag(&thumb,0x112,3,1,1);
        merge_tiff_tag(&thumb,0x11a,5,1,dpi);merge_tiff_tag(&thumb,0x11b,5,1,dpi);
        merge_tiff_tag(&thumb,0x128,3,1,2);
        merge_tiff_tag(&thumb,0x201,4,1,MERGE_HEADER_BYTES);
        merge_tiff_tag(&thumb,0x202,4,1,thumb_length);merge_tiff_finish(&thumb);
    }
}
#include "../pixel_merge/jpeg.h"

/* DCF thumbnails require 4:2:2: two Y blocks and one each of Cb/Cr per 16x8 MCU.
 * Reuse the merge encoder's DCT, quantization, Huffman and byte-stuffing code. */
static void shot_mcu422(struct merge_jpeg *jpeg,const unsigned char *start,unsigned stride)
{
    short blocks[4][64];
    for (unsigned y=0;y<8;++y) for (unsigned x=0;x<8;++x) {
        const unsigned char *p=start+y*stride+6*x;
        unsigned block=x>>2,index=8*y+2*(x&3);
        blocks[block][index]=merge_jpeg_luma(p);blocks[block][index+1]=merge_jpeg_luma(p+3);
        int r=p[0]+p[3],g=p[1]+p[4],b=p[2]+p[5];
        blocks[2][8*y+x]=(short)((-43*r-85*g+128*b+255)>>9);
        blocks[3][8*y+x]=(short)((128*r-107*g-21*b+255)>>9);
    }
    merge_jpeg_block(jpeg,blocks[0],0);merge_jpeg_block(jpeg,blocks[1],0);
    merge_jpeg_block(jpeg,blocks[2],1);merge_jpeg_block(jpeg,blocks[3],2);
}
/* Integer 3x main image retains the original GUI pixels for zoom. The MPF
 * previews match the native camera JPEG's VGA and Full-HD candidates. Keep
 * one padded MCU strip; no allocation proportional to the upscaled frame. */
static int shot_encode(struct merge_jpeg *jpeg,int image)
{
    unsigned width=image==1 ? 160 : image==2 ? 640 : image==3 ? 1620 : snapshot_width*3;
    unsigned height=image==1 ? 120 : image==2 ? 424 : image==3 ? 1080 : snapshot_height*3;
    unsigned stride=(width+15)&~15u,rows=8;
    unsigned fit_width=width,fit_height=merge_ratio(snapshot_height*width,snapshot_width);
    if (fit_height>height) { fit_height=height;fit_width=merge_ratio(snapshot_width*height,snapshot_height); }
    unsigned left=(width-fit_width)/2,top=(height-fit_height)/2;
    if (!fit_width || !fit_height || stride>JPEG_MAX_WIDTH) return 0;
    for (unsigned x=0;x<stride;++x) {
        unsigned dx=x<width ? x : width-1;
        jpeg_xmap[x]=dx<left || dx>=left+fit_width ? 0xffffu :
            image ? merge_ratio((dx-left)*snapshot_width,fit_width) : dx/3;
    }
    /* Match all three native sample JPEGs: horizontal 2:1, vertical 1:1. */
    merge_jpeg_header_sampling(jpeg,width,height,1,0,1);
    for (unsigned y=0;y<height;y+=rows) {
        if (!capture_idle()) { jpeg_detail=JD_GUARD;return 0; }
        for (unsigned dy=0;dy<rows;++dy) {
            unsigned yy=y+dy<height ? y+dy : height-1;
            unsigned sy=yy<top || yy>=top+fit_height ? 0xffffu :
                image ? merge_ratio((yy-top)*snapshot_height,fit_height) : yy/3;
            for (unsigned x=0;x<stride;++x) {
                unsigned char *dest=jpeg->rgb+3*(dy*stride+x);
                if (sy==0xffffu || jpeg_xmap[x]==0xffffu) { dest[0]=dest[1]=dest[2]=0;continue; }
                const unsigned char *source=snapshot_file+HEADER+4*(sy*snapshot_width+jpeg_xmap[x]);
                for (unsigned c=0;c<3;++c) dest[c]=source[c];
            }
        }
        for (unsigned x=0;x<width;x+=16) {
            shot_mcu422(jpeg,jpeg->rgb+3*x,stride*3);
            if (jpeg->used>MERGE_JPEG_BUFFER-MERGE_JPEG_MCU_MAX && !merge_jpeg_flush(image,jpeg)) return 0;
        }
    }
    return merge_jpeg_finish(image,jpeg);
}
static int shot_auxiliary(struct merge_jpeg *jpeg,unsigned image)
{
    if (!shot_encode(jpeg,image) || jpeg_used[image]<=12+MERGE_HEADER_BYTES) return 0;
    /* Drop the temporary Exif APP1; retain standalone SOI/codestream/EOI. */
    jpeg_used[image]-=10+MERGE_HEADER_BYTES;
    for (u32 i=2;i<jpeg_used[image];++i) jpeg_output[image][i]=jpeg_output[image][i+10+MERGE_HEADER_BYTES];
    return 1;
}
static void shot_mpf(void)
{
    for (u32 i=0;i<MPF_BYTES;++i) jpeg_mpf[i]=0;
    jpeg_mpf[0]=255;jpeg_mpf[1]=0xe2;jpeg_mpf[3]=MPF_BYTES-2;
    jpeg_mpf[4]='M';jpeg_mpf[5]='P';jpeg_mpf[6]='F';
    unsigned char *t=jpeg_mpf+8;
    put32(t,0x002a4949u);put32(t+4,8);put16(t+8,3);
    put16(t+10,0xb000);put16(t+12,7);put32(t+14,4);put32(t+18,0x30303130u);
    put16(t+22,0xb001);put16(t+24,4);put32(t+26,1);put32(t+30,3);
    put16(t+34,0xb002);put16(t+36,7);put32(t+38,48);put32(t+42,50);
    u32 primary=jpeg_used[0]+thumb_length+MPF_BYTES;
    u32 origin=12+MERGE_HEADER_BYTES+thumb_length+8;
    put32(t+50,0xa0030000u);put32(t+54,primary);put16(t+62,2);put16(t+64,3);
    put32(t+66,0x40010001u);put32(t+70,jpeg_used[2]);put32(t+74,primary-origin);
    put32(t+82,0x40010002u);put32(t+86,jpeg_used[3]);put32(t+90,primary+jpeg_used[2]-origin);
    jpeg_mpf_bytes=MPF_BYTES;
}

static int shot_native_write(u32 object,const unsigned char *data,u32 bytes)
{
    while (bytes) {
        if (!capture_idle()) { jpeg_detail=JD_GUARD;return 0; }
        u32 count=bytes>65536 ? 65536 : bytes,actual=0;
        struct { u32 kind;const void *address;u32 capacity; } request={1,data,count};
        CALL(0x1034f9edu,void,const void *,u32)(data,count);
        u32 result=CALL(0x10567dadu,u32,u32,void *,u32,u32 *)(object,&request,count,&actual);
        if (result!=FILE_OK || actual!=count) { jpeg_detail=result!=FILE_OK && result ? result : JD_WRITE;return 0; }
        data+=count;bytes-=count;
    }
    return 1;
}
/* Return 1 only after native close/registration and metadata parsing succeed. */
static int shot_store(unsigned char *context)
{
    _Alignas(8) u32 spec[10]={1},result[7]={0},date[2]={0};unsigned char flags[4]={0};
    u32 bytes=jpeg_used[0]+thumb_length+jpeg_mpf_bytes+jpeg_used[2]+jpeg_used[3],object=0,opened=0,complete=0;
    spec[4]=bytes; /* One JPEG (format 0), exact 64-bit byte count at +16. */
    if (!capture_idle()) { jpeg_detail=JD_GUARD;return 0; }
    jpeg_detail=JD_DATE;
    if (CALL(0x10509b5bu,u32,void *,const void *)(date,shot_date)) return 0;
    /* Card-specific stock allocator, ordinary-photo operation 2. It holds the
     * DCF mutex, reserves a free identity and advances native numbering. */
    jpeg_detail=CALL(0x10507991u,u32,u32,u32,void *,void *,void *,void *)(
        drive-'A',2,flags,date,spec,result);
    if (jpeg_detail!=FILE_OK) return 0; /* allocator owns rollback on its failure */
    if (result[0]!=1 || result[1]!=1) { jpeg_detail=JD_RESERVE;return 0; }
    u32 id=result[2];jpeg_detail=JD_ID;
    if (!CALL(0x105094e5u,u32,u32)(id) || (id>>29)!=(u32)(drive-'A') || (id&15u)) return 0;
    jpeg_id=id;jpeg_detail=JD_OBJECT;
    object=CALL(0x10567c09u,u32,u32)(id);
    if (!object) goto cancel;
    jpeg_detail=JD_PATH;
    const char *path=CALL(0x10567f61u,const char *,u32)(object);
    u32 n=0;
    if ((u32)path<0xb0000000u || (u32)path>0xc0000000u-sizeof(jpeg_path)) goto release;
    for (;n<sizeof(jpeg_path)-1 && path[n];++n) jpeg_path[n]=path[n];
    jpeg_path[n]=0;
    if (n!=29 || jpeg_path[0]!=drive || jpeg_path[1]!=':' ||
        jpeg_path[2]!='\\' || jpeg_path[3]!='D' || jpeg_path[4]!='C' || jpeg_path[5]!='I' ||
        jpeg_path[6]!='M' || jpeg_path[7]!='\\' || jpeg_path[n-4]!='.' ||
        jpeg_path[n-3]!='J' || jpeg_path[n-2]!='P' || jpeg_path[n-1]!='G' ||
        jpeg_path[16]!='\\' || file_status(jpeg_path)!=FILE_MISSING || !capture_idle()) goto release;
    u32 folder=0,number=0;
    for (n=8;n<11;++n) {
        if (jpeg_path[n]<'0' || jpeg_path[n]>'9') goto release;
        folder=folder*10+(unsigned)(jpeg_path[n]-'0');
    }
    for (n=21;n<25;++n) {
        if (jpeg_path[n]<'0' || jpeg_path[n]>'9') goto release;
        number=number*10+(unsigned)(jpeg_path[n]-'0');
    }
    if (folder!=((id>>19)&0x3ffu) || number!=((id>>5)&0x3fffu)) goto release;
    for (n=11;n<21;++n) if (n!=16 && !((jpeg_path[n]>='A' && jpeg_path[n]<='Z') ||
        (jpeg_path[n]>='0' && jpeg_path[n]<='9') || jpeg_path[n]=='_')) goto release;
    char raw[32];for (n=0;n<sizeof(raw);++n) raw[n]=jpeg_path[n];
    for (n=0;raw[n];++n) {}
    raw[n-3]='N';raw[n-2]='E';raw[n-1]='F';
    if (file_status(raw)!=FILE_MISSING) { jpeg_detail=JD_COLLISION;goto release; }
    jpeg_detail=CALL(0x10567cafu,u32,u32)(object);
    if (jpeg_detail!=FILE_OK) goto release;
    opened=1;
    complete=shot_native_write(object,jpeg_output[0],12+MERGE_HEADER_BYTES) &&
        shot_native_write(object,jpeg_output[1],thumb_length) &&
        shot_native_write(object,jpeg_mpf,jpeg_mpf_bytes) &&
        shot_native_write(object,jpeg_output[0]+12+MERGE_HEADER_BYTES,jpeg_used[0]-12-MERGE_HEADER_BYTES) &&
        shot_native_write(object,jpeg_output[2],jpeg_used[2]) &&
        shot_native_write(object,jpeg_output[3],jpeg_used[3]);
    {
        _Alignas(8) u32 record[14]={0};record[0]=id;record[2]=(u32)context;
        record[6]=complete ? bytes : 0;
        for (n=0;n<12;++n) context[0x2864+n]=shot_date[n];
        __atomic_store_n(&jpeg_notice_pending,0,__ATOMIC_RELEASE);
        __atomic_store_n(&jpeg_notice_id,id,__ATOMIC_RELEASE); /* Hold only this file notice until metadata is reparsed. */
        u32 previous=jpeg_detail;
        u32 finalized=CALL(0x104ef467u,u32,u32,u32,void *)(object,complete && capture_idle() ? 0 : 3,record);
        jpeg_detail=complete ? finalized : previous;
        object=0; /* The finalizer always owns release, including on error. */
        complete=complete && !finalized && capture_idle();
        if (!complete && !jpeg_detail) jpeg_detail=JD_FINALIZE;
    }
    if (complete) {
        jpeg_detail=JD_OBJECT;
        object=CALL(0x10567c09u,u32,u32)(id);
        if (object) {
            CALL(0x10567fffu,void,u32)(object);CALL(0x1056788bu,void,u32)(object);object=0;
            jpeg_detail=CALL(0x1055e1a1u,u32,u32)(id);
            if (jpeg_detail==1) {
                /* Same defer -> invalidate -> parse -> publish ordering as pre_capture.
                 * Never synthesize or duplicate a notice if the native callback was absent. */
                u32 ready=2;
                if (__atomic_compare_exchange_n(&jpeg_notice_pending,&ready,3,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
                    z72_photo_publish_image(0x041f0002u,(u32)jpeg_notice_payload);jpeg_notice_replayed=1;
                }
                __atomic_store_n(&jpeg_notice_id,0,__ATOMIC_RELEASE);__atomic_store_n(&jpeg_notice_pending,0,__ATOMIC_RELEASE);
                ++jpeg_saved;return 1;
            }
            if (!jpeg_detail) jpeg_detail=JD_METADATA;
        }
    }
release:
    __atomic_store_n(&jpeg_notice_id,0,__ATOMIC_RELEASE);__atomic_store_n(&jpeg_notice_pending,0,__ATOMIC_RELEASE);
    if (object) CALL(0x1056788bu,void,u32)(object);
    /* Only a file actually opened by this request may be removed. Never touch
     * a collision or a reserved identity owned by an ordinary photo. */
    if (opened) CALL(0x105beb81u,u32,const char *)(jpeg_path);
cancel:
    CALL(0x105070fdu,void,u32)(id);
    return 0;
}
static int save_playback_impl(void)
{
    jpeg_status=1;jpeg_detail=0;jpeg_id=0;jpeg_path[0]=0;jpeg_notice_replayed=0;
    for (u32 i=0;i<sizeof(shot_date);++i) shot_date[i]=0;
    jpeg_workspace_mode=jpeg_workspace_bytes=0;
    if (!capture_idle()) { jpeg_detail=JD_GUARD;return 0; }
    jpeg_detail=JD_DATE;
    if (!CALL(0x103dbfd7u,u32,void *,void *)(0,shot_date)) return 0;
    jpeg_detail=JD_DATE_RANGE;
    u32 year=shot_date[0]|((u32)shot_date[1]<<8);
    if (year<1980 || year>2107 || !shot_date[2] || shot_date[2]>12 ||
        !shot_date[3] || shot_date[3]>31 || shot_date[4]>23 || shot_date[5]>59 || shot_date[6]>59) return 0;
    enum { CODEC_BYTES=(sizeof(struct merge_jpeg)+JPEG_MAX_WIDTH*8*3+2*JPEG_MAX_WIDTH+63u)&~63u,
           WORK_BYTES=CODEC_BYTES+JPEG_LIMIT+THUMB_LIMIT+SMALL_LIMIT+PREVIEW_LIMIT+0x2870+127u };
    jpeg_workspace_bytes=WORK_BYTES;
    u32 end=(u32)snapshot_file+CAPACITY;
    u32 pixels_end=(u32)snapshot_file+HEADER+snapshot_width*snapshot_height*4u;
    u32 start=(pixels_end+63u)&~63u;
    void *owner=0;
    if (start<=end && WORK_BYTES<=end-start) {
        jpeg_workspace_mode=1; /* Reuse unused tail; source pixels stay intact. */
    } else {
        jpeg_workspace_mode=2;
        owner=CALL(0x1034fe31u,void *,u32,u32)(WORK_BYTES,0);
        if (!owner) { jpeg_status=2;jpeg_detail=JD_WORKSPACE;return 0; }
        start=((u32)owner+63u)&~63u;
    }
    struct merge_jpeg *jpeg=(void *)start;
    jpeg_output[0]=(unsigned char *)jpeg+CODEC_BYTES;jpeg_output[1]=jpeg_output[0]+JPEG_LIMIT;
    jpeg_output[2]=jpeg_output[1]+THUMB_LIMIT;jpeg_output[3]=jpeg_output[2]+SMALL_LIMIT;
    unsigned char *context=jpeg_output[3]+PREVIEW_LIMIT;
    jpeg_xmap=(void *)((unsigned char *)jpeg+sizeof(*jpeg)+JPEG_MAX_WIDTH*8*3);
    for (u32 i=0;i<0x2870;++i) context[i]=0;
    for (u32 i=0;i<4;++i) jpeg_used[i]=0;
    thumb_length=jpeg_mpf_bytes=0;
    int saved=0;jpeg_detail=JD_ENCODE;
    if (shot_auxiliary(jpeg,1)) {
        thumb_length=jpeg_used[1];
        int previews=snapshot_width<720 || (shot_auxiliary(jpeg,2) && shot_auxiliary(jpeg,3));
        if (previews && shot_encode(jpeg,0)) {
            u32 app1=MERGE_HEADER_BYTES+8+thumb_length;
            jpeg_output[0][4]=(unsigned char)(app1>>8);jpeg_output[0][5]=(unsigned char)app1;
            if (snapshot_width>=720) shot_mpf();
            jpeg_status=3;saved=shot_store(context);
        }
    }
    if (owner) CALL(0x1034fe7fu,void,void *)(owner);
    for (u32 i=0;i<4;++i) jpeg_output[i]=0;
    jpeg_xmap=0;jpeg_status=saved ? 4 : jpeg_status;
    return saved;
}

/* Every failed JPEG attempt has a nonzero detail, even native zero failures.
 * Do not leak a successful reserve status as the explanation of later refusal. */
static int save_playback(void)
{
    int saved=save_playback_impl();
    if (!saved && (!jpeg_detail || jpeg_detail==FILE_OK || jpeg_detail==1)) jpeg_detail=JD_STORE;
    return saved;
}
