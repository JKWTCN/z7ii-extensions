/* SPDX-License-Identifier: MIT */
#ifndef Z72_PEOPLE_TWOSTAGE_INFER_H
#define Z72_PEOPLE_TWOSTAGE_INFER_H

#include <stdint.h>
#include "subject_af_types.h"
#include "../bird_af/bird_twostage_conv.h"
#include "people_twostage_stage1_weights.h"
#include "people_twostage_stage2_weights.h"

enum {
    FACE_IMAGE_WIDTH = 384,
    FACE_IMAGE_HEIGHT = 256,
    PEOPLE_TS_TAG = 0x32504550u,

    PEOPLE_TS_HP3_OFF = 7,
    PEOPLE_TS_HP4_OFF = 41,
    PEOPLE_TS_FP3_OFF = -89,
    PEOPLE_TS_FP4_OFF = -54,
    PEOPLE_TS_HEAD_PREF_FLOOR = -612,
    PEOPLE_TS_S1_PRE_GATE = -545,
    PEOPLE_TS_JOINT_W1 = 128,
    PEOPLE_TS_JOINT_W2 = 128,
    PEOPLE_TS_JOINT_GATE = -391,
    PEOPLE_TS_S2_OBJ_FLOOR = -1200,
    PEOPLE_TS_VIS_GATE = 640,
    PEOPLE_TS_EYE_SC_GATE = -500
};

struct face_hit {
    unsigned x, y, width, height;
    int score;
};

struct eye_point {
    int x, y, score;
};

struct eye_pair {
    struct eye_point p[2];
};

static inline int face_clamp(int value, int low, int high)
{
    return value < low ? low : (value > high ? high : value);
}

static inline int people_ts_abs(int value)
{
    return value < 0 ? -value : value;
}

static const uint8_t people_ts_sig_q7_lut[129] = {
    2, 2, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 5, 5, 5, 6,
    6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 12, 12, 13, 14, 14,
    15, 16, 17, 18, 19, 20, 21, 22, 23, 25, 26, 27, 29, 30, 31, 33,
    34, 36, 38, 39, 41, 43, 45, 46, 48, 50, 52, 54, 56, 58, 60, 62,
    64, 66, 68, 70, 72, 74, 76, 78, 80, 82, 83, 85, 87, 89, 90, 92,
    94, 95, 97, 98, 99, 101, 102, 103, 105, 106, 107, 108, 109, 110, 111, 112,
    113, 114, 114, 115, 116, 116, 117, 118, 118, 119, 119, 120, 120, 121, 121, 122,
    122, 122, 123, 123, 123, 124, 124, 124, 124, 124, 125, 125, 125, 125, 125, 126,
    126,
};

static const uint16_t people_ts_ext_p3_lut[193] = {
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 6, 6, 6, 6, 6,
    7, 7, 7, 7, 8, 8, 8, 8, 9, 9, 9, 9, 10, 10, 10, 11,
    11, 11, 12, 12, 12, 13, 13, 14, 14, 14, 15, 15, 16, 16, 17, 17,
    18, 19, 19, 20, 20, 21, 22, 22, 23, 24, 25, 25, 26, 27, 28, 29,
    30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 41, 42, 43, 45, 46, 47,
    49, 50, 52, 54, 55, 57, 59, 61, 63, 65, 67, 69, 71, 73, 76, 78,
    81, 83, 86, 89, 91, 94, 97, 100, 104, 107, 110, 114, 117, 121, 125, 129,
    133, 137, 142, 146, 151, 155, 160, 166, 171, 176, 182, 188, 194, 200, 206, 213,
    219, 226, 233, 241, 248, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256,
    256,
};

static const uint16_t people_ts_ext_p4_lut[193] = {
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 6, 6, 6, 6, 6,
    6, 7, 7, 7, 7, 8, 8, 8, 8, 9, 9, 9, 9, 10, 10, 10,
    11, 11, 11, 12, 12, 13, 13, 13, 14, 14, 15, 15, 16, 16, 17, 17,
    18, 18, 19, 19, 20, 21, 21, 22, 23, 23, 24, 25, 26, 27, 27, 28,
    29, 30, 31, 32, 33, 34, 35, 36, 37, 39, 40, 41, 42, 44, 45, 47,
    48, 50, 51, 53, 54, 56, 58, 60, 62, 64, 66, 68, 70, 72, 74, 77,
    79, 82, 84, 87, 90, 93, 95, 98, 102, 105, 108, 112, 115, 119, 123, 126,
    130, 135, 139, 143, 148, 153, 157, 162, 168, 173, 178, 184, 190, 196, 202, 209,
    215, 222, 229, 236, 244, 252, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256,
    256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256,
    256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256, 256,
    256,
};

static const uint16_t people_ts_s2_ext_q4_lut[193] = {
    64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
    64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64, 64,
    64, 64, 64, 64, 64, 64, 64, 65, 67, 69, 71, 73, 76, 78, 80, 83,
    86, 88, 91, 94, 97, 100, 103, 107, 110, 114, 117, 121, 125, 129, 133, 137,
    141, 146, 150, 155, 160, 165, 170, 176, 181, 187, 193, 199, 206, 212, 219, 226,
    233, 240, 248, 256, 264, 272, 281, 290, 299, 309, 318, 328, 339, 350, 361, 372,
    384, 396, 409, 422, 435, 449, 463, 478, 493, 509, 525, 542, 559, 576, 595, 614,
    633, 653, 674, 695, 717, 740, 764, 768, 768, 768, 768, 768, 768, 768, 768, 768,
    768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768,
    768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768,
    768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768,
    768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768, 768,
    768,
};

static inline int people_ts_sig_q7(int v_q9)
{
    int idx = (v_q9 + 2048 + 16) >> 5;
    if (idx < 0) idx = 0;
    else if (idx > 128) idx = 128;
    return (int)people_ts_sig_q7_lut[idx];
}

static inline int people_ts_ext_lut(int v_q9, const uint16_t *lut)
{
    int idx = (v_q9 + 1536 + 8) >> 4;
    if (idx < 0) idx = 0;
    else if (idx > 192) idx = 192;
    return (int)lut[idx];
}

static inline int people_ts_roi_q4_to_px(int val_q4, int side)
{
    return (int)(((int32_t)val_q4 * (int32_t)side * 2731 + (1 << 20)) >> 21);
}

/* Exact rounded (32 * num / den) for |num| <= den without hardware/libgcc division. */
static inline int people_ts_lin3x3_shift_q4(int num, int den)
{
    if (den <= 0 || num == 0) return 0;
    int neg = num < 0;
    uint32_t a = (uint32_t)(neg ? -num : num);
    uint32_t d = (uint32_t)den;
    uint32_t rem = (a << 5u) + (d >> 1u);
    uint32_t q = 0u;
    for (int bit = 5; bit >= 0; --bit) {
        uint32_t sh = d << (unsigned)bit;
        if (rem >= sh) {
            rem -= sh;
            q |= (1u << (unsigned)bit);
        }
    }
    return neg ? -(int)q : (int)q;
}

