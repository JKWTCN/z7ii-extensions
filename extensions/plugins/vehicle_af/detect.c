/* SPDX-License-Identifier: MIT */
#include "subject_af_types.h"
#ifndef Z72_SUBJECT_AF_SLAVE
#include "vehicle_af.h"
#endif

/* The trained model shares the bird cascade's full-frame Q9 layer layout. */
#define Z72_AF_FULL_FRAME
#include "../bird_af/bird_fixed_infer.h"
#include "vehicle_weights.h"

static int bird_fixed_parallel(const int16_t *src,int16_t *dst,unsigned w,unsigned h,
                               const struct bird_fixed_layer *layer,int relu)
{
    (void)src;
    (void)dst;
    (void)w;
    (void)h;
    (void)layer;
    (void)relu;
    return 0;
}

static unsigned offset(int q9)
{
    /* Q9 logits at the half-pixel boundaries of round(8*sigmoid(logit)). */
    static const int16_t limits[]={-1386,-750,-403,-128,129,404,751,1387};
    unsigned i=0;
    while (i<sizeof(limits)/sizeof(*limits) && q9>=limits[i]) ++i;
    return i;
}

int z72_vehicle_af_infer(const unsigned char *frame,const struct z72_subject_af_roi *roi,
                          struct z72_subject_af_hit *hit)
{
    bird_cascade_input(frame,0,0,1,BIRD_BODY_W,BIRD_BODY_H,8);
    bird_cascade_forward(BIRD_BODY_W,BIRD_BODY_H,vehicle_layers);
    int score=VEHICLE_SCORE_GATE_Q9-1;
    unsigned x=0,y=0,width=0,height=0;
    for (unsigned r=0;r<BIRD_BODY_H;++r) for (unsigned c=0;c<BIRD_BODY_W;++c) {
        const int16_t *p=bird_cascade_output+8*(r*BIRD_BODY_W+c);
        if (p[0]<=score) continue;
        unsigned cx=bird_fixed_clamp(8*c+offset(p[1]),1,BIRD_FRAME_W-2);
        unsigned cy=bird_fixed_clamp(8*r+offset(p[2]),1,BIRD_FRAME_H-2);
        if (!z72_subject_af_contains(roi,cx,cy)) continue;
        score=p[0];
        x=cx;
        y=cy;
        width=bird_fixed_clamp(bird_cascade_extent(p[3]),2,BIRD_FRAME_W-1);
        height=bird_fixed_clamp(bird_cascade_extent(p[4]),2,BIRD_FRAME_H-1);
    }
    if (!width) return 0;
    *hit=(struct z72_subject_af_hit){
        z72_subject_af_fraction(x,BIRD_FRAME_W),z72_subject_af_fraction(y,BIRD_FRAME_H),
        z72_subject_af_fraction(width,BIRD_FRAME_W),z72_subject_af_fraction(height,BIRD_FRAME_H)
    };
    return 1;
}

#ifndef Z72_SUBJECT_AF_SLAVE
static int vehicle_detect(const unsigned char *frame,const struct z72_subject_af_roi *roi,
                          z72_u32 epoch,struct z72_subject_af_hit *hit)
{
    return z72_vehicle_af_infer(frame,roi,hit) && z72_subject_af_current(epoch);
}

const struct z72_subject_af_detector vehicle_detector={
    .detect=vehicle_detect,.preview_candidates=1,
    .max_patch=32,.candidate_limit=44,.fresh_fallback=130,.peer_model=Z72_SUBJECT_AF_VEHICLE
};
#endif
