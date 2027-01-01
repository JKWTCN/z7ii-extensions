/* SPDX-License-Identifier: MIT */
/* Unified-S1 v12 features with a frame classifier. */
#include "unified_af.h"
#include "class_weights.h"
#include "unified_s1_v12_weights.h"
#include "work_buffer.h"

#define UNI_IMG_W 384u
#define UNI_S8_W   48u
#define UNI_S8_H   32u
#define UNI_P4_W   24u
#define UNI_P4_H   16u
#define UNI_P5_W   12u
#define UNI_P5_H    8u
#define UNI_P6_W    6u
#define UNI_P6_H    4u

struct activations {
    _Alignas(4) int16_t buf_s8[UNI_S8_W * UNI_S8_H * 8u];
    _Alignas(4) int16_t buf_p3[UNI_S8_W * UNI_S8_H * 24u];
    _Alignas(4) int16_t buf_p4[UNI_P4_W * UNI_P4_H * 36u];
    _Alignas(4) int16_t buf_p5[UNI_P5_W * UNI_P5_H * 40u];
    _Alignas(4) int16_t buf_tmp_a[UNI_S8_W * UNI_S8_H * 24u];
    _Alignas(4) int16_t buf_tmp_b[UNI_S8_W * UNI_S8_H * 12u];
    _Alignas(4) int16_t buf_head[UNI_S8_W * UNI_S8_H * 8u];
};

static inline int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static void add_relu_hwc(int16_t *dst, const int16_t *src, unsigned n)
{
    unsigned i = 0;
#if defined(__arm__)
    for (; i + 1u < n; i += 2u) {
        bird_word a = *(const bird_word *)(src + i);
        bird_word b = *(const bird_word *)(dst + i);
        __asm__("uadd16 %0, %0, %1\n\tusat16 %0, #13, %0" : "+r"(b) : "r"(a) : "cc");
        *(bird_word *)(dst + i) = b;
    }
#endif
    for (; i < n; ++i) {
        dst[i] = bird_ts_act((int)dst[i] + (int)src[i], 1);
    }
}

static void up2_add_relu_hwc(int16_t *dst, const int16_t *src,
                             unsigned sw, unsigned sh, unsigned ch)
{
    unsigned dw = sw << 1u;
    for (unsigned sy = 0; sy < sh; ++sy) {
        unsigned dy0 = sy << 1u;
        for (unsigned sx = 0; sx < sw; ++sx) {
            unsigned dx0 = sx << 1u;
            const int16_t *sp = src + (sy * sw + sx) * ch;
            int16_t *d00 = dst + (dy0 * dw + dx0) * ch;
            int16_t *d01 = d00 + ch;
            int16_t *d10 = d00 + dw * ch;
            int16_t *d11 = d10 + ch;
            unsigned c = 0;
#if defined(__arm__)
            for (; c + 1u < ch; c += 2u) {
                bird_word s = *(const bird_word *)(sp + c);
                bird_word v0 = *(const bird_word *)(d00 + c);
                bird_word v1 = *(const bird_word *)(d01 + c);
                bird_word v2 = *(const bird_word *)(d10 + c);
                bird_word v3 = *(const bird_word *)(d11 + c);
                __asm__("uadd16 %0, %0, %4\n\tusat16 %0, #13, %0\n\t"
                        "uadd16 %1, %1, %4\n\tusat16 %1, #13, %1\n\t"
                        "uadd16 %2, %2, %4\n\tusat16 %2, #13, %2\n\t"
                        "uadd16 %3, %3, %4\n\tusat16 %3, #13, %3"
                        : "+&r"(v0), "+&r"(v1), "+&r"(v2), "+&r"(v3)
                        : "r"(s) : "cc");
                *(bird_word *)(d00 + c) = v0;
                *(bird_word *)(d01 + c) = v1;
                *(bird_word *)(d10 + c) = v2;
                *(bird_word *)(d11 + c) = v3;
            }
#endif
            for (; c < ch; ++c) {
                int s = (int)sp[c];
                d00[c] = bird_ts_act((int)d00[c] + s, 1);
                d01[c] = bird_ts_act((int)d01[c] + s, 1);
                d10[c] = bird_ts_act((int)d10[c] + s, 1);
                d11[c] = bird_ts_act((int)d11[c] + s, 1);
            }
        }
    }
}

