/* SPDX-License-Identifier: MIT */
#include "lcd_underlay.h"
#include "display_state.h"
#include "f2_menu.h"
#include "features.h"
#include "graphics.h"

typedef z72_u32 u32;
#define WORD Z72_DISPLAY_WORD
#define BYTE Z72_DISPLAY_BYTE
#define HALF(a) (*(volatile unsigned short *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
enum {
    LCD_W=Z72_LCD_WIDTH, LCD_H=Z72_LCD_HEIGHT, CLIP_RECTS=32,
    LCD_TARGET=2, SCRATCH_TARGET=1, CLEAR_COMMAND=Z72_GRAPHICS_FAMILY+0x17,
    /* Native allocation 5 is the photo LCD scratch OSD. */
    LCD_OSD=0xb181d384u, SCRATCH_OSD=0xb181d388u,
    GRAPHICS_TASK_ID=0xb1808bd0u, OSD_IMAGE=0x105a9911u, OSD_FINISH=0x105a8b43u,
    CLIP_LIST=0x1106, CLIP_ENABLED=0x1131
};
enum clear_mode { PARTIAL, TOGGLE_FRAME, SCRATCH, RESTORE };

struct snapshot {
    u32 content[Z72_FEATURE_COUNT];
    int shown,painted,changed;
};

static const struct z72_lcd_underlay *layers[Z72_FEATURE_COUNT];
static u32 layer_count;
static u32 painted[Z72_FEATURE_COUNT]; /* Graphics task writes, GUI task reads. */
static u32 redrawn,present_pending;
static u32 restore; /* Graphics task, after a native scratch present. */
static u32 kicked[Z72_FEATURE_COUNT],kick_armed; /* GUI task. */
static u32 settled; /* GUI task writes once the OSD is ready in this live session. */
/* Graphics task, during one clear: where the layers may paint. */
static int region[CLIP_RECTS][4];
static u32 region_count,textures_drawn;
static const u32 full_clear[7]={0,0,LCD_W,LCD_H,0,0,0};

static int clamp(int value,int low,int high)
{
    return value<low ? low : value>high ? high : value;
}

/* Native clip rectangles are {x,y,w,h} with the origin at the bottom-left. */
static u32 intersect(int out[][4],const int rects[][4],u32 count,int x0,int y0,int x1,int y1)
{
    u32 kept=0;
    for (u32 i=0;i<count;++i) {
        int left=clamp(rects[i][0],x0,x1), bottom=clamp(rects[i][1],y0,y1);
        int right=clamp((int)((u32)rects[i][0]+(u32)rects[i][2]),x0,x1);
        int top=clamp((int)((u32)rects[i][1]+(u32)rects[i][3]),y0,y1);
        if (right<=left || top<=bottom) continue;
        out[kept][0]=left; out[kept][1]=bottom;
        out[kept][2]=right-left; out[kept++][3]=top-bottom;
    }
    return kept;
}

static int live(void)
{
    return (WORD(Z72_ACTIVE_OUTPUT_BITS)&7u)==Z72_LCD_OUTPUT && z72_f2_photo_context();
}

static void take_snapshot(struct snapshot *snapshot)
{
    snapshot->shown=snapshot->painted=snapshot->changed=0;
    for (u32 i=0;i<layer_count;++i) {
        u32 content=layers[i]->content(),shown=__atomic_load_n(&painted[i],__ATOMIC_ACQUIRE);
        snapshot->content[i]=content;
        snapshot->shown|=content!=0;
        snapshot->painted|=shown!=0;
        snapshot->changed|=content!=shown;
    }
}

static int active_osd(u32 canvas)
{
    u32 index;
    /* Compare registry indices because the active-surface getter translates
     * buffer addresses. The native OSD allocation is a raw address. */
    return canvas && CALL(0x1056a091u,u32,u32,u32,u32,u32 *)(
        canvas,LCD_W|(LCD_H<<16),0,&index) && index &&
        index==CALL(0x1056a0dbu,u32,void)();
}

static int canvas_erased(const struct snapshot *snapshot)
{
    u32 canvas=WORD(LCD_OSD);
    /* The display allocation is in native direct-access RAM. */
    if ((canvas&3u) || canvas<0xbd200000u || canvas>0xd0000000u-LCD_W*LCD_H*4)
        return 0;
    for (u32 i=0;i<layer_count;++i) {
        if (snapshot->content[i] && layers[i]->erased &&
            layers[i]->erased(snapshot->content[i],(const volatile u32 *)canvas)) return active_osd(canvas);
    }
    return 0;
}