/* 50/50 wide-offset and 3x3 linear margin-512 sub-pixel eye center on 24x24x8 eye map. */
static void people_ts_decode_eye_q4(const int16_t *eye_map, unsigned idx,
                                    unsigned hm_ch, unsigned dx_ch, unsigned dy_ch,
                                    int pk, int *out_x_q4, int *out_y_q4)
{
    const int16_t *ep = eye_map + idx * 8u;
    int cx = (int)(idx % 24u);
    int cy = (int)(idx / 24u);
    int off_x = face_clamp(cx * 32 + ((people_ts_sig_q7((int)ep[dx_ch]) >> 1) - 16), 0, 768);
    int off_y = face_clamp(cy * 32 + ((people_ts_sig_q7((int)ep[dy_ch]) >> 1) - 16), 0, 768);

    int thr = pk - 512;
    int ws = 0, wx = 0, wy = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        int yy = cy + dy;
        if (yy < 0 || yy >= 24) continue;
        const int16_t *row = eye_map + (unsigned)yy * 24u * 8u;
        for (int dx = -1; dx <= 1; ++dx) {
            int xx = cx + dx;
            if (xx < 0 || xx >= 24) continue;
            int w = (int)row[(unsigned)xx * 8u + hm_ch] - thr;
            if (w > 0) {
                ws += w;
                wx += w * dx;
                wy += w * dy;
            }
        }
    }
    int lx = face_clamp(cx * 32 + 16 + people_ts_lin3x3_shift_q4(wx, ws), 0, 768);
    int ly = face_clamp(cy * 32 + 16 + people_ts_lin3x3_shift_q4(wy, ws), 0, 768);
    *out_x_q4 = (off_x + lx + 1) >> 1;
    *out_y_q4 = (off_y + ly + 1) >> 1;
}

struct people_ts_s4_ring {
    int16_t a[3][96 * 16];
    int16_t b[3][96 * 16];
    int16_t p3_row[48 * 16];
};

/* Shared mutually exclusive workspace for Stage 1 (174.0 KiB) and Stage 2 (66.4 KiB).
 * 64-byte aligned so dual-core splits (ring[2], row_feat[2], p3/map halves) share zero cache lines. */
static _Alignas(64) union {
    struct {
        union {
            struct {
                struct people_ts_s4_ring ring[2];
                unsigned char lower_pixels[136 * 384];
            } stream;
            struct {
                int16_t p4[16 * 24 * 36];
                int16_t t0[16 * 24 * 36];
                union {
                    int16_t p4_ctx[16 * 24 * 36];
                    struct {
                        int16_t p5[8 * 12 * 48];
                        int16_t t1[8 * 12 * 64];
                        int16_t t2[4 * 6 * 96];
                    } deep;
                } aux;
            } net;
            struct {
                int16_t row_feat[2][48 * 28];
                int16_t map[32 * 48 * 12];
            } fine;
        } scratch;
        int16_t p3[32 * 48 * 28];
    } s1;
    struct {
        int16_t p1[24 * 24 * 16];
        int16_t p2[12 * 12 * 24];
        int16_t p3[6 * 6 * 48];
        int16_t t0[24 * 24 * 16];
        int16_t t1[24 * 24 * 16];
        unsigned char roi[48 * 48];
    } s2;
} people_ts_ws;

struct people_ts_cand {
    int score;
    int cx, cy, w, h;
};

