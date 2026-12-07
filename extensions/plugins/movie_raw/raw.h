/* SPDX-License-Identifier: MIT */
#ifndef Z72_RAW_RECORDER_H
#define Z72_RAW_RECORDER_H
#include "z72.h"

#define RAW_CFG_SYNC_OFF (4u<<24)
#define RAW_DEFAULT_OPTIONS 0x01010085u

int raw_enabled(void);
z72_u32 raw_options(void);
int raw_apply_options(z72_u32 options,int persist);
void raw_movie_ui(z72_u32 events,void (*next)(z72_u32));
int raw_save_options(z72_u32 options);
void raw_restore_options(void);
#endif
