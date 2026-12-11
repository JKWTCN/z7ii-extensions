/* SPDX-License-Identifier: MIT */
#ifndef Z72_I_MENU_ITEMS_H
#define Z72_I_MENU_ITEMS_H
#include "z72.h"

/* A feature's own photo i-menu item. It joins the f1 Customize i menu list
 * under the feature's Setup title. A slot holding it shows a tile whose
 * command dials step through the choices and whose OK opens a panel with
 * one tile per choice, or the feature's menu page when open_menu is set,
 * all handled by the feature instead of a camera setting. */
struct z72_i_menu_item {
    z72_u32 item; /* Slot value from Z72_I_MENU_FIRST_ITEM; saved by the camera, so never reuse or renumber. */
    z72_u32 icon; /* Icon for the f1 list and slot overview (72x36). */
    z72_u32 tile_icon; /* Corner icon (18x12) on the i-menu tile; 0 for none. */
    z72_u32 choice_count; /* 2 to Z72_I_MENU_MAX_CHOICES. */
    z72_u32 first_choice_label; /* Offset of the first choice's full text among the feature's labels; the panel title. */
    z72_u32 first_tile_label; /* Offset of the first choice's short text, for the panel's tiles; may equal first_choice_label. */
    z72_u32 (*current)(void); /* The selected choice. */
    const char *(*value_text)(z72_u32 choice); /* Short ASCII text for the tile. */
    void (*select)(z72_u32 choice);
    /* Optional: OK and taps on the tile open the feature's menu page through
     * z72_photo_menu_launch instead of the choice panel. */
    void (*open_menu)(void);
};
/* Above every camera item number (0-58 on C 1.70) and within page 2's saved range. */
enum { Z72_I_MENU_FIRST_ITEM=0xc0u, Z72_I_MENU_LAST_ITEM=0xffu, Z72_I_MENU_MAX_CHOICES=6, Z72_I_MENU_MAX_ITEMS=4 };

int z72_i_menu_items_prepare(void);
void z72_i_menu_items_publish(void);
/* Live pass: finishes publishing once the code patch it needs is in. */
void z72_i_menu_items_update(void);
int z72_i_menu_items_registered(void);
int z72_i_menu_items_consume_input(z72_u32 key,z72_u32 *result);
/* Selects the next choice, or the previous one, wrapping around. */
void z72_i_menu_items_step(const struct z72_i_menu_item *item,int forward);
/* The item in the slot of root tile 0-11, or 0 for a camera item. */
const struct z72_i_menu_item *z72_i_menu_items_in_tile(z72_u32 tile);
/* The item's registration order, 0 to Z72_I_MENU_MAX_ITEMS-1. */
z72_u32 z72_i_menu_items_index(const struct z72_i_menu_item *item);
/* The text id of the item's name: its feature's Setup title. */
z72_u32 z72_i_menu_items_name(const struct z72_i_menu_item *item);
/* The item in the focused root tile of either photo i menu (live view or
 * information display), or 0. */
const struct z72_i_menu_item *z72_i_menu_items_focused(void);
/* The text ids of the item's first choice: full, and short for the panel's tiles. */
z72_u32 z72_i_menu_items_first_choice_text(const struct z72_i_menu_item *item);
z72_u32 z72_i_menu_items_first_tile_text(const struct z72_i_menu_item *item);
#endif
