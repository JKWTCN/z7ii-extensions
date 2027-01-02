/* SPDX-License-Identifier: MIT */
#ifndef Z72_TASK_WAKE_H
#define Z72_TASK_WAKE_H

#include "z72.h"

#define Z72_WAKE_FOREVER 0xffffffffu

struct z72_task_wake {
    z72_u32 event;
};

static inline int z72_task_wake_init(struct z72_task_wake *w)
{
    if (!w) return 0;
    if ((int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)<=0) {
        ((void (*)(z72_u32 *))0x10361083u)(&w->event);
        __atomic_thread_fence(__ATOMIC_RELEASE);
    }
    return (int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)>0;
}

static inline void z72_task_wake_signal(struct z72_task_wake *w)
{
    if (!w || (int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)<=0) return;
    ((void (*)(z72_u32 *,z72_u32))0x103610cdu)(&w->event,1u);
}

static inline int z72_task_wake_wait(struct z72_task_wake *w,z72_u32 timeout_ms)
{
    if (!w || (int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)<=0) {
        z72_u32 delay=timeout_ms==Z72_WAKE_FOREVER || timeout_ms>50u ? 50u : timeout_ms;
        if (delay) ((void (*)(z72_u32))0x103dc539u)(delay);
        return 0;
    }
    z72_u32 bits=0;
    int woke;
    if (timeout_ms==Z72_WAKE_FOREVER) {
        ((void (*)(z72_u32 *,z72_u32,z72_u32 *))0x103610dbu)(&w->event,1u,&bits);
        woke=(bits&1u)!=0;
    } else {
        woke=((int (*)(z72_u32 *,z72_u32,z72_u32 *,z72_u32))0x10361117u)(
            &w->event,1u,&bits,timeout_ms)!=0 && (bits&1u)!=0;
    }
    if (woke) ((void (*)(z72_u32 *,z72_u32))0x103610d3u)(&w->event,1u);
    return woke;
}

static inline __attribute__((noreturn)) void z72_native_task_exit(void)
{
    for (;;) ((void (*)(void))0x101045f1u)();
}

#endif
