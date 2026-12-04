/* SPDX-License-Identifier: MIT */
#include "bird_af.h"
#include "bird_result.h"

typedef z72_u32 u32;
#define NATIVE(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define WORD(a) (*(volatile u32 *)(a))
#define HALF(a) (*(volatile uint16_t *)(a))
#define BYTE(a) (*(volatile unsigned char *)(a))
#define LOAD(a) __atomic_load_n(&(a),__ATOMIC_ACQUIRE)
#define STORE(a,b) __atomic_store_n(&(a),b,__ATOMIC_RELEASE)

enum {
    ASSOCIATE_NATIVE=0x10271de5u, ASSOCIATE_200=0xb186b1c4u, ASSOCIATE_203=0xb186bdc4u,
    RECOGNITION_FRAME=0xb25ef020u,
    DISPLAY_SUBSCRIBERS=0xb25d874cu, DISPLAY_NATIVE=0x104be877u,
    DISPLAY_EVENT=0x04380001u, DISPLAY_BYTES=0x464u, DISPLAY_MAX_EXTENT=8256u,
    FACE_RING=0xafc3dc00u, FACE_SLOT=0x18000u, FACE_WIDTH=384u, FACE_HEIGHT=256u,
    WIDE_RECT=0xb23cce18u, WIDE_MODE=0xb1866d5du, FULL_WIDTH=8256u, FULL_HEIGHT=5504u,
    CAPTURE_INTERVAL_MS=65u, FRESH_SOURCE_MS=125u, MAX_SOURCE_MS=650u,
    INPUT_IDLE=0, INPUT_FILLING, INPUT_READY, INPUT_BUSY
};

struct bird_roi { unsigned left,top,right,bottom; };
static _Alignas(64) unsigned char snapshot[FACE_SLOT];
static u32 display_snapshot[DISPLAY_BYTES/4],display_lock;
static struct bird_task { u32 descriptor[7],control[8],started; } inference_task,bird_assist_task;
static u32 generation,input_state,result_lock,last_capture,last_generation,installed;
static struct { u32 epoch,tick; struct bird_roi roi; } sample;

static u32 now(void)
{
    return NATIVE(0x1062e59du,u32,void)();
}

static u32 property(u32 id)
{
    return NATIVE(0x1063c7d5u,u32,u32)(id);
}

static int bird_mode(void)
{
    u32 area=LOAD(generation)&7u;
    u32 menu=BYTE(0xb1824f0cu),playback=BYTE(0xb1828174u);
    return area && !WORD(0xb25519b8u) && !(menu>=1u && menu<=3u) &&
        !(playback>=1u && playback<=3u) && !HALF(0xb202c016u) &&
        bird_af_focus_supported(property(BIRD_AF_FOCUS)) &&
        property(0x56cu)==area && property(area==BIRD_AF_WIDE ? 0x58au : 0x58bu)==BIRD_AF_NATIVE_SUBJECT;
}

static int bird_roi_contains(const struct bird_roi *roi,u32 x,u32 y)
{
    return x>=roi->left && y>=roi->top && x<roi->right && y<roi->bottom;
}

static int bird_roi_get(u32 area,struct bird_roi *roi)
{
    *roi=(struct bird_roi){0,0,FACE_WIDTH,FACE_HEIGHT};
    if (area==BIRD_AF_AUTO) return 1;
    if (BYTE(WIDE_MODE)!=BIRD_AF_WIDE) return 0;
    /* Native Wide L focus rectangle, in the full AF grid. Two snapshots
     * reject a torn update from the multi selector or geometry editor. */
    u32 a=WORD(WIDE_RECT),b=WORD(WIDE_RECT+4u);
    if (a!=WORD(WIDE_RECT) || b!=WORD(WIDE_RECT+4u)) return 0;
    u32 left=a&65535u,top=a>>16,right=b&65535u,bottom=b>>16;
    if (left>=right || top>=bottom || right>FULL_WIDTH || bottom>FULL_HEIGHT) return 0;
    *roi=(struct bird_roi){
        bird_div(left*FACE_WIDTH,FULL_WIDTH),bird_div(top*FACE_HEIGHT,FULL_HEIGHT),
        bird_div(right*FACE_WIDTH+FULL_WIDTH-1u,FULL_WIDTH),
        bird_div(bottom*FACE_HEIGHT+FULL_HEIGHT-1u,FULL_HEIGHT)
    };
    return 1;
}

#include "bird_direct_live.h"
#include "bird_head_follow_live.h"

static unsigned clipped_size(unsigned size,unsigned center,unsigned extent)
{
    unsigned half=extent-1-center;
    if (half>center) half=center;
    return size>2*half ? 2*half : size;
}

struct bird_box { unsigned x,y,width,height; };

