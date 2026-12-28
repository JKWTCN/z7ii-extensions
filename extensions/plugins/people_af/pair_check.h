/* SPDX-License-Identifier: MIT */
#ifndef Z72_PEOPLE_PAIR_CHECK_H
#define Z72_PEOPLE_PAIR_CHECK_H

#include "ridge.h"

/* Align both eyes to (6,8) and (22,8). The eye vector and its perpendicular
 * provide the two sampling directions in sixteenths of a luma pixel. */
static inline int pair_sample(const uint8_t *frame,int x0,int y0,int x1,int y1,
                              uint8_t out[PAIR_HEIGHT][PAIR_WIDTH])
{
    if ((unsigned)x0>=Z72_SUBJECT_AF_WIDTH || (unsigned)x1>=Z72_SUBJECT_AF_WIDTH ||
        (unsigned)y0>=Z72_SUBJECT_AF_HEIGHT || (unsigned)y1>=Z72_SUBJECT_AF_HEIGHT) return 0;
    int dx=x1-x0,dy=y1-y0;
    if (dx<5 || dx>96 || 2*(dy<0 ? -dy : dy)>dx) return 0;
    for (int j=-8;j<=8;++j) {
        int u=x0*16-6*dx-j*dy,v=y0*16-6*dy+j*dx;
        /* Both endpoints must leave room for the 2x2 interpolation. */
        if (u<0 || u+28*dx>=(Z72_SUBJECT_AF_WIDTH-1)*16 ||
            (unsigned)v>=(Z72_SUBJECT_AF_HEIGHT-1)*16 ||
            (unsigned)(v+28*dy)>=(Z72_SUBJECT_AF_HEIGHT-1)*16) return 0;
        for (int i=0;i<PAIR_WIDTH;++i,u+=dx,v+=dy) {
            const uint8_t *p=frame+(v>>4)*Z72_SUBJECT_AF_WIDTH+(u>>4);
            int x=u&15,y=v&15;
            int a=p[0]*(16-x)+p[1]*x;
            int b=p[Z72_SUBJECT_AF_WIDTH]*(16-x)+p[Z72_SUBJECT_AF_WIDTH+1]*x;
            out[j+8][i]=(uint8_t)((a*(16-y)+b*y+128)>>8);
        }
    }
    return 1;
}

#ifdef Z72_PEOPLE_PAIR
#include <pair_weights.h>
enum { PAIR_CELLS=(PAIR_HEIGHT-2)*(PAIR_WIDTH-2) };
_Static_assert(sizeof(pair_weights)==3*PAIR_CELLS, "Expected a three-channel ridge table");
_Static_assert(PAIR_GAIN>0 && PAIR_GAIN<=1024, "Invalid pair score scaling");

/* A highlight, eyebrow or occluder edge can look like a strong eye peak
 * while the lid itself has no detail. Check 4x4 tiles around each peak.
 * Use relative contrast so the same test works on shaded faces. */
static int pair_visible(const uint8_t image[PAIR_HEIGHT][PAIR_WIDTH])
{
    /* Judge each side against its own range. A bright cheek on the
     * opposite side must not set the threshold for an eye in shade. */
    for (int left=0;left<=17;left+=17) {
        int low=255,high=0,minimum=255;
        for (int y=2;y<14;y+=4)
            for (int x=left;x<left+12;x+=4) {
                int lo=255,hi=0;
                for (int j=0;j<4;++j)
                    for (int i=0;i<4;++i) {
                        int v=image[y+j][x+i];
                        if (v<lo) lo=v;
                        if (v>hi) hi=v;
                    }
                if (lo<low) low=lo;
                if (hi>high) high=hi;
                if (hi-lo<minimum) minimum=hi-lo;
            }
        if (high-low<10 || 40*minimum<high-low) return 0;
    }
    return 1;
}

/* On a retry, look for two dark lid lines between lighter skin above
 * and below. Compare equal 5x3 areas in the roll-aligned patch, using
 * each side's own contrast range. A flat strip across the nose can be
 * the edge of an occluder, even when both outer peaks look plausible. */
static int pair_context(const uint8_t image[PAIR_HEIGHT][PAIR_WIDTH])
{
    int eyes=0,ranges=0,widest=0;
    for (int cx=6;cx<=22;cx+=16) {
        int lo=255,hi=0,cheek_lo=255,cheek_hi=0,eye=0,above=0,below=0;
        for (int j=0;j<PAIR_HEIGHT;++j)
            for (int i=cx-5;i<=cx+5;++i) {
                int v=image[j][i];
                if (v<lo) lo=v;
                if (v>hi) hi=v;
                if (j>=12 && i>=cx-2 && i<=cx+2) {
                    if (v<cheek_lo) cheek_lo=v;
                    if (v>cheek_hi) cheek_hi=v;
                }
            }
        int span=hi-lo;
        /* An eyebrow over a covered eye can have the same dark line. */
        if (span<20 || 40*(cheek_hi-cheek_lo)<span) return 0;
        for (int j=7;j<=9;++j)
            for (int i=cx-2;i<=cx+2;++i) {
                eye+=image[j][i];
                above+=image[j-4][i];
                below+=image[j+4][i];
            }
        /* At least 15% on each flank and 20% on average. */
        int scale=15*(span+1);
        if (100*(above-eye)<15*scale || 100*(below-eye)<15*scale ||
            100*(above+below-2*eye)<40*scale) return 0;
        eyes+=eye;
        ranges+=span;
        if (span>widest) widest=span;
    }
    int lo=255,hi=0,bridge=0;
    for (int j=6;j<=10;++j)
        for (int i=12;i<=16;++i) {
            int v=image[j][i];
            if (v<lo) lo=v;
            if (v>hi) hi=v;
            if (j>=7 && j<=9) bridge+=v;
        }
    return 100*(hi-lo)>=6*widest && 4*(2*bridge-eyes)>=15*ranges;
}

