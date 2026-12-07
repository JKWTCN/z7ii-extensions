/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_CASCADE_LIVE_H
#define Z72_BIRD_CASCADE_LIVE_H

#include "bird_fixed_infer.h"
#include "bird_cascade_select.h"
#include "bird_fixed_parallel.h"

static int bird_fixed_detect(const unsigned char *frame,const struct z72_subject_af_roi *roi,
                             u32 epoch,struct z72_subject_af_hit *hit)
{
    struct bird_proposal body=bird_cascade_propose(frame,roi->left,roi->top,roi->right,roi->bottom);
    if (!body.step || body.score<BIRD_BODY_GATE || !z72_subject_af_current(epoch)) return 0;
    struct bird_local local=bird_cascade_locate(frame,&body,roi->left,roi->top,roi->right,roi->bottom);
    if (!z72_subject_af_current(epoch)) return 0;
    struct bird_direct_pick pick=local.head.score>=BIRD_HEAD_GATE ? local.head : local.small;
    if (!pick.side || (local.head.score<BIRD_HEAD_GATE && local.small.score<BIRD_SMALL_GATE)) return 0;
    u32 side=bird_fixed_clamp(pick.side,8,44);
    hit->x=z72_subject_af_fraction(pick.x,FACE_WIDTH);
    hit->y=z72_subject_af_fraction(pick.y,FACE_HEIGHT);
    hit->width=z72_subject_af_fraction(side,FACE_WIDTH);
    hit->height=z72_subject_af_fraction(side,FACE_HEIGHT);
    return 1;
}

#endif
