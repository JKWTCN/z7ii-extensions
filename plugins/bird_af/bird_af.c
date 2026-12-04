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
    CAPTURE_INTERVAL_MS=65u, FRESH_SOURCE_MS=125u, MAX_SOURCE_MS=260u, PATCH_CHECK_MS=75u,
    PATCH_SIDE=8u, PATCH_PIXELS=PATCH_SIDE*PATCH_SIDE, PATCH_RADIUS=8, PATCH_ERROR=8u*PATCH_PIXELS,
    INPUT_IDLE=0, INPUT_FILLING, INPUT_READY, INPUT_BUSY
};

struct bird_roi { unsigned left,top,right,bottom; };
static _Alignas(64) unsigned char snapshot[FACE_SLOT];
static u32 display_snapshot[DISPLAY_BYTES/4],display_lock;
static struct bird_task { u32 descriptor[7],control[8],started; } inference_task,dispatcher_task;
static u32 generation,input_state,result_lock,last_capture,last_generation,installed;
static struct { u32 epoch,tick; struct bird_roi roi; } sample;
static struct {
    struct bird_hit hit;
    u32 epoch,tick,checked_at;
    unsigned char patch[PATCH_PIXELS];
    int valid,matchable,checked,needs_check,dx,dy;
} latest;

static u32 now(void)
{
    return NATIVE(0x1062e59du,u32,void)();
}

