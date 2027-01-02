/* SPDX-License-Identifier: MIT */
#ifndef Z72_TASK_WAKE_H
#define Z72_TASK_WAKE_H
#include "z72.h"
#define Z72_WAKE_FOREVER 0xffffffffu
struct z72_task_wake { z72_u32 event; };
extern unsigned vp_wake_init_calls;
extern unsigned vp_wake_signals;
extern unsigned vp_wake_forever_waits;
extern unsigned vp_wake_timed_waits;
extern z72_u32 vp_wake_last_timeout;
static inline int z72_task_wake_init(struct z72_task_wake *w)
{
    ++vp_wake_init_calls;
    if (!w) return 0;
    w->event = 1u;
    return 1;
}
static inline void z72_task_wake_signal(struct z72_task_wake *w)
{
    (void)w;
    ++vp_wake_signals;
}
static inline int z72_task_wake_wait(struct z72_task_wake *w, z72_u32 timeout_ms)
{
    (void)w;
    vp_wake_last_timeout = timeout_ms;
    if (timeout_ms == Z72_WAKE_FOREVER) { ++vp_wake_forever_waits; return 1; }
    ++vp_wake_timed_waits;
    return 0;
}
#endif
