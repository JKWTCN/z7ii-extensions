/* SPDX-License-Identifier: MIT */
#include "ridge.h"
#include "pair_check.h"

_Static_assert(sizeof(struct ridge_grid) == 25 * 23 && RIDGE_CELLS == 49, "fit.py feature layout");
_Static_assert(sizeof(struct ridge_peak) == 3 * sizeof(int32_t), "replay.py eye layout");
_Static_assert(PAIR_WIDTH==29 && PAIR_HEIGHT==17, "fit_pairs.py grid layout");

int encode_pair(const uint8_t *frame, const int *xy, uint8_t out[PAIR_HEIGHT][PAIR_WIDTH])
{
    return pair_sample(frame, xy[0], xy[1], xy[2], xy[3], out);
}

/* Same feature extraction for the host fit and the two ARM builds. */
int encode(const uint8_t *frame, const int *box, struct ridge_grid *grids)
{
    uint8_t luma[RIDGE_GRID_H][RIDGE_GRID_W];
    if (!ridge_in_bounds(box[0], box[1], box[2], box[3])) return 0;
    for (int i = 0; i < 2; ++i)
        ridge_encode(frame, box[0], box[1], box[2], i ? -1 : 1, &grids[i], luma);
    return 1;
}

int locate_pair(const uint8_t *frame, const int *box, const int8_t table[RIDGE_CELLS][16],
                struct ridge_peak *out)
{
    const struct z72_subject_af_roi roi = {0, 0, 384, 256};
    static struct ridge_workspace work;
    return ridge_pair(frame, box[0], box[1], box[2], box[3], &roi, table, &work, out);
}

#ifdef REFERENCE
#include "people_twostage_infer.h"
enum { PATCH_SIDE=5, PATCH_BYTES=PATCH_SIDE*PATCH_SIDE };
#include "preprocess.h"

/* Single native face and no eyes. A negative result means the raw patch
 * guard would have stopped both runs before either eye estimator. */
int baseline(const uint8_t *frame, const int *b, struct eye_pair *out)
{
    struct face_hit box = {b[0], b[1], b[2], b[3], 0};
    uint8_t probe[PATCH_BYTES];
    if (!patch(frame, &box, probe)) return -1;
    unsigned gain = portrait_gain(portrait_scene_mean(frame));
    return people_twostage_eyes(portrait_input(frame, gain), &box, out);
}

#ifdef TEST_SEARCH
#include "face_search.h"

/* Cold full-frame comparison. Only the sequence test requests a warm state.
 * Both paths return the eye mask, or -1 for no usable box. */
int fullframe(const uint8_t *frame, int *b, struct eye_pair *eyes, const int8_t table[RIDGE_CELLS][16],
              int gate, int mode, const struct z72_subject_af_roi *roi, int *stats)
{
    static struct search_state state;
    struct face_hit box;
    uint8_t probe[PATCH_BYTES];
    unsigned mask = 0;
    if (mode) {
        if (mode == 1) state.life = 0;
        int found = search_face(&state, frame, roi, &box);
        stats[0] = found == SEARCH_TRACKED ? 1 : found == SEARCH_VERIFIED ? 2 : 0;
        stats[1] = SEARCH_BUDGET - state.remaining;
        stats[2] = !stats[0] && state.remaining < SEARCH_TREES;
        stats[3] = sizeof(state);
        if (!found || !patch(frame, &box, probe)) {
            state.life = 0;
            return -1;
        }
        static struct ridge_workspace work;
        struct ridge_peak pair[2];
        if (search_eyes(frame, &box, roi, table, gate, &work, pair)) {
            mask = 3;
            for (int i = 0; i < 2; ++i)
                eyes->p[i] = (struct eye_point){pair[i].x, pair[i].y, pair[i].score};
        }
    } else {
        unsigned gain = portrait_gain(portrait_scene_mean(frame));
        if (!people_twostage_detect(portrait_input(frame, gain), roi, &box, eyes, &mask) ||
            !patch(frame, &box, probe)) return -1;
    }
    b[0] = box.x; b[1] = box.y; b[2] = box.width; b[3] = box.height;
    return (int)mask;
}
#endif
#endif
