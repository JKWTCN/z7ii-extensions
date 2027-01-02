/* SPDX-License-Identifier: MIT */
#ifndef Z72_AIRCRAFT_MODEL_H
#define Z72_AIRCRAFT_MODEL_H

#include <stdint.h>
#if defined(Z72_SUBJECT_AF_SLAVE) && defined(Z72_BIRD_S4)
#include "subject_af_slave_parallel.h"
#endif
#include "aircraft_weights.h"

enum {
    AIRCRAFT_FRAME_W = 384,
    AIRCRAFT_FRAME_H = 256
};

struct aircraft_box {
    int score;
    unsigned x, y, width, height;
};

/* Shared mutually exclusive workspace: 288.0 KiB (294,912 B). */
static _Alignas(64) struct {
    union {
        int16_t s4_a[64 * 96 * 12];
        struct {
            int16_t p4[16 * 24 * 32];
            int16_t p5[8 * 12 * 48];
            int16_t t0[16 * 24 * 48];
            int16_t t1[16 * 24 * 32];
            int16_t t2[8 * 12 * 64];
        } net;
        int16_t p3_f[32 * 48 * 24];
    } scratch;
    union {
        int16_t s4_b[64 * 96 * 12];
        struct {
            int16_t p3[32 * 48 * 24];
            int16_t p3_tmp[32 * 48 * 12];
            int16_t out_p3[32 * 48 * 8];
        } s;
    } main;
} aircraft_ws;

static inline int aircraft_sig_q7(int v_q9)
{
    int idx = (v_q9 + 2048 + 16) >> 5;
    if (idx < 0) idx = 0;
    else if (idx > 128) idx = 128;
    return (int)aircraft_sig_q7_lut[idx];
}

static inline int aircraft_ext(int v_q9, const uint16_t *lut)
{
    int idx = (v_q9 + 1536 + 8) >> 4;
    if (idx < 0) idx = 0;
    else if (idx > 192) idx = 192;
    return (int)lut[idx];
}

