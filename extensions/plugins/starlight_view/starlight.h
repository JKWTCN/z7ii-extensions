/* SPDX-License-Identifier: MIT */
#ifndef Z72_STARLIGHT_H
#define Z72_STARLIGHT_H
#include "z72.h"
int starlight_enabled(void);
void starlight_update(void);
void starlight_install(void);
void starlight_request_refresh(void);
const z72_u32 *starlight_filter(z72_u32 handle,const z72_u32 *root);
#endif
