/* SPDX-License-Identifier: MIT */
/* Native C fixed-point replay for S4 17-layer joint pet (head @ stride 4 + body @ stride 8).
 * Uses the exact same bird_fixed_infer.h / bird_cascade_infer.h engine shipped on Z 7II.
 */
#define Z72_AF_FULL_FRAME
#define Z72_BIRD_JOINT
#define BIRD_JOINT_FINE 1
#define BIRD_JOINT_WEIGHTS "pet_fine_weights.h"
#include "bird_fixed_infer.h"

#if defined(_WIN32)
#define REPLAY_EXPORT __declspec(dllexport)
#else
#define REPLAY_EXPORT __attribute__((visibility("default")))
#endif

static int bird_fixed_parallel(const int16_t *src,int16_t *dst,unsigned w,unsigned h,
                               const struct bird_fixed_layer *layer,int relu)
{
    (void)src; (void)dst; (void)w; (void)h; (void)layer; (void)relu;
    return 0;
}

static unsigned pet_s4_offset(int logit)
{
    /* Round 4*sigmoid(logit/512) to [0..4] input pixels (stride 4). */
    static const int16_t th[]={-996,-262,263,997};
    unsigned o=0;
    while (o<4 && logit>=th[o]) ++o;
    return o;
}

static unsigned pet_s8_offset(int logit)
{
    /* Round 8*sigmoid(logit/512) to [0..8] input pixels (stride 8). */
    static const int16_t th[]={-1386,-750,-403,-128,129,404,751,1387};
    unsigned o=0;
    while (o<8 && logit>=th[o]) ++o;
    return o;
}

/* Output 10 int32_t: [head_score, hx, hy, hw, hh, body_score, bx, by, bw, bh] */
static void decode_joint(int32_t out[10])
{
    bird_cascade_forward(BIRD_FINE_W,BIRD_FINE_H,bird_joint_layers);
    bird_fixed_conv(bird_cascade_mid,bird_cascade_fine,BIRD_BODY_W,BIRD_BODY_H,bird_joint_layers+16,0);

    int h_score=-32768; unsigned hx=0,hy=0,hw=0,hh=0;
    for (unsigned y=0;y<BIRD_FINE_H;++y) for (unsigned x=0;x<BIRD_FINE_W;++x) {
        const int16_t *v=bird_cascade_output+8*(y*BIRD_FINE_W+x);
        if (v[0]<=h_score) continue;
        h_score=v[0];
        hx=(unsigned)bird_fixed_clamp((int)(4*x+pet_s4_offset(v[1])),0,BIRD_FRAME_W-1);
        hy=(unsigned)bird_fixed_clamp((int)(4*y+pet_s4_offset(v[2])),0,BIRD_FRAME_H-1);
        hw=(bird_cascade_extent(v[3])+1u)>>1;
        hh=(bird_cascade_extent(v[4])+1u)>>1;
    }

    int b_score=-32768; unsigned bx=0,by=0,bw=0,bh=0;
    for (unsigned y=0;y<BIRD_BODY_H;++y) for (unsigned x=0;x<BIRD_BODY_W;++x) {
        const int16_t *v=bird_cascade_fine+5*(y*BIRD_BODY_W+x);
        if (v[0]<=b_score) continue;
        b_score=v[0];
        bx=(unsigned)bird_fixed_clamp((int)(8*x+pet_s8_offset(v[1])),0,BIRD_FRAME_W-1);
        by=(unsigned)bird_fixed_clamp((int)(8*y+pet_s8_offset(v[2])),0,BIRD_FRAME_H-1);
        bw=bird_cascade_extent(v[3]);
        bh=bird_cascade_extent(v[4]);
    }

    out[0]=h_score; out[1]=(int32_t)hx; out[2]=(int32_t)hy; out[3]=(int32_t)hw; out[4]=(int32_t)hh;
    out[5]=b_score; out[6]=(int32_t)bx; out[7]=(int32_t)by; out[8]=(int32_t)bw; out[9]=(int32_t)bh;
}

REPLAY_EXPORT void pet_s4_replay_frame(const unsigned char *frame,int32_t out[10])
{
    bird_cascade_input(frame,0,0,1,BIRD_FINE_W,BIRD_FINE_H,4);
    decode_joint(out);
}

REPLAY_EXPORT void pet_s4_replay_features(const int16_t *features,unsigned count,int32_t *out)
{
    for (unsigned i=0;i<count;++i) {
        for (unsigned j=0;j<BIRD_FINE_CELLS;++j) {
            for (unsigned k=0;k<5;++k) bird_cascade_scratch[8*j+k]=features[5*j+k];
            for (unsigned k=5;k<8;++k) bird_cascade_scratch[8*j+k]=0;
        }
        decode_joint(out);
        features+=5*BIRD_FINE_CELLS;
        out+=10;
    }
}

/* Unicorn Cortex-A7 ARM parity entry point */
REPLAY_EXPORT void z72_main(const unsigned char *frame,int32_t out[10])
{
    pet_s4_replay_frame(frame,out);
}
