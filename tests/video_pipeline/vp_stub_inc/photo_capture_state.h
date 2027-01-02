/* SPDX-License-Identifier: MIT */
#ifndef Z72_PHOTO_CAPTURE_STATE_H
#define Z72_PHOTO_CAPTURE_STATE_H
#include "z72.h"
extern int vp_powering_off;
static inline int z72_photo_powering_off(void) { return vp_powering_off; }
static inline int z72_photo_capture_idle(void) { return 1; }
#endif
