/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOVIE_RASTER_H
#define Z72_MOVIE_RASTER_H
#include "z72.h"

/* Each recorder owns a separate descriptor, event and queue message. Its
 * outstanding native completion must keep referring to that recorder. */
#define Z72_RASTER_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))
#define Z72_RASTER_WORD(a) (*(volatile z72_u32 *)(a))
enum {
    RASTER_MODE=0xb1809694u, RASTER_LOCK=0xb18096acu, RASTER_GATE=0xb18096b0u,
    RASTER_QUEUE=0xb1d533d8u,
    RASTER_SUCCESS=0x42190c41u, RASTER_FAILURE=0x42190c48u
};

/* 0x1038A354 builds a byte-copy command from these pitches and addresses.
 * The task queue retains the message and its descriptor until the callback. */
static struct {
    unsigned short format,src_pitch,dst_pitch,width,rows,padding;
    z72_u32 source,dest,options[5];
} raster;
_Static_assert(sizeof(raster)==40,"Native raster descriptor");
static z72_u32 raster_event;

static void raster_complete(z72_u32 code,z72_u32 context)
{
    (void)context;
    /* The terminal callback at 0x10389D9E follows device cleanup.
     * Control notifications from 0x1038A4E0 are not transfer completions. */
    if (code==RASTER_SUCCESS || code==RASTER_FAILURE)
        Z72_RASTER_CALL(0x103610cdu,void,z72_u32 *,z72_u32)(&raster_event,code==RASTER_SUCCESS ? 1u : 2u);
}

static struct {
    z72_u32 queue_links[3];
    void (*callback)(z72_u32,z72_u32);
    z72_u32 opcode;
    void *descriptor;
    z72_u32 context;
} raster_message={{0},raster_complete,0x42190c01u,&raster,0};

static int raster_ready(void)
{
    if ((int)Z72_RASTER_WORD(RASTER_QUEUE+0x20u)<=0 || !Z72_RASTER_WORD(RASTER_MODE+0x0cu) ||
        (int)Z72_RASTER_WORD(RASTER_LOCK)<=0) return 0;
    if ((int)raster_event<=0) Z72_RASTER_CALL(0x10361083u,void,z72_u32 *)(&raster_event);
    return (int)raster_event>0;
}

static z72_u32 raster_wait(z72_u32 timeout)
{
    z72_u32 events=0;
    if (!Z72_RASTER_CALL(0x10361117u,int,z72_u32 *,z72_u32,z72_u32 *,z72_u32)(&raster_event,3u,&events,timeout))
        return 0;
    return events&3u;
}
#undef Z72_RASTER_WORD
#undef Z72_RASTER_CALL
#endif
