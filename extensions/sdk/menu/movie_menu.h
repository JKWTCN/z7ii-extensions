/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOVIE_MENU_H
#define Z72_MOVIE_MENU_H
#include "z72.h"

int z72_movie_menu_can_open(void);
z72_u32 z72_movie_menu_open(const z72_u32 *header,const z72_u32 *callbacks);
z72_u32 z72_movie_menu_show_child(const z72_u32 *previous,const z72_u32 *header,const z72_u32 *callbacks);
int z72_movie_menu_prepare(void);
void z72_movie_menu_publish(void);
void z72_movie_menu_row_status(z72_u32 *cell,z72_u32 row,z72_u32 value);
void z72_movie_menu_switch_status(z72_u32 *cell,z72_u32 row,z72_u32 enabled);
#endif
