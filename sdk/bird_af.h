/* SPDX-License-Identifier: MIT */
#ifndef Z72_BIRD_AF_H
#define Z72_BIRD_AF_H

#include "z72.h"

enum { BIRD_AF_WIDE=4, BIRD_AF_AUTO=6, BIRD_AF_NATIVE_SUBJECT=1 };
int bird_af_prepare(void);
void bird_af_set_area(z72_u32 area);

#endif
