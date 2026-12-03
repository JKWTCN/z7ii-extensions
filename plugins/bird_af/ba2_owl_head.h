/* SPDX-License-Identifier: MIT */
#ifndef Z72_BA2_OWL_HEAD_H
#define Z72_BA2_OWL_HEAD_H

#include "ba2_owl_head_weights.h"

enum { OWL_HEAD_GRID=4u, OWL_HEAD_SIDE=24u, OWL_HEAD_MAX_LUMA=64u };
static u32 owl_head_seen[FACE_HEIGHT/OWL_HEAD_GRID][FACE_WIDTH/(OWL_HEAD_GRID*32u)];
struct owl_head_hit { u32 x,y,accepted; int score; };

static int owl_head_score(const unsigned char *frame,u32 x,u32 y)
{
    _Alignas(4) int16_t features[CUB_EYE_PADDED_INPUTS];
    cub_eye_patch(frame,x,y,OWL_HEAD_SIDE,18u,features);
    cub_eye_patch(frame,x,y,OWL_HEAD_SIDE,36u,features+CUB_EYE_PIXELS);
    for (u32 i=CUB_EYE_INPUTS;i<CUB_EYE_PADDED_INPUTS;++i) features[i]=0;
    int score=OWL_HEAD_BIAS;
    for (u32 node=0;node<32u;node+=4u) {
        const int *bias=owl_head_hidden_bias+node;
        int sums[]={bias[0],bias[1],bias[2],bias[3]};
        bird_dot4(features,owl_head_weights[node/4u],CUB_EYE_PADDED_INPUTS/4u,sums);
        for (u32 lane=0;lane<4u;++lane)
            if (sums[lane]>0) score+=(sums[lane]>>5)*owl_head_outputs[node+lane];
    }
    return score;
}

static struct owl_head_hit owl_head_find(const unsigned char *frame,const struct bird_roi *roi,
                                        struct bird_crop crop,u32 count)
{
    struct owl_head_hit best={0,0,0,INT32_MIN};
    zero(owl_head_seen,sizeof(owl_head_seen));
    for (u32 i=0;i<count;++i) {
        u32 x,y,side=cub_heat_window(cub_heat_candidates[i].position,&x,&y,crop);
        if (!side || side>34u) continue;
        /* Score a small, fixed-size head patch once per 4-pixel grid point,
         * using the neighborhood of each BA2 proposal, including those the
         * full-frame heatmap excluded from its shortlist. */
        x=(x+OWL_HEAD_GRID/2u)&~(OWL_HEAD_GRID-1u);
        y=(y+OWL_HEAD_GRID/2u)&~(OWL_HEAD_GRID-1u);
        if (x<OWL_HEAD_SIDE/2u || x>FACE_WIDTH-OWL_HEAD_SIDE/2u ||
            y<OWL_HEAD_SIDE/2u || y>FACE_HEIGHT-OWL_HEAD_SIDE/2u || !bird_roi_contains(roi,x,y)) continue;
        u32 col=x/OWL_HEAD_GRID;
        u32 *mask=&owl_head_seen[y/OWL_HEAD_GRID][col/32u];
        u32 bit=1u<<(col&31u);
        if (*mask&bit) continue;
        *mask|=bit;
        int score=owl_head_score(frame,x,y);
        if (score>best.score) best=(struct owl_head_hit){x,y,0,score};
    }
    best.accepted=best.score>OWL_HEAD_THRESHOLD;
    return best;
}

#endif
