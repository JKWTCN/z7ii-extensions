// SPDX-License-Identifier: MIT
// Single-frame scalar reference. No peer task, temporal history or camera I/O.
#include <stdio.h>
#define Z72_BIRD_S4
#include "subject_af_types.h"
enum { Z72_BIRD_HEAD=1, Z72_BIRD_BODY, Z72_BIRD_SMALL, Z72_BIRD_BODY_FOLLOW };
#include "bird_joint_live.h"
#define BIRD_EYE_WEIGHTS "bird_fine_eye_weights.h"
#include "bird_eye_infer.h"

static int bird_fixed_parallel(const int16_t *s, int16_t *d, unsigned w, unsigned h,
                               const struct bird_fixed_layer *l, int r)
{
    (void)s; (void)d; (void)w; (void)h; (void)l; (void)r;
    return 0; // Run the existing serial convolution.
}

int main(int argc, char **argv)
{
    static unsigned char frame[384 * 256];
    struct z72_subject_af_roi roi = {0, 0, 384, 256};
    struct z72_subject_af_hit hit = {0};
    FILE *fp = argc == 2 ? fopen(argv[1], "rb") : NULL;
    if (!fp || fread(frame, 1, sizeof frame, fp) != sizeof frame || fgetc(fp) != EOF)
        return 1;
    fclose(fp);
    int kind = bird_joint_detect(frame, &roi, 0, 0, &hit);
    if (!kind || kind == Z72_BIRD_BODY_FOLLOW) {
        puts("null");
        return 0;
    }
    int x = hit.x * 384 >> 16, y = hit.y * 256 >> 16, side = hit.width * 384 >> 16;
    if (kind == Z72_BIRD_HEAD && side > 8) {
        int eye[3], limit = side * BIRD_EYE_MAX_MOVE_PERCENT / 100;
        bird_eye_locate(frame, x, y, side, eye);
        if (eye[2] >= BIRD_EYE_GATE && z72_subject_af_contains(&roi, eye[0], eye[1]) &&
            eye[0] >= x-limit && eye[0] <= x+limit && eye[1] >= y-limit && eye[1] <= y+limit) {
            hit.x = z72_subject_af_fraction(eye[0], 384);
            hit.y = z72_subject_af_fraction(eye[1], 256);
        }
    }
    printf("[%.17g,%.17g]\n", hit.x / 65536.0, hit.y / 65536.0);
    return 0;
}
