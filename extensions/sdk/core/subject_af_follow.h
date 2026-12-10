/* SPDX-License-Identifier: MIT */
#ifndef Z72_SUBJECT_AF_FOLLOW_H
#define Z72_SUBJECT_AF_FOLLOW_H

#include "subject_af_match.h"

/* Both structures are accessed under result_lock. Inference only submits a seed. */
static struct {
    struct subject_patch patch;
    struct z72_subject_af_hit hit;
    u32 epoch,tick;
    int valid;
} follow_seed;
static struct {
    struct subject_patch patch;
    unsigned char anchor[SUBJECT_TRACK_POINTS];
    struct z72_subject_af_hit hit;
    u32 epoch,seed_tick,good_tick,attempt_tick;
    int valid,failed,vx,vy;
} follow_track;

static struct {
    struct z72_subject_af_hit hit;
    u32 epoch,tick;
} recent;

static void subject_follow_hint(const struct z72_subject_af_detector *detector,u32 epoch,u32 tick)
{
    if (__atomic_exchange_n(&result_lock,1,__ATOMIC_ACQUIRE)) return;
    if (follow_track.valid && follow_track.epoch==epoch && tick-follow_track.good_tick<=SUBJECT_TRACK_GRACE)
        detector->hint(follow_track.patch.x,follow_track.patch.y);
    else if (!follow_seed.valid || follow_seed.epoch!=epoch) detector->hint(-1,0);
    STORE(result_lock,0);
}

static void subject_follow_offer(const struct z72_subject_af_detector *detector,u32 epoch,u32 source,
                                 u32 completed,const unsigned char *pixels,const struct z72_subject_af_hit *hit,
                                 int retry)
{
    if (completed-source>MAX_SOURCE_MS) return;
    struct subject_patch patch;
    patch.x=(u32)hit->x*FACE_WIDTH>>16;
    patch.y=(u32)hit->y*FACE_HEIGHT>>16;
    patch.side=subject_patch_limit((int)((u32)hit->width*FACE_WIDTH>>16),12,detector->max_patch);
    int sampled=subject_patch_sample(pixels,patch.x,patch.y,patch.side,patch.pixels);
    if (!sampled && !detector->fresh_fallback) return;
    /* The stock AF callback may be confirming a track as the reply arrives.
     * The worker can yield briefly without holding up that callback. */
    for (unsigned waits=0;__atomic_exchange_n(&result_lock,1,__ATOMIC_ACQUIRE);++waits) {
        if (!retry || waits==3u || z72_subject_af_tick()-completed>=4u) return;
        if (!z72_subject_af_current(epoch)) return;
        NATIVE(0x103dc539u,void,u32)(1u);
    }
    if (epoch==LOAD(generation)) {
        if (detector->fresh_fallback) {
            recent.hit=*hit;
            recent.epoch=epoch;
            recent.tick=source;
        }
        if (sampled) {
            follow_seed.patch=patch;
            follow_seed.hit=*hit;
            follow_seed.epoch=epoch;
            follow_seed.tick=completed;
            follow_seed.valid=1;
        }
    }
    STORE(result_lock,0);
}

static void subject_follow_update(u32 epoch,u32 tick,const unsigned char *image,const struct z72_subject_af_roi *roi)
{
    struct subject_patch_match match;
    if (follow_track.valid && (follow_track.epoch!=epoch || tick-follow_track.good_tick>SUBJECT_TRACK_GRACE ||
                             !z72_subject_af_contains(roi,follow_track.patch.x,follow_track.patch.y)))
        follow_track.valid=0;
    if (follow_track.valid && tick-follow_track.attempt_tick>=SUBJECT_TRACK_INTERVAL) {
        follow_track.attempt_tick=tick;
        int matched=subject_patch_track(image,&follow_track.patch,follow_track.anchor,follow_track.vx,follow_track.vy,
                                    SUBJECT_TRACK_RADIUS,&match);
        if (matched && !z72_subject_af_contains(roi,match.x,match.y)) {
            follow_track.valid=0;
        } else if (matched) {
            follow_track.vx=subject_patch_limit(match.x-follow_track.patch.x,-6,6);
            follow_track.vy=subject_patch_limit(match.y-follow_track.patch.y,-6,6);
            subject_patch_update(&follow_track.patch,&match);
            follow_track.good_tick=tick;
            follow_track.failed=0;
        } else if (++follow_track.failed>=2) follow_track.valid=0;
    }
    if (follow_seed.valid && follow_seed.epoch==epoch) {
        u32 age=tick-follow_seed.tick;
        /* A GUI callback that began before the worker finished must not consume the seed. */
        if (age<0x80000000u) {
            follow_seed.valid=0;
            if (age<=SUBJECT_TRACK_GRACE &&
                subject_patch_track(image,&follow_seed.patch,0,0,0,SUBJECT_TRACK_LATE_RADIUS,&match) &&
                z72_subject_af_contains(roi,match.x,match.y) &&
                (!follow_track.valid || (subject_patch_abs(match.x-follow_track.patch.x)<=12 &&
                                        subject_patch_abs(match.y-follow_track.patch.y)<=12))) {
                follow_track.patch=follow_seed.patch;
                follow_track.patch.x=match.x;
                follow_track.patch.y=match.y;
                for (unsigned i=0;i<SUBJECT_TRACK_POINTS;++i)
                    follow_track.patch.pixels[i]=follow_track.anchor[i]=match.pixels[i];
                follow_track.hit=follow_seed.hit;
                follow_track.epoch=epoch;
                follow_track.seed_tick=follow_track.good_tick=follow_track.attempt_tick=tick;
                follow_track.valid=1;
                follow_track.failed=follow_track.vx=follow_track.vy=0;
            }
        }
    } else follow_seed.valid=0;
    if (follow_track.valid && tick-follow_track.seed_tick>SUBJECT_TRACK_EXPIRE)
        follow_track.valid=0;
}

static int subject_follow_read(const struct z72_subject_af_detector *detector,u32 epoch,u32 tick,const unsigned char *image,
                               const struct z72_subject_af_roi *roi,struct z72_subject_af_hit *hit)
{
    if (__atomic_exchange_n(&result_lock,1,__ATOMIC_ACQUIRE)) return 0;
    if (epoch!=LOAD(generation)) {
        STORE(result_lock,0);
        return 0;
    }
    if (follow_track.valid && follow_track.epoch==epoch && tick-follow_track.good_tick>=0x80000000u)
        tick=follow_track.good_tick;
    if (image) subject_follow_update(epoch,tick,image,roi);
    int valid=follow_track.valid && follow_track.epoch==epoch &&
        tick-follow_track.good_tick<=SUBJECT_TRACK_GRACE && tick-follow_track.seed_tick<=SUBJECT_TRACK_EXPIRE &&
        z72_subject_af_contains(roi,follow_track.patch.x,follow_track.patch.y);
    if (valid) {
        *hit=follow_track.hit;
        hit->x=z72_subject_af_fraction(follow_track.patch.x,FACE_WIDTH);
        hit->y=z72_subject_af_fraction(follow_track.patch.y,FACE_HEIGHT);
    } else if (detector->fresh_fallback && recent.epoch==epoch && tick-recent.tick<=detector->fresh_fallback &&
        z72_subject_af_contains(roi,(u32)recent.hit.x*FACE_WIDTH>>16,(u32)recent.hit.y*FACE_HEIGHT>>16)) {
        *hit=recent.hit;
        valid=1;
    }
    STORE(result_lock,0);
    return valid;
}

#endif
