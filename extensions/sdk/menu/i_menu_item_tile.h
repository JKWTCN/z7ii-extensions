/* SPDX-License-Identifier: MIT */
#ifndef Z72_I_MENU_ITEM_TILE_H
#define Z72_I_MENU_ITEM_TILE_H
#include "z72.h"

/* Draws the item's value text on its root tile; i_menu.c calls these on
 * every photo i-menu phase. */
void z72_i_menu_item_tiles_refresh(void);
void z72_i_menu_item_tiles_release(void);
#endif
