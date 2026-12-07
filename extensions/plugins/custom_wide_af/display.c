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

static void wide_display_resize_axis(short *origin,short *size,int steps,int low,int high)
{
    int span=high-low;
    int enlarge=steps>(int)WIDE_STOCK;
    if (enlarge && span<*size) return;
    int resized=steps>(int)WIDE_FIXED_MAX ? wide_af_scaled_extent(*size,steps,span) :
        (*size*steps+(int)WIDE_STOCK/2)/(int)WIDE_STOCK;
    if (resized<4) resized=4; /* The native renderer draws two-pixel sides. */
    int start=*origin+(*size-resized)/2;
    if (enlarge) {
        if (resized>span) resized=span;
        start=wide_af_fit_start(start,low,high-resized);
    }
    *origin=start;
    *size=resized;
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
    struct wide_display_rect resized[2];
    resized[0]=rect[0];
    wide_display_resize_axis(&resized[0].x,&resized[0].width,width_steps,viewport[0],viewport[2]);
    wide_display_resize_axis(&resized[0].y,&resized[0].height,height_steps,viewport[1],viewport[3]);
    /* The second rectangle is the native subject mark. The drawing routine
     * consumes both entries synchronously to build its own command records. */
    if (count==2) resized[1]=rect[1];
    /* A lone enlarged box fits the native outline layer (0x106dda84).
     * Style 1 rasterizes the entire bounding region into an AF bitmap. */
    if (count==1 && !(rect[0].attributes&WIDE_DISPLAY_CENTER_MARK) &&
        (resized[0].width>rect[0].width || resized[0].height>rect[0].height))
        request[0]=WIDE_DISPLAY_OUTLINE;
    return draw(renderer,resized,request,count,display);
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
