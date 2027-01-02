/* SPDX-License-Identifier: MIT */
#ifndef PLM_TEST_PHOTO_CAPTURE_STATE_H
#define PLM_TEST_PHOTO_CAPTURE_STATE_H
#include "z72.h"
enum {
    Z72_PHOTO_SELF_TIMER=0x0008, Z72_PHOTO_RELEASE_MODE=0x0209, Z72_PHOTO_CONTINUOUS_MODE=0x020a,
    Z72_PHOTO_SILENT=0x057a, Z72_PHOTO_BRACKETING_TYPE=0x056f,
    Z72_PHOTO_FLASH_BRACKETING=2, Z72_PHOTO_BRACKETING_COUNT=0x0570, Z72_PHOTO_BRACKETING_PROGRAM=0x057d
};
int z72_photo_powering_off(void);
int z72_photo_capture_idle(void);
z72_u32 z72_photo_property(z72_u32 property);
int z72_photo_set_property(z72_u32 property, z72_u32 value);
#endif
