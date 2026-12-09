/* SPDX-License-Identifier: MIT */
#include "diagnostics.h"

enum {
    REC_START=1, REC_ARMED, REC_TARGET, REC_GRAPH, REC_READY, REC_ALLOCATE, REC_BUFFERS,
    REC_CODEC, REC_TIMING_POST, REC_TIMING_APPLIED
};
enum {
    MUX_NOT_REACHED, MUX_CONTEXT, MUX_FORMAT, MUX_SAMPLES, MUX_UNWRITTEN_TIME,
    MUX_AUDIO, MUX_FRAME_INTERVAL, MUX_TAIL, MUX_NATIVE_FAILED, MUX_WRITTEN
};

static struct {
    u32 checkpoint, start_events, arguments, tv, post_status, timing_status,
        period_us, graph_frames, buffers_allocated, carried, apply_recorded_ms, result;
    u32 mux_status, mux_submitted, mux_samples, mux_first_frame, mux_sample_flags,
        mux_audio_samples, mux_elapsed_ms, mux_video_ticks, mux_frame, mux_interval_ms,
        mux_writer_events;
    u32 native_limit_ms, storage_budget_mib, storage_used_mib, stop_condition;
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
    FIELD(mux_status);
    if (__atomic_load_n(&trace.native_limit_ms,__ATOMIC_RELAXED)) {
        FIELD(native_limit_ms);
        FIELD(storage_budget_mib);
        FIELD(storage_used_mib);
        FIELD(stop_condition);
    }
    if (__atomic_load_n(&trace.mux_status,__ATOMIC_RELAXED)) {
        FIELD(mux_submitted);
        FIELD(mux_samples);
        FIELD(mux_first_frame);
        FIELD(mux_sample_flags);
        FIELD(mux_writer_events);
        FIELD(mux_audio_samples);
        FIELD(mux_elapsed_ms);
        FIELD(mux_video_ticks);
        FIELD(mux_frame);
        FIELD(mux_interval_ms);
    }
#undef FIELD
}

const struct z72_diagnostics_source z72_slow_shutter_diagnostics={"movie_slow_shutter",collect_trace};
