/* SPDX-License-Identifier: MIT */
#ifndef Z72_MOVIE_NLOG_COMPLETION_H
#define Z72_MOVIE_NLOG_COMPLETION_H
#include "z72.h"
typedef void (*nlog_wait_result)(z72_u32 work, z72_u32 observed, z72_u32 expected, z72_u32 result);
enum { NLOG_DONE_SLOT = 0xb2bd0f98u, NLOG_DONE_NATIVE = 0x10269d37u };
static nlog_wait_result nlog_done_wait_sink;
static z72_u32 nlog_done_enabled;
static inline z72_u32 nlog_done_dispatch(z72_u32 context) { return context; }
static inline z72_u32 nlog_completion_watch_prepare(nlog_wait_result sink)
{
    nlog_done_wait_sink = sink;
    return 1u;
}
#endif
