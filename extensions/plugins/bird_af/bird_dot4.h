/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_DOT4_H
#define Z72_BIRD_DOT4_H

#include <stdint.h>

typedef uint32_t bird_word __attribute__((__may_alias__));
typedef int16_t bird_short __attribute__((__may_alias__));

/* Each input pair is followed in the weight stream by the taps for four outputs. */
static inline void bird_dot4(const int16_t *src,const bird_short *weights,unsigned groups,int sums[4])
{
#if defined(__arm__)
    const bird_word *input=(const bird_word *)src,*taps=(const bird_word *)weights;
    int sum0=sums[0],sum1=sums[1],sum2=sums[2],sum3=sums[3];
    unsigned value;
    __asm__ volatile(
        "1:\n\t"
        "ldr %[value], [%[input]], #4\n\t"
        "ldmia.w %[taps]!, {r4, r5, r6, r8}\n\t"
        "smlad %[s0], %[value], r4, %[s0]\n\t"
        "smlad %[s1], %[value], r5, %[s1]\n\t"
        "smlad %[s2], %[value], r6, %[s2]\n\t"
        "smlad %[s3], %[value], r8, %[s3]\n\t"
        "ldr %[value], [%[input]], #4\n\t"
        "ldmia.w %[taps]!, {r4, r5, r6, r8}\n\t"
        "smlad %[s0], %[value], r4, %[s0]\n\t"
        "smlad %[s1], %[value], r5, %[s1]\n\t"
        "smlad %[s2], %[value], r6, %[s2]\n\t"
        "smlad %[s3], %[value], r8, %[s3]\n\t"
        "subs %[groups], #1\n\t"
        "bne 1b"
        : [s0] "+&r"(sum0), [s1] "+&r"(sum1), [s2] "+&r"(sum2), [s3] "+&r"(sum3),
          [input] "+&r"(input), [taps] "+&r"(taps), [groups] "+&r"(groups), [value] "=&r"(value)
        :
        : "r4","r5","r6","r8","cc","memory");
    sums[0]=sum0;
    sums[1]=sum1;
    sums[2]=sum2;
    sums[3]=sum3;
#else
    for (unsigned i=0;i<2u*groups;++i,src+=2,weights+=8) {
        for (unsigned lane=0;lane<4u;++lane)
            sums[lane]+=src[0]*weights[2u*lane]+src[1]*weights[2u*lane+1u];
    }
#endif
}

#endif