/* Single-row S4-SAD8 feature extraction fused with 8->16 stem PW (96x16 Q9). */
static void people_ts_s4_sad8_stem_row(const unsigned char *r0, int16_t *out_row)
{
    const struct bird_ts_layer *layer = &people_ts_s1_layers[0];
    const int16_t *w_base = layer->weights;
    const int32_t *b_base = layer->bias;
    unsigned shift = layer->weight_shift;
    int round = 1 << (shift - 1u);
    const unsigned char *r1 = r0 + 384u;
    const unsigned char *r2 = r1 + 384u;
    const unsigned char *r3 = r2 + 384u;

    for (unsigned sx = 0; sx < 96u; ++sx) {
        unsigned x = sx * 4u;
        int16_t *out = out_row + sx * 16u;
#if defined(__arm__)
        bird_word w0 = *(const bird_word *)(r0 + x);
        bird_word w1 = *(const bird_word *)(r1 + x);
        bird_word w2 = *(const bird_word *)(r2 + x);
        bird_word w3 = *(const bird_word *)(r3 + x);

        uint32_t o0, e1, o1, q01, o2, e3, o3, q23;
        bird_word v01, v23, v45, v67;
        uint32_t c_two = 0x00020002u;
        uint32_t c_off = 0x02000200u;
        __asm__("uxtb16 %0, %4\n\tuxtb16 %1, %4, ror #8\n\tuadd16 %0, %0, %1\n\t"
                "uxtb16 %2, %5\n\tuxtb16 %3, %5, ror #8\n\tuadd16 %2, %2, %3\n\t"
                "uadd16 %0, %0, %2\n\tuadd16 %0, %0, %6\n\tbic %0, %0, #0x00030003\n\tssub16 %0, %0, %7"
                : "=&r"(q01), "=&r"(o0), "=&r"(e1), "=&r"(o1)
                : "r"(w0), "r"(w1), "r"(c_two), "r"(c_off) : "cc");
        v01 = (bird_word)q01;
        __asm__("uxtb16 %0, %4\n\tuxtb16 %1, %4, ror #8\n\tuadd16 %0, %0, %1\n\t"
                "uxtb16 %2, %5\n\tuxtb16 %3, %5, ror #8\n\tuadd16 %2, %2, %3\n\t"
                "uadd16 %0, %0, %2\n\tuadd16 %0, %0, %6\n\tbic %0, %0, #0x00030003\n\tssub16 %0, %0, %7"
                : "=&r"(q23), "=&r"(o2), "=&r"(e3), "=&r"(o3)
                : "r"(w2), "r"(w3), "r"(c_two), "r"(c_off) : "cc");
        v23 = (bird_word)q23;

        uint32_t s0w = (w0 >> 8u) | (w0 & 0xff000000u);
        uint32_t s1w = (w1 >> 8u) | (w1 & 0xff000000u);
        uint32_t s2w = (w2 >> 8u) | (w2 & 0xff000000u);
        uint32_t s3w = (w3 >> 8u) | (w3 & 0xff000000u);

        uint32_t gx_acc = 0u, gy_acc = 0u, gd_acc = 0u;
        __asm__("usada8 %0, %1, %2, %0" : "+r"(gx_acc) : "r"(w0), "r"(s0w));
        __asm__("usada8 %0, %1, %2, %0" : "+r"(gx_acc) : "r"(w1), "r"(s1w));
        __asm__("usada8 %0, %1, %2, %0" : "+r"(gx_acc) : "r"(w2), "r"(s2w));
        __asm__("usada8 %0, %1, %2, %0" : "+r"(gx_acc) : "r"(w3), "r"(s3w));

        __asm__("usada8 %0, %1, %2, %0" : "+r"(gy_acc) : "r"(w0), "r"(w1));
        __asm__("usada8 %0, %1, %2, %0" : "+r"(gy_acc) : "r"(w1), "r"(w2));
        __asm__("usada8 %0, %1, %2, %0" : "+r"(gy_acc) : "r"(w2), "r"(w3));

        __asm__("usada8 %0, %1, %2, %0" : "+r"(gd_acc) : "r"(w1), "r"(s0w));
        __asm__("usada8 %0, %1, %2, %0" : "+r"(gd_acc) : "r"(w2), "r"(s1w));
        __asm__("usada8 %0, %1, %2, %0" : "+r"(gd_acc) : "r"(w3), "r"(s2w));

        uint32_t mx01, mn01, mx23, mn23, mx4, mn4, tmp, mx2, mn2, mx1, mn1;
        __asm__("usub8 %2, %3, %4\n\tsel %0, %3, %4\n\tsel %1, %4, %3"
                : "=&r"(mx01), "=&r"(mn01), "=&r"(tmp) : "r"(w0), "r"(w1) : "cc");
        __asm__("usub8 %2, %3, %4\n\tsel %0, %3, %4\n\tsel %1, %4, %3"
                : "=&r"(mx23), "=&r"(mn23), "=&r"(tmp) : "r"(w2), "r"(w3) : "cc");
        __asm__("usub8 %1, %2, %3\n\tsel %0, %2, %3"
                : "=&r"(mx4), "=&r"(tmp) : "r"(mx01), "r"(mx23) : "cc");
        __asm__("usub8 %1, %2, %3\n\tsel %0, %3, %2"
                : "=&r"(mn4), "=&r"(tmp) : "r"(mn01), "r"(mn23) : "cc");
        uint32_t mx_rot = (mx4 >> 16u) | (mx4 << 16u);
        __asm__("usub8 %1, %2, %3\n\tsel %0, %2, %3"
                : "=&r"(mx2), "=&r"(tmp) : "r"(mx4), "r"(mx_rot) : "cc");
        uint32_t mx_s8 = mx2 >> 8u;
        __asm__("usub8 %1, %2, %3\n\tsel %0, %2, %3"
                : "=&r"(mx1), "=&r"(tmp) : "r"(mx2), "r"(mx_s8) : "cc");
        uint32_t mn_rot = (mn4 >> 16u) | (mn4 << 16u);
        __asm__("usub8 %1, %2, %3\n\tsel %0, %3, %2"
                : "=&r"(mn2), "=&r"(tmp) : "r"(mn4), "r"(mn_rot) : "cc");
        uint32_t mn_s8 = mn2 >> 8u;
        __asm__("usub8 %1, %2, %3\n\tsel %0, %3, %2"
                : "=&r"(mn1), "=&r"(tmp) : "r"(mn2), "r"(mn_s8) : "cc");

        int gx = (int)(gx_acc >> 2u);
        int gy = (int)(gy_acc >> 2u);
        int gd = (int)(gd_acc >> 2u);
        int rng = (int)(((mx1 & 0xffu) - (mn1 & 0xffu)) << 2u);

        __asm__("pkhbt %0, %1, %2, lsl #16" : "=r"(v45) : "r"(gx), "r"(gy));
        __asm__("pkhbt %0, %1, %2, lsl #16" : "=r"(v67) : "r"(gd), "r"(rng));

        const bird_word *wp = (const bird_word *)w_base;
        for (unsigned c = 0; c < 16u; c += 4u, wp += 16u) {
            int s0 = b_base[c] + round;
            int s1 = b_base[c + 1u] + round;
            int s2 = b_base[c + 2u] + round;
            int s3 = b_base[c + 3u] + round;
            __asm__("smlad %0, %4, %5, %0\n\tsmlad %1, %4, %6, %1\n\t"
                    "smlad %2, %4, %7, %2\n\tsmlad %3, %4, %8, %3"
                    : "+&r"(s0), "+&r"(s1), "+&r"(s2), "+&r"(s3)
                    : "r"(v01), "r"(wp[0]), "r"(wp[1]), "r"(wp[2]), "r"(wp[3]));
            __asm__("smlad %0, %4, %5, %0\n\tsmlad %1, %4, %6, %1\n\t"
                    "smlad %2, %4, %7, %2\n\tsmlad %3, %4, %8, %3"
                    : "+&r"(s0), "+&r"(s1), "+&r"(s2), "+&r"(s3)
                    : "r"(v23), "r"(wp[4]), "r"(wp[5]), "r"(wp[6]), "r"(wp[7]));
            __asm__("smlad %0, %4, %5, %0\n\tsmlad %1, %4, %6, %1\n\t"
                    "smlad %2, %4, %7, %2\n\tsmlad %3, %4, %8, %3"
                    : "+&r"(s0), "+&r"(s1), "+&r"(s2), "+&r"(s3)
                    : "r"(v45), "r"(wp[8]), "r"(wp[9]), "r"(wp[10]), "r"(wp[11]));
            __asm__("smlad %0, %4, %5, %0\n\tsmlad %1, %4, %6, %1\n\t"
                    "smlad %2, %4, %7, %2\n\tsmlad %3, %4, %8, %3"
                    : "+&r"(s0), "+&r"(s1), "+&r"(s2), "+&r"(s3)
                    : "r"(v67), "r"(wp[12]), "r"(wp[13]), "r"(wp[14]), "r"(wp[15]));
            s0 >>= shift; s1 >>= shift; s2 >>= shift; s3 >>= shift;
            bird_word p01, p23;
            __asm__("usat %0, #13, %0\n\tusat %1, #13, %1\n\tpkhbt %2, %0, %1, lsl #16"
                    : "+r"(s0), "+r"(s1), "=r"(p01) : : "cc");
            __asm__("usat %0, #13, %0\n\tusat %1, #13, %1\n\tpkhbt %2, %0, %1, lsl #16"
                    : "+r"(s2), "+r"(s3), "=r"(p23) : : "cc");
            *(bird_word *)(out + c) = p01;
            *(bird_word *)(out + c + 2u) = p23;
        }
#else
        const unsigned char *rp[4] = {r0 + x, r1 + x, r2 + x, r3 + x};
        int f0 = 4 * ((((int)rp[0][0] + (int)rp[0][1] + (int)rp[1][0] + (int)rp[1][1] + 2) >> 2) - 128);
        int f1 = 4 * ((((int)rp[0][2] + (int)rp[0][3] + (int)rp[1][2] + (int)rp[1][3] + 2) >> 2) - 128);
        int f2 = 4 * ((((int)rp[2][0] + (int)rp[2][1] + (int)rp[3][0] + (int)rp[3][1] + 2) >> 2) - 128);
        int f3 = 4 * ((((int)rp[2][2] + (int)rp[2][3] + (int)rp[3][2] + (int)rp[3][3] + 2) >> 2) - 128);
        int gx_sum = 0, gy_sum = 0, gd_sum = 0;
        int mn = 255, mx = 0;
        for (unsigned j = 0; j < 4u; ++j) {
            for (unsigned i = 0; i < 4u; ++i) {
                int v = (int)rp[j][i];
                if (v < mn) mn = v;
                if (v > mx) mx = v;
                if (i < 3u) {
                    int d = v - (int)rp[j][i + 1u];
                    gx_sum += d < 0 ? -d : d;
                }
                if (j < 3u) {
                    int dv = v - (int)rp[j + 1u][i];
                    gy_sum += dv < 0 ? -dv : dv;
                    unsigned ci = i < 3u ? i + 1u : 3u;
                    int dd = (int)rp[j + 1u][i] - (int)rp[j][ci];
                    gd_sum += dd < 0 ? -dd : dd;
                }
            }
        }
        _Alignas(4) int16_t feat[8] = {
            (int16_t)f0, (int16_t)f1, (int16_t)f2, (int16_t)f3,
            (int16_t)(gx_sum >> 2), (int16_t)(gy_sum >> 2), (int16_t)(gd_sum >> 2),
            (int16_t)(4 * (mx - mn))
        };
        for (unsigned c = 0; c < 16u; c += 4u) {
            const int32_t *bias = b_base + c;
            int sums[4] = {bias[0], bias[1], bias[2], bias[3]};
            bird_dot4(feat, w_base + c * 8u, 2u, sums);
            out[c]      = bird_ts_act((sums[0] + round) >> shift, 1);
            out[c + 1u] = bird_ts_act((sums[1] + round) >> shift, 1);
            out[c + 2u] = bird_ts_act((sums[2] + round) >> shift, 1);
            out[c + 3u] = bird_ts_act((sums[3] + round) >> shift, 1);
        }
#endif
    }
}

