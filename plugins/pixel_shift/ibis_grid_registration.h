/* SPDX-License-Identifier: MIT */
enum {
    PIXEL_CAL_KERNEL_ONE=4096, PIXEL_CAL_NEIGHBORHOOD=5,
    PIXEL_CAL_RAW_ROWS=18,
    PIXEL_CAL_ROW_SPACING=MERGE_HEIGHT/MERGE_PROBE_BANDS&~1u,
    PIXEL_CAL_DENSE_SPACING=MERGE_HEIGHT/(2*MERGE_PROBE_BANDS)&~1u,
    PIXEL_CAL_INPUT_BYTES=(PIXEL_CAL_RAW_ROWS*MERGE_ROW_BYTES+63u)&~63u
};
struct pixel_cal_probe { unsigned short values[PIXEL_CAL_NEIGHBORHOOD*PIXEL_CAL_NEIGHBORHOOD]; };
struct pixel_cal_kernel { short weight[PIXEL_CAL_NEIGHBORHOOD],gradient[PIXEL_CAL_NEIGHBORHOOD]; };

static struct pixel_cal_kernel pixel_cal_kernel(int shift)
{
    /* Five-point Lagrange coefficients at 0, 1/8, 1/4 and 3/8 of a
     * Bayer-plane sample. These are the nominal half-pixel grid shifts
     * halved for midpoint alignment and divided by the two-pixel spacing.
     * Derivatives are in RAW pixels. Values and derivatives are Q12. */
    static const struct pixel_cal_kernel positive[]={
        {{ 0,    0,4096,   0,   0},{171,-1365,    0,1365,-171}},
        {{39, -298,4018, 382, -45},{142,-1011, -636,1688,-183}},
        {{70, -504,3780, 840, -90},{101, -640,-1248,1963,-176}},
        {{89, -618,3398,1358,-131},{ 53, -269,-1812,2173,-145}}
    };
    const struct pixel_cal_kernel *source=&positive[merge_abs(shift)/(PIXEL_CAL_SHIFT_ONE/2)];
    struct pixel_cal_kernel kernel;
    for (unsigned i=0;i<PIXEL_CAL_NEIGHBORHOOD;++i) {
        unsigned index=shift<0 ? PIXEL_CAL_NEIGHBORHOOD-1-i : i;
        kernel.weight[i]=source->weight[index];
        kernel.gradient[i]=shift<0 ? -source->gradient[index] : source->gradient[index];
    }
    return kernel;
}

static int pixel_cal_interpolate(const short *weights,const int *samples)
{
    int sum=0;
    for (unsigned i=0;i<PIXEL_CAL_NEIGHBORHOOD;++i) sum+=weights[i]*samples[i];
    return (sum+PIXEL_CAL_KERNEL_ONE/2)>>12;
}

static struct merge_probe_point pixel_cal_sample(const struct pixel_cal_probe *probe,
                                                  const struct pixel_cal_kernel *x,
                                                  const struct pixel_cal_kernel *y)
{
    int rows[PIXEL_CAL_NEIGHBORHOOD],gradients[PIXEL_CAL_NEIGHBORHOOD];
    for (unsigned row=0;row<PIXEL_CAL_NEIGHBORHOOD;++row) {
        const unsigned short *line=probe->values+row*PIXEL_CAL_NEIGHBORHOOD;
        int samples[PIXEL_CAL_NEIGHBORHOOD];
        for (unsigned i=0;i<PIXEL_CAL_NEIGHBORHOOD;++i) samples[i]=line[i];
        rows[row]=pixel_cal_interpolate(x->weight,samples);
        gradients[row]=pixel_cal_interpolate(x->gradient,samples);
    }
    return (struct merge_probe_point){
        (short)pixel_cal_interpolate(y->weight,rows),
        (short)pixel_cal_interpolate(y->weight,gradients),
        (short)pixel_cal_interpolate(y->gradient,rows)
    };
}

static void pixel_cal_neighborhood(const unsigned short *center,struct pixel_cal_probe *probe,int light)
{
    enum { ROWS=PIXEL_CAL_NEIGHBORHOOD+4, STRIDE=2*MERGE_RAW_WIDTH };
    unsigned horizontal[ROWS][PIXEL_CAL_NEIGHBORHOOD];
    if (light) {
        /* Retain more texture where the stronger prefilter leaves too little gradient. */
        const unsigned short *first=center-3*STRIDE-6;
        for (unsigned y=0;y<PIXEL_CAL_NEIGHBORHOOD+2;++y) {
            const unsigned short *p=first+y*STRIDE;
            for (unsigned x=0;x<PIXEL_CAL_NEIGHBORHOOD;++x,p+=2)
                horizontal[y][x]=p[0]+2u*p[2]+p[4];
        }
        for (unsigned y=0;y<PIXEL_CAL_NEIGHBORHOOD;++y)
            for (unsigned x=0;x<PIXEL_CAL_NEIGHBORHOOD;++x)
                probe->values[y*PIXEL_CAL_NEIGHBORHOOD+x]=
                    (horizontal[y][x]+2u*horizontal[y+1][x]+horizontal[y+2][x]+8u)/16u;
        return;
    }
    /* Apply two binomial smoothing passes before interpolating the Bayer planes. */
    const unsigned short *first=center-4*STRIDE-8;
    for (unsigned y=0;y<ROWS;++y) {
        const unsigned short *p=first+y*STRIDE;
        for (unsigned x=0;x<PIXEL_CAL_NEIGHBORHOOD;++x,p+=2)
            horizontal[y][x]=p[0]+4u*p[2]+6u*p[4]+4u*p[6]+p[8];
    }
    for (unsigned y=0;y<PIXEL_CAL_NEIGHBORHOOD;++y)
        for (unsigned x=0;x<PIXEL_CAL_NEIGHBORHOOD;++x)
            probe->values[y*PIXEL_CAL_NEIGHBORHOOD+x]=
                (horizontal[y][x]+4u*horizontal[y+1][x]+6u*horizontal[y+2][x]+
                 4u*horizontal[y+3][x]+horizontal[y+4][x]+128u)/256u;
}

