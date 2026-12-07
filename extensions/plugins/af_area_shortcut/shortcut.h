/* SPDX-License-Identifier: MIT */
#ifndef Z72_AF_AREA_SHORTCUT_H
#define Z72_AF_AREA_SHORTCUT_H
#include "f2_menu.h"
#include "photo_af.h"
z72_u32 af_shortcut_target(z72_u32 button);
int af_shortcut_save(z72_u32 button,z72_u32 target);
void af_shortcut_load(void);
extern __attribute__((visibility("hidden"))) const struct z72_f2_action af_action;
#endif
