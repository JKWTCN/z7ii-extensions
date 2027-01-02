/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOVIE_RASTER_H
#define Z72_MOVIE_RASTER_H
#include "z72.h"
enum {
    RASTER_MODE = 0xb1809694u, RASTER_LOCK = 0xb18096acu, RASTER_GATE = 0xb18096b0u,
    RASTER_QUEUE = 0xb1d533d8u, RASTER_SUCCESS = 0x42190c41u, RASTER_FAILURE = 0x42190c48u
};
static struct {
    unsigned short format, src_pitch, dst_pitch, width, rows, padding;
    z72_u32 source, dest, options[5];
} raster;
static z72_u32 raster_event;
static void raster_complete(z72_u32 code, z72_u32 context)
{
    (void)context;
    if (code == RASTER_SUCCESS || code == RASTER_FAILURE)
        raster_event |= (code == RASTER_SUCCESS ? 1u : 2u);
}
static struct {
    z72_u32 queue_links[3];
    void (*callback)(z72_u32, z72_u32);
    z72_u32 opcode;
    void *descriptor;
    z72_u32 context;
} raster_message = {{0}, raster_complete, 0x42190c01u, &raster, 0};
static int raster_ready(void) { return (int)raster_event > 0; }
static z72_u32 raster_wait(z72_u32 timeout) { (void)timeout; return raster_event & 3u; }
#endif
