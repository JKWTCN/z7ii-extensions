/* SPDX-License-Identifier: MIT */
#ifndef Z72_PHOTO_CAPTURE_STATE_H
#define Z72_PHOTO_CAPTURE_STATE_H

#include "z72.h"

enum {
    Z72_PHOTO_SELF_TIMER=0x0008, Z72_PHOTO_RELEASE_MODE=0x0209, Z72_PHOTO_CONTINUOUS_MODE=0x020a,
    Z72_PHOTO_SILENT=0x057a, Z72_PHOTO_BRACKETING_TYPE=0x056f,
    Z72_PHOTO_FLASH_BRACKETING=2, Z72_PHOTO_BRACKETING_COUNT=0x0570, Z72_PHOTO_BRACKETING_PROGRAM=0x057d
};

static inline int z72_photo_powering_off(void)
{
    return *(const volatile unsigned char *)0xb2098509u || *(const volatile unsigned char *)0xb2098521u ||
           *(const volatile unsigned char *)0xb20984e8u;
}

static inline int z72_photo_capture_idle(void)
{
    return *(const volatile unsigned char *)0xb23f6a80u==2 && !*(const volatile unsigned char *)0xb23f6a81u &&
           !*(const volatile unsigned char *)0xb1869364u && !*(const volatile unsigned char *)0xb1869365u &&
           !*(const volatile unsigned char *)0xb186936bu && !*(const volatile z72_u32 *)0xb18693a8u &&
           !*(const volatile z72_u32 *)0xb18693acu;
}

static inline z72_u32 z72_photo_property(z72_u32 property)
{
    return ((z72_u32 (*)(z72_u32))0x10100491u)(property);
}

static inline int z72_photo_set_property(z72_u32 property,z72_u32 value)
{
    return !z72_photo_powering_off() &&
           !((z72_u32 (*)(z72_u32,z72_u32))0x106342dfu)(property,value) && z72_photo_property(property)==value;
}

#endif