#if defined(__arm__)
static inline unsigned unified_byte_reduce(bird_word value, int maximum)
{
    unsigned res = value & 255u;
    for (unsigned s = 8u; s < 32u; s += 8u) {
        unsigned b = (value >> s) & 255u;
        res = maximum ? (b > res ? b : res) : (b < res ? b : res);
    }
    return res;
}
#endif

/* Bit-exact 8ch S8 extractor matching PR #65 extract_s8_features_int() in HWC layout. */
static void unified_s8_input(const unsigned char *gray384x256, int16_t *out_s8_q9)
{
    for (unsigned cy = 0; cy < UNI_S8_H; ++cy) {
        unsigned by = cy << 3u;
        for (unsigned cx = 0; cx < UNI_S8_W; ++cx) {
            unsigned bx = cx << 3u;
            const unsigned char *p = gray384x256 + by * UNI_IMG_W + bx;
            int32_t q0, q1, q2, q3, hi, lo;
#if defined(__arm__)
            if (!((uintptr_t)gray384x256 & 3u)) {
                bird_word vlo = 0xffffffffu, vhi = 0u;
                int32_t qs[4];
                for (unsigned i = 0u; i < 4u; ++i) {
                    const unsigned char *q = p + (i >> 1u) * (4u * UNI_IMG_W) + (i & 1u) * 4u;
                    unsigned total = 0u;
                    for (unsigned yy = 0u; yy < 4u; ++yy) {
                        bird_word v = *(const bird_word *)(q + yy * UNI_IMG_W), tmp;
                        __asm__("usada8 %[total], %[val], %[zero], %[total]\n\t"
                                "usub8  %[tmp], %[val], %[lo]\n\t"
                                "sel    %[lo], %[lo], %[val]\n\t"
                                "usub8  %[tmp], %[val], %[hi]\n\t"
                                "sel    %[hi], %[val], %[hi]"
                                : [total] "+&r"(total), [lo] "+&r"(vlo), [hi] "+&r"(vhi), [tmp] "=&r"(tmp)
                                : [val] "r"(v), [zero] "r"(0u) : "cc");
                    }
                    qs[i] = (int32_t)(total >> 2u) - 512;
                }
                q0 = qs[0]; q1 = qs[1]; q2 = qs[2]; q3 = qs[3];
                lo = (int32_t)unified_byte_reduce(vlo, 0);
                hi = (int32_t)unified_byte_reduce(vhi, 1);
            } else
#endif
            {
                int32_t qs[4] = {0, 0, 0, 0};
                hi = 0; lo = 255;
                for (unsigned y = 0; y < 8u; ++y) {
                    const unsigned char *row = p + y * UNI_IMG_W;
                    unsigned qy = (y >> 2u) << 1u;
                    for (unsigned x = 0; x < 8u; ++x) {
                        int32_t px = (int32_t)row[x];
                        qs[qy | (x >> 2u)] += px;
                        if (px > hi) hi = px;
                        if (px < lo) lo = px;
                    }
                }
                q0 = (qs[0] >> 2) - 512;
                q1 = (qs[1] >> 2) - 512;
                q2 = (qs[2] >> 2) - 512;
                q3 = (qs[3] >> 2) - 512;
            }
            int32_t ch4 = 4 * (hi - lo);
            int32_t ch5 = clamp_i32(((q1 + q3) - (q0 + q2)) >> 1, -512, 511);
            int32_t ch6 = clamp_i32(((q2 + q3) - (q0 + q1)) >> 1, -512, 511);
            int32_t ch7 = clamp_i32(((q0 + q1 + q2 + q3) >> 2) + 512 - 4 * lo, 0, 1020);
            int16_t *o = out_s8_q9 + (cy * UNI_S8_W + cx) * 8u;
            o[0] = (int16_t)q0; o[1] = (int16_t)q1; o[2] = (int16_t)q2; o[3] = (int16_t)q3;
            o[4] = (int16_t)ch4; o[5] = (int16_t)ch5; o[6] = (int16_t)ch6; o[7] = (int16_t)ch7;
        }
    }
}