/* Full-frame 2x2 avg -> 2x2 pixel-unshuffle + stem 4->12 PW into n_rows x 96 x 12. */
static void aircraft_s4_stem_rows(const unsigned char *src_rows, int16_t *dst_rows, unsigned n_rows)
{
    const struct bird_ts_layer *layer = &aircraft_layers[0];
    const int16_t *w_base = layer->weights;
    const int32_t *b_base = layer->bias;
    unsigned shift = layer->weight_shift;
    int round = 1 << (shift - 1u);
#if defined(__arm__)
    int aligned = !((uintptr_t)src_rows & 3u);
    uint32_t c_two = 0x00020002u;
    uint32_t c_off = 0x02000200u;
#endif
    for (unsigned sy = 0; sy < n_rows; ++sy) {
        const unsigned char *r0 = src_rows + (sy * 4u) * 384u;
        const unsigned char *r1 = r0 + 384u;
        const unsigned char *r2 = r1 + 384u;
        const unsigned char *r3 = r2 + 384u;
        int16_t *out_row = dst_rows + sy * 96u * 12u;
        for (unsigned sx = 0; sx < 96u; ++sx) {
            unsigned x = sx * 4u;
            int16_t *out = out_row + sx * 12u;
#if defined(__arm__)
            bird_word v01, v23;
            if (aligned) {
                bird_word w0 = *(const bird_word *)(r0 + x);
                bird_word w1 = *(const bird_word *)(r1 + x);
                bird_word w2 = *(const bird_word *)(r2 + x);
                bird_word w3 = *(const bird_word *)(r3 + x);
                __asm__("uxtb16 %0, %1\n\tuxtab16 %0, %0, %1, ror #8\n\t"
                        "uxtab16 %0, %0, %2\n\tuxtab16 %0, %0, %2, ror #8\n\t"
                        "uadd16 %0, %0, %3\n\tbic %0, %0, #0x00030003\n\tssub16 %0, %0, %4"
                        : "=&r"(v01) : "r"(w0), "r"(w1), "r"(c_two), "r"(c_off) : "cc");
                __asm__("uxtb16 %0, %1\n\tuxtab16 %0, %0, %1, ror #8\n\t"
                        "uxtab16 %0, %0, %2\n\tuxtab16 %0, %0, %2, ror #8\n\t"
                        "uadd16 %0, %0, %3\n\tbic %0, %0, #0x00030003\n\tssub16 %0, %0, %4"
                        : "=&r"(v23) : "r"(w2), "r"(w3), "r"(c_two), "r"(c_off) : "cc");
            } else {
                int f0 = 4 * ((((int)r0[x]      + (int)r0[x + 1u] + (int)r1[x]      + (int)r1[x + 1u] + 2) >> 2) - 128);
                int f1 = 4 * ((((int)r0[x + 2u] + (int)r0[x + 3u] + (int)r1[x + 2u] + (int)r1[x + 3u] + 2) >> 2) - 128);
                int f2 = 4 * ((((int)r2[x]      + (int)r2[x + 1u] + (int)r3[x]      + (int)r3[x + 1u] + 2) >> 2) - 128);
                int f3 = 4 * ((((int)r2[x + 2u] + (int)r2[x + 3u] + (int)r3[x + 2u] + (int)r3[x + 3u] + 2) >> 2) - 128);
                __asm__("pkhbt %0, %1, %2, lsl #16" : "=r"(v01) : "r"(f0), "r"(f1));
                __asm__("pkhbt %0, %1, %2, lsl #16" : "=r"(v23) : "r"(f2), "r"(f3));
            }
            const bird_word *wp = (const bird_word *)w_base;
            for (unsigned c = 0; c < 12u; c += 4u, wp += 8u) {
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
            int f0 = 4 * ((((int)r0[x]      + (int)r0[x + 1u] + (int)r1[x]      + (int)r1[x + 1u] + 2) >> 2) - 128);
            int f1 = 4 * ((((int)r0[x + 2u] + (int)r0[x + 3u] + (int)r1[x + 2u] + (int)r1[x + 3u] + 2) >> 2) - 128);
            int f2 = 4 * ((((int)r2[x]      + (int)r2[x + 1u] + (int)r3[x]      + (int)r3[x + 1u] + 2) >> 2) - 128);
            int f3 = 4 * ((((int)r2[x + 2u] + (int)r2[x + 3u] + (int)r3[x + 2u] + (int)r3[x + 3u] + 2) >> 2) - 128);
            _Alignas(4) int16_t feat[4] = {(int16_t)f0, (int16_t)f1, (int16_t)f2, (int16_t)f3};
            for (unsigned c = 0; c < 12u; c += 4u) {
                const int32_t *bias = b_base + c;
                int sums[4] = {bias[0], bias[1], bias[2], bias[3]};
                bird_dot4(feat, w_base + c * 4u, 1u, sums);
                out[c]      = bird_ts_act((sums[0] + round) >> shift, 1);
                out[c + 1u] = bird_ts_act((sums[1] + round) >> shift, 1);
                out[c + 2u] = bird_ts_act((sums[2] + round) >> shift, 1);
                out[c + 3u] = bird_ts_act((sums[3] + round) >> shift, 1);
            }
#endif
        }
    }
}

static struct aircraft_box aircraft_decode_grid(const int16_t *map, unsigned gw, unsigned gh,
                                                unsigned stride, const uint16_t *ext_lut,
                                                unsigned left, unsigned top, unsigned right, unsigned bottom)
{
    struct aircraft_box best = {-32768, 0u, 0u, 0u, 0u};
    int half = (int)(stride >> 1u);
    int scale = (int)(stride << 1u);
    for (unsigned y = 0; y < gh; ++y) {
        const int16_t *row = map + y * gw * 8u;
        for (unsigned x = 0; x < gw; ++x) {
            const int16_t *v = row + x * 8u;
            int sc = (int)v[0];
            if (sc <= best.score) continue;
            int dx = ((scale * aircraft_sig_q7((int)v[1]) + 64) >> 7) - half;
            int dy = ((scale * aircraft_sig_q7((int)v[2]) + 64) >> 7) - half;
            unsigned px = (unsigned)bird_ts_clamp((int)(stride * x) + dx, 1, AIRCRAFT_FRAME_W - 2);
            unsigned py = (unsigned)bird_ts_clamp((int)(stride * y) + dy, 1, AIRCRAFT_FRAME_H - 2);
            if (px < left || px >= right || py < top || py >= bottom) continue;
            unsigned bw = (unsigned)bird_ts_clamp(aircraft_ext((int)v[3], ext_lut), 4, AIRCRAFT_FRAME_W - 1);
            unsigned bh = (unsigned)bird_ts_clamp(aircraft_ext((int)v[4], ext_lut), 4, AIRCRAFT_FRAME_H - 1);
            best.score = sc;
            best.x = px;
            best.y = py;
            best.width = bw;
            best.height = bh;
        }
    }
    return best;
}

#if defined(Z72_SUBJECT_AF_SLAVE) && defined(Z72_BIRD_S4)
struct aircraft_par_ctx {
    const unsigned char *frame;
    const unsigned char *lower_pixels;
    unsigned stage;
};

static void aircraft_half(void *raw, unsigned lower)
{
    const struct aircraft_par_ctx *c = (const struct aircraft_par_ctx *)raw;
    const struct bird_ts_layer *L = aircraft_layers;
    switch (c->stage) {
    case 0u: {
        const unsigned char *src = lower ? c->lower_pixels : c->frame;
        aircraft_s4_stem_rows(src, aircraft_ws.main.s4_b + lower * 32u * 96u * 12u, 32u);
        break;
    }
    case 1u: {
        unsigned y0 = lower * 32u;
        bird_ts_conv_dw_rows(aircraft_ws.main.s4_b, aircraft_ws.scratch.s4_a, 96u, 64u, &L[1], y0, y0 + 32u);
        break;
    }
    case 2u: {
        unsigned y0 = lower * 16u;
        unsigned off12 = y0 * 48u * 12u;
        unsigned off24 = y0 * 48u * 24u;
        bird_ts_conv_dw_rows(aircraft_ws.scratch.s4_a, aircraft_ws.main.s.p3_tmp, 96u, 64u, &L[2], y0, y0 + 16u);
        bird_ts_conv_pw(aircraft_ws.main.s.p3_tmp + off12, aircraft_ws.main.s.p3 + off24, 48u, 16u, &L[3], 1);
        break;
    }
    case 3u: {
        unsigned y0 = lower * 8u;
        unsigned off24 = y0 * 24u * 24u;
        unsigned off32 = y0 * 24u * 32u;
        bird_ts_conv_dw_rows(aircraft_ws.main.s.p3, aircraft_ws.scratch.net.t0, 48u, 32u, &L[4], y0, y0 + 8u);
        bird_ts_conv_pw(aircraft_ws.scratch.net.t0 + off24, aircraft_ws.scratch.net.p4 + off32, 24u, 8u, &L[5], 1);
        break;
    }
    case 4u: {
        unsigned y0 = lower * 8u;
        unsigned off32 = y0 * 24u * 32u;
        unsigned off48 = y0 * 24u * 48u;
        bird_ts_conv_dw_rows(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t1, 24u, 16u, &L[6], y0, y0 + 8u);
        bird_ts_conv_pw(aircraft_ws.scratch.net.t1 + off32, aircraft_ws.scratch.net.t0 + off48, 24u, 8u, &L[7], 1);
        bird_ts_conv_pw(aircraft_ws.scratch.net.t0 + off48, aircraft_ws.scratch.net.t1 + off32, 24u, 8u, &L[8], 1);
        break;
    }
    case 5u: {
        unsigned off48 = lower * 4u * 12u * 48u;
        unsigned off64 = lower * 4u * 12u * 64u;
        bird_ts_conv_pw(aircraft_ws.scratch.net.t0 + off48, aircraft_ws.scratch.net.t2 + off64, 12u, 4u, &L[12], 1);
        bird_ts_conv_pw(aircraft_ws.scratch.net.t2 + off64, aircraft_ws.scratch.net.t0 + off48, 12u, 4u, &L[13], 1);
        bird_ts_add_sat(aircraft_ws.scratch.net.p5 + off48, aircraft_ws.scratch.net.t0 + off48, 4u * 12u * 48u);
        break;
    }
    case 6u: {
        /* out_p3 is unused until L[23]; keep L[15]/L[16]/L[17] slices strictly disjoint across halves. */
        unsigned off48 = lower * 2u * 6u * 48u;
        unsigned off96 = lower * 2u * 6u * 96u;
        int16_t *t_exp = aircraft_ws.main.s.out_p3 + off96;
        int16_t *t_mid = aircraft_ws.main.s.out_p3 + 4u * 6u * 96u + off96;
        bird_ts_conv_pw_tiled(aircraft_ws.scratch.net.t0 + off48, t_exp, 6u, 2u, &L[15], 1);
        bird_ts_conv_pw_tiled(t_exp, t_mid, 6u, 2u, &L[16], 1);
        bird_ts_conv_pw_tiled(t_mid, aircraft_ws.scratch.net.t1 + off48, 6u, 2u, &L[17], 1);
        break;
    }
    case 7u: {
        unsigned y0 = lower * 8u;
        unsigned off32 = y0 * 24u * 32u;
        unsigned off8 = y0 * 24u * 8u;
        bird_ts_conv_dw_rows(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t1, 24u, 16u, &L[19], y0, y0 + 8u);
        bird_ts_conv_pw(aircraft_ws.scratch.net.t1 + off32, aircraft_ws.scratch.net.t0 + off8, 24u, 8u, &L[20], 0);
        break;
    }
    case 8u: {
        unsigned y0 = lower * 8u;
        unsigned off32 = y0 * 24u * 32u;
        unsigned off24 = y0 * 24u * 24u;
        bird_ts_conv_pw(aircraft_ws.scratch.net.t1 + off32, aircraft_ws.scratch.net.t0 + off24, 24u, 8u, &L[21], 1);
        bird_ts_upadd_sat(aircraft_ws.main.s.p3 + (lower * 16u) * 48u * 24u,
                          aircraft_ws.scratch.net.t0 + off24, 48u, 16u, 24u);
        break;
    }
    case 9u: {
        unsigned y0 = lower * 16u;
        unsigned off24 = y0 * 48u * 24u;
        unsigned off8 = y0 * 48u * 8u;
        bird_ts_conv_dw_rows(aircraft_ws.main.s.p3, aircraft_ws.scratch.p3_f, 48u, 32u, &L[22], y0, y0 + 16u);
        bird_ts_conv_pw(aircraft_ws.scratch.p3_f + off24, aircraft_ws.main.s.out_p3 + off8, 48u, 16u, &L[23], 0);
        break;
    }
    }
}
#endif

static struct aircraft_box aircraft_propose(const unsigned char *frame,
                                            unsigned left, unsigned top, unsigned right, unsigned bottom)
{
    const struct bird_ts_layer *L = aircraft_layers;
#if defined(Z72_SUBJECT_AF_SLAVE) && defined(Z72_BIRD_S4)
    struct aircraft_box empty = {-32768, 0u, 0u, 0u, 0u};
    int dual_ready = 0;
    if (!z72_slave_parallel_begin(&aircraft_ws, &dual_ready, 0)) return empty;
    /* Static storage stays valid if a timed-out helper resumes after return. */
    static struct aircraft_par_ctx ctx;
    ctx.frame = frame;
    if (dual_ready) {
        /* Copy lower half (128x384 = 49,152 B <= s4_a 147,456 B) so a timed-out
         * helper never reads the shared mailbox after this frame returns. */
        const unsigned char *src_b = frame + 128u * AIRCRAFT_FRAME_W;
        unsigned char *dst_b = (unsigned char *)aircraft_ws.scratch.s4_a;
        if (!((uintptr_t)src_b & 3u)) {
            bird_word *dst = (bird_word *)dst_b;
            const bird_word *src = (const bird_word *)src_b;
            for (unsigned i = 0; i < (128u * AIRCRAFT_FRAME_W) / sizeof(*dst); ++i) dst[i] = src[i];
        } else {
            for (unsigned i = 0; i < 128u * AIRCRAFT_FRAME_W; ++i) dst_b[i] = src_b[i];
        }
        ctx.lower_pixels = dst_b;
    } else {
        ctx.lower_pixels = frame + 128u * AIRCRAFT_FRAME_W;
    }

    ctx.stage = 0u;
    if (!z72_slave_parallel_split(&aircraft_ws, aircraft_half, &ctx, 64u, 0)) return empty;
    ctx.stage = 1u;
    if (!z72_slave_parallel_split(&aircraft_ws, aircraft_half, &ctx, 64u, 0)) return empty;
    ctx.stage = 2u;
    if (!z72_slave_parallel_split(&aircraft_ws, aircraft_half, &ctx, 32u, 0)) return empty;
    ctx.stage = 3u;
    if (!z72_slave_parallel_split(&aircraft_ws, aircraft_half, &ctx, 16u, 0)) return empty;
    ctx.stage = 4u;
    if (!z72_slave_parallel_split(&aircraft_ws, aircraft_half, &ctx, 16u, 0)) return empty;
    bird_ts_add_sat(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t1, 24u * 16u * 32u);

    bird_ts_conv_dw(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t0, 24u, 16u, &L[9]);
    bird_ts_conv_pw(aircraft_ws.scratch.net.t0, aircraft_ws.scratch.net.p5, 12u, 8u, &L[10], 1);
    bird_ts_conv_dw(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t0, 12u, 8u, &L[11]);

    ctx.stage = 5u;
    if (!z72_slave_parallel_split(&aircraft_ws, aircraft_half, &ctx, 8u, 0)) return empty;

    bird_ts_conv_dw(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t0, 12u, 8u, &L[14]);

    ctx.stage = 6u;
    if (!z72_slave_parallel_split(&aircraft_ws, aircraft_half, &ctx, 4u, 0)) return empty;

    bird_ts_upadd_sat(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t1, 12u, 8u, 48u);
    bird_ts_conv_pw(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t0, 12u, 8u, &L[18], 1);
    bird_ts_upadd_sat(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t0, 24u, 16u, 32u);

    ctx.stage = 7u;
    if (!z72_slave_parallel_split(&aircraft_ws, aircraft_half, &ctx, 16u, 0)) return empty;
    struct aircraft_box p4 = aircraft_decode_grid(aircraft_ws.scratch.net.t0, 24u, 16u, 16u,
                                                  aircraft_ext_p4_lut, left, top, right, bottom);

    ctx.stage = 8u;
    if (!z72_slave_parallel_split(&aircraft_ws, aircraft_half, &ctx, 16u, 0)) return empty;
    ctx.stage = 9u;
    if (!z72_slave_parallel_split(&aircraft_ws, aircraft_half, &ctx, 32u, 0)) return empty;
    struct aircraft_box p3 = aircraft_decode_grid(aircraft_ws.main.s.out_p3, 48u, 32u, 8u,
                                                  aircraft_ext_p3_lut, left, top, right, bottom);
#else
    aircraft_s4_stem_rows(frame, aircraft_ws.main.s4_b, 64u);
    bird_ts_conv_dw(aircraft_ws.main.s4_b, aircraft_ws.scratch.s4_a, 96u, 64u, &L[1]);

    bird_ts_conv_dw(aircraft_ws.scratch.s4_a, aircraft_ws.main.s.p3_tmp, 96u, 64u, &L[2]);
    bird_ts_conv_pw(aircraft_ws.main.s.p3_tmp, aircraft_ws.main.s.p3, 48u, 32u, &L[3], 1);

    bird_ts_conv_dw(aircraft_ws.main.s.p3, aircraft_ws.scratch.net.t0, 48u, 32u, &L[4]);
    bird_ts_conv_pw(aircraft_ws.scratch.net.t0, aircraft_ws.scratch.net.p4, 24u, 16u, &L[5], 1);

    bird_ts_conv_dw(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t1, 24u, 16u, &L[6]);
    bird_ts_conv_pw(aircraft_ws.scratch.net.t1, aircraft_ws.scratch.net.t0, 24u, 16u, &L[7], 1);
    bird_ts_conv_pw(aircraft_ws.scratch.net.t0, aircraft_ws.scratch.net.t1, 24u, 16u, &L[8], 1);
    bird_ts_add_sat(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t1, 24u * 16u * 32u);

    bird_ts_conv_dw(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t0, 24u, 16u, &L[9]);
    bird_ts_conv_pw(aircraft_ws.scratch.net.t0, aircraft_ws.scratch.net.p5, 12u, 8u, &L[10], 1);

    bird_ts_conv_dw(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t0, 12u, 8u, &L[11]);
    bird_ts_conv_pw(aircraft_ws.scratch.net.t0, aircraft_ws.scratch.net.t2, 12u, 8u, &L[12], 1);
    bird_ts_conv_pw(aircraft_ws.scratch.net.t2, aircraft_ws.scratch.net.t0, 12u, 8u, &L[13], 1);
    bird_ts_add_sat(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t0, 12u * 8u * 48u);

    bird_ts_conv_dw(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t0, 12u, 8u, &L[14]);
    bird_ts_conv_pw_tiled(aircraft_ws.scratch.net.t0, aircraft_ws.scratch.net.t1, 6u, 4u, &L[15], 1);
    bird_ts_conv_pw_tiled(aircraft_ws.scratch.net.t1, aircraft_ws.scratch.net.t0, 6u, 4u, &L[16], 1);
    bird_ts_conv_pw_tiled(aircraft_ws.scratch.net.t0, aircraft_ws.scratch.net.t1, 6u, 4u, &L[17], 1);
    bird_ts_upadd_sat(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t1, 12u, 8u, 48u);

    bird_ts_conv_pw(aircraft_ws.scratch.net.p5, aircraft_ws.scratch.net.t0, 12u, 8u, &L[18], 1);
    bird_ts_upadd_sat(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t0, 24u, 16u, 32u);
    bird_ts_conv_dw(aircraft_ws.scratch.net.p4, aircraft_ws.scratch.net.t1, 24u, 16u, &L[19]);

    bird_ts_conv_pw(aircraft_ws.scratch.net.t1, aircraft_ws.scratch.net.t0, 24u, 16u, &L[20], 0);
    struct aircraft_box p4 = aircraft_decode_grid(aircraft_ws.scratch.net.t0, 24u, 16u, 16u,
                                                  aircraft_ext_p4_lut, left, top, right, bottom);

    bird_ts_conv_pw(aircraft_ws.scratch.net.t1, aircraft_ws.scratch.net.t0, 24u, 16u, &L[21], 1);
    bird_ts_upadd_sat(aircraft_ws.main.s.p3, aircraft_ws.scratch.net.t0, 48u, 32u, 24u);

    bird_ts_conv_dw(aircraft_ws.main.s.p3, aircraft_ws.scratch.p3_f, 48u, 32u, &L[22]);
    bird_ts_conv_pw(aircraft_ws.scratch.p3_f, aircraft_ws.main.s.out_p3, 48u, 32u, &L[23], 0);
    struct aircraft_box p3 = aircraft_decode_grid(aircraft_ws.main.s.out_p3, 48u, 32u, 8u,
                                                  aircraft_ext_p3_lut, left, top, right, bottom);
#endif

    if (p4.score > -32768) {
        int p4_adj = p4.score + AIRCRAFT_P4_OFF_Q9;
        if (p3.score == -32768 || p4_adj > p3.score) {
            p4.score = p4_adj;
            return p4;
        }
    }
    return p3;
}
#endif /* Z72_AIRCRAFT_MODEL_H */
