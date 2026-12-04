/* SPDX-License-Identifier: MIT */
#ifndef Z72_SETTINGS_CARD_H
#define Z72_SETTINGS_CARD_H

#include "z72.h"

static char z72_settings_drive='B';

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

static inline char z72_other_ready_drive(char drive)
{
    return z72_ready_drive(drive=='A' ? Z72_CARD_SD : Z72_CARD_CFB);
}

static inline char z72_data_drive(void)
{
    /* C 1.70 "Primary slot selection", before native photo routing applies the backup role. */
    z72_u32 index=*(const volatile unsigned char *)0xb189dab8u==Z72_CARD_SD ? Z72_CARD_SD : Z72_CARD_CFB;
    char drive=z72_ready_drive(index);
    return drive ? drive : z72_ready_drive(index^1u);
}

static inline int z72_open_existing(z72_u32 *file,const char *path)
{
    for (z72_u32 i=0;i<10;++i) ((volatile z72_u32 *)file)[i]=0;
    Z72_STORAGE_CALL(0x104d3c01u,void,z72_u32 *,const char *)(file,path);
    return Z72_STORAGE_CALL(0x104d3c05u,z72_u32,z72_u32 *,z72_u32,z72_u32)(file,0,0)==Z72_STORAGE_OK;
}

/* Leave the selected drive in path even when both cards lack the CFG. */
static inline int z72_open_settings(z72_u32 *file,char *path)
{
    char drive=z72_data_drive();
    path[0]=drive;
    if (!drive) return 0;
    if (z72_open_existing(file,path)) return 1;
    path[0]=z72_other_ready_drive(drive);
    if (path[0] && z72_open_existing(file,path)) return 1;
    path[0]=drive;
    return 0;
}

#undef Z72_STORAGE_CALL
#endif
