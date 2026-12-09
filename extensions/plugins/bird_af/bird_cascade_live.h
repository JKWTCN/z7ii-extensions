/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_CASCADE_LIVE_H
#define Z72_BIRD_CASCADE_LIVE_H

#include "bird_fixed_infer.h"
#include "bird_cascade_select.h"

static int bird_cascade_detect(const unsigned char *frame,const struct z72_subject_af_roi *roi,
                              uint32_t epoch,int (*current)(uint32_t),struct z72_subject_af_hit *hit)
{
    struct bird_proposal body=bird_cascade_propose(frame,roi->left,roi->top,roi->right,roi->bottom);
    if (!bird_cascade_admit(&body) || (current && !current(epoch))) return 0;
    struct bird_local local=bird_cascade_locate(frame,&body,roi->left,roi->top,roi->right,roi->bottom);
    if (current && !current(epoch)) return 0;
    struct bird_direct_pick pick=bird_cascade_pick(&body,&local);
    if (!pick.side) return 0;
    unsigned side=bird_fixed_clamp(pick.side,8,44);
    hit->x=z72_subject_af_fraction(pick.x,Z72_SUBJECT_AF_WIDTH);
    hit->y=z72_subject_af_fraction(pick.y,Z72_SUBJECT_AF_HEIGHT);
    hit->width=z72_subject_af_fraction(side,Z72_SUBJECT_AF_WIDTH);
    hit->height=z72_subject_af_fraction(side,Z72_SUBJECT_AF_HEIGHT);
    return 1;
}

#endif