static void unified_s1_forward(struct activations *a)
{
    bird_ts_conv_pw(a->buf_s8,     a->buf_tmp_a, UNI_S8_W, UNI_S8_H, &unified_s1_layers[0], 1);
    bird_ts_conv_dw(a->buf_tmp_a, a->buf_tmp_b, UNI_S8_W, UNI_S8_H, &unified_s1_layers[1]);
    bird_ts_conv_pw(a->buf_tmp_b, a->buf_p3,    UNI_S8_W, UNI_S8_H, &unified_s1_layers[2], 1);

    bird_ts_conv_dw(a->buf_p3,    a->buf_tmp_b, UNI_S8_W, UNI_S8_H, &unified_s1_layers[3]);
    bird_ts_conv_pw(a->buf_tmp_b, a->buf_p4,    UNI_P4_W, UNI_P4_H, &unified_s1_layers[4], 1);

    bird_ts_conv_dw(a->buf_p4,    a->buf_tmp_b, UNI_P4_W, UNI_P4_H, &unified_s1_layers[5]);
    bird_ts_conv_pw(a->buf_tmp_b, a->buf_p5,    UNI_P5_W, UNI_P5_H, &unified_s1_layers[6], 1);

    bird_ts_conv_dw(a->buf_p5,    a->buf_tmp_a, UNI_P5_W, UNI_P5_H, &unified_s1_layers[7]);
    bird_ts_conv_pw(a->buf_tmp_a, a->buf_tmp_b, UNI_P5_W, UNI_P5_H, &unified_s1_layers[8], 1);
    bird_ts_conv_pw(a->buf_tmp_b, a->buf_tmp_a, UNI_P5_W, UNI_P5_H, &unified_s1_layers[9], 1);
    add_relu_hwc(a->buf_p5, a->buf_tmp_a, UNI_P5_W * UNI_P5_H * 40u);

    bird_ts_conv_dw(a->buf_p5,          a->buf_tmp_a, UNI_P5_W, UNI_P5_H, &unified_s1_layers[10]);
    bird_ts_conv_pw_tiled(a->buf_tmp_a, a->buf_tmp_b, UNI_P6_W, UNI_P6_H, &unified_s1_layers[11], 1);
    bird_ts_conv_pw_tiled(a->buf_tmp_b, a->buf_tmp_a, UNI_P6_W, UNI_P6_H, &unified_s1_layers[12], 1);
    bird_ts_conv_pw_tiled(a->buf_tmp_a, a->buf_tmp_b, UNI_P6_W, UNI_P6_H, &unified_s1_layers[13], 1);
    up2_add_relu_hwc(a->buf_p5, a->buf_tmp_b, UNI_P6_W, UNI_P6_H, 40u);

    bird_ts_conv_pw(a->buf_p5, a->buf_tmp_a, UNI_P5_W, UNI_P5_H, &unified_s1_layers[14], 1);
    up2_add_relu_hwc(a->buf_p4, a->buf_tmp_a, UNI_P5_W, UNI_P5_H, 36u);
    bird_ts_conv_dw(a->buf_p4, a->buf_tmp_b, UNI_P4_W, UNI_P4_H, &unified_s1_layers[15]);

    bird_ts_conv_pw(a->buf_tmp_b, a->buf_tmp_a, UNI_P4_W, UNI_P4_H, &unified_s1_layers[16], 1);
    up2_add_relu_hwc(a->buf_p3, a->buf_tmp_a, UNI_P4_W, UNI_P4_H, 24u);
    bird_ts_conv_dw(a->buf_p3, a->buf_tmp_a, UNI_S8_W, UNI_S8_H, &unified_s1_layers[17]);

    bird_ts_conv_pw(a->buf_tmp_a, a->buf_head, UNI_S8_W, UNI_S8_H, &unified_s1_layers[18], 0);
}

