/* SPDX-License-Identifier: MIT */
enum {
    PIXEL_SHIFT_ONE=16,
    PIXEL_PROBE_BANDS=64, PIXEL_PROBE_TILES=8, PIXEL_PROBE_POINTS=32,
    PIXEL_PROBE_SAMPLES=PIXEL_PROBE_POINTS*PIXEL_PROBE_BANDS*2
};

struct pixel_offset { int x,y; };
struct pixel_alignment {
    int x,y;                      /* Integer source coordinates relative to the output band. */
    int fx,fy;                    /* Remaining source offset in sixteenths of a RAW pixel. */
    unsigned subx,suby;           /* Output phase on the doubled grid. */
};

static struct pixel_alignment pixel_nominal(unsigned frame,unsigned scale)
{
    static const unsigned char x[]={0,1,1,0}, y[]={0,0,1,1};
    unsigned phase=scale==2 ? (frame>>2)&3u : 0;
    /* In the RAW, the image moves left for a positive X command and down
     * for a positive Y command. A half-Y step uses the next source row
     * to land on the positive half-row of the output grid. */
    return (struct pixel_alignment){-(int)x[frame&3u],(int)(y[frame&3u]+y[phase]),
                                    0,0,x[phase],y[phase]};
}

static struct pixel_offset pixel_nominal_offset(const struct pixel_alignment *plan)
{
    return (struct pixel_offset){plan->x*PIXEL_SHIFT_ONE-(int)plan->subx*8,
                                 plan->y*PIXEL_SHIFT_ONE-(int)plan->suby*8};
}

static unsigned pixel_abs(int value)
{
    return (unsigned)(value<0 ? -value : value);
}

static int pixel_near(struct pixel_offset a,struct pixel_offset b,unsigned limit)
{
    return pixel_abs(a.x-b.x)<=limit && pixel_abs(a.y-b.y)<=limit;
}

/* The probe compares the same green phase in every RAW. Gradients and
 * differences are in linear sensor values, before white balance. */
struct pixel_probe_point { short value,gx,gy; };

struct pixel_probe_fit {
    long long xx,xy,yy,xd,yd;
    int x,y,d;
};

static int pixel_fit_shift(long long numerator,long long denominator,unsigned units_per_pixel)
{
    /* Round to the requested pixel units without a runtime divider. */
    unsigned value=0;
    long long target=(numerator<0 ? -numerator : numerator)*units_per_pixel+denominator/2;
    for (unsigned bit=2*units_per_pixel;bit;bit>>=1)
        if (denominator*(value|bit)<=target) value|=bit;
    return numerator<0 ? -(int)value : (int)value;
}

static int pixel_fit_tile_scaled(const struct pixel_probe_fit *fit,struct pixel_offset *offset,
                                 unsigned units_per_pixel)
{
    /* Center the terms so small exposure differences do not look like motion. */
    long long xx=fit->xx-(long long)fit->x*fit->x/PIXEL_PROBE_SAMPLES;
    long long xy=fit->xy-(long long)fit->x*fit->y/PIXEL_PROBE_SAMPLES;
    long long yy=fit->yy-(long long)fit->y*fit->y/PIXEL_PROBE_SAMPLES;
    long long xd=fit->xd-(long long)fit->x*fit->d/PIXEL_PROBE_SAMPLES;
    long long yd=fit->yd-(long long)fit->y*fit->d/PIXEL_PROBE_SAMPLES;
    if (xx<PIXEL_PROBE_SAMPLES*16 || yy<PIXEL_PROBE_SAMPLES*16) return 0;
    /* Bound the products in the two-variable solve. */
    while ((xx|yy|(xd<0 ? -xd : xd)|(yd<0 ? -yd : yd))>=1LL<<23) {
        xx>>=1; xy>>=1; yy>>=1; xd>>=1; yd>>=1;
    }
    long long det=xx*yy-xy*xy;
    if (!xx || !yy || det<=xx*yy/4) return 0;
    *offset=(struct pixel_offset){pixel_fit_shift(yy*xd-xy*yd,det,units_per_pixel),
                                  pixel_fit_shift(xx*yd-xy*xd,det,units_per_pixel)};
    return 1;
}
