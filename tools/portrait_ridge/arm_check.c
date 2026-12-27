/* SPDX-License-Identifier: MIT */
/* Exercise the real worker on one native face. Stub the clock and fail
 * immediately if it tries to run a full-frame detection on the peer. */
#include "subject_af.h"
#include "subject_af_peer.h"
#ifdef Z72_PEOPLE_SEARCH
static unsigned now;
#define z72_subject_af_tick() now
/* The on-camera SDK calls the firmware copy routine. Model that copy locally. */
void __aeabi_memcpy4(void *dst, const void *src, unsigned n)
{
    for (unsigned i=0; i<n; ++i) ((unsigned char *)dst)[i]=((const unsigned char *)src)[i];
}
#else
#define z72_subject_af_tick() 0u
#endif
#define z72_subject_af_peer_infer(...) (__builtin_trap(), 0)
#define z72_subject_af_peer_infer_with_data(...) (__builtin_trap(), 0)
/* Force the local route. The isolated modes must skip this call. */
#ifdef Z72_PEOPLE_SEARCH
#define z72_people_eye_try(...) (__builtin_trap(), Z72_EYE_CANCELLED)
#else
#define z72_people_eye_try(...) Z72_EYE_LOCAL
#endif
#include "people.c"

u32 people_af_enabled_epoch(void) { return search.snapshot.epoch; }
unsigned char pixels[FACE_IMAGE_WIDTH*FACE_IMAGE_HEIGHT];

struct people_result answer;
void probe(const int *args, int *output)
{
    struct people_sample *sample = &answer.sample;
    sample->box = (struct face_hit){args[0], args[1], args[2], args[3], 0};
    sample->roi = (struct z72_subject_af_roi){args[4], args[5], args[6], args[7]};
    sample->is_face = 1;
    sample->known_x = args[8];
    sample->known_y = args[9];
    sample->epoch = args[10];
#ifdef Z72_PEOPLE_SEARCH
    sample->tick = now = args[11];
    sample->focus = args[12];
    sample->area = args[13];
    sample->is_face = 0;
    sample->want_eyes = args[14];
    unsigned tracks = search_tracks, verified = search_verified;
#endif
    search.snapshot.epoch=sample->epoch;
    search.snapshot.tick=sample->tick;
#ifdef TEST_PAIR_COST
    /* Isolate eye work on a supplied box. In this fixture use mode 4
     * for cascade boxes and mode 5 only for borrowed head boxes. */
    answer.valid=1;
    ridge_eyes(&answer,pixels,(sample->epoch & 7)==5);
#else
    portrait_refresh(&answer,pixels);
#endif
#ifdef Z72_PEOPLE_RIDGE
    if (answer.ridge_mask && (answer.raw_mask || !answer.valid)) __builtin_trap();
    output[0] = answer.ridge_mask ? answer.ridge_mask : answer.raw_mask;
#else
    output[0] = answer.raw_mask;
#endif
    output[1] = answer.raw_mask;
    output[2] = answer.valid;
    for (unsigned i = 0; i < 2; ++i) {
        output[3+2*i] = answer.eyes.p[i].x;
        output[4+2*i] = answer.eyes.p[i].y;
    }
#ifdef Z72_PEOPLE_SEARCH
    if (head_runs || localization.runs || answer.raw_mask) __builtin_trap();
    output[7]=sample->box.x; output[8]=sample->box.y;
    output[9]=sample->box.width; output[10]=sample->box.height;
    output[11]=tracks!=search_tracks ? 1 : verified!=search_verified ? 2 : 0;
#endif
}