static inline void people_ts_dw_border_3ptrs(const int16_t *r0, const int16_t *r1, const int16_t *r2,
                                             int16_t *output, unsigned width, unsigned sx,
                                             unsigned in, unsigned shift, int round,
                                             const int16_t *weights, const int32_t *bias,
                                             const int16_t *zero)
{
    const int16_t *rows[3] = {r0, r1, r2};
    const int16_t *p[9];
    for (unsigned dy = 0; dy < 3u; ++dy) {
        const int16_t *row = rows[dy];
        for (int dx = -1; dx <= 1; ++dx) {
            unsigned xx = sx + (unsigned)dx;
            p[3u * dy + (unsigned)(dx + 1)] = (row && xx < width) ? row + xx * in : zero;
        }
    }
#if defined(__arm__)
    for (unsigned c = 0; c < in; c += 2u) {
        int lo = bias[c], hi = bias[c + 1u];
        const int16_t *w = weights + c;
        for (unsigned tap = 0; tap < 9u; ++tap) {
            bird_word a = *(const bird_word *)(p[tap] + c);
            bird_word b = *(const bird_word *)(w + tap * in);
            __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1"
                    : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
        }
        output[c]      = bird_ts_act((lo + round) >> shift, 1);
        output[c + 1u] = bird_ts_act((hi + round) >> shift, 1);
    }
#else
    for (unsigned c = 0; c < in; ++c) {
        int sum = bias[c];
        for (unsigned tap = 0; tap < 9u; ++tap) sum += p[tap][c] * weights[tap * in + c];
        output[c] = bird_ts_act((sum + round) >> shift, 1);
    }
#endif
}

/* 3x3 depthwise conv on a single output row from 3 explicit input row pointers (NULL = zero row). */
static void people_ts_dw_row_3ptrs(const int16_t *r0, const int16_t *r1, const int16_t *r2,
                                   int16_t *dst_row, unsigned width,
                                   const struct bird_ts_layer *layer)
{
    static _Alignas(4) const int16_t zero[48] = {0};
    unsigned in = layer->in, step = layer->stride, shift = layer->weight_shift;
    unsigned ow = width >> (step - 1u);
    int round = 1 << (shift - 1u);
    const int16_t *weights = layer->weights;
    const int32_t *bias = layer->bias;

    if (!r0 || !r2) {
        for (unsigned x = 0; x < ow; ++x)
            people_ts_dw_border_3ptrs(r0, r1, r2, dst_row + x * in, width, x * step,
                                      in, shift, round, weights, bias, zero);
        return;
    }
    people_ts_dw_border_3ptrs(r0, r1, r2, dst_row, width, 0u, in, shift, round, weights, bias, zero);
    unsigned x_end = (step == 1u) ? (ow > 1u ? ow - 1u : 1u)
                                  : ((ow * 2u - 1u < width) ? ow : (ow > 1u ? ow - 1u : 1u));
#if defined(__arm__)
    if (step == 1u && x_end > 1u) {
        for (unsigned c = 0; c < in; c += 2u) {
            int b0 = bias[c] + round, b1 = bias[c + 1u] + round;
            bird_word wc[9];
            const int16_t *wp = weights + c;
            for (unsigned t = 0; t < 9u; ++t) wc[t] = *(const bird_word *)(wp + t * in);
            const int16_t *p0 = r0 + in + c;
            const int16_t *p1 = r1 + in + c;
            const int16_t *p2 = r2 + in + c;
            bird_word a00 = *(const bird_word *)(p0 - in), a01 = *(const bird_word *)p0;
            bird_word a10 = *(const bird_word *)(p1 - in), a11 = *(const bird_word *)p1;
            bird_word a20 = *(const bird_word *)(p2 - in), a21 = *(const bird_word *)p2;
            int16_t *out = dst_row + c;
            for (unsigned x = 1u; x < x_end; ++x) {
                p0 += in; p1 += in; p2 += in; out += in;
                int lo = b0, hi = b1;
                bird_word a02 = *(const bird_word *)p0;
                bird_word a12 = *(const bird_word *)p1;
                bird_word a22 = *(const bird_word *)p2;
                __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a00), "r"(wc[0]));
                __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a01), "r"(wc[1]));
                __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a02), "r"(wc[2]));
                __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a10), "r"(wc[3]));
                __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a11), "r"(wc[4]));
                __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a12), "r"(wc[5]));
                __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a20), "r"(wc[6]));
                __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a21), "r"(wc[7]));
                __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a22), "r"(wc[8]));
                lo >>= shift; hi >>= shift;
                bird_word packed;
                __asm__("usat %0, #13, %0\n\tusat %1, #13, %1\n\tpkhbt %2, %0, %1, lsl #16"
                        : "+r"(lo), "+r"(hi), "=r"(packed) : : "cc");
                *(bird_word *)out = packed;
                a00 = a01; a01 = a02;
                a10 = a11; a11 = a12;
                a20 = a21; a21 = a22;
            }
        }
    } else
