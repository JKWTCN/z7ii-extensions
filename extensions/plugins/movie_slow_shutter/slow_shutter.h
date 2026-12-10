/* SPDX-License-Identifier: MIT */
#ifndef Z72_SLOW_SHUTTER_H
#define Z72_SLOW_SHUTTER_H
#include "movie_timing.h"

struct z72_diagnostic_log;
extern __attribute__((visibility("hidden"))) const struct z72_movie_timing z72_slow_timing;
z72_u32 z72_slow_shutter_enabled(void);
int z72_slow_shutter_set(z72_u32 on,int persist);
int z72_slow_shutter_save_settings(z72_u32 on);
void z72_slow_shutter_restore_settings(void);
void z72_slow_shutter_collect_settings(struct z72_diagnostic_log *log);
#endif
