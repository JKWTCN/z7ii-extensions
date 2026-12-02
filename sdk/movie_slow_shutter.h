/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOVIE_SLOW_SHUTTER_H
#define Z72_MOVIE_SLOW_SHUTTER_H
#include "z72.h"

void z72_slow_shutter_install(z72_u32 mux_task,void (*audio_task)(z72_u32));
int z72_slow_shutter_set(z72_u32 on,int persist);
z72_u32 z72_slow_shutter_enabled(void);
int z72_slow_shutter_save_settings(z72_u32 on);
void z72_slow_shutter_hud_update(void);
z72_u32 z72_slow_shutter_mux(z72_u32 context,z72_u32 flags,z72_u32 (*finish)(z72_u32,z72_u32));

#endif