#endif
    {
        for (unsigned x = 1u; x < x_end; ++x) {
            unsigned off = (x * step) * in;
            const int16_t *p0 = r0 + off;
            const int16_t *p1 = r1 + off;
            const int16_t *p2 = r2 + off;
            int16_t *out = dst_row + x * in;
#if defined(__arm__)
            for (unsigned c = 0; c < in; c += 2u) {
                int lo = bias[c] + round, hi = bias[c + 1u] + round;
                const int16_t *wc = weights + c;
                bird_word a, b;
                a = *(const bird_word *)(p0 - in + c); b = *(const bird_word *)(wc);          __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(p0      + c); b = *(const bird_word *)(wc + in);     __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(p0 + in + c); b = *(const bird_word *)(wc + 2u*in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(p1 - in + c); b = *(const bird_word *)(wc + 3u*in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(p1      + c); b = *(const bird_word *)(wc + 4u*in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(p1 + in + c); b = *(const bird_word *)(wc + 5u*in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(p2 - in + c); b = *(const bird_word *)(wc + 6u*in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(p2      + c); b = *(const bird_word *)(wc + 7u*in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(p2 + in + c); b = *(const bird_word *)(wc + 8u*in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                lo >>= shift; hi >>= shift;
                bird_word packed;
                __asm__("usat %0, #13, %0\n\tusat %1, #13, %1\n\tpkhbt %2, %0, %1, lsl #16"
                        : "+r"(lo), "+r"(hi), "=r"(packed) : : "cc");
                *(bird_word *)(out + c) = packed;
            }
#else
            const int16_t *p0l = p0 - in, *p0r = p0 + in;
            const int16_t *p1l = p1 - in, *p1r = p1 + in;
            const int16_t *p2l = p2 - in, *p2r = p2 + in;
            for (unsigned c = 0; c < in; ++c) {
                const int16_t *wc = weights + c;
                int sum = bias[c]
                    + p0l[c]*wc[0]     + p0[c]*wc[in]     + p0r[c]*wc[2u*in]
                    + p1l[c]*wc[3u*in] + p1[c]*wc[4u*in]  + p1r[c]*wc[5u*in]
                    + p2l[c]*wc[6u*in] + p2[c]*wc[7u*in]  + p2r[c]*wc[8u*in];
                out[c] = bird_ts_act((sum + round) >> shift, 1);
            }
#endif
        }
    }
    for (unsigned x = x_end; x < ow; ++x)
        people_ts_dw_border_3ptrs(r0, r1, r2, dst_row + x * in, width, x * step,
                                  in, shift, round, weights, bias, zero);
}

/* 3-row pointer-rotation Stream-S4-SAD8: computes p3 rows [py_start, py_end) into p3_dst.
 * pixels points to grayscale row pix_y0 (0 for single-core/Core0; 120 for Core1 lower_pixels). */
static void people_ts_stream_s4_rows(const unsigned char *pixels, unsigned pix_y0,
                                     int16_t *p3_dst, unsigned py_start, unsigned py_end,
                                     struct people_ts_s4_ring *ring)
{
    const struct bird_ts_layer *L = people_ts_s1_layers;
    int16_t *ap = ring->a[0], *ac = ring->a[1], *an = ring->a[2];
    int16_t *bp = ring->b[0], *bc = ring->b[1], *bn = ring->b[2];

    unsigned b_first = py_start ? (py_start * 2u - 1u) : 0u;
    if (b_first > 0u)
        people_ts_s4_sad8_stem_row(pixels + ((b_first - 1u) * 4u - pix_y0) * 384u, ap);
    people_ts_s4_sad8_stem_row(pixels + (b_first * 4u - pix_y0) * 384u, ac);

    if (py_start > 0u) {
        unsigned ry = b_first;
        const int16_t *bot = (const int16_t *)0;
        if (ry + 1u < 64u) {
            people_ts_s4_sad8_stem_row(pixels + ((ry + 1u) * 4u - pix_y0) * 384u, an);
            bot = an;
        }
        people_ts_dw_row_3ptrs(ap, ac, bot, bp, 96u, &L[1]);
        int16_t *t = ap; ap = ac; ac = an; an = t;
    }

    for (unsigned py = py_start; py < py_end; ++py) {
        for (unsigned sub = 0; sub < 2u; ++sub) {
            unsigned ry = py * 2u + sub;
            int16_t *b_dst = sub ? bn : bc;
            const int16_t *top = ry ? ap : (const int16_t *)0;
            const int16_t *bot = (const int16_t *)0;
            if (ry + 1u < 64u) {
                people_ts_s4_sad8_stem_row(pixels + ((ry + 1u) * 4u - pix_y0) * 384u, an);
                bot = an;
            }
            people_ts_dw_row_3ptrs(top, ac, bot, b_dst, 96u, &L[1]);
            int16_t *t = ap; ap = ac; ac = an; an = t;
        }
        people_ts_dw_row_3ptrs(py ? bp : (const int16_t *)0, bc, bn, ring->p3_row, 96u, &L[2]);
        bird_ts_conv_pw(ring->p3_row, p3_dst + py * 48u * 28u, 48u, 1u, &L[3], 1);
        int16_t *tb = bp; bp = bn; bn = tb;
    }
}

/* Row-streamed L[20] (fpn_p3_smooth) -> L[22] (head_p3) for rows [y_start, y_end). */
static void people_ts_stream_p3_head(const int16_t *p3, int16_t *row_feat, int16_t *map,
                                     unsigned y_start, unsigned y_end)
{
    const struct bird_ts_layer *L = people_ts_s1_layers;
    for (unsigned y = y_start; y < y_end; ++y) {
        const int16_t *r0 = y ? p3 + (y - 1u) * 48u * 28u : (const int16_t *)0;
        const int16_t *r1 = p3 + y * 48u * 28u;
        const int16_t *r2 = (y + 1u < 32u) ? p3 + (y + 1u) * 48u * 28u : (const int16_t *)0;
        people_ts_dw_row_3ptrs(r0, r1, r2, row_feat, 48u, &L[20]);
        bird_ts_conv_pw(row_feat, map + y * 48u * 12u, 48u, 1u, &L[22], 0);
    }
}

/* Decode top-1 usable candidate inside ROI from P3 (48x32) or wide P4 (24x16) 12ch map. */
static void people_ts_decode_grid(const int16_t *map, unsigned gw, unsigned gh, unsigned stride,
                                  unsigned ch_off, const uint16_t *ext_lut, int min_w, int max_w,
                                  int min_h, int max_h, const struct z72_subject_af_roi *roi,
                                  struct people_ts_cand *out)
{
    int best_s = -32768;
    int best_cx = 0, best_cy = 0, best_w = 0, best_h = 0;
    for (unsigned y = 0; y < gh; ++y) {
        const int16_t *row = map + y * gw * 12u;
        for (unsigned x = 0; x < gw; ++x) {
            const int16_t *p = row + x * 12u + ch_off;
            int sc = (int)p[0];
            if (sc <= best_s) continue;
            int w = people_ts_ext_lut((int)p[3], ext_lut);
            int h = people_ts_ext_lut((int)p[4], ext_lut);
            if (w < min_w || w > max_w || h < min_h || h > max_h) continue;
            int dx_sig = people_ts_sig_q7((int)p[1]);
            int dy_sig = people_ts_sig_q7((int)p[2]);
            int cx_q4, cy_q4;
            if (stride == 8u) {
                cx_q4 = face_clamp((int)(x << 7u) + (2 * dx_sig - 64), 0, (FACE_IMAGE_WIDTH - 1) << 4);
                cy_q4 = face_clamp((int)(y << 7u) + (2 * dy_sig - 64), 0, (FACE_IMAGE_HEIGHT - 1) << 4);
            } else {
                cx_q4 = face_clamp((int)(x << 8u) + (4 * dx_sig - 128), 0, (FACE_IMAGE_WIDTH - 1) << 4);
                cy_q4 = face_clamp((int)(y << 8u) + (4 * dy_sig - 128), 0, (FACE_IMAGE_HEIGHT - 1) << 4);
            }
            int cx = (cx_q4 + 8) >> 4;
            int cy = (cy_q4 + 8) >> 4;
            if (roi && !z72_subject_af_contains(roi, (unsigned)cx, (unsigned)cy)) continue;
            best_s = sc;
            best_cx = cx;
            best_cy = cy;
            best_w = w;
            best_h = h;
        }
    }
    out->score = best_s;
    out->cx = best_cx;
    out->cy = best_cy;
    out->w = best_w;
    out->h = best_h;
}

static void people_ts_combine_dual(const struct people_ts_cand *c3, const struct people_ts_cand *c4,
                                   int off3, int off4, struct people_ts_cand *out)
{
    int m3 = c3->score - off3;
    int m4 = c4->score - off4;
    if (m4 >= m3) {
        out->score = m4;
        out->cx = c4->cx;
        out->cy = c4->cy;
        out->w = c4->w;
        out->h = c4->h;
    } else {
        out->score = m3;
        out->cx = c3->cx;
        out->cy = c3->cy;
        out->w = c3->w;
        out->h = c3->h;
    }
}

static int people_ts_box_to_side(int w, int h, int is_head)
{
    int mx = w > h ? w : h;
    int mult = is_head ? 140 : 132;
    return face_clamp((mx * mult + 50) / 100, 20, 256);
}

static int people_ts_origin(int center, int side, int extent)
{
    return face_clamp(center - (side >> 1), 0, extent - side);
}

/* All sides come from people_ts_box_to_side. Crop before touching the shared
 * inference workspace so a peer request can overlap local inference. */
static void people_ts_crop_roi_48(const unsigned char *pixels, int cx, int cy, int s,
                                  unsigned char *dst, const unsigned char *curve)
{
    int left = people_ts_origin(cx, s, FACE_IMAGE_WIDTH);
    int top = people_ts_origin(cy, s, FACE_IMAGE_HEIGHT);
    unsigned off[48];
    for (unsigned i = 0; i < 48u; ++i) {
        unsigned o = (((2u * i + 1u) * (unsigned)s * 683u) >> 16u);
        off[i] = o < (unsigned)s ? o : (unsigned)(s - 1);
    }
    for (unsigned y = 0; y < 48u; ++y) {
        const unsigned char *row = pixels + ((unsigned)top + off[y]) * 384u + (unsigned)left;
        unsigned char *out = dst + y * 48u;
        for (unsigned x = 0; x < 48u; ++x)
            out[x] = row[off[x]];
    }
    if (curve)
        for (unsigned i = 0; i < 48u * 48u; ++i) dst[i] = curve[dst[i]];
}

struct people_ts_s2_out {
    int obj_sc;
    int cx, cy, w, h;
    int elx, ely, el_sc, el_vis;
    int erx, ery, er_sc, er_vis;
};

/* Stage 2: 18-layer 16/24/48 single-branch ConvNorm with decoupled box/obj and eye/vis branches. */
static void people_ts_run_stage2(const unsigned char *crop, int cx, int cy, int act_s,
                                 struct people_ts_s2_out *res, int eyes_only)
{
    const struct bird_ts_layer *L = people_ts_s2_layers;
    int left = people_ts_origin(cx, act_s, FACE_IMAGE_WIDTH);
    int top = people_ts_origin(cy, act_s, FACE_IMAGE_HEIGHT);

    const struct bird_ts_layer *stem = &L[0];
    unsigned shift = stem->weight_shift;
    int round = 1 << (shift - 1u);
    for (unsigned y = 0; y < 24u; ++y) {
        const unsigned char *r0 = crop + (y * 2u) * 48u;
        const unsigned char *r1 = r0 + 48u;
        int16_t *out_row = people_ts_ws.s2.t1 + y * 24u * 16u;
        for (unsigned x = 0; x < 24u; ++x) {
            _Alignas(4) int16_t feat[4];
            feat[0] = (int16_t)(4 * ((int)r0[x * 2u]      - 128));
            feat[1] = (int16_t)(4 * ((int)r0[x * 2u + 1u] - 128));
            feat[2] = (int16_t)(4 * ((int)r1[x * 2u]      - 128));
            feat[3] = (int16_t)(4 * ((int)r1[x * 2u + 1u] - 128));
            int16_t *out = out_row + x * 16u;
            for (unsigned c = 0; c < 16u; c += 4u) {
                const int32_t *bias = stem->bias + c;
                int sums[4] = {bias[0], bias[1], bias[2], bias[3]};
                bird_dot4(feat, stem->weights + c * 4u, 1u, sums);
                out[c]      = bird_ts_act((sums[0] + round) >> shift, 1);
                out[c + 1u] = bird_ts_act((sums[1] + round) >> shift, 1);
                out[c + 2u] = bird_ts_act((sums[2] + round) >> shift, 1);
                out[c + 3u] = bird_ts_act((sums[3] + round) >> shift, 1);
            }
        }
    }

    bird_ts_conv_dw(people_ts_ws.s2.t1, people_ts_ws.s2.t0, 24u, 24u, &L[1]);
    bird_ts_conv_pw(people_ts_ws.s2.t0, people_ts_ws.s2.p1, 24u, 24u, &L[2], 1);

    bird_ts_conv_dw(people_ts_ws.s2.p1, people_ts_ws.s2.t0, 24u, 24u, &L[3]);
    bird_ts_conv_pw(people_ts_ws.s2.t0, people_ts_ws.s2.p2, 12u, 12u, &L[4], 1);

    /* P2 residual context block (single-branch DW + PW). */
    bird_ts_conv_dw(people_ts_ws.s2.p2, people_ts_ws.s2.t0, 12u, 12u, &L[5]);
    bird_ts_conv_pw(people_ts_ws.s2.t0, people_ts_ws.s2.t1, 12u, 12u, &L[6], 1);
    bird_ts_add_sat(people_ts_ws.s2.p2, people_ts_ws.s2.t1, 12u * 12u * 24u);

    bird_ts_conv_dw(people_ts_ws.s2.p2, people_ts_ws.s2.t0, 12u, 12u, &L[7]);
    bird_ts_conv_pw(people_ts_ws.s2.t0, people_ts_ws.s2.p3, 6u, 6u, &L[8], 1);

    bird_ts_conv_dw(people_ts_ws.s2.p3, people_ts_ws.s2.t0, 6u, 6u, &L[9]);
    bird_ts_conv_pw(people_ts_ws.s2.t0, people_ts_ws.s2.p3, 6u, 6u, &L[10], 1);

    bird_ts_conv_pw(people_ts_ws.s2.p3, people_ts_ws.s2.t0, 6u, 6u, &L[11], 1);
    bird_ts_upadd_sat(people_ts_ws.s2.p2, people_ts_ws.s2.t0, 12u, 12u, 24u);
    bird_ts_conv_dw(people_ts_ws.s2.p2, people_ts_ws.s2.t0, 12u, 12u, &L[12]);

    bird_ts_conv_pw(people_ts_ws.s2.t0, people_ts_ws.s2.t1, 12u, 12u, &L[13], 1);
    bird_ts_upadd_sat(people_ts_ws.s2.p1, people_ts_ws.s2.t1, 24u, 24u, 16u);

    if (!eyes_only) {
        /* Decoupled Box/Obj branch: fpn_1_box_dw(16) -> head_box(16 -> 8, ch0..4 active). */
        bird_ts_conv_dw(people_ts_ws.s2.p1, people_ts_ws.s2.t1, 24u, 24u, &L[14]);
        bird_ts_conv_pw(people_ts_ws.s2.t1, people_ts_ws.s2.t0, 24u, 24u, &L[15], 0);

        const int16_t *bmap = people_ts_ws.s2.t0;
        int obj_best = -32768;
        unsigned oi = 0u;
        for (unsigned i = 0; i < 576u; ++i) {
            int s = (int)bmap[i * 8u];
            if (s > obj_best) { obj_best = s; oi = i; }
    }
    const int16_t *op = bmap + oi * 8u;
    int ox = (int)(oi % 24u), oy = (int)(oi / 24u);
    int odx_q4 = (people_ts_sig_q7((int)op[1]) >> 1) - 16;
    int ody_q4 = (people_ts_sig_q7((int)op[2]) >> 1) - 16;
    int rx_q4 = face_clamp(ox * 32 + odx_q4, 0, 768);
    int ry_q4 = face_clamp(oy * 32 + ody_q4, 0, 768);
    int rw_q4 = people_ts_ext_lut((int)op[3], people_ts_s2_ext_q4_lut);
    int rh_q4 = people_ts_ext_lut((int)op[4], people_ts_s2_ext_q4_lut);

    res->obj_sc = obj_best;
    res->cx = face_clamp(left + people_ts_roi_q4_to_px(rx_q4, act_s), 0, FACE_IMAGE_WIDTH - 1);
    res->cy = face_clamp(top  + people_ts_roi_q4_to_px(ry_q4, act_s), 0, FACE_IMAGE_HEIGHT - 1);
    res->w  = face_clamp(people_ts_roi_q4_to_px(rw_q4, act_s), 12, 240);
    res->h  = face_clamp(people_ts_roi_q4_to_px(rh_q4, act_s), 6, 252);
    }

    /* Decoupled Eye/Vis branch: fpn_1_eye_dw(16) -> head_eye(16 -> 8 exact). */
    bird_ts_conv_dw(people_ts_ws.s2.p1, people_ts_ws.s2.t1, 24u, 24u, &L[16]);
    bird_ts_conv_pw(people_ts_ws.s2.t1, people_ts_ws.s2.t0, 24u, 24u, &L[17], 0);

    const int16_t *emap = people_ts_ws.s2.t0;
    int el_best = -32768, er_best = -32768;
    unsigned li = 0u, ri = 0u;
    for (unsigned i = 0; i < 576u; ++i) {
        const int16_t *p = emap + i * 8u;
        if ((int)p[0] > el_best) { el_best = (int)p[0]; li = i; }
        if ((int)p[3] > er_best) { er_best = (int)p[3]; ri = i; }
    }

    int elx_q4, ely_q4, erx_q4, ery_q4;
    people_ts_decode_eye_q4(emap, li, 0u, 1u, 2u, el_best, &elx_q4, &ely_q4);
    res->el_sc  = el_best;
    res->el_vis = (int)emap[li * 8u + 6u];
    res->elx    = face_clamp(left + people_ts_roi_q4_to_px(elx_q4, act_s), 0, FACE_IMAGE_WIDTH - 1);
    res->ely    = face_clamp(top  + people_ts_roi_q4_to_px(ely_q4, act_s), 0, FACE_IMAGE_HEIGHT - 1);

    people_ts_decode_eye_q4(emap, ri, 3u, 4u, 5u, er_best, &erx_q4, &ery_q4);
    res->er_sc  = er_best;
    res->er_vis = (int)emap[ri * 8u + 7u];
    res->erx    = face_clamp(left + people_ts_roi_q4_to_px(erx_q4, act_s), 0, FACE_IMAGE_WIDTH - 1);
    res->ery    = face_clamp(top  + people_ts_roi_q4_to_px(ery_q4, act_s), 0, FACE_IMAGE_HEIGHT - 1);
}

static unsigned people_ts_build_eyes(const struct people_ts_s2_out *s2, int bx, int by, int bw, int bh,
                                     struct eye_pair *eyes)
{
    int hw = (bw - 1) >> 1;
    int hh = (bh - 1) >> 1;
    int l_ok = s2->el_vis >= PEOPLE_TS_VIS_GATE && s2->el_sc >= PEOPLE_TS_EYE_SC_GATE &&
               people_ts_abs(s2->elx - bx) <= hw && people_ts_abs(s2->ely - by) <= hh;
    int r_ok = s2->er_vis >= PEOPLE_TS_VIS_GATE && s2->er_sc >= PEOPLE_TS_EYE_SC_GATE &&
               people_ts_abs(s2->erx - bx) <= hw && people_ts_abs(s2->ery - by) <= hh;
    if (l_ok && r_ok &&
        people_ts_abs(s2->elx - s2->erx) + people_ts_abs(s2->ely - s2->ery) < 3) {
        if (s2->el_vis < s2->er_vis) l_ok = 0;
        else r_ok = 0;
    }
    eyes->p[0].x = s2->elx;
    eyes->p[0].y = s2->ely;
    eyes->p[0].score = s2->el_vis;
    eyes->p[1].x = s2->erx;
    eyes->p[1].y = s2->ery;
    eyes->p[1].score = s2->er_vis;
    return (unsigned)(l_ok ? 1u : 0u) | (unsigned)(r_ok ? 2u : 0u);
}

/* Standalone Stage 2 eye localization for native camera faces. */
static inline unsigned people_ts_crop_eyes(const unsigned char *crop, const struct face_hit *box,
                                           struct eye_pair *eyes)
{
    struct people_ts_s2_out s2;
    int side = people_ts_box_to_side((int)box->width, (int)box->height, 0);
    people_ts_run_stage2(crop, (int)box->x, (int)box->y, side, &s2, 1);
    return people_ts_build_eyes(&s2, (int)box->x, (int)box->y, (int)box->width, (int)box->height, eyes);
}

static inline unsigned people_twostage_filter_known(const struct eye_pair *eyes, unsigned mask,
                                                    int side, int known_x, int known_y)
{
    if (known_x < 0 || !mask) return mask;
    int min_d = side / 6;
    if (min_d < 3) min_d = 3;
    int min_d2 = min_d * min_d;
    unsigned out_mask = 0u;
    for (unsigned i = 0; i < 2u; ++i) {
        if (!(mask & (1u << i))) continue;
        int dx = eyes->p[i].x - known_x;
        int dy = eyes->p[i].y - known_y;
        if (dx * dx + dy * dy >= min_d2) out_mask |= (1u << i);
    }
    return out_mask;
}

#if defined(Z72_SUBJECT_AF_SLAVE) && defined(Z72_BIRD_S4)
#include "parallel.h"
#endif

/* Full two-stage People AF inference (Dual-Scale Wide-P4 S4 -> empty-frame short-circuit -> Stage 2). */
static int people_twostage_detect(const unsigned char *pixels, const struct z72_subject_af_roi *roi,
                                  struct face_hit *box, struct eye_pair *eyes, unsigned *eye_mask)
{
    const struct bird_ts_layer *L = people_ts_s1_layers;

    /* 1. Streaming S4-SAD8 stem -> s4_dw -> p3_dw -> p3_pw into p3[32x48x28]. */
#if defined(Z72_SUBJECT_AF_SLAVE) && defined(Z72_BIRD_S4)
    if (!people_parallel_stem(pixels) ||
        !people_parallel_split(4u, pixels) || !people_parallel_split(6u, pixels)) return 0;
#else
    people_ts_stream_s4_rows(pixels, 0u, people_ts_ws.s1.p3, 0u, 32u,
                             &people_ts_ws.s1.scratch.stream.ring[0]);
    /* 2. P4 -> P4 residual context block (24x16x36). */
    bird_ts_conv_dw(people_ts_ws.s1.p3, people_ts_ws.s1.scratch.net.t0, 48u, 32u, &L[4]);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t0, people_ts_ws.s1.scratch.net.p4, 24u, 16u, &L[5], 1);
    bird_ts_conv_dw(people_ts_ws.s1.scratch.net.p4, people_ts_ws.s1.scratch.net.t0, 24u, 16u, &L[6]);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t0, people_ts_ws.s1.scratch.net.aux.p4_ctx, 24u, 16u, &L[7], 1);
#endif
    bird_ts_add_sat(people_ts_ws.s1.scratch.net.p4, people_ts_ws.s1.scratch.net.aux.p4_ctx, 16u * 24u * 36u);

    /* 3. P5 -> P5_ctx -> P6 -> FPN P6..P4. */
    bird_ts_conv_dw(people_ts_ws.s1.scratch.net.p4, people_ts_ws.s1.scratch.net.t0, 24u, 16u, &L[8]);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t0, people_ts_ws.s1.scratch.net.aux.deep.p5, 12u, 8u, &L[9], 1);

    bird_ts_conv_dw(people_ts_ws.s1.scratch.net.aux.deep.p5, people_ts_ws.s1.scratch.net.t0, 12u, 8u, &L[10]);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t0, people_ts_ws.s1.scratch.net.aux.deep.t1, 12u, 8u, &L[11], 1);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.aux.deep.t1, people_ts_ws.s1.scratch.net.t0, 12u, 8u, &L[12], 1);
    bird_ts_add_sat(people_ts_ws.s1.scratch.net.aux.deep.p5, people_ts_ws.s1.scratch.net.t0, 12u * 8u * 48u);

    bird_ts_conv_dw(people_ts_ws.s1.scratch.net.aux.deep.p5, people_ts_ws.s1.scratch.net.t0, 12u, 8u, &L[13]);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t0, people_ts_ws.s1.scratch.net.aux.deep.t2, 6u, 4u, &L[14], 1);
    bird_ts_conv_pw_tiled(people_ts_ws.s1.scratch.net.aux.deep.t2, people_ts_ws.s1.scratch.net.aux.deep.t1, 6u, 4u, &L[15], 1);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.aux.deep.t1, people_ts_ws.s1.scratch.net.t0, 6u, 4u, &L[16], 1);

    bird_ts_upadd_sat(people_ts_ws.s1.scratch.net.aux.deep.p5, people_ts_ws.s1.scratch.net.t0, 12u, 8u, 48u);
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.aux.deep.p5, people_ts_ws.s1.scratch.net.aux.deep.t1, 12u, 8u, &L[17], 1);
    bird_ts_upadd_sat(people_ts_ws.s1.scratch.net.p4, people_ts_ws.s1.scratch.net.aux.deep.t1, 24u, 16u, 36u);
    bird_ts_conv_dw(people_ts_ws.s1.scratch.net.p4, people_ts_ws.s1.scratch.net.t0, 24u, 16u, &L[18]);

    /* 4. Wide P4 Head (24x16, [20..256 x 14..256]). */
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t0, people_ts_ws.s1.scratch.net.p4, 24u, 16u, &L[21], 0);
    struct people_ts_cand h4, f4;
    people_ts_decode_grid(people_ts_ws.s1.scratch.net.p4, 24u, 16u, 16u, 0u, people_ts_ext_p4_lut,
                          20, 256, 14, 256, roi, &h4);
    people_ts_decode_grid(people_ts_ws.s1.scratch.net.p4, 24u, 16u, 16u, 5u, people_ts_ext_p4_lut,
                          20, 256, 14, 256, roi, &f4);

    /* 5. FPN P4 -> P3 + row-streamed smooth + Fine P3 Head (48x32). */
    bird_ts_conv_pw(people_ts_ws.s1.scratch.net.t0, people_ts_ws.s1.scratch.net.p4, 24u, 16u, &L[19], 1);
    bird_ts_upadd_sat(people_ts_ws.s1.p3, people_ts_ws.s1.scratch.net.p4, 48u, 32u, 28u);