static void zero(void *address,u32 bytes)
{
    NATIVE(0x10361035u,void,void *,u32)(address,bytes);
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

struct bird_crop { u32 x,y; };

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

#include "ba2_bird_live.h"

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

static int sample_patch(const unsigned char *image,const struct bird_box *box,unsigned char *samples)
{
    unsigned left=box->x-box->width/2,top=box->y-box->height/2;
    unsigned low=255,high=0;
    for (unsigned y=0;y<PATCH_SIDE;++y) {
        const unsigned char *row=image+(top+(2*y+1)*box->height/(2*PATCH_SIDE))*FACE_WIDTH;
        for (unsigned x=0;x<PATCH_SIDE;++x) {
            unsigned col=left+(2*x+1)*box->width/(2*PATCH_SIDE);
            unsigned value=(row[col]+row[col+1]+row[FACE_WIDTH+col]+row[FACE_WIDTH+col+1]+2u)>>2;
            *samples++=value;
            if (value<low) low=value;
            if (value>high) high=value;
        }
    }
    return high-low>=16;
}

struct patch_match { unsigned error; int dx,dy; };

static void compare_patch(const unsigned char *image,const struct bird_box *box,
                          int dx,int dy,struct patch_match *best)
{
    const int radius=PATCH_RADIUS;
    if (dx < -radius || dx > radius || dy < -radius || dy > radius) return;
    int left=(int)(box->x-box->width/2)+dx,top=(int)(box->y-box->height/2)+dy;
    if (left<0 || top<0 || left+(int)box->width>=(int)FACE_WIDTH ||
        top+(int)box->height>=(int)FACE_HEIGHT) return;
    const struct bird_box moved={left+box->width/2,top+box->height/2,box->width,box->height};
    unsigned char samples[PATCH_PIXELS];
    if (!sample_patch(image,&moved,samples)) return;
    unsigned difference=0;
    for (unsigned i=0;i<PATCH_PIXELS;++i) {
        int delta=(int)samples[i]-latest.patch[i];
        difference+=delta<0 ? -delta : delta;
    }
    if (difference<best->error) *best=(struct patch_match){difference,dx,dy};
}

static struct patch_match match_patch(const unsigned char *image)
{
    struct bird_box box;
    struct patch_match best={~0u,0,0};
    if (!bird_make_box(&latest.hit,FACE_WIDTH,FACE_HEIGHT,&box)) return best;
    if (latest.checked && (latest.dx || latest.dy)) {
        compare_patch(image,&box,latest.dx,latest.dy,&best);
        if (best.error<=2*PATCH_PIXELS) return best;
    }
    compare_patch(image,&box,0,0,&best);
    if (best.error<=2*PATCH_PIXELS) return best;

    /* Search within eight preview pixels, then refine the best position. */
    const int radius=PATCH_RADIUS;
    for (int y=-radius;y<=radius;y+=4)
        for (int x=-radius;x<=radius;x+=4)
            if (x || y) compare_patch(image,&box,x,y,&best);
    for (int step=2;step;step/=2) {
        int x=best.dx,y=best.dy;
        for (int dy=-step;dy<=step;dy+=step)
            for (int dx=-step;dx<=step;dx+=step)
                if (dx || dy) compare_patch(image,&box,x+dx,y+dy,&best);
    }
    return best;
}

static uint16_t shift_center(unsigned center,int shift,unsigned extent)
{
    if (!shift) return center;
    int pixel=(int)((center*extent)>>16)+shift;
    return bird_div(((unsigned)pixel<<16)+extent-1,extent);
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
    ba2_copy(snapshot,(const void *)image,sizeof(snapshot));
    STORE(input_state,INPUT_READY);
}

static u32 bird_crop_axis(int origin,u32 max,u32 mask)
{
    if (origin<0) return 0;
    if ((u32)origin>max) return max;
    return (u32)origin&mask;
}

static struct bird_crop bird_crop_for_roi(const struct bird_roi *roi,u32 view)
{
    int x=(int)((roi->left+roi->right)/2u)-(int)SCAN_WIDTH/2;
    int y=(int)((roi->top+roi->bottom)/2u)-(int)SCAN_HEIGHT/2;
    if (view && roi->right-roi->left>SCAN_WIDTH)
        x=(view&1u) ? (int)roi->left : (int)roi->right-(int)SCAN_WIDTH+15;
    if (view && roi->bottom-roi->top>SCAN_HEIGHT)
        y=(view&2u) ? (int)roi->top : (int)roi->bottom-(int)SCAN_HEIGHT;
    return (struct bird_crop){
        bird_crop_axis(x,FACE_WIDTH-SCAN_WIDTH,~15u),
        bird_crop_axis(y,FACE_HEIGHT-SCAN_HEIGHT,~0u)
    };
}

static void bird_worker(void *unused)
{
    (void)unused;
    u32 last_epoch=0,scan_view=0,profile=0,misses=0;
    static const struct bird_crop views[]={{80,9},{0,0},{96,48},{0,48},{96,0}};
    for (;;) {
        u32 ready=INPUT_READY;
        if (__atomic_compare_exchange_n(&input_state,&ready,INPUT_BUSY,0,
                                        __ATOMIC_ACQUIRE,__ATOMIC_RELAXED)) {
            u32 epoch=sample.epoch;
            if (epoch==LOAD(generation) && now()-sample.tick<=FRESH_SOURCE_MS && bird_mode()) {
                struct bird_hit hit={0};
                if (epoch!=last_epoch) {
                    last_epoch=epoch;
                    scan_view=profile=misses=0;
                }
                struct bird_crop crop=(epoch&7u)==BIRD_AF_WIDE ?
                    bird_crop_for_roi(&sample.roi,scan_view) : views[scan_view];
                int valid=ba2_detect(epoch,&sample.roi,crop,profile,&hit);
                /* Try both rankers on a search window before moving it.
                 * After a hit, continue with the ranker that found the bird. */
                if (valid>0) misses=0;
                if (valid==0) {
                    profile^=1u;
                    if (++misses==2u) {
                        misses=0;
                        if (++scan_view==sizeof(views)/sizeof(views[0])) scan_view=0;
                    }
                }
                if (valid>=0 && epoch==LOAD(generation) && !__atomic_exchange_n(&result_lock,1,__ATOMIC_ACQUIRE)) {
                    if (!valid && latest.valid && latest.epoch==epoch) {
                        if (!latest.needs_check) latest.checked=0;
                        latest.needs_check=1;
                        if (!latest.matchable || now()-latest.tick>MAX_SOURCE_MS) latest.valid=0;
                    } else {
                        struct bird_box box;
                        latest.epoch=epoch;
                        latest.tick=sample.tick;
                        latest.hit=hit;
                        latest.valid=valid;
                        latest.checked=latest.needs_check=0;
                        latest.matchable=valid && bird_make_box(&hit,FACE_WIDTH,FACE_HEIGHT,&box) &&
                            box.width>=PATCH_SIDE && box.height>=PATCH_SIDE && sample_patch(snapshot,&box,latest.patch);
                    }
                    STORE(result_lock,0);
                }
            }
            STORE(input_state,INPUT_IDLE);
        }
        NATIVE(0x103dc539u,void,u32)(LOAD(generation)&7u ? 10u : 60u);
    }
}

static int bird_read_hit(u32 epoch,u32 tick,const unsigned char *image,const struct bird_roi *roi,
                         struct bird_hit *hit)
{
    if (LOAD(ba2_fault) || __atomic_exchange_n(&result_lock,1,__ATOMIC_ACQUIRE)) return 0;
    u32 age=tick-latest.tick;
    int valid=latest.valid && latest.epoch==epoch && age<=MAX_SOURCE_MS;
    if (valid) {
        *hit=latest.hit;
        if (age>FRESH_SOURCE_MS || latest.needs_check) {
            if (image && latest.matchable) {
                struct patch_match match=match_patch(image);
                latest.checked=match.error<=PATCH_ERROR;
                latest.dx=match.dx;
                latest.dy=match.dy;
                latest.checked_at=tick;
            }
            valid=latest.checked && tick-latest.checked_at<=PATCH_CHECK_MS;
            if (valid) {
                hit->x=shift_center(hit->x,latest.dx,FACE_WIDTH);
                hit->y=shift_center(hit->y,latest.dy,FACE_HEIGHT);
            }
        }
        valid=valid && bird_roi_contains(roi,(u32)hit->x*FACE_WIDTH>>16,(u32)hit->y*FACE_HEIGHT>>16);
    }
    STORE(result_lock,0);
    return valid;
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
    int valid=bird_read_hit(epoch,tick,(const unsigned char *)image,&roi,&hit);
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
            bird_roi_get(area,&roi) && bird_read_hit(epoch,now(),0,&roi,&hit) && bird_make_box(&hit,w,h,&box);
        if ((valid || WORD(data+0x348u)) && epoch==LOAD(generation) &&
            !__atomic_exchange_n(&display_lock,1,__ATOMIC_ACQUIRE)) {
            ba2_copy(display_snapshot,(const void *)data,DISPLAY_BYTES);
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
    if (LOAD(ba2_fault)) return 0;
    if (installed) return ba2_hooks_owned();
    if (WORD(ASSOCIATE_200)!=ASSOCIATE_NATIVE || WORD(ASSOCIATE_203)!=ASSOCIATE_NATIVE ||
        WORD(ASSOCIATE_NATIVE-1u)!=0x6841b510u || WORD(0xb1866d88u)!=0x106d103du)
        return 0;
    u32 slot=0;
    for (u32 i=0;i<4;++i)
        if (WORD(DISPLAY_SUBSCRIBERS+4u*i)==DISPLAY_NATIVE) slot=DISPLAY_SUBSCRIBERS+4u*i;
    if (!slot || !start_task(&dispatcher_task,1u,ba2_dispatcher) ||
        !start_task(&inference_task,2u,bird_worker) || !ba2_install()) return 0;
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
