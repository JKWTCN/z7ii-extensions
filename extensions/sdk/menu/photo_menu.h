/* SPDX-License-Identifier: MIT */
#ifndef Z72_PHOTO_MENU_H
#define Z72_PHOTO_MENU_H
#include "features.h"

int z72_photo_menu_prepare(z72_open_setup_choice open,struct z72_menu_page *first);
void z72_photo_menu_publish(void);
void z72_photo_menu_refresh_status(const struct z72_feature_setup *setup);
#endif
