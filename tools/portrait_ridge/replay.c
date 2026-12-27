/* SPDX-License-Identifier: MIT */
#include "ridge.h"

_Static_assert(sizeof(struct ridge_grid) == 25 * 23 && RIDGE_CELLS == 49, "fit.py feature layout");
_Static_assert(sizeof(struct ridge_peak) == 3 * sizeof(int32_t), "replay.py eye layout");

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
#endif
