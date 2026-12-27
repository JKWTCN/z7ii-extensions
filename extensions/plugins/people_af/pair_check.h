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

/* Compare normalized scores as fractions. Avoid division by a variable on
 * the worker. Reuse the score map storage after extracting the peaks. */
static inline int pair_select(const uint8_t *frame,struct ridge_workspace *work,int gate,
                              const int *scores,const struct ridge_peak candidates[][2],
                              int count,struct ridge_peak pair[2])
{
    int best=-1,best_num=0,best_den=1,visible=0;
    for (int k=0;k<count;++k) {
        if (scores[k]<gate/2) continue;
        const struct ridge_peak *p=candidates[k];
        uint8_t (*image)[PAIR_WIDTH]=work->aligned;
        if (!pair_sample(frame,p[0].x,p[0].y,p[1].x,p[1].y,image)) continue;
        int sum=0;
        for (int j=1;j<PAIR_HEIGHT-1;++j)
            for (int i=1;i<PAIR_WIDTH-1;++i) sum+=image[j][i];
        int mean=(sum+PAIR_CELLS/2)/PAIR_CELLS;
        int value=0,norm=0,cell=0;
        for (int j=1;j<PAIR_HEIGHT-1;++j)
            for (int i=1;i<PAIR_WIDTH-1;++i) {
                int raw=image[j][i]-mean;
                int x=(int)image[j][i+1]-image[j][i-1];
                int y=(int)image[j+1][i]-image[j-1][i];
                if (x<0) x=-x;
                if (y<0) y=-y;
                const int8_t *w=pair_weights[cell++];
                value+=raw*w[0]+x*w[1]+y*w[2];
                norm+=(raw<0 ? -raw : raw)+x+y;
            }
        /* |value| <= 1215*255*128. Scale both terms before applying gain. */
        if (norm<3*PAIR_CELLS) continue;
        int den=norm/64;
        int num=(scores[k]-gate*2/3)*den+(value/64)*PAIR_GAIN;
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
#endif
#endif
