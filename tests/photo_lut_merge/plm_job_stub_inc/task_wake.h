/* SPDX-License-Identifier: MIT */
#ifndef Z72_TASK_WAKE_H
#define Z72_TASK_WAKE_H
#include "z72.h"
#define Z72_WAKE_FOREVER 0xffffffffu
struct z72_task_wake { z72_u32 event; };
extern unsigned plm_job_wake_signals;
static inline int z72_task_wake_init(struct z72_task_wake *w)
{
    if (!w) return 0;
    w->event = 1u;
    return 1;
}
static inline void z72_task_wake_signal(struct z72_task_wake *w)
{
    (void)w;
    ++plm_job_wake_signals;
}
static inline int z72_task_wake_wait(struct z72_task_wake *w, z72_u32 timeout_ms)
{
    (void)w; (void)timeout_ms;
    return 1;
}
#endif