void z72_lcd_underlay_texture(const struct z72_lcd_texture *texture,const struct z72_lcd_box *area)
{
    const struct z72_lcd_box dest=area ? *area : (struct z72_lcd_box){0,0,LCD_W,LCD_H};
    int clipped[CLIP_RECTS][4];
    u32 count=intersect(clipped,region,region_count,
                        dest.x,LCD_H-dest.y-dest.h,dest.x+dest.w,LCD_H-dest.y);
    if (!count) return;
    CALL(0x10643407u,void,u32,u32,const void *)(CLIP_LIST,count*4,clipped);
    u32 image[23];
    CALL(0x10361035u,void,void *,u32)(image,sizeof(image));
    image[1]=1; /* Native RGBA texture. */
    image[2]=(u32)texture->rgba;
    image[5]=texture->width|(texture->height<<16);
    /* The texture renderer takes top-left corners and applies its own Y transform. */
    image[6]=(u32)dest.x|((u32)dest.y<<16);
    image[7]=(u32)(dest.x+dest.w)|((u32)(dest.y+dest.h)<<16);
    image[16]=360; /* Upright, in degrees. */
    image[19]=texture->stride;
    image[20]=texture->height;
    CALL(OSD_IMAGE,void,const u32 *)(image);
    CALL(OSD_FINISH,void,void)();
    ++textures_drawn;
}

/* Returns zero if a shown layer could not paint. */
static int paint_layers(const struct snapshot *snapshot,int record)
{
    int complete=1;
    for (u32 i=0;i<layer_count;++i) {
        u32 content=snapshot->content[i];
        int done=content && layers[i]->paint(content);
        if (content && !done) complete=0;
        if (record) __atomic_store_n(&painted[i],done ? content : 0u,__ATOMIC_RELEASE);
    }
    return complete;
}

static u32 clear(volatile u32 *message,const struct snapshot *snapshot,enum clear_mode mode,const u32 *rect)
{
    u32 graphics=CALL(0x106449afu,u32,void)();
    if (!graphics) return 0;
    /* The stock GUI can erase the whole primary OSD outside the clear queue.
     * Recover before the next widget draw even if the scratch route was skipped. */
    if (mode==PARTIAL && snapshot->shown && canvas_erased(snapshot)) mode=RESTORE;
    int refresh=mode!=PARTIAL;
    u32 enabled=CALL(0x10643441u,u32,u32)(CLIP_ENABLED);
    u32 old_count=WORD(WORD(graphics+0x1c)+0x208);
    if (old_count>CLIP_RECTS) return 0;
    int old[CLIP_RECTS][4];
    /* Match integer getter and setter, including the native list length. */
    if (old_count) CALL(0x10643495u,void,u32,u32,void *)(CLIP_LIST,old_count*4,old);
    if (refresh) {
        CALL(0x10643407u,void,u32,u32,const void *)(CLIP_LIST,4,full_clear);
        if (!enabled) CALL(0x106433cbu,void,u32,u32)(CLIP_ENABLED,1);
        region[0][0]=0; region[0][1]=0; region[0][2]=LCD_W; region[0][3]=LCD_H;
        region_count=1;
    } else if (!enabled) {
        for (u32 i=0;i<4;++i) region[0][i]=(int)rect[i];
        region_count=1;
    } else {
        int x0=(int)rect[0], y0=(int)rect[1];
        region_count=intersect(region,(const int (*)[4])old,old_count,x0,y0,x0+(int)rect[2],y0+(int)rect[3]);
    }

    u32 payload=refresh ? (u32)full_clear : message[5];
    u32 local[7]={message[0],message[1],message[2],(u32)z72_graphics_defer_completion,message[4],payload,0};
    z72_graphics_native(local);
    if (refresh || region_count) {
        if (!refresh && !enabled) CALL(0x106433cbu,void,u32,u32)(CLIP_ENABLED,1);
        textures_drawn=0;
        int complete=paint_layers(snapshot,mode==TOGGLE_FRAME);
        if (refresh) {
            if (!textures_drawn) CALL(OSD_FINISH,void,void)();
            restore=mode==SCRATCH;
            /* A layer that could not paint retries on a later clear without
             * another kick, so a busy asset cannot start a redraw loop. */
            if (mode==TOGGLE_FRAME && complete) __atomic_store_n(&redrawn,1,__ATOMIC_RELEASE);
        }
        CALL(0x10643407u,void,u32,u32,const void *)(CLIP_LIST,old_count*4,old);
        if (!enabled) CALL(0x106433cbu,void,u32,u32)(CLIP_ENABLED,0);
    }
    region_count=0;
    if (refresh && mode!=SCRATCH) __atomic_store_n(&present_pending,1,__ATOMIC_RELEASE);
    message[6]=local[6];
    CALL(message[3],void,u32,u32)(0x42010062u,local[6]);
    return 1;
}