/* The verifier and optional displacement fit share the same features and
 * L1 normalization. Each dot product is bounded by 1215*255*128. */
static inline int pair_features(const uint8_t image[PAIR_HEIGHT][PAIR_WIDTH],
                                int *norm,int *steps)
{
    int sum=0;
    for (int j=1;j<PAIR_HEIGHT-1;++j)
        for (int i=1;i<PAIR_WIDTH-1;++i) sum+=image[j][i];
    int mean=(sum+PAIR_CELLS/2)/PAIR_CELLS;
    int value=0,n=0,cell=0;
    for (int j=1;j<PAIR_HEIGHT-1;++j)
        for (int i=1;i<PAIR_WIDTH-1;++i,++cell) {
            int raw=image[j][i]-mean;
            int x=(int)image[j][i+1]-image[j][i-1];
            int y=(int)image[j+1][i]-image[j-1][i];
            if (x<0) x=-x;
            if (y<0) y=-y;
            const int8_t *w=pair_weights[cell];
            value+=raw*w[0]+x*w[1]+y*w[2];
            n+=(raw<0 ? -raw : raw)+x+y;
#ifdef PAIR_STEP_Q16
            if (steps) {
                const int8_t (*s)[4]=pair_steps+3*cell;
                for (int k=0;k<4;++k)
                    steps[k]+=raw*s[0][k]+x*s[1][k]+y*s[2][k];
            }
#else
            (void)steps;
#endif
        }
    *norm=n;
    return value;
}

#ifdef PAIR_STEP_Q16
_Static_assert(sizeof(pair_steps)==3*PAIR_CELLS*4, "Expected four displacement outputs");
_Static_assert(PAIR_STEP_Q16>0 && PAIR_STEP_Q16<=65536, "Invalid displacement scale");

/* Move at most one pixel per axis, and only beyond a full pixel of
 * predicted error. Compare Q16 numerators to avoid variable division. */
static inline int pair_direction(int64_t raw,int norm)
{
    int64_t score=raw*PAIR_STEP_Q16,threshold=(int64_t)norm*65536;
    return score>threshold ? 1 : score< -threshold ? -1 : 0;
}

static inline int pair_improves(int before,int n0,int after,int n1)
{
    return n1>=3*PAIR_CELLS && (int64_t)after*PAIR_GAIN>=(int64_t)1000*n1 &&
        ((int64_t)after*n0-(int64_t)before*n1)*PAIR_GAIN>(int64_t)150*n0*n1;
}
#endif

/* Compare normalized scores as fractions. Avoid division by a variable on
 * the worker. Reuse the score map storage after extracting the peaks.
 * Only the final retry supplies a nonzero face width. */
static int pair_rank(const uint8_t *frame,struct ridge_workspace *work,int gate,
                     const int *scores,const struct ridge_peak candidates[][2],
                     int count,struct ridge_peak pair[2],int retry_width)
{
    int best=-1,best_num=0,best_den=1,visible=0;
    for (int k=0;k<count;++k) {
        if (scores[k]<gate/2) continue;
        const struct ridge_peak *p=candidates[k];
        uint8_t (*image)[PAIR_WIDTH]=work->aligned;
        if (!pair_sample(frame,p[0].x,p[0].y,p[1].x,p[1].y,image)) continue;
        int norm,value=pair_features(image,&norm,0);
        /* |value| <= 1215*255*128. Scale both terms before applying gain. */
        if (norm<3*PAIR_CELLS) continue;
        int den=norm/64;
        int evidence=(value/64)*PAIR_GAIN;
        int num=(scores[k]-gate*2/3)*den+evidence;
        if (retry_width) {
            /* Require both strong aligned evidence and a large combined
             * margin. Tiny faces need the full gate on the patch alone. */
            int margin=gate*5/8;
            if (evidence<(retry_width<32 ? gate : margin)*den ||
                num<margin*den || !pair_context(image)) continue;
        }
        if (num>=0 && (best<0 || (int64_t)num*best_den>(int64_t)best_num*den)) {
            best=k;
            best_num=num;
            best_den=den;
            visible=pair_visible(image);
        }
    }
    if (best<0 || !visible) return 0;
    for (int k=0;k<2;++k) pair[k]=candidates[best][k];
    return 1;
}

static inline int pair_select(const uint8_t *frame,struct ridge_workspace *work,int gate,
                              const int *scores,const struct ridge_peak candidates[][2],
                              int count,struct ridge_peak pair[2])
{
    return pair_rank(frame,work,gate,scores,candidates,count,pair,0);
}
#endif
#endif
