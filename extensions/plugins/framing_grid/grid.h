/* SPDX-License-Identifier: MIT */
#ifndef Z72_FRAMING_GRID_H
#define Z72_FRAMING_GRID_H
#include "features.h"

#include "lcd_presets.h"
enum grid_style { GRID_OFF=Z72_LCD_GRID_OFF, GRID_FOUR=Z72_LCD_GRID_FOUR,
                  GRID_THIRDS=Z72_LCD_GRID_THIRDS, GRID_GOLDEN=Z72_LCD_GRID_GOLDEN,
                  GRID_TWO=Z72_LCD_GRID_TWO, GRID_STYLE_COUNT=Z72_LCD_GRID_FOLLOW };
z72_u32 grid_style(void);
int grid_save(z72_u32 style);
int grid_menu_prepare(void);
void grid_menu_publish(void);
extern const struct z72_menu_resources grid_resources;
#endif
