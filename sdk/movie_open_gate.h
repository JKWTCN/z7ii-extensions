/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOVIE_OPEN_GATE_H
#define Z72_MOVIE_OPEN_GATE_H

#include "z72.h"

enum { Z72_OG_ICON_BASE=0x15edu, Z72_OG_ICON_COUNT=3u };

struct z72_icon_resource {
    z72_u32 flags,bytes,reserved[2];
    const unsigned char *data;
};

void z72_open_gate_install(z72_u32 size_title,z72_u32 wheel_title,z72_u32 mux_task,
                           struct z72_icon_resource *atlas,z72_u32 zebra_completion);
int z72_open_gate_engaged(void);
void z72_open_gate_mux_header(z72_u32 context);

#endif