static int bird_make_box(const struct bird_hit *hit,unsigned width,unsigned height,struct bird_box *box)
{
    box->x=((z72_u32)hit->x*width)>>16;
    box->y=((z72_u32)hit->y*height)>>16;
    box->width=clipped_size(((z72_u32)hit->width*width)>>16,box->x,width);
    box->height=clipped_size(((z72_u32)hit->height*height)>>16,box->y,height);
    return box->width>=2 && box->height>=2;
}

static int start_task(struct bird_task *task,unsigned affinity,void (*entry)(void *))
{
    if (task->started) return 1;
    if (!(int)task->control[0]) {
        const z72_u32 *source=NATIVE(0x103d3dffu,const z72_u32 *,z72_u32)(0x10005u);
        z72_u32 address=(z72_u32)source;
        unsigned bytes=sizeof(task->descriptor);
        if ((address&3u) || !((address>=0x10020000u && address<=0x12497b78u-bytes) ||
            (address>=0xb1800000u && address<=0xb5f00000u-bytes))) return 0;
        for (unsigned i=0;i<7;++i) task->descriptor[i]=source[i];
        task->descriptor[0]=(task->descriptor[0]&~255u)|affinity;
        task->descriptor[1]=30; /* Below the native GUI's priority 26. */
        task->descriptor[2]=8192;
        task->descriptor[6]&=0xffffu;
        NATIVE(0x103dc46bu,int,void *,void (*)(void *),void *)(task->control,entry,task->descriptor);
    }
    task->started=(int)task->control[0]>0 && !NATIVE(0x103606dfu,int,void *)(task->control);
    return task->started;
}

static void bird_set_candidate(z72_u32 job,const struct bird_hit *hit)
{
    struct bird_box box;
    if (!bird_make_box(hit,FACE_WIDTH,FACE_HEIGHT,&box)) return;

    /* One 56-byte FD record. Keep the eye fields empty and use frontal pose
     * (index zero in the native weighting tables). */
    z72_u32 entry=job+0x1c8u;
    for (unsigned offset=0;offset<56;offset+=4) WORD(entry+offset)=0;
    HALF(entry)=box.x;
    HALF(entry+2)=box.y;
    HALF(entry+4)=box.width;
    HALF(entry+6)=box.height;
    BYTE(entry+8)=BYTE(job+0x1b8u);
    HALF(entry+0x0c)=1000;
    WORD(job+0x1c4u)=1;
}


