/* SPDX-License-Identifier: MIT */
#include "histogram.h"
#include "display_state.h"
#include "live_frame.h"
#include "lcd_orientation.h"

typedef z72_u32 u32;
#define WORD Z72_DISPLAY_WORD
#define HALF(a) (*(volatile unsigned short *)(a))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

enum {
    PAGE_TABLE=0xb2b74000u, SAMPLE_ROWS=64, SAMPLE_INTERVAL=100, SAMPLE_MAX_AGE=400
};

static waveform_plot samples;
static u32 sample_lock,sample_tick,sample_output,sample_orientation;
static enum waveform_view sample_view;

/* Precomputed (y<=16 ? 0 : y>=235 ? 31 : (y-16)*31/219) for all 256 byte values. */
static const unsigned char level_lut[256]={
     0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
     0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 2,
     2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4,
     4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 6, 6, 6, 6, 6,
     6, 6, 7, 7, 7, 7, 7, 7, 7, 8, 8, 8, 8, 8, 8, 8,
     9, 9, 9, 9, 9, 9, 9,10,10,10,10,10,10,10,11,11,
    11,11,11,11,11,12,12,12,12,12,12,12,13,13,13,13,
    13,13,13,14,14,14,14,14,14,14,15,15,15,15,15,15,
    15,15,16,16,16,16,16,16,16,17,17,17,17,17,17,17,
    18,18,18,18,18,18,18,19,19,19,19,19,19,19,20,20,
    20,20,20,20,20,21,21,21,21,21,21,21,22,22,22,22,
    22,22,22,23,23,23,23,23,23,23,24,24,24,24,24,24,
    24,25,25,25,25,25,25,25,26,26,26,26,26,26,26,27,
    27,27,27,27,27,27,28,28,28,28,28,28,28,29,29,29,
    29,29,29,29,30,30,30,30,30,30,30,31,31,31,31,31,
    31,31,31,31,31,31,31,31,31,31,31,31,31,31,31,31
};

static int frame_span(u32 address,u32 size,int *cached)
{
    int has_cached=0;
    if (!size || address<0x40000000u || address>0xffffffffu-size) return 0;
    for (u32 section=address>>20;section<=(address+size-1u)>>20;++section) {
        u32 entry=WORD(PAGE_TABLE+4u*section)^(section<<20);
        if (entry==0x14426u) has_cached=1;
        else if (entry!=0x14422u) return 0;
    }
    *cached=has_cached;
    return 1;
}

static void invalidate_cached_span(u32 address,u32 size)
{
    if (!size || address<0x40000000u || address>0xffffffffu-size) return;
    u32 end=address+size;
    for (u32 section=address>>20;section<=(end-1u)>>20;++section) {
        u32 entry=WORD(PAGE_TABLE+4u*section)^(section<<20);
        if (entry!=0x14426u) continue;
        u32 seg_start=section<<20;
        u32 seg_end=seg_start+0x100000u;
        if (seg_start<address) seg_start=address;
        if (!seg_end || seg_end>end) seg_end=end;
        u32 aligned_start=seg_start&~63u;
        u32 aligned_end=((seg_end-1u)&~63u)+64u;
        CALL(0x1034fa29u,void,const void *,u32)((const void *)aligned_start,aligned_end-aligned_start);
    }
}

