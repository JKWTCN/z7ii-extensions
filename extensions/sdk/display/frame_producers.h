/* SPDX-License-Identifier: MIT */
#ifndef Z72_FRAME_PRODUCERS_H
#define Z72_FRAME_PRODUCERS_H
#include "z72.h"
typedef z72_u32 (*z72_frame_fn)(z72_u32,z72_u32,z72_u32,z72_u32);
typedef z72_u32 (*z72_frame_wrapper)(z72_frame_fn,z72_u32,z72_u32,z72_u32,z72_u32);
void z72_frame_producers_bind(z72_frame_wrapper wrap);
void z72_frame_producers_refresh(void);
volatile z72_u32 *z72_frame_target_slot(z72_u32 slot,z72_u32 expected);
#endif
