/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_DIRECT_LIVE_H
#define Z72_BIRD_DIRECT_LIVE_H

#include "bird_fixed_infer.h"
#include "bird_direct_select.h"
#include "bird_fixed_parallel.h"

static unsigned bird_direct_view,bird_direct_misses;
static int bird_direct_x=-1,bird_direct_y;

static void bird_direct_reset(void)
{
    bird_direct_view=bird_direct_misses=0;
    bird_direct_x=-1;
}

static void bird_direct_origin(const struct z72_subject_af_roi *roi,unsigned *left,unsigned *top)
{
    static const unsigned positions[][2]={
        {96,64},{0,0},{192,128},{0,128},{192,0},
        {96,0},{0,64},{192,64},{96,128}
    };
    if (bird_direct_x>=0 ||
        (roi->right-roi->left<=BIRD_TILE_W && roi->bottom-roi->top<=BIRD_TILE_H)) {
        int x=bird_direct_x>=0 ? bird_direct_x : (int)(roi->left+roi->right)/2;
        int y=bird_direct_x>=0 ? bird_direct_y : (int)(roi->top+roi->bottom)/2;
        *left=bird_fixed_clamp(x-BIRD_TILE_W/2,0,384-BIRD_TILE_W)&~7u;
        *top=bird_fixed_clamp(y-BIRD_TILE_H/2,0,256-BIRD_TILE_H)&~7u;
        return;
    }
    for (unsigned tries=0;tries<sizeof(positions)/sizeof(*positions);++tries) {
        *left=positions[bird_direct_view][0];
        *top=positions[bird_direct_view][1];
        if (++bird_direct_view==sizeof(positions)/sizeof(*positions)) bird_direct_view=0;
        if (*left<roi->right && *top<roi->bottom && *left+BIRD_TILE_W>roi->left && *top+BIRD_TILE_H>roi->top)
            return;
    }
}

static int bird_fixed_detect(const unsigned char *frame,const struct z72_subject_af_roi *roi,
                             u32 epoch,struct z72_subject_af_hit *hit)
{
    unsigned left=0,top=0;
    if (bird_direct_x>=0 && !z72_subject_af_contains(roi,bird_direct_x,bird_direct_y)) bird_direct_reset();
    bird_direct_origin(roi,&left,&top);
    bird_direct_infer(frame,left,top,BIRD_TILE_W/4,BIRD_TILE_H/4);
    struct bird_direct_pick pick=bird_direct_select(roi->left,roi->top,roi->right,roi->bottom,
                                                   left,top,BIRD_TILE_W/4,BIRD_TILE_H/4);
    if (!z72_subject_af_current(epoch)) return -1;
    if (!pick.side || pick.score<BIRD_DIRECT_GATE) {
        if (++bird_direct_misses>=2) bird_direct_x=-1;
        return 0;
    }
    bird_direct_misses=0;
    bird_direct_x=pick.x;
    bird_direct_y=pick.y;
    u32 side=bird_fixed_clamp(pick.side,8,44);
    hit->x=z72_subject_af_fraction(pick.x,FACE_WIDTH);
    hit->y=z72_subject_af_fraction(pick.y,FACE_HEIGHT);
    hit->width=z72_subject_af_fraction(side,FACE_WIDTH);
    hit->height=z72_subject_af_fraction(side,FACE_HEIGHT);
    return 1;
}

#endif
