/* SPDX-License-Identifier: MIT */
/* Exercise the real worker on one native face. Stub the clock and fail
 * immediately if it tries to run a full-frame detection on the peer. */
#include "subject_af.h"
#define z72_subject_af_tick() 0u
#define z72_subject_af_peer_infer(...) (__builtin_trap(), 0)
#include "people.c"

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
    portrait_refresh(&answer);
#ifdef Z72_PEOPLE_RIDGE
    if (answer.ridge != (answer.mask == 3 && !answer.raw_mask)) __builtin_trap();
#endif
    output[0] = answer.mask;
    output[1] = answer.raw_mask;
    output[2] = answer.valid;
    for (unsigned i = 0; i < 2; ++i) {
        output[3+2*i] = answer.eyes.p[i].x;
        output[4+2*i] = answer.eyes.p[i].y;
    }
}
