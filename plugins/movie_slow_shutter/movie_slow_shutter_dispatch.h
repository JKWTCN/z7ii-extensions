/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOVIE_SLOW_SHUTTER_DISPATCH_H
#define Z72_MOVIE_SLOW_SHUTTER_DISPATCH_H

#include "code_copy.h"

enum {
    SENSOR_TASK=0x1026c66fu, SENSOR_SLOT=0xb23ed64cu,
    SENSOR_PREFIX_SIZE=0x2e6u, SENSOR_VENEERS=18u
};

static _Alignas(64) unsigned char sensor_dispatch[2u+SENSOR_PREFIX_SIZE+8u*SENSOR_VENEERS];

static int build_sensor_dispatch(u32 timing)
{
    const u32 native=SENSOR_TASK&~1u;
    if (copy_code(sensor_dispatch+2,native,SENSOR_PREFIX_SIZE,0x6e88ece6u)) return 0;
    const struct { u32 site, target; } calls[]={
        {0x1026c69au,0x1026c26bu},{0x1026c6acu,0x1026c345u},
        {0x1026c6b6u,0x103610d3u},{0x1026c6dau,0x103610d3u},
        {0x1026c6deu,0x102e9f3bu},{0x1026c6fau,0x1026c26bu},
        {0x1026c704u,0x1026c345u},{0x1026c70eu,0x103610d3u},
        {0x1026c71au,0x1026c345u},{0x1026c72eu,0x102d9781u},
        {0x1026c732u,0x1026c1d5u},{0x1026c746u,0x102d9929u},
        {0x1026c758u,0x1026c345u},{0x1026c790u,timing}
    };
    const u32 exits[]={0x1026c794u,0x1026c798u,0x1026c7aau,0x1026c80eu};
    const u32 base=(u32)(sensor_dispatch+2)-native;
    u32 stub=(u32)(sensor_dispatch+2+SENSOR_PREFIX_SIZE);
    for (u32 i=0;i<sizeof(calls)/sizeof(calls[0]);++i,stub+=8u)
        write_call(base+calls[i].site,stub,calls[i].target);
    /* Keep the original literal pool and resume with the native stack and registers.
     * These are the only branches or fallthroughs leaving the copied prefix. */
    for (u32 i=0;i<sizeof(exits)/sizeof(exits[0]);++i,stub+=8u) {
        const u32 site=base+exits[i];
        write_stub(stub,exits[i]|1u);
        *(volatile unsigned short *)site=(unsigned short)(0xe000u|((stub-site-4u)>>1));
    }
    clean_code(sensor_dispatch,sizeof(sensor_dispatch));
    sync_code();
    return 1;
}

#endif