#if defined(Z72_SUBJECT_AF_SLAVE) && defined(Z72_BIRD_S4)
    if (!people_parallel_split(20u, pixels)) return 0;
#else
    people_ts_stream_p3_head(people_ts_ws.s1.p3, people_ts_ws.s1.scratch.fine.row_feat[0],
                             people_ts_ws.s1.scratch.fine.map, 0u, 32u);
#endif

    struct people_ts_cand h3, f3, head, face;
    people_ts_decode_grid(people_ts_ws.s1.scratch.fine.map, 48u, 32u, 8u, 0u, people_ts_ext_p3_lut,
                          10, 56, 6, 84, roi, &h3);
    people_ts_decode_grid(people_ts_ws.s1.scratch.fine.map, 48u, 32u, 8u, 5u, people_ts_ext_p3_lut,
                          10, 56, 6, 84, roi, &f3);
    people_ts_combine_dual(&h3, &h4, PEOPLE_TS_HP3_OFF, PEOPLE_TS_HP4_OFF, &head);
    people_ts_combine_dual(&f3, &f4, PEOPLE_TS_FP3_OFF, PEOPLE_TS_FP4_OFF, &face);

    /* 6. Head-priority candidate selection + empty-frame Stage 2 short-circuit. */
    int use_head = (head.score >= PEOPLE_TS_HEAD_PREF_FLOOR) || (head.score >= face.score);
    const struct people_ts_cand *pick = use_head ? &head : &face;
    if (pick->score < PEOPLE_TS_S1_PRE_GATE) {
        if (eye_mask) *eye_mask = 0u;
        return 0;
    }

    /* 7. Stage 2 verification, rectangular box blend, and dual-eye localization. */
    struct people_ts_s2_out s2;
    int side = people_ts_box_to_side(pick->w, pick->h, use_head);
    people_ts_crop_roi_48(pixels, pick->cx, pick->cy, side, people_ts_ws.s2.roi, 0);
    people_ts_run_stage2(people_ts_ws.s2.roi, pick->cx, pick->cy, side, &s2, 0);

    int joint = (PEOPLE_TS_JOINT_W1 * pick->score + PEOPLE_TS_JOINT_W2 * s2.obj_sc + 128) >> 8;
    if (joint < PEOPLE_TS_JOINT_GATE || s2.obj_sc < PEOPLE_TS_S2_OBJ_FLOOR) {
        if (eye_mask) *eye_mask = 0u;
        return 0;
    }

    int ox = face_clamp((pick->cx + s2.cx + 1) >> 1, 0, FACE_IMAGE_WIDTH - 1);
    int oy = face_clamp((pick->cy + s2.cy + 1) >> 1, 0, FACE_IMAGE_HEIGHT - 1);
    int ow = face_clamp((pick->w  + s2.w  + 1) >> 1, 16, 248);
    int oh = face_clamp((pick->h  + s2.h  + 1) >> 1, 2, 252);
    int max_w = 2 * (ox < FACE_IMAGE_WIDTH - 1 - ox ? ox : FACE_IMAGE_WIDTH - 1 - ox);
    int max_h = 2 * (oy < FACE_IMAGE_HEIGHT - 1 - oy ? oy : FACE_IMAGE_HEIGHT - 1 - oy);
    if (ow > max_w) ow = max_w;
    if (oh > max_h) oh = max_h;
    if (ow < 16 || oh < 2 || (roi && !z72_subject_af_contains(roi, (unsigned)ox, (unsigned)oy))) {
        if (eye_mask) *eye_mask = 0u;
        return 0;
    }

    box->x = (unsigned)ox;
    box->y = (unsigned)oy;
    box->width = (unsigned)ow;
    box->height = (unsigned)oh;
    box->score = joint;

    unsigned em = 0u;
    if (eyes) em = people_ts_build_eyes(&s2, ox, oy, ow, oh, eyes);
    if (eye_mask) *eye_mask = em;
    return 1;
}

#endif /* Z72_PEOPLE_TWOSTAGE_INFER_H */
