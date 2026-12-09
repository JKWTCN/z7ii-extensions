/* SPDX-License-Identifier: MIT */
#include "subject_af_types.h"
#ifndef Z72_SUBJECT_AF_SLAVE
#include "aircraft_af.h"
#endif
#define Z72_AF_FULL_FRAME
#include "../bird_af/bird_fixed_infer.h"
#include "aircraft_weights.h"
#include "aircraft_model.h"

static int bird_fixed_parallel(const int16_t *src,int16_t *dst,unsigned w,unsigned h,
                               const struct bird_fixed_layer *layer,int relu)
{
    (void)src; (void)dst; (void)w; (void)h; (void)layer; (void)relu;
    return 0;
}

int z72_aircraft_af_infer(const unsigned char *frame,const struct z72_subject_af_roi *roi,
                          struct z72_subject_af_hit *hit)
{
    bird_cascade_input(frame,0,0,1,BIRD_BODY_W,BIRD_BODY_H,8);
    struct aircraft_box pick=aircraft_propose(roi->left,roi->top,roi->right,roi->bottom);
    if (pick.score<AIRCRAFT_GATE_Q9 || pick.width<2 || pick.height<2) return 0;
    *hit=(struct z72_subject_af_hit){
        z72_subject_af_fraction(pick.x,BIRD_FRAME_W),z72_subject_af_fraction(pick.y,BIRD_FRAME_H),
        z72_subject_af_fraction(bird_fixed_clamp(pick.width,2,BIRD_FRAME_W-1),BIRD_FRAME_W),
        z72_subject_af_fraction(bird_fixed_clamp(pick.height,2,BIRD_FRAME_H-1),BIRD_FRAME_H)
    };
    return 1;
}

#ifndef Z72_SUBJECT_AF_SLAVE
static int detect(const unsigned char *frame,const struct z72_subject_af_roi *roi,
                  z72_u32 epoch,struct z72_subject_af_hit *hit)
{
    return z72_aircraft_af_infer(frame,roi,hit) && z72_subject_af_current(epoch);
}

const struct z72_subject_af_detector aircraft_detector={
    .detect=detect,.preview_candidates=1,.max_patch=48,.candidate_limit=44,.fresh_fallback=125,
    .peer_model=Z72_SUBJECT_AF_AIRCRAFT
};
#endif
