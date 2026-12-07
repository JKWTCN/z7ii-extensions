/* SPDX-License-Identifier: MIT */
#ifndef Z72_SHUTTER_INPUT_H
#define Z72_SHUTTER_INPUT_H
#include "z72.h"
void z72_shutter_notify(z72_u32 event);
int z72_shutter_input_ready(void);
int z72_shutter_input_install(void);
int z72_shutter_input_active(void);
void z72_shutter_replay(z72_u32 flags);
#endif
