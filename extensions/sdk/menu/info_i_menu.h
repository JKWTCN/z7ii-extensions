/* SPDX-License-Identifier: MIT */
#ifndef Z72_INFO_I_MENU_H
#define Z72_INFO_I_MENU_H
#include "z72.h"

/* The photo i menu opened over the information display (C 1.70), e.g. with
 * viewfinder priority while the rear screen is off. It is its own app, with
 * its own state and key tables, but the same slots, tiles and tile engine as
 * the live-view i menu. Feature i-menu items are carried into it. */
int z72_info_i_prepare(void);
void z72_info_i_publish(void);
/* Its app is the active one. */
int z72_info_i_active(void);
/* It shows the tile page (not a panel or a dial adjustment). */
int z72_info_i_root_shown(void);
#endif
