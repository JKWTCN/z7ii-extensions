/* SPDX-License-Identifier: MIT */
#ifndef Z72_CARD_SLOTS_H
#define Z72_CARD_SLOTS_H
#include "z72.h"
#define Z72_STORAGE_OK 0x043a0080u
enum { Z72_CARD_CFB, Z72_CARD_SD };
extern char vp_drive_cfb;
extern char vp_drive_sd;
static inline char z72_ready_drive(z72_u32 index)
{
    return index == Z72_CARD_CFB ? vp_drive_cfb : index == Z72_CARD_SD ? vp_drive_sd : 0;
}
#endif
