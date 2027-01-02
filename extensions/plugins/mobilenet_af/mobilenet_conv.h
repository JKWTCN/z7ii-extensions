/* SPDX-License-Identifier: MIT */
/* MobileNetV2-FPN pure-integer Q9 inference kernels (ARMv7-A Cortex-A7).
 *
 * Adapted from MobileNetV2 inverted residual bottlenecks (Sandler et al., CVPR 2018)
 * and Feature Pyramid Networks (Lin et al., CVPR 2017) for integer-only execution
 * without NEON/VFP or heap allocation. Uses bird_dot4() (ARMv7-A smlad, MIT) for
 * all 4-channel-aligned pointwise convolutions and an exact int32 scalar fallback
 * for non-4-aligned stem layers.
 */
#ifndef Z72_MOBILENET_CONV_H
#define Z72_MOBILENET_CONV_H

#include <stdint.h>
#include "../bird_af/bird_dot4.h"

#define MBNET_Q9_RELU6_MAX 3072  /* 6 * 512 */
#define MBNET_Q9_RELU_MAX  8191
#define MBNET_Q9_LIN_MIN  (-8192)
#define MBNET_Q9_LIN_MAX   8191

enum {
    MBNET_ACT_LINEAR = 0,
    MBNET_ACT_RELU   = 1,
    MBNET_ACT_RELU6  = 2,
};

struct mbnet_layer {
    const int16_t *weights;
    const int32_t *bias;
    unsigned in, out, kernel, stride, depthwise, weight_shift, dot4_layout;
};

static inline int16_t mbnet_act(int32_t v, int act_mode, uint32_t *sat_cnt)
{
    int32_t lo = (act_mode == MBNET_ACT_LINEAR) ? MBNET_Q9_LIN_MIN : 0;
    int32_t hi = (act_mode == MBNET_ACT_RELU6)  ? MBNET_Q9_RELU6_MAX : MBNET_Q9_RELU_MAX;
    if (v < lo) {
        if (sat_cnt && act_mode == MBNET_ACT_LINEAR) (*sat_cnt)++;
        return (int16_t)lo;
    }
    if (v > hi) {
        if (sat_cnt) (*sat_cnt)++;
        return (int16_t)hi;
    }
    return (int16_t)v;
}

/* Exact Q9 pointwise 1x1 conv matching q9_conv_ste() round-half-up:
 *   dst = act((dot + (1 << (sh - 1))) >> sh)
 * Uses bird_dot4() interleaved [cout/4, cin/2, 4, 2] layout when dot4_layout != 0,
 * and plain [cout, cin] layout otherwise (for 10-ch stem/s3 layers). */
static inline void mbnet_conv_pw(const int16_t *src, int16_t *dst,
                                   unsigned width, unsigned height,
                                   const struct mbnet_layer *layer,
                                   int act_mode, uint32_t *sat_cnt)
{
    unsigned in = layer->in, out = layer->out, shift = layer->weight_shift;
    int32_t round = (int32_t)(1u << (shift - 1u));
    unsigned npix = width * height;

    if (layer->dot4_layout) {
        unsigned groups = in >> 2u;
        for (unsigned i = 0u; i < npix; ++i) {
            const int16_t *pixel = src + i * in;
            int16_t *output = dst + i * out;
            for (unsigned c = 0u; c < out; c += 4u) {
                const int32_t *b = layer->bias + c;
                int sums[4] = { b[0], b[1], b[2], b[3] };
                bird_dot4(pixel, layer->weights + c * in, groups, sums);
                output[c]      = mbnet_act((sums[0] + round) >> shift, act_mode, sat_cnt);
                output[c + 1u] = mbnet_act((sums[1] + round) >> shift, act_mode, sat_cnt);
                output[c + 2u] = mbnet_act((sums[2] + round) >> shift, act_mode, sat_cnt);
                output[c + 3u] = mbnet_act((sums[3] + round) >> shift, act_mode, sat_cnt);
            }
        }
    } else {
        for (unsigned i = 0u; i < npix; ++i) {
            const int16_t *pixel = src + i * in;
            int16_t *output = dst + i * out;
            for (unsigned o = 0u; o < out; ++o) {
                int32_t acc = layer->bias[o];
                const int16_t *w = layer->weights + o * in;
                for (unsigned c = 0u; c < in; ++c) {
                    acc += (int32_t)pixel[c] * (int32_t)w[c];
                }
                output[o] = mbnet_act((acc + round) >> shift, act_mode, sat_cnt);
            }
        }
    }
}

