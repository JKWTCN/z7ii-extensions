/* SPDX-License-Identifier: MIT */
/* Red -> Green tests for Pet AF Two-Stage Inference:
 * - Item 3: Union strict-aliasing / lifetime UB in pet_ts_run() reading
 *   pet_ts_buf.s1.out AFTER pet_ts_eval_s2_roi() activates pet_ts_buf.s2.
 * - Item 6: Removal of 20.6% dead Stage-2 MACs (L13/L14 out_box, 156,672 MACs
 *   and 9,216 B BSS) while preserving 100% bit-exact Stage-2 eye output.
 */
/* z72-test: include=extensions/plugins/bird_af */
/* z72-test: include=extensions/plugins/pet_af */

#include "z72_test.h"
#include "subject_af_types.h"
#include "bird_twostage_conv.h"

/* Instrument bird_ts_conv_dw / bird_ts_conv_pw BEFORE including pet_twostage_infer.h
 * so we can:
 *  (a) count exact MACs executed during pet_ts_stage2_infer(), and
 *  (b) optionally poison pet_ts_buf.s1.out the instant Stage-2 writes into
 *      pet_ts_buf.s2 (valid C11 union lifetime clobber!). */
static uint64_t g_counted_macs = 0;
static int g_count_macs_enabled = 0;
static int g_poison_s1_on_s2_write = 0;
static int g_mock_s1_active = 0;
static int g_mock_s2_active = 0;
static void (*g_poison_cb)(void) = NULL;
static void (*g_mock_s1_cb)(void) = NULL;
static void (*g_mock_s2_cb)(int16_t *dst) = NULL;

static inline void test_wrap_conv_dw(const int16_t *src, int16_t *dst, unsigned w, unsigned h,
                                     const struct bird_ts_layer *layer)
{
    if (g_count_macs_enabled) {
        unsigned ow = w >> (layer->stride - 1u);
        unsigned oh = h >> (layer->stride - 1u);
        g_counted_macs += (uint64_t)ow * oh * layer->in * layer->kernel * layer->kernel;
    }
    if (g_mock_s1_active || g_mock_s2_active) return;
    bird_ts_conv_dw(src, dst, w, h, layer);
}

static inline void test_wrap_conv_pw(const int16_t *src, int16_t *dst, unsigned w, unsigned h,
                                     const struct bird_ts_layer *layer, int relu)
{
    if (g_count_macs_enabled) {
        g_counted_macs += (uint64_t)w * h * layer->in * layer->out;
    }
    if (g_mock_s1_active) {
        /* Last S1 layer is 48x32 -> 12ch (relu == 0). */
        if (w == 48u && h == 32u && layer->out == 12u && relu == 0 && g_mock_s1_cb) {
            g_mock_s1_cb();
        }
        return;
    }
    if (g_mock_s2_active) {
        if (g_poison_s1_on_s2_write && g_poison_cb) {
            g_poison_cb();
        }
        /* Last S2 eye layer is 24x24 -> 8ch (relu == 0). */
        if (w == 24u && h == 24u && layer->out == 8u && relu == 0 && g_mock_s2_cb) {
            g_mock_s2_cb(dst);
        }
        return;
    }
    bird_ts_conv_pw(src, dst, w, h, layer, relu);
}

static inline void test_wrap_conv_pw_tiled(const int16_t *src, int16_t *dst, unsigned w, unsigned h,
                                           const struct bird_ts_layer *layer, int relu)
{
    if (g_count_macs_enabled) {
        g_counted_macs += (uint64_t)w * h * layer->in * layer->out;
    }
    if (g_mock_s1_active || g_mock_s2_active) return;
    bird_ts_conv_pw_tiled(src, dst, w, h, layer, relu);
}

static inline void test_wrap_add_sat(int16_t *dst, const int16_t *src, unsigned n)
{
    if (g_mock_s1_active || g_mock_s2_active) return;
    bird_ts_add_sat(dst, src, n);
}

static inline void test_wrap_upadd_sat(int16_t *dst, const int16_t *src, unsigned w, unsigned h, unsigned c)
{
    if (g_mock_s1_active || g_mock_s2_active) return;
    bird_ts_upadd_sat(dst, src, w, h, c);
}

#define bird_ts_conv_dw       test_wrap_conv_dw
#define bird_ts_conv_pw       test_wrap_conv_pw
#define bird_ts_conv_pw_tiled test_wrap_conv_pw_tiled
#define bird_ts_add_sat       test_wrap_add_sat
#define bird_ts_upadd_sat     test_wrap_upadd_sat

