/* SPDX-License-Identifier: MIT */
#include "wide.h"

/* C 1.70 focus overlay's primary drawing method. This runs after the AF
 * display task has built the stock rectangles, before emitting draw commands. */
#define WIDE_DISPLAY_RENDERER 0xb181a5d8u
#define WIDE_DISPLAY_DRAW_SLOT (*(volatile z72_u32 *)(WIDE_DISPLAY_RENDERER+4u))
#define WIDE_DISPLAY_DRAW_NATIVE 0x10767d11u

enum { WIDE_DISPLAY_BITMAP=1, WIDE_DISPLAY_OUTLINE=4, WIDE_DISPLAY_WITH_SUBJECT=7,
       WIDE_DISPLAY_CENTER_MARK=1u<<16 };

struct wide_display_rect {
    short x,y,width,height;
    z72_u32 attributes;
};

typedef z72_u32 (*wide_display_draw_fn)(z72_u32,const struct wide_display_rect *,
                                        unsigned char *,z72_u32,z72_u32);

static void wide_display_resize_axis(short *origin,short *size,int steps,int low,int high,int outline)
{
    int span=high-low;
    int resized=steps>(int)WIDE_FIXED_MAX ? wide_af_scaled_extent(*size,steps,span) :
        (*size*steps+(int)WIDE_STOCK/2)/(int)WIDE_STOCK;
    if (resized<4) resized=4; /* The native renderer draws two-pixel sides. */
    int start=*origin+(*size-resized)/2;
    if (outline) {
        if (resized>span) resized=span;
        start=wide_af_fit_start(start,low,high-resized);
    }
    *origin=start;
    *size=resized;
}

static void wide_display_align_subject_axis(short *origin,short *size)
{
    /* Style 7 truncates both subject edges to even coordinates. */
    int end=(*origin+*size)/2*2;
    *origin=*origin/2*2;
    *size=end-*origin;
}

static z72_u32 wide_display_draw(z72_u32 renderer,const struct wide_display_rect *rect,
                                 unsigned char *request,z72_u32 count,z72_u32 display)
{
    wide_display_draw_fn draw=(wide_display_draw_fn)WIDE_DISPLAY_DRAW_NATIVE;
    if (renderer!=WIDE_DISPLAY_RENDERER || (z72_u32)rect!=0xb1fa3bc0u ||
        (z72_u32)request!=0xb1fa3dc8u || (display!=1 && display!=4) ||
        !((count==1 && request[0]==WIDE_DISPLAY_BITMAP) ||
          (count==2 && request[0]==WIDE_DISPLAY_WITH_SUBJECT)))
        return draw(renderer,rect,request,count,display);

    z72_u32 scale=wide_af_live_scale();
    z72_u32 width_steps=scale&0xffu,height_steps=(scale>>8)&0xffu;
    if (!scale || scale==WIDE_DEFAULT_SIZE ||
        rect[0].width<4 || rect[0].height<4)
        return draw(renderer,rect,request,count,display);

    /* 0x106b8508 copies the same viewport edges used by the native position clamp. */
    const short *viewport=(const short *)(request+0x0a);
    int outline=width_steps>WIDE_STOCK || height_steps>WIDE_STOCK;
    int left=viewport[0],top=viewport[1],right=viewport[2],bottom=viewport[3];
    if (outline) {
        /* The outline layer rounds edges up to even coordinates. Keep the
         * rounded edges inside the viewport even at the maximum size. */
        left=(left+1)&~1;
        top=(top+1)&~1;
        right&=~1;
        bottom&=~1;
        if (right-left<4 || bottom-top<4)
            return draw(renderer,rect,request,count,display);
    }
    struct wide_display_rect resized[3];
    resized[0]=rect[0];
    wide_display_resize_axis(&resized[0].x,&resized[0].width,width_steps,left,right,outline);
    wide_display_resize_axis(&resized[0].y,&resized[0].height,height_steps,top,bottom,outline);
    z72_u32 entries=1;
    if (outline) {
        /* Style 7 still sends the primary frame to the bitmap layer. Style 4
         * registers all rectangles as outlines and clears the AF bitmap. */
        request[0]=WIDE_DISPLAY_OUTLINE;
        if (resized[0].attributes&WIDE_DISPLAY_CENTER_MARK) {
            int x=resized[0].x+resized[0].width/2-2;
            int y=resized[0].y+resized[0].height/2-2;
            resized[entries++]=(struct wide_display_rect){x,y,4,4,resized[0].attributes};
        }
    }
    if (count==2) {
        resized[entries]=rect[1];
        if (outline) {
            wide_display_align_subject_axis(&resized[entries].x,&resized[entries].width);
            wide_display_align_subject_axis(&resized[entries].y,&resized[entries].height);
        }
        ++entries;
    }
    return draw(renderer,resized,request,entries,display);
}

z72_u32 wide_display_ready(void)
{
    return WIDE_DISPLAY_DRAW_SLOT==WIDE_DISPLAY_DRAW_NATIVE;
}

void wide_display_install(void)
{
    __asm__ volatile("dmb sy" ::: "memory");
    WIDE_DISPLAY_DRAW_SLOT=(z72_u32)wide_display_draw;
}