static inline void mbnet_dw_border_px(const int16_t *src, int16_t *output,
                                        unsigned width, unsigned height,
                                        unsigned sy, unsigned sx,
                                        unsigned in, unsigned shift, int32_t round,
                                        const int16_t *weights, const int32_t *bias,
                                        const int16_t *zero, int act_mode,
                                        uint32_t *sat_cnt)
{
    const int16_t *p[9];
    for (int dy = -1; dy <= 1; ++dy) {
        unsigned yy = sy + (unsigned)dy;
        const int16_t *row = (yy < height) ? src + yy * width * in : (const int16_t *)0;
        for (int dx = -1; dx <= 1; ++dx) {
            unsigned xx = sx + (unsigned)dx;
            p[3 * (dy + 1) + (dx + 1)] = (row && xx < width) ? row + xx * in : zero;
        }
    }
#if defined(__arm__)
    for (unsigned c = 0u; c < in; c += 2u) {
        int32_t lo = bias[c], hi = bias[c + 1u];
        const int16_t *w = weights + c;
        for (unsigned tap = 0u; tap < 9u; ++tap) {
            bird_word a = *(const bird_word *)(p[tap] + c);
            bird_word b = *(const bird_word *)(w + tap * in);
            __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
        }
        output[c]      = mbnet_act((lo + round) >> shift, act_mode, sat_cnt);
        output[c + 1u] = mbnet_act((hi + round) >> shift, act_mode, sat_cnt);
    }
#else
    for (unsigned c = 0u; c < in; ++c) {
        int32_t acc = bias[c];
        for (unsigned tap = 0u; tap < 9u; ++tap) {
            acc += (int32_t)p[tap][c] * (int32_t)weights[tap * in + c];
        }
        output[c] = mbnet_act((acc + round) >> shift, act_mode, sat_cnt);
    }
#endif
}

