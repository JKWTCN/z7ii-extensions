/* SPDX-License-Identifier: MIT */
#ifndef Z72_CARD_SLOTS_H
#define Z72_CARD_SLOTS_H

#include "z72.h"

#define Z72_STORAGE_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define Z72_STORAGE_OK 0x043a0080u
enum { Z72_CARD_CFB, Z72_CARD_SD };

static inline char z72_ready_drive(z72_u32 index)
{
    void *slot=Z72_STORAGE_CALL(0x10509395u,void *,z72_u32)(index);
    z72_u32 ready=0,answered=0;
    if (!slot || Z72_STORAGE_CALL(0x10495c1du,z72_u32,void *,z72_u32,z72_u32 *,z72_u32 *)(
            slot,0,&ready,&answered)!=Z72_STORAGE_OK || !ready) return 0;
    return index==Z72_CARD_CFB ? 'A' : 'B';
}

#undef Z72_STORAGE_CALL
#endif
