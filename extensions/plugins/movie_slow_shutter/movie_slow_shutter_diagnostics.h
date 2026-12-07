/* SPDX-License-Identifier: MIT */
#ifdef Z72_SLOW_SHUTTER_TRACE
#include "diagnostics.h"

enum {
    REC_START=1, REC_ARMED, REC_TARGET, REC_GRAPH, REC_READY, REC_ALLOCATE, REC_BUFFERS,
    REC_CODEC, REC_TIMING_POST, REC_TIMING_APPLIED
};

static struct {
    u32 checkpoint, start_events, arguments, tv, post_status, timing_status,
        period_us, graph_frames, buffers_allocated, carried, apply_recorded_ms, result;
} trace;

#define TRACE(field,value) __atomic_store_n(&trace.field,(value),__ATOMIC_RELAXED)

static void collect_trace(struct z72_diagnostic_log *log)
{
#define FIELD(field) z72_diagnostics_u32(log,#field,__atomic_load_n(&trace.field,__ATOMIC_RELAXED))
    FIELD(checkpoint);
    FIELD(start_events);
    FIELD(arguments);
    FIELD(tv);
    FIELD(post_status);
    FIELD(timing_status);
    FIELD(period_us);
    FIELD(graph_frames);
    FIELD(buffers_allocated);
    FIELD(carried);
    FIELD(apply_recorded_ms);
    FIELD(result);
#undef FIELD
}

const struct z72_diagnostics_source z72_slow_shutter_diagnostics={"movie_slow_shutter",collect_trace};
#else
#define TRACE(field,value) ((void)0)
#endif
