/* SPDX-License-Identifier: MIT */
#ifndef Z72_NEW_HORIZON_H
#define Z72_NEW_HORIZON_H
#include "z72.h"

/* Persisted values. The original OFF and ON values are Type C and Type B. */
enum { HORIZON_TYPE_C, HORIZON_TYPE_B, HORIZON_TYPE_A };

int horizon_install(void);
z72_u32 horizon_style(void);
void horizon_set_style(z72_u32 value);

#endif
