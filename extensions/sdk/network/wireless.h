/* SPDX-License-Identifier: MIT */
#ifndef Z72_WIRELESS_H
#define Z72_WIRELESS_H

#include "z72.h"

int z72_wireless_install(z72_u32 fallback,z72_u32 options);
int z72_wireless_available(void);
void z72_wireless_set_options(z72_u32 options);
void *z72_wireless_shared(z72_u32 offset);
void z72_wifi_idle_install(void);

#endif