u32 z72_lcd_underlay_draw(volatile u32 *message)
{
    if (!layer_count || message[4]!=CLEAR_COMMAND || !__atomic_load_n(&settled,__ATOMIC_ACQUIRE)) return 0;
    u32 address=message[5], completion=message[3], target=BYTE(Z72_GRAPHICS_TARGET);
    if ((target!=LCD_TARGET && target!=SCRATCH_TARGET) ||
        (completion!=Z72_GRAPHICS_COMPLETE && completion!=(u32)z72_graphics_defer_completion) ||
        address<0xb1800000u || address>0xc0000000u-7u*4 || (address&3u)) return 0;
    const volatile u32 *source=(const volatile u32 *)address;
    u32 rect[4]={source[0],source[1],source[2],source[3]};
    if (source[4] || source[5] || source[6] || !rect[2] || !rect[3] ||
        rect[0]>=LCD_W || rect[1]>=LCD_H || rect[2]>LCD_W-rect[0] || rect[3]>LCD_H-rect[1] ||
        !live()) return 0;
    struct snapshot snapshot;
    take_snapshot(&snapshot);
    if (!snapshot.shown && !snapshot.painted) return 0;
    if (target==LCD_TARGET) {
        enum clear_mode mode=PARTIAL;
        if (snapshot.changed) mode=TOGGLE_FRAME;
        else if (restore && active_osd(WORD(LCD_OSD))) mode=RESTORE;
        return clear(message,&snapshot,mode,rect);
    }
    /* The temporary present starts with a native full clear. Seed it before
     * its widgets, then seed the regular surface on its first clear after the
     * original target is restored. */
    if (snapshot.shown && !rect[0] && !rect[1] && rect[2]==LCD_W && rect[3]==LCD_H &&
        active_osd(WORD(SCRATCH_OSD)))
        return clear(message,&snapshot,SCRATCH,rect);
    return 0;
}

int z72_lcd_underlay_ready(void)
{
    if (!HALF(GRAPHICS_TASK_ID) || !WORD(LCD_OSD)) return 0;
    const unsigned short *size=CALL(0x10635147u,const unsigned short *,u32)(0);
    return size && size[0]==LCD_W && size[1]==LCD_H && !z72_display_work_pending();
}

int z72_lcd_underlay_painted(const struct z72_lcd_underlay *layer)
{
    for (u32 i=0;i<layer_count;++i)
        if (layers[i]==layer) return __atomic_load_n(&painted[i],__ATOMIC_ACQUIRE)!=0;
    return 0;
}

static int already_kicked(const struct snapshot *snapshot)
{
    if (!kick_armed) return 0;
    for (u32 i=0;i<layer_count;++i)
        if (kicked[i]!=snapshot->content[i]) return 0;
    return 1;
}

/* Layers with content lose it to the screen that replaces live view. Mark
 * them stale so the return to live view kicks one full repaint. Clears are
 * not taken until the OSD is ready again, as at startup. */
static void leave_live(void)
{
    kick_armed=0;
    __atomic_store_n(&settled,0,__ATOMIC_RELEASE);
    for (u32 i=0;i<layer_count;++i) {
        if (__atomic_load_n(&painted[i],__ATOMIC_ACQUIRE) || layers[i]->content())
            __atomic_store_n(&painted[i],Z72_LCD_UNDERLAY_STALE,__ATOMIC_RELEASE);
    }
}

void z72_lcd_underlay_update(void)
{
    if (!layer_count) return;
    if (!live()) {
        leave_live();
        return;
    }
    struct snapshot snapshot;
    take_snapshot(&snapshot);
    if (!snapshot.shown && !snapshot.painted && !__atomic_load_n(&redrawn,__ATOMIC_ACQUIRE)) {
        kick_armed=0;
        return;
    }
    if (!z72_lcd_underlay_ready()) return;
    __atomic_store_n(&settled,1,__ATOMIC_RELEASE);
    /* Request one full clear per content change; the graphics task repaints
     * every layer from it. */
    int kick=snapshot.changed && !already_kicked(&snapshot);
    if (kick) {
        for (u32 i=0;i<layer_count;++i) kicked[i]=snapshot.content[i];
        kick_armed=1;
        if (BYTE(Z72_GRAPHICS_TARGET)==LCD_TARGET)
            CALL(0x105a9669u,void,const u32 *)(full_clear);
    }
    u32 was_redrawn=__atomic_exchange_n(&redrawn,0,__ATOMIC_ACQ_REL);
    if (was_redrawn || !snapshot.changed) kick_armed=0;
    if (kick || was_redrawn) CALL(0x10554cf9u,void,void)();
}

void z72_lcd_underlay_present(void)
{
    /* A busy LCD can defer submission until a later native GUI pass. */
    if (!__atomic_load_n(&present_pending,__ATOMIC_ACQUIRE) || !live() || z72_display_work_pending()) return;
    if (__atomic_exchange_n(&present_pending,0,__ATOMIC_ACQ_REL))
        CALL(0x105218bbu,void,void)();
}

u32 z72_lcd_underlay_prepare(void)
{
    layer_count=0;
    for (u32 i=0;i<Z72_FEATURE_COUNT;++i) {
        const struct z72_lcd_underlay *layer=z72_feature_registry[i]->lcd_underlay;
        if (layer) layers[layer_count++]=layer;
    }
    return layer_count;
}
