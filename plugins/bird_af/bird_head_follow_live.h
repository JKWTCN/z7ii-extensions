/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_HEAD_FOLLOW_LIVE_H
#define Z72_BIRD_HEAD_FOLLOW_LIVE_H

#include "bird_head_follow.h"

/* Both structures are accessed under result_lock. Inference only submits a seed. */
static struct {
    struct bird_head_patch patch;
    struct bird_hit hit;
    u32 epoch,tick;
    int valid;
} head_seed;
static struct {
    struct bird_head_patch patch;
    unsigned char anchor[HEAD_TRACK_POINTS];
    struct bird_hit hit;
    u32 epoch,seed_tick,good_tick,attempt_tick;
    int valid,failed,vx,vy;
} head_track;

static uint16_t head_coordinate(unsigned pixel,unsigned extent)
{
    return bird_div((pixel<<16)+extent-1u,extent);
}

static void bird_follow_hint(u32 epoch,u32 tick)
{
    if (__atomic_exchange_n(&result_lock,1,__ATOMIC_ACQUIRE)) return;
    if (head_track.valid && head_track.epoch==epoch && tick-head_track.good_tick<=HEAD_TRACK_GRACE) {
        bird_direct_x=head_track.patch.x;
        bird_direct_y=head_track.patch.y;
    } else if (!head_seed.valid || head_seed.epoch!=epoch) bird_direct_x=-1;
    STORE(result_lock,0);
}

static void bird_follow_offer(u32 epoch,u32 source,u32 completed,const struct bird_hit *hit)
{
    struct bird_head_patch patch;
    patch.x=(u32)hit->x*FACE_WIDTH>>16;
    patch.y=(u32)hit->y*FACE_HEIGHT>>16;
    patch.side=bird_head_limit((int)((u32)hit->width*FACE_WIDTH>>16),12,24);
    if (completed-source>MAX_SOURCE_MS) return;
    if (!bird_head_sample(snapshot,patch.x,patch.y,patch.side,patch.pixels)) return;
    if (__atomic_exchange_n(&result_lock,1,__ATOMIC_ACQUIRE)) return;
    if (epoch==LOAD(generation)) {
        head_seed.patch=patch;
        head_seed.hit=*hit;
        head_seed.epoch=epoch;
        head_seed.tick=completed;
        head_seed.valid=1;
    }
    STORE(result_lock,0);
}

static void bird_follow_update(u32 epoch,u32 tick,const unsigned char *image,const struct bird_roi *roi)
{
    struct bird_head_match match;
    if (head_track.valid && (head_track.epoch!=epoch || tick-head_track.good_tick>HEAD_TRACK_GRACE ||
                             !bird_roi_contains(roi,head_track.patch.x,head_track.patch.y)))
        head_track.valid=0;
    if (head_track.valid && tick-head_track.attempt_tick>=HEAD_TRACK_INTERVAL) {
        head_track.attempt_tick=tick;
        int matched=bird_head_track(image,&head_track.patch,head_track.anchor,head_track.vx,head_track.vy,
                                    HEAD_TRACK_RADIUS,&match);
        if (matched && !bird_roi_contains(roi,match.x,match.y)) {
            head_track.valid=0;
        } else if (matched) {
            head_track.vx=bird_head_limit(match.x-head_track.patch.x,-6,6);
            head_track.vy=bird_head_limit(match.y-head_track.patch.y,-6,6);
            bird_head_update(&head_track.patch,&match);
            head_track.good_tick=tick;
            head_track.failed=0;
        } else if (++head_track.failed>=2) head_track.valid=0;
    }
    if (head_seed.valid && head_seed.epoch==epoch) {
        u32 age=tick-head_seed.tick;
        /* A GUI callback that began before the worker finished must not consume the seed. */
        if (age<0x80000000u) {
            head_seed.valid=0;
            if (age<=HEAD_TRACK_GRACE &&
                bird_head_track(image,&head_seed.patch,0,0,0,HEAD_TRACK_LATE_RADIUS,&match) &&
                bird_roi_contains(roi,match.x,match.y) &&
                (!head_track.valid || (bird_head_abs(match.x-head_track.patch.x)<=12 &&
                                        bird_head_abs(match.y-head_track.patch.y)<=12))) {
                head_track.patch=head_seed.patch;
                head_track.patch.x=match.x;
                head_track.patch.y=match.y;
                for (unsigned i=0;i<HEAD_TRACK_POINTS;++i)
                    head_track.patch.pixels[i]=head_track.anchor[i]=match.pixels[i];
                head_track.hit=head_seed.hit;
                head_track.epoch=epoch;
                head_track.seed_tick=head_track.good_tick=head_track.attempt_tick=tick;
                head_track.valid=1;
                head_track.failed=head_track.vx=head_track.vy=0;
            }
        }
    } else head_seed.valid=0;
    if (head_track.valid && tick-head_track.seed_tick>HEAD_TRACK_EXPIRE)
        head_track.valid=0;
}

static int bird_follow_read(u32 epoch,u32 tick,const unsigned char *image,
                            const struct bird_roi *roi,struct bird_hit *hit)
{
    if (__atomic_exchange_n(&result_lock,1,__ATOMIC_ACQUIRE)) return 0;
    if (head_track.valid && head_track.epoch==epoch && tick-head_track.good_tick>=0x80000000u)
        tick=head_track.good_tick;
    if (image) bird_follow_update(epoch,tick,image,roi);
    int valid=head_track.valid && head_track.epoch==epoch &&
        tick-head_track.good_tick<=HEAD_TRACK_GRACE && tick-head_track.seed_tick<=HEAD_TRACK_EXPIRE &&
        bird_roi_contains(roi,head_track.patch.x,head_track.patch.y);
    if (valid) {
        *hit=head_track.hit;
        hit->x=head_coordinate(head_track.patch.x,FACE_WIDTH);
        hit->y=head_coordinate(head_track.patch.y,FACE_HEIGHT);
    }
    STORE(result_lock,0);
    return valid;
}

#endif
