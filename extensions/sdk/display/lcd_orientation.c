/* SPDX-License-Identifier: MIT */
#include "lcd_orientation.h"

static z72_u32 live_orientation;

z72_u32 z72_lcd_live_orientation(void)
{
    return __atomic_load_n(&live_orientation,__ATOMIC_ACQUIRE);
}

void z72_lcd_publish_orientation(z72_u32 orientation)
{
    __atomic_store_n(&live_orientation,orientation,__ATOMIC_RELEASE);
}

void z72_lcd_font_transform(z72_u32 matrix[7],z72_u32 orientation,int ax,int ay,int tx,int ty)
{
    const int width=Z72_LCD_WIDTH*65536,height=Z72_LCD_HEIGHT*65536;
    matrix[1]=matrix[3]=0;
    switch (orientation) {
    case Z72_LCD_LEFT:
        matrix[0]=matrix[4]=matrix[6]=0;
        matrix[1]=(z72_u32)ay;
        matrix[2]=(z72_u32)(width-ty);
        matrix[3]=(z72_u32)-ax;
        matrix[5]=(z72_u32)(height-tx);
        break;
    case Z72_LCD_RIGHT:
        matrix[0]=matrix[4]=matrix[6]=0;
        matrix[1]=(z72_u32)-ay;
        matrix[2]=(z72_u32)ty;
        matrix[3]=(z72_u32)ax;
        matrix[5]=(z72_u32)tx;
        break;
    case Z72_LCD_INVERTED:
        matrix[0]=(z72_u32)-ax;
        matrix[2]=(z72_u32)(width-tx);
        matrix[4]=(z72_u32)-ay;
        matrix[5]=(z72_u32)ty;
        matrix[6]=0;
        break;
    default:
        matrix[0]=(z72_u32)ax;
        matrix[2]=(z72_u32)tx;
        matrix[4]=(z72_u32)ay;
        matrix[5]=(z72_u32)(height-ty);
        break;
    }
}
