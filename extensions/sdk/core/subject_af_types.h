/* SPDX-License-Identifier: MIT */
#ifndef Z72_SUBJECT_AF_TYPES_H
#define Z72_SUBJECT_AF_TYPES_H

#include <stdint.h>

enum { Z72_SUBJECT_AF_WIDTH=384, Z72_SUBJECT_AF_HEIGHT=256 };
struct z72_subject_af_roi { unsigned left,top,right,bottom; };
struct z72_subject_af_hit { uint16_t x,y,width,height; }; /* Q16 image fractions. */

static inline int z72_subject_af_contains(const struct z72_subject_af_roi *roi,unsigned x,unsigned y)
{
    return x>=roi->left && y>=roi->top && x<roi->right && y<roi->bottom;
}

static inline unsigned z72_subject_af_div(unsigned numerator,unsigned denominator)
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

static inline uint16_t z72_subject_af_fraction(unsigned pixel,unsigned extent)
{
    return z72_subject_af_div((pixel<<16)+extent-1u,extent);
}
#endif
