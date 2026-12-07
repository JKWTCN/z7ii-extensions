/* SPDX-License-Identifier: MIT */
#ifndef Z72_PLAYBACK_MENU_H
#define Z72_PLAYBACK_MENU_H
#include "features.h"

int z72_playback_menu_prepare(z72_open_setup_choice open,struct z72_menu_page *first);
void z72_playback_menu_publish(void);
void z72_playback_switch_status(z72_u32 *cell,z72_u32 row,z72_u32 enabled);
#endif
