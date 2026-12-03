/* SPDX-License-Identifier: MIT */
#ifndef Z72_BA2_CUB_EYE_H
#define Z72_BA2_CUB_EYE_H

#include "bird_result.h"
#include "bird_dot4.h"
#include "ba2_cub_eye_weights.h"

enum { CUB_EYE_GRID=9u, CUB_EYE_PIXELS=CUB_EYE_GRID*CUB_EYE_GRID, CUB_EYE_FIRST_SCALE=18u };
static const unsigned char cub_eye_sizes[]={52,48,44,40,34,28,24,20};
_Static_assert(CUB_EYE_INPUTS==2u*CUB_EYE_PIXELS && CUB_EYE_HIDDEN%4u==0u, "Invalid eye model shape");

static void cub_eye_patch(const unsigned char *frame,u32 x,u32 y,u32 side,u32 extent,
                          int16_t *features)
{
    signed char offset[CUB_EYE_GRID];
    for (u32 i=0;i<CUB_EYE_GRID;++i) {
        int step=((int)(2u*i+1u)-(int)CUB_EYE_GRID)*(int)side;
        offset[i]=step<0 ? -(int)bird_div(-step+extent-1u,extent) : (int)bird_div(step,extent);
    }
    unsigned char patch[CUB_EYE_PIXELS];
    u32 sum=0;
    for (u32 j=0;j<CUB_EYE_GRID;++j) {
        const unsigned char *line=frame+((int)y+offset[j])*PITCH+x;
        for (u32 i=0;i<CUB_EYE_GRID;++i) {
            u32 value=line[offset[i]];
            patch[j*CUB_EYE_GRID+i]=value;
            sum+=value;
        }
    }
    int mean=(int)(sum/CUB_EYE_PIXELS);
    u32 deviation=0;
    for (u32 i=0;i<CUB_EYE_PIXELS;++i) {
        int delta=(int)patch[i]-mean;
        deviation+=delta<0 ? -delta : delta;
    }
    u32 divisor=deviation/CUB_EYE_PIXELS+10u;
    for (u32 i=0;i<CUB_EYE_PIXELS;++i) {
        int value=32*((int)patch[i]-mean);
        int normalized=value<0 ? -(int)bird_div(-value+divisor-1u,divisor) : (int)bird_div(value,divisor);
        features[i]=normalized<-64 ? -64 : (normalized>63 ? 63 : normalized);
    }
}

static int cub_eye_score(const unsigned char *frame,u32 x,u32 y,u32 side,int mirror)
{
    _Alignas(4) int16_t features[CUB_EYE_PADDED_INPUTS];
    cub_eye_patch(frame,x,y,side,18u,features);
    cub_eye_patch(frame,x,y,side,36u,features+CUB_EYE_PIXELS);
    if (mirror) {
        for (u32 row=0;row<2u*CUB_EYE_GRID;++row) {
            int16_t *line=features+row*CUB_EYE_GRID;
            for (u32 col=0;col<CUB_EYE_GRID/2u;++col) {
                u32 opposite=CUB_EYE_GRID-1u-col;
                int16_t value=line[opposite];
                line[opposite]=line[col];
                line[col]=value;
            }
        }
    }
    for (u32 i=CUB_EYE_INPUTS;i<CUB_EYE_PADDED_INPUTS;++i) features[i]=0;
    int score=CUB_EYE_OUTPUT_BIAS;
    for (u32 node=0;node<CUB_EYE_HIDDEN;node+=4u) {
        const bird_short *weights=cub_eye_input_weights[node/4u];
        const int *bias=cub_eye_input_bias+node;
        int sums[]={bias[0],bias[1],bias[2],bias[3]};
        bird_dot4(features,weights,CUB_EYE_PADDED_INPUTS/4u,sums);
        for (u32 lane=0;lane<4u;++lane) {
            /* ReLU and 1/32 restore the hidden activation's Q8 scale. */
            if (sums[lane]>0) score+=(sums[lane]>>5)*cub_eye_output_weights[node+lane];
        }
    }
    return score;
}

static int cub_eye_better(int score,u32 position,int previous,u32 previous_position)
{
    return score>previous || (score==previous && position<previous_position);
}

#endif
