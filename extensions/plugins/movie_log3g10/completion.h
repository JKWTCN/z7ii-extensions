/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOVIE_LOG3G10_COMPLETION_H
#define Z72_MOVIE_LOG3G10_COMPLETION_H

#include "code_copy.h"

typedef void (*l3g10_wait_result)(z72_u32 work,z72_u32 observed,z72_u32 expected,z72_u32 result);

enum {
    L3G10_DONE_SLOT = 0xb2bd0f98u, L3G10_DONE_NATIVE = 0x10269d37u,
    L3G10_DONE_SIZE = 0x154, L3G10_DONE_EVENT_LITERAL = 0x4f0, L3G10_DONE_HDMI_MASK=0xb2bddd98u,
    L3G10_DONE_STUBS = L3G10_DONE_EVENT_LITERAL+4
};

static const z72_u32 l3g10_done_calls[][2]={
    {0x08au,0x10263a5bu}, {0x092u,0x102bc335u}, {0x0d6u,0x1026aa2bu},
    {0x0fcu,0x103610d3u}, {0x112u,0x102663a3u}, {0x11cu,0x10269567u},
    {0x122u,0x1026aa51u}, {0x128u,0x10269a6fu}, {0x148u,0x102cced5u},
};

/* The native entry is 2 modulo 4. Keep that alignment for literal loads. */
static _Alignas(64) unsigned char l3g10_done_code[L3G10_DONE_STUBS+sizeof(l3g10_done_calls)+8];
static l3g10_wait_result l3g10_done_wait_sink;
static z72_u32 l3g10_done_enabled;

static __attribute__((used,noinline)) void l3g10_done_notify(z72_u32 work, z72_u32 status,
                                                          z72_u32 expected,z72_u32 result)
{
    if (__atomic_load_n(&l3g10_done_enabled,__ATOMIC_ACQUIRE))
        l3g10_done_wait_sink(work,status,expected,result);
}

/* r5 holds the work item in the native caller. Preserve the original wait
 * result and let the native copy do timeout handling, accounting and display. */
static __attribute__((naked)) z72_u32 l3g10_done_wait(void)
{
    __asm__ volatile(
        "push {r4, lr}\n"
        "push {r0-r3}\n"
        "movw r4, #0x1193\n"
        "movt r4, #0x1036\n"
        "blx r4\n"
        "str r0, [sp]\n"
        "mov r3, r0\n"
        "mov r0, r5\n"
        "ldr r1, [sp, #8]\n"
        "ldr r1, [r1]\n"
        "ldr r2, [sp, #4]\n"
        "bl l3g10_done_notify\n"
        "pop {r0-r3}\n"
        "pop {r4, pc}\n");
}

static z72_u32 l3g10_done_dispatch(z72_u32 context)
{
    z72_u32 entry=(z72_u32)(l3g10_done_code+2)|1u;
    return ((z72_u32 (*)(z72_u32))entry)(context);
}

/* Build the wait observer before any dispatch table can call it. */
static inline z72_u32 l3g10_completion_watch_prepare(l3g10_wait_result sink)
{
    if (!sink) return 0;
    if (!l3g10_done_wait_sink) {
        const z72_u32 entry=(z72_u32)l3g10_done_code+2u;
        if (*(const volatile z72_u32 *)0x1026a224u!=0xb1864864u ||
            copy_code(l3g10_done_code+2,L3G10_DONE_NATIVE&~1u,L3G10_DONE_SIZE,0xe3fa8aacu)) return 0;
        *(z72_u32 *)(l3g10_done_code+L3G10_DONE_EVENT_LITERAL)=0xb1864864u;
        z72_u32 stub=(z72_u32)l3g10_done_code+L3G10_DONE_STUBS;
        for (z72_u32 i=0;i<sizeof(l3g10_done_calls)/sizeof(l3g10_done_calls[0]);++i,stub+=8u)
            write_call(entry+l3g10_done_calls[i][0],stub,l3g10_done_calls[i][1]);
        write_call(entry+0x0ccu,stub,(z72_u32)l3g10_done_wait);
        clean_code(l3g10_done_code,sizeof(l3g10_done_code));
        sync_code();
        l3g10_done_wait_sink=sink;
    }
    return l3g10_done_wait_sink==sink;
}
#endif
