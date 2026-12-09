/* SPDX-License-Identifier: MIT */
#include "subject_af_peer.h"

#define BIRD_CASCADE_TRIAL
#include "bird_cascade_live.h"

static int bird_fixed_parallel(const int16_t *src,int16_t *dst,unsigned width,unsigned height,
                               const struct bird_fixed_layer *layer,int relu)
{
    (void)src; (void)dst; (void)width; (void)height; (void)layer; (void)relu;
    return 0;
}

int z72_bird_af_infer(const unsigned char *frame,const struct z72_subject_af_roi *roi,
                      struct z72_subject_af_hit *hit)
{
    return bird_cascade_detect(frame,roi,0,0,hit);
}
