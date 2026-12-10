/* SPDX-License-Identifier: MIT */
#ifndef Z72_I_MENU_PAGE2_H
#define Z72_I_MENU_PAGE2_H
#include "features.h"

/* What the photo i-menu slot settings currently hold. Saved, so a power-off
 * while page 2 is in the camera's slots restores page 1 at the next start. */
enum i_menu_page2_state { PAGE1_SHOWN, PAGE2_SHOWN, PAGE2_EDITING, PAGE2_STATE_COUNT };

extern __attribute__((visibility("hidden"))) const struct z72_feature_setup i_menu_page2_menu;

enum i_menu_page2_state i_menu_page2_state(void);
/* Puts page 2 into the camera's slots for Custom Settings f1 Customize i menu. */
int i_menu_page2_start_editing(void);
/* Keeps the edited slots as page 2 and puts page 1 back. */
int i_menu_page2_finish_editing(void);
#endif