#include "pet_twostage_infer.h"

#undef bird_ts_conv_dw
#undef bird_ts_conv_pw
#undef bird_ts_conv_pw_tiled
#undef bird_ts_add_sat
#undef bird_ts_upadd_sat

/* ---- Item 3: Union strict-aliasing / active-member clobber test ---- */

static int g_s2_call_index = 0;

static void poison_s1_out_on_s2_activation(void)
{
    /* Legal under C11 union lifetime rules: activating pet_ts_buf.s2 ends
     * the lifetime of pet_ts_buf.s1, leaving all bytes of s1.out indeterminate. */
    for (unsigned i = 0; i < PET_TS_P3_N * 12u; ++i) {
        pet_ts_buf.s1.out[i] = (int16_t)-32000;
    }
}

static void populate_mock_s1_top1_and_top2(void)
{
    for (unsigned i = 0; i < PET_TS_P3_N * 12u; ++i) {
        pet_ts_buf.s1.out[i] = (int16_t)-30000;
    }
    /* Top-1 candidate at cell (10, 16) -> cx ~= 84, cy ~= 132.
     * Passes s1_head_roi_q9 (-380) with score -200, but S2 will reject it. */
    int16_t *c1 = pet_ts_buf.s1.out + (16 * 48 + 10) * 12;
    c1[3] = 512;   /* log_w -> ~28 px */
    c1[4] = 512;   /* log_h -> ~28 px */
    c1[5] = -200;  /* head score: Top-1 */
    c1[6] = 0;     /* sigmoid(0) = 128 -> +4 px */
    c1[7] = 0;

    /* Top-2 candidate at cell (32, 16) -> cx ~= 260, cy ~= 132 (>48px from Top-1).
     * Passes s1_head_roi_q9 (-380) with score -250, and S2 will strongly confirm it. */
    int16_t *c2 = pet_ts_buf.s1.out + (16 * 48 + 32) * 12;
    c2[3] = 640;   /* log_w */
    c2[4] = 640;   /* log_h */
    c2[5] = -250;  /* head score: Top-2 */
    c2[6] = 0;
    c2[7] = 0;

    /* Switch mock to Stage-2 mode now that S1 output has been produced. */
    g_mock_s1_active = 0;
    g_mock_s2_active = 1;
}

static void populate_mock_s2_eye_map(int16_t *dst)
{
    if (dst != pet_ts_buf.s2.out_eye) return;
    ++g_s2_call_index;
    for (unsigned i = 0; i < PET_TS_S2_P1_N * 8u; ++i) {
        dst[i] = (int16_t)-2000;
    }
    if (g_s2_call_index == 1) {
        /* Top-1 S2: weak eyes -> joint_q9 = (140*(-200) + 116*(-800)) >> 8 = -471 < -140 */
        dst[(12 * 24 + 8) * 8 + 0] = -800;
        dst[(12 * 24 + 16) * 8 + 3] = -800;
    } else {
        /* Top-2 S2: strong eyes -> joint_q9 = (140*(-250) + 116*(+600)) >> 8 = +135 >= -140 */
        dst[(12 * 24 + 8) * 8 + 0] = 600;
        dst[(12 * 24 + 8) * 8 + 1] = 0;
        dst[(12 * 24 + 8) * 8 + 2] = 0;
        dst[(12 * 24 + 8) * 8 + 6] = 2000;
        dst[(12 * 24 + 16) * 8 + 3] = 600;
        dst[(12 * 24 + 16) * 8 + 4] = 0;
        dst[(12 * 24 + 16) * 8 + 5] = 0;
        dst[(12 * 24 + 16) * 8 + 7] = 2000;
    }
}

