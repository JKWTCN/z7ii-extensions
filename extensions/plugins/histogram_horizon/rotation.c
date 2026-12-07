/* SPDX-License-Identifier: MIT */
#include "histogram.h"
#include "display_state.h"
#include "lcd_orientation.h"

typedef z72_u32 u32;
#define WORD Z72_DISPLAY_WORD
#define BYTE Z72_DISPLAY_BYTE
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

enum { PLOT_X=212, PLOT_Y=Z72_LCD_PORTRAIT_HISTOGRAM_TOP, PLOT_W=200, PLOT_H=Z72_LCD_PORTRAIT_HISTOGRAM_HEIGHT };
static u32 last_plot_orientation;

static u32 histogram_lcd_ready(void)
{
    if ((WORD(Z72_ACTIVE_OUTPUT_BITS)&7u)!=Z72_LCD_OUTPUT || z72_active_photo_output()!=Z72_LCD_OUTPUT ||
        !WORD(0xb181d384u)) return 0;
    const unsigned short *size=CALL(0x10635147u,const unsigned short *,u32)(0);
    return size[0]==Z72_LCD_WIDTH && size[1]==Z72_LCD_HEIGHT;
}

u32 histogram_lcd_orientation(void)
{
    u32 orientation=z72_lcd_live_orientation();
    return orientation && histogram_lcd_ready() ? orientation : 0;
}

static void histogram_rectangle(struct z72_lcd_box box,u32 orientation,u32 color)
{
    if (orientation==Z72_LCD_INVERTED) {
        /* The native primary LCD histogram sits at (475, 269). */
        box.x+=475-PLOT_X;
        box.y+=269-PLOT_Y;
    }
    struct z72_lcd_box dest=z72_lcd_rotate_box(box,orientation);
    short rect[4]={dest.x,dest.y,dest.x+dest.w,dest.y+dest.h};
    CALL(0x10528f2du,void,const short *,u32,u32)(rect,color,0);
}

void histogram_clear_rotated(u32 orientation,int live)
{
    if (!last_plot_orientation || last_plot_orientation==orientation ||
        !histogram_lcd_ready() || z72_display_work_pending()) return;
    if (live) {
        histogram_rectangle((struct z72_lcd_box){PLOT_X,PLOT_Y,PLOT_W,PLOT_H},last_plot_orientation,0x2ed);
        CALL(0x10637aa9u,void,u32)(0);
        CALL(0x10554cf9u,void,void)();
    }
    last_plot_orientation=0;
}

__attribute__((target("hwdiv")))
u32 histogram_draw_rotated(u32 orientation)
{
    u32 scale=WORD(HISTOGRAM_STATE+0x34);
    if (!scale || !BYTE(HISTOGRAM_STATE+0x10) || histogram_lcd_orientation()!=orientation)
        return 0;
    histogram_rectangle((struct z72_lcd_box){PLOT_X,PLOT_Y,PLOT_W,PLOT_H},orientation,0x2f4);
    for (int x=50;x<PLOT_W;x+=50)
        histogram_rectangle((struct z72_lcd_box){PLOT_X+x,PLOT_Y,2,PLOT_H},orientation,0x2da);

    /* The native LCD graph groups its 256 input bins into 100 columns. */
    u32 index=0;
    int run_start=0,run_height=0;
    for (int column=0;column<PLOT_W/2;++column) {
        u32 count=2+(!(column&1) || column%9==0);
        u32 peak=0;
        for (u32 i=0;i<count;++i) {
            u32 bin=WORD(HISTOGRAM_BINS+4*index++);
            if (bin>peak) peak=bin;
        }
        u32 divisor=scale;
        if (divisor>0xffffffffu/PLOT_H) { divisor>>=7; peak>>=7; }
        int height=peak>=divisor ? PLOT_H : (int)(peak*PLOT_H/divisor);
        /* Adjacent columns of equal height have the same pixels. Submit one
         * wider rectangle without changing sampling, scale or refresh rate. */
        if (height!=run_height) {
            if (run_height)
                histogram_rectangle((struct z72_lcd_box){PLOT_X+2*run_start,PLOT_Y+PLOT_H-run_height,
                    2*(column-run_start),run_height},orientation,1);
            run_start=column;
            run_height=height;
        }
    }
    if (run_height)
        histogram_rectangle((struct z72_lcd_box){PLOT_X+2*run_start,PLOT_Y+PLOT_H-run_height,
            PLOT_W-2*run_start,run_height},orientation,1);
    histogram_rectangle((struct z72_lcd_box){PLOT_X,PLOT_Y,PLOT_W,1},orientation,0x2d9);
    histogram_rectangle((struct z72_lcd_box){PLOT_X,PLOT_Y+PLOT_H-1,PLOT_W,1},orientation,0x2d9);
    histogram_rectangle((struct z72_lcd_box){PLOT_X,PLOT_Y,1,PLOT_H},orientation,0x2d9);
    histogram_rectangle((struct z72_lcd_box){PLOT_X+PLOT_W-1,PLOT_Y,1,PLOT_H},orientation,0x2d9);
    CALL(0x10637aa9u,void,u32)(0);
    last_plot_orientation=orientation;
    return 1;
}
