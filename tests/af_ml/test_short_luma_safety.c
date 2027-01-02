/* SPDX-License-Identifier: MIT */
/* Empirical verification of Item 8c:
 * Do the 5 Slave ML models read beyond roi.bottom (rows 216..255) in movie
 * SHORT_LUMA mode (Z72_MOVIE_AF_HEIGHT == 216), and does stale photo data in
 * rows 216..255 alter activations / scores inside roi = {0, 0, 384, 216}?
 */
/* z72-test: include=extensions/plugins/bird_af */
/* z72-test: include=extensions/plugins/pet_af */
/* z72-test: include=extensions/plugins/people_af */
/* z72-test: include=extensions/plugins/aircraft_af */
/* z72-test: include=extensions/plugins/vehicle_af */
/* z72-test: define=Z72_BIRD_S4=1 */

#include "z72_test.h"
#include "aircraft_model.h"
#include "vehicle_model.h"
#include "bird_twostage_infer.h"
#include "pet_twostage_infer.h"
#include "people_twostage_infer.h"

enum { MOVIE_H = 216, FULL_H = 256, FRAME_W = 384 };

static uint8_t frame_zero_tail[FRAME_W * FULL_H];
static uint8_t frame_stale_tail[FRAME_W * FULL_H];

static void build_test_frames(void)
{
    /* Deterministic rich texture in active movie rows 0..215 (identical in both). */
    for (unsigned y = 0; y < MOVIE_H; ++y) {
        for (unsigned x = 0; x < FRAME_W; ++x) {
            unsigned v = ((x * 37u + y * 53u) ^ ((x >> 2) * 19u + (y >> 2) * 29u)) & 0xffu;
            /* Add strong high-contrast structure near the bottom of active movie area (y=180..215). */
            if (y >= 176 && x >= 120 && x < 260) {
                v = ((x + y) & 4u) ? 235u : 20u;
            }
            frame_zero_tail[y * FRAME_W + x] = (uint8_t)v;
            frame_stale_tail[y * FRAME_W + x] = (uint8_t)v;
        }
    }
    /* Rows 216..255: zeroed tail vs stale non-zero photo pixels. */
    memset(frame_zero_tail + MOVIE_H * FRAME_W, 0, (FULL_H - MOVIE_H) * FRAME_W);
    for (unsigned y = MOVIE_H; y < FULL_H; ++y) {
        for (unsigned x = 0; x < FRAME_W; ++x) {
            unsigned v = (((x ^ y) & 8u) ? 250u : 15u);
            frame_stale_tail[y * FRAME_W + x] = (uint8_t)v;
        }
    }
}

