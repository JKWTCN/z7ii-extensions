/* SPDX-License-Identifier: MIT */
#ifndef Z72_I_MENU_ITEM_PANEL_H
#define Z72_I_MENU_ITEM_PANEL_H
#include "z72.h"

/* The panel OK opens on a feature's photo i-menu item; photo_af_i.c routes
 * the panel's draw, keys and events here. */
struct z72_i_menu_item_panel_guard {
    z72_u32 image_area;
    int active,hidden;
};

int z72_i_menu_item_panel_prepare(void);
/* Replaces the stock draw of Choose image area's panel opened from an item's tile. */
int z72_i_menu_item_panel_draw(z72_u32 scene,z72_u32 lcd,z72_u32 evf,z72_u32 pool,z72_u32 parent,z72_u32 *result);
int z72_i_menu_item_panel_open(void);
z72_u32 z72_i_menu_item_panel_count(void);
void z72_i_menu_item_panel_choose(z72_u32 choice);
/* OK or a tap on an item's tile is about to open its panel. */
void z72_i_menu_item_panel_opening(void);
/* Bracket the native i-menu calls: input, events and cursor moves. */
void z72_i_menu_item_panel_guard_begin(struct z72_i_menu_item_panel_guard *guard,int moves_cursor);
void z72_i_menu_item_panel_guard_end(const struct z72_i_menu_item_panel_guard *guard);
#endif
