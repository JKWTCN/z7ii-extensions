/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_RESULT_H
#define Z72_BIRD_RESULT_H

#include <stdint.h>

struct bird_hit {
    /* Center and size in Q16 fractions of the source image. */
    uint16_t x,y,width,height;
};

static unsigned bird_div(unsigned numerator,unsigned denominator)
{
#if defined(__arm__)
    unsigned quotient;
    __asm__(".arch_extension idiv\n\tudiv %0, %1, %2"
            : "=r"(quotient) : "r"(numerator),"r"(denominator));
    return quotient;
#else
    return numerator/denominator;
#endif
}

#endif
