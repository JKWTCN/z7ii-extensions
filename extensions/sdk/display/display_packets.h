/* SPDX-License-Identifier: MIT */
#ifndef Z72_DISPLAY_PACKETS_H
#define Z72_DISPLAY_PACKETS_H
#include "z72.h"

enum z72_display_channel { Z72_DISPLAY_PRIMARY, Z72_DISPLAY_SECONDARY };
int z72_display_packets_ready(void);
void z72_display_packets_install(void);
#endif
