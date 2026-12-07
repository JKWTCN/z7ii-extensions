/* SPDX-License-Identifier: MIT */
#include "lcd_presets.h"
static int (*policy)(void);
void z72_lcd_presets_bind(int (*overlays)(void)) { __atomic_store_n(&policy,overlays,__ATOMIC_RELEASE); }
int z72_lcd_preset_overlays(void)
{
    int (*current)(void)=__atomic_load_n(&policy,__ATOMIC_ACQUIRE);
    return current ? current() : Z72_LCD_NATIVE;
}
