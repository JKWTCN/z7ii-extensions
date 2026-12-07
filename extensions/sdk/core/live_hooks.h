/* SPDX-License-Identifier: MIT */
#ifndef Z72_LIVE_HOOKS_H
#define Z72_LIVE_HOOKS_H

#include "z72.h"

typedef z72_u32 (*z72_live_callback)(z72_u32,z72_u32,z72_u32,z72_u32);

/* Each slot has one dispatcher. Feature callbacks go through features.c. */
#define Z72_LIVE_KEY_SLOT (*(volatile z72_u32 *)0xb1821b30u)
#define Z72_LIVE_KEY_NATIVE ((z72_live_callback)0x104e6c1du)
#define Z72_INPUT_SLOT (*(volatile z72_u32 *)0xb181d9fcu)
#define Z72_INPUT_NATIVE ((z72_live_callback)0x1053d50fu)
#define Z72_LIVE_UPDATE_SLOT (*(volatile z72_u32 *)0xb1821b38u)
#define Z72_LIVE_UPDATE_NATIVE ((z72_live_callback)0x104e6cb5u)
#define Z72_LIVE_IDLE_SLOT (*(volatile z72_u32 *)0xb1821b5cu)
#define Z72_LIVE_IDLE_OTHER_SLOT (*(volatile z72_u32 *)0xb1821b80u)
#define Z72_LIVE_IDLE_NATIVE ((z72_live_callback)0x104e7177u)

static inline int z72_input_hook_ready(void)
{
    return Z72_INPUT_SLOT==(z72_u32)Z72_INPUT_NATIVE;
}

static inline int z72_live_update_hook_ready(void)
{
    return Z72_LIVE_UPDATE_SLOT==(z72_u32)Z72_LIVE_UPDATE_NATIVE;
}

static inline void z72_input_hook_install(z72_live_callback dispatch)
{
    __atomic_store_n(&Z72_INPUT_SLOT,(z72_u32)dispatch,__ATOMIC_RELEASE);
}

static inline void z72_live_update_hook_install(z72_live_callback dispatch)
{
    __atomic_store_n(&Z72_LIVE_UPDATE_SLOT,(z72_u32)dispatch,__ATOMIC_RELEASE);
}

#endif