static void sample_frame(u32 frame,u32 output,u32 orientation,enum waveform_view view,u32 now)
{
    const u32 root=output==Z72_LCD_OUTPUT ? 0xb1d697dcu : 0xb1d6ad3cu;
    const u32 slot=frame-root-0xf8u;
    if (slot>=8u*0x88u || slot%0x88u || WORD(frame)!=1 || HALF(frame+4)!=2 ||
        WORD(frame+0x84u)!=0x102637c3u) return;

    const u32 pitch=HALF(frame+6),width=HALF(frame+0xe),height=HALF(frame+0x10);
    const u32 left=HALF(frame+0x12),top=HALF(frame+0x14),rows=HALF(frame+0xc);
    const u32 y=WORD(frame+0x18),uv=WORD(frame+0x1c);
    int cached=0;
    if (width<WAVEFORM_COLUMNS || height<SAMPLE_ROWS || pitch>4096 || rows>4096 ||
        left+width>HALF(frame+0xa) || left+width>pitch || top+height>rows ||
        uv<=y || uv-y<pitch*rows || !frame_span(y,pitch*rows,&cached)) return;

    if (cached) invalidate_cached_span(y+top*pitch,height*pitch);

    for (u32 row=0;row<WAVEFORM_LEVELS;++row)
        for (u32 col=0;col<WAVEFORM_COLUMNS;++col) samples[row][col]=0;

    /* Always iterate in strictly ascending row-major memory order (src_y outer,
     * src_x inner) across all orientations to avoid strided uncached DRAM reads. */
    const volatile unsigned char *luma=(const volatile unsigned char *)(y+top*pitch+left);
    unsigned short xs[SAMPLE_ROWS];
    if (orientation==Z72_LCD_LANDSCAPE) {
        for (u32 c=0;c<WAVEFORM_COLUMNS;++c) xs[c]=(unsigned short)(((2u*c+1u)*width)>>7);
        for (u32 r=0;r<SAMPLE_ROWS;++r) {
            u32 sy=((2u*r+1u)*height)>>7;
            const volatile unsigned char *line=luma+sy*pitch;
            for (u32 c=0;c<WAVEFORM_COLUMNS;++c)
                ++samples[level_lut[line[xs[c]]]][c];
        }
    } else if (orientation==Z72_LCD_INVERTED) {
        for (u32 c=0;c<WAVEFORM_COLUMNS;++c) xs[c]=(unsigned short)((width-1u)-(((2u*c+1u)*width)>>7));
        for (int r=SAMPLE_ROWS-1;r>=0;--r) {
            u32 sy=(height-1u)-(((2u*(u32)r+1u)*height)>>7);
            const volatile unsigned char *line=luma+sy*pitch;
            for (int c=WAVEFORM_COLUMNS-1;c>=0;--c)
                ++samples[level_lut[line[xs[c]]]][c];
        }
    } else if (orientation==Z72_LCD_LEFT) {
        for (u32 r=0;r<SAMPLE_ROWS;++r) xs[r]=(unsigned short)((width-1u)-(((2u*r+1u)*width)>>7));
        for (u32 c=0;c<WAVEFORM_COLUMNS;++c) {
            u32 sy=((2u*c+1u)*height)>>7;
            const volatile unsigned char *line=luma+sy*pitch;
            for (int r=SAMPLE_ROWS-1;r>=0;--r)
                ++samples[level_lut[line[xs[r]]]][c];
        }
    } else {
        for (u32 r=0;r<SAMPLE_ROWS;++r) xs[r]=(unsigned short)(((2u*r+1u)*width)>>7);
        for (int c=WAVEFORM_COLUMNS-1;c>=0;--c) {
            u32 sy=(height-1u)-(((2u*(u32)c+1u)*height)>>7);
            const volatile unsigned char *line=luma+sy*pitch;
            for (u32 r=0;r<SAMPLE_ROWS;++r)
                ++samples[level_lut[line[xs[r]]]][c];
        }
    }
    sample_output=output;
    sample_orientation=orientation;
    sample_view=view;
    sample_tick=now;
}

void waveform_observe_frame(u32 route,u32 frame)
{
    if (route==0 || route==2) {
        enum waveform_view view=histogram_waveform_view();
        u32 output=route==0 ? Z72_LCD_OUTPUT : Z72_EVF_OUTPUT;
        if (view && z72_active_live_output()==output &&
            !__atomic_exchange_n(&sample_lock,1,__ATOMIC_ACQUIRE)) {
            u32 now=CALL(0x1062e59du,u32,void)();
            u32 orientation=view==WAVEFORM_PHOTO && output==Z72_LCD_OUTPUT ? histogram_lcd_orientation() : 0;
            if (now && (output!=sample_output || orientation!=sample_orientation || view!=sample_view ||
                        now-sample_tick>=SAMPLE_INTERVAL))
                sample_frame(frame,output,orientation,view,now);
            __atomic_store_n(&sample_lock,0,__ATOMIC_RELEASE);
        }
    }
}

int waveform_install(void)
{
    return z72_live_frame_install()==Z72_INLINE_READY && waveform_painter_install();
}

int waveform_copy(waveform_plot plot,u32 output,u32 orientation,enum waveform_view view)
{
    if (__atomic_exchange_n(&sample_lock,1,__ATOMIC_ACQUIRE)) return 0;
    u32 now=CALL(0x1062e59du,u32,void)();
    int fresh=sample_tick && sample_output==output && sample_orientation==orientation && sample_view==view &&
              now-sample_tick<=SAMPLE_MAX_AGE;
    if (fresh) CALL(0x10360f44u,void,void *,const void *,u32)(plot,samples,sizeof(samples));
    __atomic_store_n(&sample_lock,0,__ATOMIC_RELEASE);
    return fresh;
}
