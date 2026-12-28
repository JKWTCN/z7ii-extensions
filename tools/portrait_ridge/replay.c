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

/* v0.46.0 moved curve construction out of the full-frame correction
 * loop and lets the eye worker apply the same LUT during sampling. */
static const uint8_t *reference_input(const uint8_t *frame)
{
    unsigned gain = portrait_gain(portrait_scene_mean(frame));
#ifdef REFERENCE_CROP
    uint8_t curve[256];
    if (gain != 256) portrait_curve(curve, gain);
    return portrait_input(frame, gain == 256 ? 0 : curve);
#else
    return portrait_input(frame, gain);
#endif
}

/* Single native face and no eyes. A negative result means the raw patch
 * guard would have stopped both runs before either eye estimator. */
int baseline(const uint8_t *frame, const int *b, struct eye_pair *out)
{
    struct face_hit box = {b[0], b[1], b[2], b[3], 0};
    uint8_t probe[PATCH_BYTES];
    if (!patch(frame, &box, probe)) return -1;
#ifdef REFERENCE_CROP
    uint8_t crop[48*48];
    people_ts_crop_roi_48(reference_input(frame), b[0], b[1],
                          people_ts_box_to_side(b[2], b[3], 0), crop, 0);
    return people_ts_crop_eyes(crop, &box, out);
#else
    return people_twostage_eyes(reference_input(frame), &box, out);
#endif
}

#ifdef TEST_SEARCH
#include "face_search.h"

#if defined(Z72_PEOPLE_SEARCH) && defined(SEARCH_BOX_ORIGIN)
/* Replay a denser crop on a fixed face. Never feeds the tracker. */
int crop_eyes(const uint8_t *frame, const int *b, int borrowed, struct eye_pair *eyes,
              const int8_t table[RIDGE_CELLS][16], int gate)
{
    static struct ridge_workspace work;
    const struct z72_subject_af_roi roi = {0, 0, 384, 256};
    const struct face_hit box = {b[0], b[1], b[2], b[3], 0};
    struct ridge_peak pair[2];
    int mask = search_eyes(frame, &box, borrowed, &roi, table, gate, &work, pair);
    for (int i = 0; i < 2; ++i)
        if (mask & (1 << i))
            eyes->p[i] = (struct eye_point){pair[i].x, pair[i].y, pair[i].score};
    return mask;
}
#endif

/* 0 = complete neural. Odd modes restart, even modes continue the sequence.
 * 1/2 = cascade, 3/4 = fallback, 5/6 = fallback with original eye windows.
 * Return the emitted eye mask, or -1 for no usable box. */
int fullframe(const uint8_t *frame, int *b, struct eye_pair *eyes, const int8_t table[RIDGE_CELLS][16],
              int gate, int mode, const struct z72_subject_af_roi *roi, int *stats)
{
    static struct search_state state;
    struct face_hit box;
    uint8_t probe[PATCH_BYTES];
    unsigned mask = 0;
    if (mode) {
        if (mode & 1) {
            state.life = 0;
#ifdef SEARCH_EYE_MASK
            state.phase = 0;
#endif
        }
        int found = search_face(&state, frame, roi, &box);
        stats[0] = found == SEARCH_TRACKED ? 1 : found == SEARCH_VERIFIED ? 2 : 0;
        stats[1] = SEARCH_BUDGET - state.remaining;
        stats[2] = !stats[0] && state.remaining < SEARCH_TREES;
        stats[3] = sizeof(state);
        if (!found || !patch(frame, &box, probe)) {
            state.life = 0;
#ifdef Z72_PEOPLE_SEARCH
            if (mode < 3) return -1;
            stats[0] = 5; /* Tried the neural fallback but found no usable face. */
            if (!people_twostage_detect(reference_input(frame), roi, &box, 0, 0) ||
                !patch(frame, &box, probe)) return -1;
            search_seed(&state, frame, &box, 1);
            stats[0] = 3;
        } else if (state.borrowed) {
            stats[0] = 4;
#else
            return -1;
#endif
        }
        static struct ridge_workspace work;
        struct ridge_peak pair[2];
#ifdef SEARCH_BOX_ORIGIN
        mask = search_eyes(frame, &box, state.borrowed && mode < 5, roi, table, gate, &work, pair);
#else
        mask = search_eyes(frame, &box, roi, table, gate, &work, pair);
#endif
#ifndef SEARCH_EYE_MASK
        /* Older search headers returned a boolean for a complete pair. */
        if (mask) mask = 3;
#endif
        for (int i = 0; i < 2; ++i)
            if (mask & (1u << i))
                eyes->p[i] = (struct eye_point){pair[i].x, pair[i].y, pair[i].score};
    } else {
        if (!people_twostage_detect(reference_input(frame), roi, &box, eyes, &mask) ||
            !patch(frame, &box, probe)) return -1;
    }
    b[0] = box.x; b[1] = box.y; b[2] = box.width; b[3] = box.height;
    return (int)mask;
}
#endif
#endif