/* 3x3 depthwise conv supporting even channels <= 72, stride 1 or 2, [9, C] layout. */
static inline void mbnet_conv_dw(const int16_t *src, int16_t *dst,
                                   unsigned width, unsigned height,
                                   const struct mbnet_layer *layer,
                                   int act_mode, uint32_t *sat_cnt)
{
    static _Alignas(4) const int16_t zero[72] = {0};
    unsigned in = layer->in, step = layer->stride, shift = layer->weight_shift;
    unsigned ow = width >> (step - 1u), oh = height >> (step - 1u);
    int32_t round = (int32_t)(1u << (shift - 1u));
    const int16_t *weights = layer->weights;
    const int32_t *bias = layer->bias;
    unsigned row_s = width * in;

    for (unsigned y = 0u; y < oh; ++y) {
        unsigned sy = y * step;
        int16_t *dst_row = dst + y * ow * in;
        if (sy == 0u || sy + 1u >= height) {
            for (unsigned x = 0u; x < ow; ++x) {
                mbnet_dw_border_px(src, dst_row + x * in, width, height, sy, x * step,
                                     in, shift, round, weights, bias, zero, act_mode, sat_cnt);
            }
            continue;
        }
        mbnet_dw_border_px(src, dst_row, width, height, sy, 0u,
                             in, shift, round, weights, bias, zero, act_mode, sat_cnt);
        unsigned x_end = (step == 1u)
            ? (ow > 1u ? ow - 1u : 1u)
            : ((ow * 2u - 1u < width) ? ow : (ow > 1u ? ow - 1u : 1u));
        const int16_t *r0_base = src + (sy - 1u) * row_s;

        for (unsigned x = 1u; x < x_end; ++x) {
            unsigned off = (x * step) * in;
            const int16_t *r0 = r0_base + off;
            const int16_t *r1 = r0 + row_s;
            const int16_t *r2 = r1 + row_s;
            int16_t *out = dst_row + x * in;
#if defined(__arm__)
            for (unsigned c = 0u; c < in; c += 2u) {
                int32_t lo = bias[c] + round, hi = bias[c + 1u] + round;
                const int16_t *wc = weights + c;
                bird_word a, b;
                a = *(const bird_word *)(r0 - in + c); b = *(const bird_word *)(wc);            __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(r0      + c); b = *(const bird_word *)(wc + in);       __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(r0 + in + c); b = *(const bird_word *)(wc + 2u * in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(r1 - in + c); b = *(const bird_word *)(wc + 3u * in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(r1      + c); b = *(const bird_word *)(wc + 4u * in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(r1 + in + c); b = *(const bird_word *)(wc + 5u * in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(r2 - in + c); b = *(const bird_word *)(wc + 6u * in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(r2      + c); b = *(const bird_word *)(wc + 7u * in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                a = *(const bird_word *)(r2 + in + c); b = *(const bird_word *)(wc + 8u * in);  __asm__("smlabb %0, %2, %3, %0\n\tsmlatt %1, %2, %3, %1" : "+&r"(lo), "+&r"(hi) : "r"(a), "r"(b));
                out[c]      = mbnet_act(lo >> shift, act_mode, sat_cnt);
                out[c + 1u] = mbnet_act(hi >> shift, act_mode, sat_cnt);
            }
#else
            for (unsigned c = 0u; c < in; ++c) {
                int32_t acc = bias[c] + round;
                const int16_t *wc = weights + c;
                acc += (int32_t)(r0 - in)[c] * (int32_t)wc[0];
                acc += (int32_t)r0[c]           * (int32_t)wc[in];
                acc += (int32_t)r0[c + in]      * (int32_t)wc[2u * in];
                acc += (int32_t)(r1 - in)[c] * (int32_t)wc[3u * in];
                acc += (int32_t)r1[c]           * (int32_t)wc[4u * in];
                acc += (int32_t)r1[c + in]      * (int32_t)wc[5u * in];
                acc += (int32_t)(r2 - in)[c] * (int32_t)wc[6u * in];
                acc += (int32_t)r2[c]           * (int32_t)wc[7u * in];
                acc += (int32_t)r2[c + in]      * (int32_t)wc[8u * in];
                out[c] = mbnet_act(acc >> shift, act_mode, sat_cnt);
            }
#endif
        }
        if (step == 1u && ow > 1u) {
            mbnet_dw_border_px(src, dst_row + (ow - 1u) * in, width, height, sy, ow - 1u,
                                 in, shift, round, weights, bias, zero, act_mode, sat_cnt);
        } else if (x_end < ow) {
            for (unsigned x = x_end; x < ow; ++x) {
                mbnet_dw_border_px(src, dst_row + x * in, width, height, sy, x * step,
                                     in, shift, round, weights, bias, zero, act_mode, sat_cnt);
            }
        }
    }
}

static inline void mbnet_add_res_hwc(int16_t *dst, const int16_t *src, unsigned n)
{
    for (unsigned i = 0u; i < n; ++i) {
        int32_t s = (int32_t)dst[i] + (int32_t)src[i];
        if (s > 32767) s = 32767;
        else if (s < -32768) s = -32768;
        dst[i] = (int16_t)s;
    }
}

/* Nearest-neighbor 2x upsample + exact int16 add (linear, clamped to int16). */
static inline void mbnet_up2_add_hwc(int16_t *dst, const int16_t *src,
                                       unsigned sw, unsigned sh, unsigned ch)
{
    unsigned dw = sw << 1u;
    for (unsigned sy = 0u; sy < sh; ++sy) {
        unsigned dy0 = sy << 1u;
        for (unsigned sx = 0u; sx < sw; ++sx) {
            unsigned dx0 = sx << 1u;
            const int16_t *sp = src + (sy * sw + sx) * ch;
            int16_t *d00 = dst + (dy0 * dw + dx0) * ch;
            int16_t *d01 = d00 + ch;
            int16_t *d10 = d00 + dw * ch;
            int16_t *d11 = d10 + ch;
            for (unsigned c = 0u; c < ch; ++c) {
                int32_t s = (int32_t)sp[c];
                int32_t v;
                v = (int32_t)d00[c] + s; d00[c] = (int16_t)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
                v = (int32_t)d01[c] + s; d01[c] = (int16_t)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
                v = (int32_t)d10[c] + s; d10[c] = (int16_t)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
                v = (int32_t)d11[c] + s; d11[c] = (int16_t)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
            }
        }
    }
}

#endif /* Z72_MOBILENET_CONV_H */