Z72_TEST(test_short_luma_tail_affects_active_roi_models)
{
    build_test_frames();
    const struct z72_subject_af_roi movie_roi = {0u, 0u, FRAME_W, MOVIE_H};
    int affected_models = 0;

    /* 1. Aircraft model: compare scores & P3 output inside active rows 0..26 (y < 216). */
    struct aircraft_box a0 = aircraft_propose(frame_zero_tail, 0u, 0u, FRAME_W, MOVIE_H);
    static int16_t a_p3_zero[27 * 48 * 8];
    memcpy(a_p3_zero, aircraft_ws.main.s.out_p3, sizeof(a_p3_zero));
    struct aircraft_box a1 = aircraft_propose(frame_stale_tail, 0u, 0u, FRAME_W, MOVIE_H);
    int a_diff = (a0.score != a1.score || a0.x != a1.x || a0.y != a1.y ||
                  memcmp(a_p3_zero, aircraft_ws.main.s.out_p3, sizeof(a_p3_zero)) != 0);
    printf("  aircraft: box0=(sc=%d,%u,%u) box1=(sc=%d,%u,%u) active_roi_changed=%d\n",
           a0.score, a0.x, a0.y, a1.score, a1.x, a1.y, a_diff);
    if (a_diff) affected_models++;

    /* 2. Vehicle model: compare scores & P3 output inside active rows 0..26 (y < 216). */
    struct vehicle_box v0 = vehicle_propose(frame_zero_tail, 0u, 0u, FRAME_W, MOVIE_H);
    static int16_t v_p3_zero[27 * 48 * 8];
    memcpy(v_p3_zero, vehicle_ws.main.s.out_p3, sizeof(v_p3_zero));
    struct vehicle_box v1 = vehicle_propose(frame_stale_tail, 0u, 0u, FRAME_W, MOVIE_H);
    int v_diff = (v0.score != v1.score || v0.x != v1.x || v0.y != v1.y ||
                  memcmp(v_p3_zero, vehicle_ws.main.s.out_p3, sizeof(v_p3_zero)) != 0);
    printf("  vehicle:  box0=(sc=%d,%u,%u) box1=(sc=%d,%u,%u) active_roi_changed=%d\n",
           v0.score, v0.x, v0.y, v1.score, v1.x, v1.y, v_diff);
    if (v_diff) affected_models++;

    /* 3. Bird S1: compare Stage-1 output inside active rows 0..26 (y < 216). */
    bird_ts_stage1_infer(frame_zero_tail);
    static int16_t b_s1_zero[27 * 48 * 12];
    memcpy(b_s1_zero, bird_ts_buf.s1.out, sizeof(b_s1_zero));
    struct bird_ts_s1_dec bd0, bd1;
    bird_ts_decode_stage1(bird_ts_buf.s1.out, &movie_roi, &bd0);
    bird_ts_stage1_infer(frame_stale_tail);
    bird_ts_decode_stage1(bird_ts_buf.s1.out, &movie_roi, &bd1);
    int b_diff = (bd0.body_score != bd1.body_score || bd0.head_score != bd1.head_score ||
                  memcmp(b_s1_zero, bird_ts_buf.s1.out, sizeof(b_s1_zero)) != 0);
    printf("  bird_s1:  head0=%d head1=%d body0=%d body1=%d active_roi_changed=%d\n",
           bd0.head_score, bd1.head_score, bd0.body_score, bd1.body_score, b_diff);
    if (b_diff) affected_models++;

    /* 4. Pet S1: compare Stage-1 output inside active rows 0..26 (y < 216). */
    pet_ts_stage1_infer(frame_zero_tail);
    static int16_t p_s1_zero[27 * 48 * 12];
    memcpy(p_s1_zero, pet_ts_buf.s1.out, sizeof(p_s1_zero));
    pet_ts_stage1_infer(frame_stale_tail);
    int p_diff = (memcmp(p_s1_zero, pet_ts_buf.s1.out, sizeof(p_s1_zero)) != 0);
    printf("  pet_s1:   active_roi_changed=%d\n", p_diff);
    if (p_diff) affected_models++;

    /* 5. People S1: compare Stage-1 fine.map inside active rows 0..26 (y < 216). */
    struct face_hit pf0 = {0}, pf1 = {0};
    struct eye_pair pe0 = {0}, pe1 = {0};
    unsigned pm0 = 0, pm1 = 0;
    int pr0 = people_twostage_detect(frame_zero_tail, &movie_roi, &pf0, &pe0, &pm0);
    static int16_t ppl_zero[27 * 48 * 12];
    memcpy(ppl_zero, people_ts_ws.s1.scratch.fine.map, sizeof(ppl_zero));
    int pr1 = people_twostage_detect(frame_stale_tail, &movie_roi, &pf1, &pe1, &pm1);
    int ppl_diff = (pr0 != pr1 || memcmp(ppl_zero, people_ts_ws.s1.scratch.fine.map, sizeof(ppl_zero)) != 0);
    printf("  people:   ok0=%d ok1=%d active_roi_changed=%d\n", pr0, pr1, ppl_diff);
    if (ppl_diff) affected_models++;

    /* Prove all 5 models' active ROI [0..215] tensors depend on rows 216..255!
     * Therefore blindly truncating mailbox copy/clean/invalidate to 81 KiB
     * without preserving zeroed rows 216..255 would leak stale photo pixels
     * into movie AF detections (UNSAFE / NOT-SAFE-TO-TRUNCATE blindly). */
    Z72_ASSERT_EQ(affected_models, 5);
}

int main(void)
{
    Z72_RUN(test_short_luma_tail_affects_active_roi_models);
    return Z72_TEST_SUMMARY();
}
