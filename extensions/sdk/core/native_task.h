/* SPDX-License-Identifier: MIT */
#ifndef Z72_NATIVE_TASK_H
#define Z72_NATIVE_TASK_H

#include "z72.h"

#define Z72_TASK_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))

static inline const unsigned char *z72_native_task_template(void)
{
    const unsigned char *original=Z72_TASK_CALL(0x103d3dffu,const unsigned char *,z72_u32)(0x10005);
    z72_u32 address=(z72_u32)original;
    if ((address&3u) ||
        ((address<0xb1800000u || address>0xb5f00000u-28) &&
         (address<0x10020000u || address>0x12497b78u-28))) return 0;
    return original;
}

static inline int z72_native_task_start(const unsigned char *original,unsigned char *descriptor,
                            z72_u32 *control,void (*worker)(void *),unsigned char core)
{
    for (z72_u32 i=0;i<28;++i) descriptor[i]=original[i];
    descriptor[0]=core;
    *(z72_u32 *)(descriptor+4)=30u;
    *(z72_u32 *)(descriptor+8)=8192;
    *(unsigned short *)(descriptor+26)=0;
    Z72_TASK_CALL(0x103dc46bu,int,void *,void (*)(void *),void *)(control,worker,descriptor);
    return (int)control[0]>0 && !Z72_TASK_CALL(0x103606dfu,z72_u32,void *)(control);
}

#undef Z72_TASK_CALL
#endif
