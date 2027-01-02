/* SPDX-License-Identifier: MIT */
#ifndef Z72_CONTROL_PANEL_BATTERY_H
#define Z72_CONTROL_PANEL_BATTERY_H
#include "features.h"

int panel_enabled(void);
int panel_supported(void);
void panel_load_settings(void);
int panel_set_enabled(z72_u32 value);
void panel_wake(void);
#endif
