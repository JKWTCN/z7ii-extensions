/* SPDX-License-Identifier: MIT */
#ifndef Z72_HISTOGRAM_HORIZON_H
#define Z72_HISTOGRAM_HORIZON_H

#include "z72.h"
enum { HISTOGRAM_STATE=0xb202bc38u, HISTOGRAM_BINS=0xb202c9fcu };
z72_u32 histogram_lcd_orientation(void);
void histogram_clear_rotated(z72_u32 orientation,int live);
z72_u32 histogram_draw_rotated(z72_u32 orientation);

#endif