Z72_TEST(test_item3_top2_must_not_read_s1_after_s2_union_switch)
{
    static uint8_t dummy_frame[PET_TS_FRAME_W * PET_TS_FRAME_H];
    memset(dummy_frame, 128, sizeof(dummy_frame));
    memset(&pet_ts_eye_state, 0, sizeof(pet_ts_eye_state));

    g_count_macs_enabled = 0;
    g_s2_call_index = 0;
    g_mock_s1_active = 1;
    g_mock_s2_active = 0;
    g_poison_s1_on_s2_write = 1;
    g_poison_cb = poison_s1_out_on_s2_activation;
    g_mock_s1_cb = populate_mock_s1_top1_and_top2;
    g_mock_s2_cb = populate_mock_s2_eye_map;

    struct pet_ts_result res;
    int accepted = pet_ts_run(dummy_frame, NULL, &pet_ts_default_gates, &res);

    g_mock_s1_active = 0;
    g_mock_s2_active = 0;
    g_poison_s1_on_s2_write = 0;
    g_poison_cb = NULL;
    g_mock_s1_cb = NULL;
    g_mock_s2_cb = NULL;

    /* On UNFIXED code: S2 poisons s1.out -> Top-2 fallback reads poisoned -32000 -> accepted == 0 (FAIL).
     * On FIXED code: Top-2 was extracted BEFORE S2 activated -> accepted == 1 at Top-2 (260, 132) (PASS). */
    Z72_ASSERT_EQ(accepted, 1);
    Z72_ASSERT_EQ(g_s2_call_index, 2);
    Z72_ASSERT_EQ(res.s1_head_q9, -250);
    Z72_ASSERT_EQ(res.head_x, 260);
    Z72_ASSERT_EQ(res.head_y, 132);
    Z72_ASSERT_GE(res.joint_q9, pet_ts_default_gates.joint_gate_q9);
}

/* ---- Item 6: Dead Stage-2 out_box (L13/L14) MAC & BSS removal + bit-exactness ---- */

static uint32_t fnv1a_i16(const int16_t *data, size_t count)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < count; ++i) {
        uint16_t u = (uint16_t)data[i];
        h ^= (uint32_t)(u & 0xffu);
        h *= 16777619u;
        h ^= (uint32_t)(u >> 8);
        h *= 16777619u;
    }
    return h;
}

Z72_TEST(test_item6_stage2_dead_out_box_removed_and_bit_exact)
{
    uint8_t roi0[48 * 48], roi1[48 * 48];
    for (unsigned y = 0; y < 48; ++y) {
        for (unsigned x = 0; x < 48; ++x) {
            roi0[y * 48 + x] = (uint8_t)((x * 5u + y * 7u + ((x ^ y) * 3u)) & 0xffu);
            roi1[y * 48 + x] = (uint8_t)(255u - ((x * 11u + y * 13u) & 0xffu));
        }
    }

    g_mock_s1_active = 0;
    g_mock_s2_active = 0;
    g_poison_s1_on_s2_write = 0;
    g_counted_macs = 0;
    g_count_macs_enabled = 1;

    pet_ts_stage2_infer(roi0);
    uint64_t macs_one_run = g_counted_macs;
    uint32_t hash0 = fnv1a_i16(pet_ts_buf.s2.out_eye, PET_TS_S2_P1_N * 8u);

    g_count_macs_enabled = 0;
    pet_ts_stage2_infer(roi1);
    uint32_t hash1 = fnv1a_i16(pet_ts_buf.s2.out_eye, PET_TS_S2_P1_N * 8u);

    printf("  pet_s2: macs=%llu sizeof(s2)=%zu hash0=0x%08x hash1=0x%08x\n",
           (unsigned long long)macs_one_run, sizeof(pet_ts_buf.s2), hash0, hash1);

    /* Unfixed Stage-2 runs L13 (82,944 MACs) + L14 (73,728 MACs) = 156,672 dead MACs
     * (total 1,070,496 MACs) and allocates 9,216 B dead out_box (sizeof(s2) == 86,400 B).
     * Fixed Stage-2 executes 913,824 MACs (exact -156,672 MACs) and sizeof(s2) == 77,184 B. */
    Z72_ASSERT_EQ(macs_one_run, 913824ull);
    Z72_ASSERT_LE(sizeof(pet_ts_buf.s2), 77184u);
    Z72_ASSERT_EQ(sizeof(pet_ts_s2_layers) / sizeof(pet_ts_s2_layers[0]), 15u);

    /* Golden bit-exact hashes captured on unfixed main (6850b31). */
    Z72_ASSERT_EQ(hash0, 0x6357d726u);
    Z72_ASSERT_EQ(hash1, 0xcd1cee57u);
}

int main(void)
{
    Z72_RUN(test_item3_top2_must_not_read_s1_after_s2_union_switch);
    Z72_RUN(test_item6_stage2_dead_out_box_removed_and_bit_exact);
    return Z72_TEST_SUMMARY();
}