static void bird_capture(u32 image,u32 epoch,u32 tick,struct bird_roi roi)
{
    u32 expected=INPUT_IDLE;
    if (!__atomic_compare_exchange_n(&input_state,&expected,INPUT_FILLING,0,
                                    __ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) return;
    if (epoch==last_generation && tick-last_capture<CAPTURE_INTERVAL_MS) {
        STORE(input_state,INPUT_IDLE);
        return;
    }
    last_capture=tick;
    last_generation=epoch;
    sample.epoch=epoch;
    sample.tick=tick;
    sample.roi=roi;
    bird_fixed_copy(snapshot,(const void *)image,sizeof(snapshot));
    STORE(input_state,INPUT_READY);
}

static void bird_worker(void *unused)
{
    (void)unused;
    u32 last_epoch=0;
    for (;;) {
        u32 ready=INPUT_READY;
        if (__atomic_compare_exchange_n(&input_state,&ready,INPUT_BUSY,0,
                                        __ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
            u32 epoch=sample.epoch;
            if (epoch==LOAD(generation) && now()-sample.tick<=FRESH_SOURCE_MS && bird_mode()) {
                if (epoch!=last_epoch) {
                    last_epoch=epoch;
                    bird_direct_reset();
                }
                struct bird_hit hit;
                bird_follow_hint(epoch,now());
                if (bird_fixed_detect(epoch,&sample.roi,&hit)>0)
                    bird_follow_offer(epoch,sample.tick,now(),&hit);
            }
            STORE(input_state,INPUT_IDLE);
        }
        NATIVE(0x103dc539u,void,u32)(LOAD(generation)&7u ? 10u : 60u);
    }
}

static void bird_apply(u32 job,u32 epoch)
{
    u32 id=WORD(WORD(job+0x0cu)+4u),area=epoch&7u;
    if (id!=0x200u && id!=0x203u) return;
    if (WORD(job+4u) || WORD(job+0x80u) || (WORD(job+0x1cu)&0x21u)!=0x21u ||
        BYTE(job+0x178u)!=area || HALF(job+0xbau)!=FACE_WIDTH ||
        HALF(job+0xbcu)!=FACE_HEIGHT || HALF(job+0xacu)!=FACE_WIDTH) return;
    u32 frame=WORD(job+0x180u),image=WORD(job+0xdcu),orientation=WORD(job+0x1b8u);
    if (!frame || WORD(job+0x184u) || WORD(RECOGNITION_FRAME)!=frame ||
        !(WORD(frame+0x14cu)&4u) || WORD(frame+8u)!=WORD(job) ||
        image-FACE_RING>=4u*FACE_SLOT || (image-FACE_RING)%FACE_SLOT ||
        orientation>=8u || WORD(0xb186acc0u+4u*orientation)) return;
    u32 descriptor=WORD(frame+0x7cu);
    if (!descriptor || WORD(descriptor+0x44u)!=image) return;
    struct bird_roi roi;
    if (!bird_roi_get(area,&roi)) return;
    if (area==BIRD_AF_WIDE && !bird_roi_contains(&roi,HALF(job+0x19au),HALF(job+0x19cu))) return;
    u32 tick=now();
    bird_capture(image,epoch,tick,roi);
    struct bird_hit hit;
    int af_on=NATIVE(0x1022cfa7u,u32,u32)(0x5au)!=0;
    int valid=bird_follow_read(epoch,tick,(const unsigned char *)image,&roi,&hit);
    if (epoch!=LOAD(generation)) return;
    /* The backing photo mode only opens the native recognition path. Suppress
     * its people candidates while this photo mode is owned by bird AF. */
    WORD(job+0x1c4u)=0;
    if (af_on && valid) bird_set_candidate(job,&hit);
}

static u32 bird_associate(u32 job)
{
    u32 epoch=LOAD(generation);
    if ((epoch&7u) && bird_mode()) bird_apply(job,epoch);
    return NATIVE(ASSOCIATE_NATIVE,u32,u32)(job);
}

static void bird_display(u32 event,u32 data)
{
    u32 epoch=LOAD(generation),area=epoch&7u;
    u32 forwarded=data;
    if (event==DISPLAY_EVENT && data && area && BYTE(data+0x44u)==area &&
        !BYTE(data+0x61u) && (BYTE(data+0x62u)==0 || BYTE(data+0x62u)==2) && bird_mode()) {
        u32 w=HALF(data+0xbcu),h=HALF(data+0xbeu);
        struct bird_roi roi;
        struct bird_hit hit;
        struct bird_box box;
        int valid=w>1 && w<=DISPLAY_MAX_EXTENT && h>1 && h<=DISPLAY_MAX_EXTENT &&
            bird_roi_get(area,&roi) && bird_follow_read(epoch,now(),0,&roi,&hit) && bird_make_box(&hit,w,h,&box);
        if ((valid || WORD(data+0x348u)) && epoch==LOAD(generation) &&
            !__atomic_exchange_n(&display_lock,1,__ATOMIC_ACQUIRE)) {
            bird_fixed_copy(display_snapshot,(const void *)data,DISPLAY_BYTES);
            forwarded=(u32)display_snapshot;
            WORD(forwarded+0x348u)=valid;
            if (valid) {
                WORD(forwarded+0xc0u)=(box.x-box.width/2)|((box.y-box.height/2)<<16);
                WORD(forwarded+0xc4u)=(box.x+box.width/2)|((box.y+box.height/2)<<16);
            }
        }
    }
    NATIVE(DISPLAY_NATIVE,void,u32,u32)(event,forwarded);
    if (forwarded!=data) STORE(display_lock,0);
}

int bird_af_prepare(void)
{
    if (installed) return 1;
    if (WORD(ASSOCIATE_200)!=ASSOCIATE_NATIVE || WORD(ASSOCIATE_203)!=ASSOCIATE_NATIVE ||
        WORD(ASSOCIATE_NATIVE-1u)!=0x6841b510u || WORD(0xb1866d88u)!=0x106d103du)
        return 0;
    u32 slot=0;
    for (u32 i=0;i<4;++i)
        if (WORD(DISPLAY_SUBSCRIBERS+4u*i)==DISPLAY_NATIVE) slot=DISPLAY_SUBSCRIBERS+4u*i;
    if (!slot || !start_task(&inference_task,2u,bird_worker)) return 0;
    if ((int)bird_assist_event<=0) NATIVE(0x10361083u,void,u32 *)(&bird_assist_event);
    if ((int)bird_assist_event>0 && start_task(&bird_assist_task,1u,bird_assist_worker))
        STORE(bird_assist_enabled,1);
    STORE(WORD(ASSOCIATE_200),(u32)bird_associate);
    STORE(WORD(ASSOCIATE_203),(u32)bird_associate);
    STORE(WORD(slot),(u32)bird_display);
    installed=1;
    return 1;
}

void bird_af_set_area(u32 area)
{
    u32 epoch=LOAD(generation);
    STORE(generation,((epoch+8u)&~7u)|area);
}
