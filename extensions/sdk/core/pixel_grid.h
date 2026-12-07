/* SPDX-License-Identifier: MIT */
#ifndef Z72_PIXEL_GRID_H
#define Z72_PIXEL_GRID_H

enum { PIXEL_MAX_SHOTS=32, PIXEL_COLUMN_ORDER_SHOTS=16 };

static inline unsigned pixel_grid_index(unsigned capture_index,unsigned columns)
{
    /* Standard grid indices for each X column, with Y in order 0, 9, 27, 18 at the defaults. */
    static const unsigned char column_order[PIXEL_COLUMN_ORDER_SHOTS]={
        0,12,15,3, 4,8,11,7, 1,13,14,2, 5,9,10,6
    };
    return columns ? column_order[capture_index] : capture_index;
}

#endif