/* Q9 log(sigmoid(x)) = min(x,0) - log(1 + exp(-abs(x))).
 * Interpolate the correction every 0.25 logit until it rounds to zero. */
static int log_probability(int x)
{
    static const uint16_t correction[]={
        355,295,243,198,160,129,103,82,65,51,40,32,25,19,15,12,9,7,6,4,3,3,2,2,1,1,1,1,0
    };
    unsigned v=x<0 ? -x : x,i=v>>7;
    int base=x<0 ? x : 0;
    if (i>=28) return base;
    return base-correction[i]+(((correction[i]-correction[i+1])*(int)(v&127u)+64)>>7);
}

/* Each level retains both distributed responses and local peaks. */
static void pool(const int16_t *src,unsigned width,unsigned channels,unsigned shift,
                 const struct z72_subject_af_roi *roi,int16_t *out)
{
    unsigned edge=(1u<<shift)-1u;
    unsigned x0=roi->left>>shift,y0=roi->top>>shift;
    unsigned x1=(roi->right+edge)>>shift,y1=(roi->bottom+edge)>>shift;
    unsigned count=(x1-x0)*(y1-y0);
    unsigned sums[40]={0};
    for (unsigned c=0;c<channels;++c) out[c]=0;
    for (unsigned y=y0;y<y1;++y) {
        for (unsigned x=x0;x<x1;++x) {
            const int16_t *p=src+(y*width+x)*channels;
            for (unsigned c=0;c<channels;++c) {
                sums[c]+=p[c];
                if (p[c]>out[c]) out[c]=p[c];
            }
        }
    }
    for (unsigned c=0;c<channels;++c) out[channels+c]=z72_subject_af_div(sums[c]+count/2,count);
}

static void classification_features(const struct activations *a,const struct z72_subject_af_roi *roi,int16_t *out)
{
    pool(a->buf_tmp_a,48,24,3,roi,out);
    pool(a->buf_tmp_b,24,36,4,roi,out+48);
    pool(a->buf_p5,12,40,5,roi,out+120);
    for (unsigned c=0;c<7;++c) out[200+c]=-32768;
    for (unsigned y=roi->top/8;y*8<roi->bottom;++y) {
        for (unsigned x=roi->left/8;x*8<roi->right;++x) {
            const int16_t *cell=a->buf_head+(y*48+x)*8;
            for (unsigned c=0;c<2;++c)
                if (cell[c]>out[200+c]) out[200+c]=cell[c];
            int bio=log_probability(cell[0]),rigid=log_probability(cell[1]);
            for (unsigned c=0;c<5;++c) {
                int score=(c<3 ? bio : rigid)+log_probability(cell[2+c]);
                if (score>out[202+c]) out[202+c]=score;
            }
        }
    }
}