static void pixel_cal_probe_band(const unsigned short *raw,struct pixel_cal_probe *reference,
                                 struct merge_probe_fit *fit,const struct pixel_cal_kernel kernel[4],int light)
{
    for (unsigned phase=0;phase<2;++phase) {
        const unsigned short *p=raw+(8+phase)*MERGE_RAW_WIDTH+MERGE_LEFT+17-phase;
        for (unsigned tile=0;tile<MERGE_PROBE_TILES;++tile) {
            for (unsigned n=0;n<MERGE_PROBE_POINTS;++n,p+=32,++reference) {
                if (!fit) {
                    pixel_cal_neighborhood(p,reference,light);
                    continue;
                }
                /* Warp both frames to the same midpoint with the same filter,
                 * then fit only the residual around the requested grid point. */
                struct pixel_cal_probe current;
                pixel_cal_neighborhood(p,&current,light);
                struct merge_probe_point a=pixel_cal_sample(reference,&kernel[0],&kernel[1]);
                struct merge_probe_point b=pixel_cal_sample(&current,&kernel[2],&kernel[3]);
                int gx=(a.gx+b.gx)>>1,gy=(a.gy+b.gy)>>1,d=a.value-b.value;
                fit[tile].xx+=gx*gx;
                fit[tile].xy+=gx*gy;
                fit[tile].yy+=gy*gy;
                fit[tile].xd+=gx*d;
                fit[tile].yd+=gy*d;
                fit[tile].x+=gx;
                fit[tile].y+=gy;
                fit[tile].d+=d;
            }
        }
    }
}

static unsigned pixel_cal_probe_source(struct merge_source *source,unsigned char *input,unsigned short *raw,
                                       struct pixel_cal_probe *reference,struct merge_probe_fit *fit,
                                       struct merge_offset seed,unsigned rows,int dense)
{
    if (pixel_cal_stop_requested()) return MERGE_CANCELLED;
    _Static_assert(PIXEL_CAL_ROW_SPACING*(MERGE_PROBE_BANDS-1)+PIXEL_CAL_RAW_ROWS<=MERGE_HEIGHT &&
                   PIXEL_CAL_DENSE_SPACING*(2*MERGE_PROBE_BANDS-1)+PIXEL_CAL_RAW_ROWS<=MERGE_HEIGHT,
                   "Calibration rows fit in the active RAW area");
    _Static_assert(MERGE_PROBE_BANDS%PIXEL_CAL_FINE_ROWS==0 && PIXEL_CAL_FINE_ROWS%PIXEL_CAL_REGION_ROWS==0,
                   "Regions have equal sample counts");
    struct pixel_cal_kernel kernel[4]={
        pixel_cal_kernel(-seed.x),pixel_cal_kernel(-seed.y),
        pixel_cal_kernel(seed.x),pixel_cal_kernel(seed.y)
    };
    int light=rows==PIXEL_CAL_FINE_ROWS;
    unsigned spacing=dense ? PIXEL_CAL_DENSE_SPACING : PIXEL_CAL_ROW_SPACING;
    unsigned bands=MERGE_PROBE_BANDS<<dense;
    unsigned status=MERGE_FILE_ERROR;
    if (merge_open_source(source,MERGE_TOP,input)) {
        for (unsigned band=0;band<bands;++band) {
            if (pixel_cal_stop_requested()) {
                status=MERGE_CANCELLED;
                break;
            }
            unsigned row=MERGE_TOP+band*spacing;
            if (band && !nx_seek(source->file,source->strip+row*MERGE_ROW_BYTES)) {
                status=MERGE_FILE_ERROR;
                break;
            }
            status=merge_read_band(source,input,raw,row,PIXEL_CAL_RAW_ROWS);
            if (status) break;
            unsigned base_band=band>>dense;
            unsigned region_row=light ? base_band/(MERGE_PROBE_BANDS/PIXEL_CAL_FINE_ROWS) :
                                        base_band/(MERGE_PROBE_BANDS/PIXEL_CAL_REGION_ROWS);
            pixel_cal_probe_band(raw,reference,fit ? fit+region_row*MERGE_PROBE_TILES : 0,kernel,light);
            reference+=2*MERGE_PROBE_TILES*MERGE_PROBE_POINTS;
            if ((band&7u)==7) pixel_sleep(1);
        }
    }
    if (source->open && !nx_close(source->file) && !status) status=MERGE_FILE_ERROR;
    source->open=0;
    return status;
}