static enum z72_subject_af_model class_head(const int16_t *input,enum z72_subject_af_model *verify)
{
    static const enum z72_subject_af_model models[UNI_CLASS_OUTPUTS]={
        Z72_SUBJECT_AF_PEOPLE,Z72_SUBJECT_AF_PET,Z72_SUBJECT_AF_BIRD,
        Z72_SUBJECT_AF_VEHICLE,Z72_SUBJECT_AF_AIRCRAFT,Z72_SUBJECT_AF_LOCAL
    };
    _Alignas(4) int16_t hidden[UNI_CLASS_HIDDEN];
    for (unsigned i=0;i<UNI_CLASS_HIDDEN;++i) {
        int sum=class_b0[i];
        const int16_t *weights=class_w0+i*UNI_CLASS_FEATURES;
#if defined(__arm__)
        if (!((uintptr_t)input & 3u)) {
            if (!((uintptr_t)weights & 3u)) {
                for (unsigned j=0;j<UNI_CLASS_FEATURES-1u;j+=2u) {
                    bird_word iv=*(const bird_word *)(input+j);
                    bird_word wv=*(const bird_word *)(weights+j);
                    __asm__("smlad %0, %1, %2, %0" : "+r"(sum) : "r"(iv), "r"(wv));
                }
                sum+=input[UNI_CLASS_FEATURES-1u]*weights[UNI_CLASS_FEATURES-1u];
            } else if (i>0u) {
                bird_word prev=*(const bird_word *)(weights-1);
                for (unsigned j=0;j<UNI_CLASS_FEATURES-1u;j+=2u) {
                    bird_word next=*(const bird_word *)(weights+j+1u);
                    bird_word wv=(prev>>16u)|(next<<16u);
                    bird_word iv=*(const bird_word *)(input+j);
                    __asm__("smlad %0, %1, %2, %0" : "+r"(sum) : "r"(iv), "r"(wv));
                    prev=next;
                }
                sum+=input[UNI_CLASS_FEATURES-1u]*(int16_t)(prev>>16u);
            } else {
                for (unsigned j=0;j<UNI_CLASS_FEATURES;++j) sum+=input[j]*weights[j];
            }
        } else
#endif
        {
            for (unsigned j=0;j<UNI_CLASS_FEATURES;++j) sum+=input[j]*weights[j];
        }
        hidden[i]=bird_ts_act((sum+128)>>8,1);
    }
    int best=INT32_MIN,second=INT32_MIN,aircraft=INT32_MIN;
    unsigned index=0;
    for (unsigned i=0;i<UNI_CLASS_OUTPUTS;++i) {
        int score=class_b1[i];
        const int16_t *weights=class_w1+i*UNI_CLASS_HIDDEN;
#if defined(__arm__)
        if (!((uintptr_t)weights & 3u)) {
            for (unsigned j=0;j<UNI_CLASS_HIDDEN;j+=2u) {
                bird_word hv=*(const bird_word *)(hidden+j);
                bird_word wv=*(const bird_word *)(weights+j);
                __asm__("smlad %0, %1, %2, %0" : "+r"(score) : "r"(hv), "r"(wv));
            }
        } else
#endif
        {
            for (unsigned j=0;j<UNI_CLASS_HIDDEN;++j) score+=hidden[j]*weights[j];
        }
        if (models[i]==Z72_SUBJECT_AF_AIRCRAFT) aircraft=score;
        if (score>best) {
            second=best;
            best=score;
            index=i;
        } else if (score>second) second=score;
    }
    /* Ask the aircraft specialist to settle an uncertain bird/background
     * decision. Scores are Q20. Require a close runner-up and plane score. */
    enum z72_subject_af_model model=models[index];
    if ((model==Z72_SUBJECT_AF_LOCAL || model==Z72_SUBJECT_AF_BIRD) &&
        best-second<=681574 && best-aircraft<=1572864) *verify=Z72_SUBJECT_AF_AIRCRAFT;
    return model;
}

static enum z72_subject_af_model classify(const unsigned char *pixels,const struct z72_subject_af_roi *roi,
                                         enum z72_subject_af_model *verify)
{
    if (roi->left>=roi->right || roi->top>=roi->bottom ||
        roi->right>Z72_SUBJECT_AF_WIDTH || roi->bottom>Z72_SUBJECT_AF_HEIGHT) return Z72_SUBJECT_AF_LOCAL;
    struct z72_buffer buffer={0};
    if (!z72_buffer_acquire(&buffer,sizeof(struct activations),Z72_LOCAL_ONLY)) return Z72_SUBJECT_AF_LOCAL;
    struct activations *a=(void *)buffer.data;
    _Alignas(4) int16_t input[UNI_CLASS_FEATURES];
    unified_s8_input(pixels,a->buf_s8);
    unified_s1_forward(a);
    classification_features(a,roi,input);
    z72_buffer_release(&buffer);
    return class_head(input,verify);
}

const struct z72_subject_af_detector unified_detector={.enabled=unified_af_enabled,.classify=classify};
