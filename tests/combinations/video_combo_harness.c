/* SPDX-License-Identifier: MIT */
/* Real-code Host C combination test harness for Z 7II video SDK & plugins.
 *
 * Driven by tests/combinations/test_video_combinations.py via clang -m32.
 * Each COMBO_SUITE_* macro compiles the real repository C/H sources wrapped
 * by z72_host_harness.write_wrapped_source() with only hardware memory/call
 * macros redirected to host mocks.
 */
#include "z72.h"
#include "z72_test.h"
#include "movie_capture.h"
#include "frame_producers.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef z72_u32 u32;
typedef unsigned char u8;
typedef unsigned short u16;

static void *harness_call(u32 address);
static void *harness_mem(u32 address);

/* Common helpers used by wrapped SDK headers / stubs */
static u32 mock_copy_code_calls;
static u32 mock_write_call_calls;
static u32 mock_clean_code_calls;
static u32 mock_sync_code_calls;
static int mock_copy_code_fail;

static int mock_copy_code(void *dst, u32 src, u32 bytes, u32 checksum)
{
    (void)src; (void)checksum;
    ++mock_copy_code_calls;
    if (mock_copy_code_fail) return 1;
    memset(dst, 0x90, bytes);
    return 0;
}

static void mock_write_call(u32 site, u32 stub, u32 target)
{
    (void)site; (void)stub; (void)target;
    ++mock_write_call_calls;
}

static void mock_clean_code(const void *addr, u32 bytes)
{
    (void)addr; (void)bytes;
    ++mock_clean_code_calls;
}

static void mock_sync_code(void)
{
    ++mock_sync_code_calls;
}

static u32 mock_zebra_wrapper_calls;
static u32 mock_zebra_wrapper(z72_frame_fn fn, u32 context, u32 a, u32 b, u32 c)
{
    ++mock_zebra_wrapper_calls;
    return fn(context, a, b, c);
}

/* ============================================================================
 * SUITE 1: CORE SDK (movie_capture.c + frame_producers.c + movie_dispatch.c + movie_ui.c)
 * ============================================================================ */
#if defined(COMBO_SUITE_CORE_SDK)

#include "features.h"
#include "services.h"
#include "movie_timing.h"

/* Forward declarations for wrapped SDK units compiled as extra TUs or inline */
static u32 mock_mux_control_slot;
static u32 mock_mux_task_slot;
static u32 mock_ui_slot;
static u32 mock_record_slot;
static u32 mock_producer_slots[18];

static const u32 producer_addrs[18] = {
    0xb2bcf484u, 0xb2bd0208u, 0xb2bd0f8cu, 0xb2bd1e98u, 0xb2bd27bcu, 0xb2bd49c4u,
    0xb2bd3304u, 0xb2bd3e58u, 0xb2bcfeccu, 0xb2bc870cu,
    0xb2bcf490u, /* STANDBY_SLOT */
    0xb2bd0214u,
    0xb2bd0f98u, /* RECORD_SLOT */
    0xb2bd1ea4u, 0xb2bd27c8u, 0xb2bd3310u, 0xb2bd3e64u, 0xb2bd49d0u,
};
static const u32 producer_natives[18] = {
    0x1026968bu, 0x1026968bu, 0x1026968bu, 0x1026968bu, 0x1026968bu, 0x1026968bu,
    0x102697cfu, 0x102697cfu, 0x10269a55u, 0x10269d37u,
    0x10269d37u, 0x10269d37u, 0x10269d37u, 0x10269d37u, 0x10269d37u, 0x10269d37u,
    0x10269d37u, 0x10269d37u,
};

static u32 mock_raw_irq_slot;
static u32 mock_graph_slot;
static u32 mock_encoder_slot;
static u32 mock_vfr_codec_slot;
static u32 mock_live_codec_slot;

static void *harness_mem(u32 address)
{
    if (address == Z72_MUX_CONTROL_SLOT) return &mock_mux_control_slot;
    if (address == 0xb1f2d84cu) return &mock_mux_task_slot;
    if (address == 0xb2982114u) return &mock_ui_slot;
    if (address == 0xb1f5926cu) return &mock_record_slot;
    if (address == 0xb2b5e098u) return &mock_raw_irq_slot;
    if (address == 0xb2bd0fa4u) return &mock_graph_slot;
    if (address == 0xb1f58dfcu) return &mock_encoder_slot;
    if (address == 0xb1d41b2cu) return &mock_live_codec_slot;
    for (u32 i = 0; i < 18u; ++i)
        if (address == producer_addrs[i]) return &mock_producer_slots[i];
    static u32 dummy[16];
    return &dummy[(address >> 2) & 15u];
}

/* Call-order trace */
static char call_order[16][24];
static int call_order_len;
static void trace_step(const char *s)
{
    if (call_order_len < 16) {
        strncpy(call_order[call_order_len], s, 23);
        call_order[call_order_len][23] = '\0';
        ++call_order_len;
    }
}

static int mock_timing_active_flag;
static int mock_timing_record_calls;
static int mock_timing_finish_calls;
static int mock_svc_record_calls;
static int mock_native_record_calls;
static int mock_before_mux_calls;
static int mock_native_finish_calls;
static int mock_native_ui_calls;
static int mock_after_ui_calls;
static int mock_ui_override_calls;
static int mock_svc_track_calls;

static int timing_active(void) { return mock_timing_active_flag; }
static void timing_record(u32 ev) { (void)ev; ++mock_timing_record_calls; trace_step("timing_record"); }
static u32 timing_finish(u32 ctx, u32 flags, z72_movie_finish next)
{
    ++mock_timing_finish_calls;
    trace_step("timing_finish");
    return next(ctx, flags);
}
static const struct z72_movie_timing test_timing = {
    .active = timing_active,
    .record = timing_record,
    .finish = timing_finish,
};

static void svc_movie_record(u32 ev) { (void)ev; ++mock_svc_record_calls; trace_step("svc_record"); }
static u32 svc_movie_open(void) { return 1; }
static u32 svc_movie_split(void) { return 2; }
static u32 svc_movie_track(u32 ctx) { (void)ctx; ++mock_svc_track_calls; trace_step("svc_track"); return 0; }
static u32 mock_rot_header_finish(u32 ctx, u32 flags) { (void)flags; trace_step("rot_header"); return svc_movie_track(ctx); }

static void feat_before_mux(u32 ctx) { (void)ctx; ++mock_before_mux_calls; trace_step("before_mux"); }
static void feat_after_ui(void) { ++mock_after_ui_calls; trace_step("after_ui"); }
static void feat_ui_override_a(u32 ev, void (*next)(u32)) { ++mock_ui_override_calls; trace_step("ui_ovr_a"); next(ev); }
static void feat_ui_override_b(u32 ev, void (*next)(u32)) { ++mock_ui_override_calls; trace_step("ui_ovr_b"); next(ev); }

static struct z72_feature feat_a, feat_b, feat_empty;
const struct z72_feature *z72_feature_registry[Z72_FEATURE_COUNT] = { &feat_a, &feat_b, &feat_empty, &feat_empty };
static struct z72_services mutable_services;
const struct z72_services *const z72_services = &mutable_services;

const struct z72_movie_timing *z72_active_movie_timing(void)
{
    for (u32 i = 0; i < Z72_FEATURE_COUNT; ++i) {
        if (!z72_feature_registry[i]) continue;
        const struct z72_movie_timing *t = z72_feature_registry[i]->movie_timing;
        if (t && t->active()) return t;
    }
    return 0;
}

void z72_movie_before_mux_header(u32 ctx)
{
    for (u32 i = 0; i < Z72_FEATURE_COUNT; ++i)
        if (z72_feature_registry[i] && z72_feature_registry[i]->before_mux_header)
            z72_feature_registry[i]->before_mux_header(ctx);
}

static void fn_native_record(u32 ev) { (void)ev; ++mock_native_record_calls; trace_step("native_record"); }
static u32 fn_native_finish(u32 ctx, u32 flags) { (void)ctx; (void)flags; ++mock_native_finish_calls; trace_step("native_finish"); return 0; }
static void fn_native_ui(u32 ev) { (void)ev; ++mock_native_ui_calls; trace_step("native_ui"); }
static u32 fn_native_done(u32 ctx, u32 a, u32 b, u32 c) { (void)ctx; (void)a; (void)b; (void)c; return 0x42u; }

static void *harness_call(u32 address)
{
    switch (address) {
    case Z72_MOVIE_RECORD_NATIVE: return (void *)fn_native_record;
    case 0x10539795u: return (void *)fn_native_finish;
    case 0x104584cfu: return (void *)fn_native_ui;
    case 0x10269d37u: return (void *)fn_native_done;
    case 0x1026968bu: return (void *)fn_native_done;
    case 0x102697cfu: return (void *)fn_native_done;
    case 0x10269a55u: return (void *)fn_native_done;
    default:
        fprintf(stderr, "Unexpected core SDK call 0x%08x\n", address);
        abort();
    }
}

/* Include wrapped real SDK C sources */
#include "frame_producers_under_test.c"
#include "movie_capture_under_test.c"
#include "movie_dispatch_under_test.c"
#include "movie_ui_under_test.c"

static void reset_core(void)
{
    z72_movie_mode_release((enum z72_movie_mode)(Z72_MOVIE_RAW | Z72_MOVIE_SLOW | Z72_MOVIE_OPEN_GATE | Z72_MOVIE_NLOG));
    __atomic_store_n(&wrapper, 0, __ATOMIC_RELEASE);
    completion[0] = NATIVE_DONE;
    completion[1] = NATIVE_DONE;
    for (u32 i = 0; i < 18u; ++i) mock_producer_slots[i] = producer_natives[i];
    mock_mux_control_slot = Z72_MUX_CONTROL;
    mock_mux_task_slot = MUX_TASK_NATIVE;
    mock_ui_slot = UI_NATIVE;
    mock_record_slot = Z72_MOVIE_RECORD_NATIVE;
    mock_raw_irq_slot = 0x1020a9b3u;
    mock_graph_slot = 0x10269f0du;
    mock_encoder_slot = 0x10485e77u;
    mock_live_codec_slot = 0x1075bb95u;
    mock_copy_code_calls = mock_write_call_calls = mock_clean_code_calls = mock_sync_code_calls = 0;
    mock_copy_code_fail = 0;
    mock_zebra_wrapper_calls = 0;
    mock_timing_active_flag = 0;
    mock_timing_record_calls = mock_timing_finish_calls = 0;
    mock_svc_record_calls = mock_native_record_calls = 0;
    mock_before_mux_calls = mock_native_finish_calls = mock_svc_track_calls = 0;
    mock_native_ui_calls = mock_after_ui_calls = mock_ui_override_calls = 0;
    call_order_len = 0;
    memset(&feat_a, 0, sizeof(feat_a));
    memset(&feat_b, 0, sizeof(feat_b));
    memset(&mutable_services, 0, sizeof(mutable_services));
}

Z72_TEST(test_mode_claim_matrix)
{
    reset_core();
    const enum z72_movie_mode modes[4] = {
        Z72_MOVIE_RAW, Z72_MOVIE_SLOW, Z72_MOVIE_OPEN_GATE, Z72_MOVIE_NLOG
    };
    /* Expected can_coexist[held][requested] (self re-claim is always forbidden) */
    const int allow[4][4] = {
        /* held=RAW       */ { 0, 1, 0, 0 },
        /* held=SLOW      */ { 1, 0, 0, 1 },
        /* held=OPEN_GATE */ { 0, 0, 0, 0 },
        /* held=NLOG      */ { 0, 1, 0, 0 },
    };
    for (int h = 0; h < 4; ++h) {
        Z72_ASSERT(z72_movie_mode_available(modes[h]));
        Z72_ASSERT(z72_movie_mode_claim(modes[h]));
        Z72_ASSERT(z72_movie_mode_claimed(modes[h]));
        for (int r = 0; r < 4; ++r) {
            Z72_ASSERT_EQ(z72_movie_mode_available(modes[r]), allow[h][r]);
            int ok = z72_movie_mode_claim(modes[r]);
            Z72_ASSERT_EQ(ok, allow[h][r]);
            if (ok) {
                Z72_ASSERT(z72_movie_mode_claimed(modes[r]));
                z72_movie_mode_release(modes[r]);
                Z72_ASSERT(!z72_movie_mode_claimed(modes[r]));
                Z72_ASSERT(z72_movie_mode_claimed(modes[h]));
            }
        }
        /* RAW + SLOW together must still exclude OPEN_GATE and NLOG */
        if (modes[h] == Z72_MOVIE_RAW) {
            Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_SLOW));
            Z72_ASSERT(!z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
            Z72_ASSERT(!z72_movie_mode_claim(Z72_MOVIE_NLOG));
            z72_movie_mode_release(Z72_MOVIE_SLOW);
        }
        /* NLOG + SLOW together must still exclude OPEN_GATE and RAW */
        if (modes[h] == Z72_MOVIE_NLOG) {
            Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_SLOW));
            Z72_ASSERT(!z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
            Z72_ASSERT(!z72_movie_mode_claim(Z72_MOVIE_RAW));
            z72_movie_mode_release(Z72_MOVIE_SLOW);
        }
        z72_movie_mode_release(modes[h]);
        Z72_ASSERT(!z72_movie_mode_claimed(modes[h]));
    }
}

Z72_TEST(test_rapid_mode_switching_and_hooks)
{
    reset_core();
    z72_frame_producers_bind(mock_zebra_wrapper);
    const u32 STANDBY_SLOT = 0xb2bcf490u;
    const u32 RECORD_SLOT = 0xb2bd0f98u;
    const u32 NATIVE_DONE_FN = 0x10269d37u;
    const u32 og_hook = 0xdead0001u, raw_hook = 0xdead0002u, nlog_hook = 0xdead0003u, slow_hook = 0xdead0004u;

    for (int i = 0; i < 100; ++i) {
        /* OPEN_GATE takes STANDBY + RECORD + RAW_IRQ + GRAPH */
        Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
        Z72_ASSERT(z72_movie_hook_replace(STANDBY_SLOT, NATIVE_DONE_FN, og_hook));
        Z72_ASSERT(z72_movie_hook_replace(RECORD_SLOT, NATIVE_DONE_FN, og_hook));
        Z72_ASSERT(z72_movie_hook_replace(0xb2b5e098u, 0x1020a9b3u, og_hook));
        Z72_ASSERT(z72_movie_hook_replace(0xb2bd0fa4u, 0x10269f0du, og_hook));
        /* Everyone else blocked */
        Z72_ASSERT(!z72_movie_mode_claim(Z72_MOVIE_RAW));
        Z72_ASSERT(!z72_movie_mode_claim(Z72_MOVIE_NLOG));
        Z72_ASSERT(!z72_movie_mode_claim(Z72_MOVIE_SLOW));
        Z72_ASSERT(z72_movie_hook_replace(STANDBY_SLOT, og_hook, NATIVE_DONE_FN));
        Z72_ASSERT(z72_movie_hook_replace(RECORD_SLOT, og_hook, NATIVE_DONE_FN));
        Z72_ASSERT(z72_movie_hook_replace(0xb2b5e098u, og_hook, 0x1020a9b3u));
        Z72_ASSERT(z72_movie_hook_replace(0xb2bd0fa4u, og_hook, 0x10269f0du));
        z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);

        /* RAW */
        Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_RAW));
        Z72_ASSERT(z72_movie_hook_replace(0xb2b5e098u, 0x1020a9b3u, raw_hook));
        Z72_ASSERT(!z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
        Z72_ASSERT(!z72_movie_mode_claim(Z72_MOVIE_NLOG));
        Z72_ASSERT(z72_movie_hook_replace(0xb2b5e098u, raw_hook, 0x1020a9b3u));
        z72_movie_mode_release(Z72_MOVIE_RAW);

        /* NLOG */
        Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_NLOG));
        Z72_ASSERT(z72_movie_hook_replace(STANDBY_SLOT, NATIVE_DONE_FN, nlog_hook));
        Z72_ASSERT(z72_movie_hook_replace(RECORD_SLOT, NATIVE_DONE_FN, nlog_hook));
        Z72_ASSERT(!z72_movie_mode_claim(Z72_MOVIE_RAW));
        Z72_ASSERT(!z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
        Z72_ASSERT(z72_movie_hook_replace(STANDBY_SLOT, nlog_hook, NATIVE_DONE_FN));
        Z72_ASSERT(z72_movie_hook_replace(RECORD_SLOT, nlog_hook, NATIVE_DONE_FN));
        z72_movie_mode_release(Z72_MOVIE_NLOG);

        /* SLOW */
        Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_SLOW));
        Z72_ASSERT(z72_movie_hook_replace(0xb2bd0fa4u, 0x10269f0du, slow_hook));
        Z72_ASSERT(!z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
        Z72_ASSERT(z72_movie_hook_replace(0xb2bd0fa4u, slow_hook, 0x10269f0du));
        z72_movie_mode_release(Z72_MOVIE_SLOW);
    }
    Z72_ASSERT_EQ(completion[0], NATIVE_DONE_FN);
    Z72_ASSERT_EQ(completion[1], NATIVE_DONE_FN);
    Z72_ASSERT_EQ(mock_raw_irq_slot, 0x1020a9b3u);
    Z72_ASSERT_EQ(mock_graph_slot, 0x10269f0du);
}

Z72_TEST(test_frame_producers_zebra_lease_and_firmware_reset)
{
    reset_core();
    const u32 STANDBY_SLOT = 0xb2bcf490u;
    const u32 RECORD_SLOT = 0xb2bd0f98u;
    const u32 NATIVE_DONE_FN = 0x10269d37u;
    const u32 fake_owner = 0x55aa1234u;

    z72_frame_producers_bind(mock_zebra_wrapper);
    Z72_ASSERT_EQ(mock_producer_slots[10], (u32)fp_standby);
    Z72_ASSERT_EQ(mock_producer_slots[12], (u32)fp_record);

    /* Acquire leases through zebra dispatcher */
    Z72_ASSERT(z72_movie_hook_replace(STANDBY_SLOT, NATIVE_DONE_FN, fake_owner));
    Z72_ASSERT(z72_movie_hook_replace(RECORD_SLOT, NATIVE_DONE_FN, fake_owner));
    Z72_ASSERT_EQ(completion[0], fake_owner);
    Z72_ASSERT_EQ(completion[1], fake_owner);

    /* Simulate firmware resetting outer slots back to NATIVE_DONE while leased */
    mock_producer_slots[10] = NATIVE_DONE_FN;
    mock_producer_slots[12] = NATIVE_DONE_FN;

    /* Releasing the held lease MUST still clear completion[0..1] */
    Z72_ASSERT(z72_movie_hook_replace(STANDBY_SLOT, fake_owner, NATIVE_DONE_FN));
    Z72_ASSERT(z72_movie_hook_replace(RECORD_SLOT, fake_owner, NATIVE_DONE_FN));
    Z72_ASSERT_EQ(completion[0], NATIVE_DONE_FN);
    Z72_ASSERT_EQ(completion[1], NATIVE_DONE_FN);

    /* Refresh restores outer zebra slots without touching foreign handler */
    mock_producer_slots[10] = 0x99990001u;
    z72_frame_producers_refresh();
    Z72_ASSERT_EQ(mock_producer_slots[10], 0x99990001u);
    Z72_ASSERT_EQ(mock_producer_slots[12], (u32)fp_record);

    /* Acquiring lease when a foreign handler occupies outer slot MUST fail */
    Z72_ASSERT(!z72_movie_hook_replace(STANDBY_SLOT, NATIVE_DONE_FN, fake_owner));
}

Z72_TEST(test_dispatch_prepare_mux_ensure_and_order)
{
    reset_core();
    mutable_services.movie_record = svc_movie_record;
    mutable_services.movie_open = svc_movie_open;
    mutable_services.movie_split = svc_movie_split;
    mutable_services.movie_track = svc_movie_track;
    feat_a.before_mux_header = feat_before_mux;
    feat_b.movie_timing = &test_timing;

    Z72_ASSERT(z72_movie_dispatch_prepare());
    z72_movie_dispatch_install();
    Z72_ASSERT(z72_movie_record_owned());
    Z72_ASSERT(z72_movie_mux_owned());

    /* Non-VFR: record() goes to movie_limit (svc_record), mux_finish() calls before_mux -> next */
    mock_timing_active_flag = 0;
    call_order_len = 0;
    record(1u);
    Z72_ASSERT_EQ(mock_svc_record_calls, 1);
    Z72_ASSERT_EQ(mock_timing_record_calls, 0);
    mux_finish(0x1000u, 0u);
    Z72_ASSERT_EQ(mock_before_mux_calls, 1);
    Z72_ASSERT_EQ(mock_timing_finish_calls, 0);
    Z72_ASSERT_STR_EQ(call_order[1], "before_mux");

    /* VFR active: record() goes to timing_record (bypasses svc_record), mux_finish() runs before_mux -> timing_finish */
    mock_timing_active_flag = 1;
    call_order_len = 0;
    record(1u);
    Z72_ASSERT_EQ(mock_svc_record_calls, 1); /* unchanged! */
    Z72_ASSERT_EQ(mock_timing_record_calls, 1);
    mux_finish(0x1000u, 0u);
    Z72_ASSERT_EQ(mock_timing_finish_calls, 1);
    Z72_ASSERT_STR_EQ(call_order[1], "before_mux");
    Z72_ASSERT_STR_EQ(call_order[2], "timing_finish");

    /* Simulate native task registration resetting MUX_TASK_SLOT -> z72_movie_mux_ensure() recovers */
    mock_mux_task_slot = MUX_TASK_NATIVE;
    Z72_ASSERT(!z72_movie_mux_owned());
    Z72_ASSERT(z72_movie_mux_ensure());
    Z72_ASSERT(z72_movie_mux_owned());

    /* Foreign mux handler MUST NOT be clobbered by z72_movie_mux_ensure() */
    mock_mux_task_slot = 0x12345678u;
    Z72_ASSERT(!z72_movie_mux_ensure());
    Z72_ASSERT_EQ(mock_mux_task_slot, 0x12345678u);
}

Z72_TEST(test_movie_ui_single_override_conflict)
{
    reset_core();
    feat_a.movie_ui = feat_ui_override_a;
    feat_b.after_movie_ui = feat_after_ui;
    Z72_ASSERT(z72_movie_ui_prepare());
    z72_movie_ui_install();
    movie_ui(0x10u);
    Z72_ASSERT_EQ(mock_ui_override_calls, 1);
    Z72_ASSERT_EQ(mock_native_ui_calls, 1);
    Z72_ASSERT_EQ(mock_after_ui_calls, 1);
    Z72_ASSERT_STR_EQ(call_order[0], "ui_ovr_a");
    Z72_ASSERT_STR_EQ(call_order[1], "native_ui");
    Z72_ASSERT_STR_EQ(call_order[2], "after_ui");

    /* Two features with .movie_ui MUST be rejected by z72_movie_ui_prepare() */
    mock_ui_slot = UI_NATIVE;
    feat_b.movie_ui = feat_ui_override_b;
    Z72_ASSERT(!z72_movie_ui_prepare());
}

int main(void)
{
    Z72_RUN(test_mode_claim_matrix);
    Z72_RUN(test_rapid_mode_switching_and_hooks);
    Z72_RUN(test_frame_producers_zebra_lease_and_firmware_reset);
    Z72_RUN(test_dispatch_prepare_mux_ensure_and_order);
    Z72_RUN(test_movie_ui_single_override_conflict);
    return z72_test_summary();
}

/* ============================================================================
 * SUITE 2: ALLOWED OPEN GATE STACK
 *   movie_open_gate (1372P 25p/29.97p/50p High) + movie_bitrate + movie_limit
 *   + movie_record_countup + movie_rotation + custom_disp movie_time_row
 * ============================================================================ */
#elif defined(COMBO_SUITE_ALLOWED_OG_STACK)

#include "features.h"
#include "services.h"
#include "movie_timing.h"
#include "inline_call.h"
#include "diagnostics.h"
#include "extension_settings.h"
#include "setup_switch.h"

/* Real stock C 1.70 video_mode table entries verified against eg1840_mas_01700.bin */
struct host_video_mode {
    u32 dimensions, timescale, frame_duration, reserved, gop, peak, average, flags;
};
static struct host_video_mode mock_mode_table[20] = {
    [4]  = { (2160u << 16) | 3840u, 30000u, 1001u, 0, 983041u,  144000000u, 120000000u, 0 },
    [6]  = { (2160u << 16) | 3840u, 25000u, 1000u, 0, 786433u,  144000000u, 120000000u, 0 },
    [8]  = { (2160u << 16) | 3840u, 24000u, 1001u, 0, 786433u,  144000000u, 120000000u, 0 },
    [10] = { (1080u << 16) | 1920u, 60000u, 1001u, 0, 1966083u,  56000000u,  48000000u, 0 },
    [12] = { (1080u << 16) | 1920u, 50000u, 1000u, 0, 1572867u,  56000000u,  48000000u, 0 },
    [14] = { (1080u << 16) | 1920u, 30000u, 1001u, 0, 983043u,   28000000u,  24000000u, 0 },
    [16] = { (1080u << 16) | 1920u, 25000u, 1000u, 0, 786435u,   28000000u,  24000000u, 0 },
    [18] = { (1080u << 16) | 1920u, 24000u, 1001u, 0, 786435u,   28000000u,  24000000u, 0 },
};

/* Mock state for movie_limit, countup, rotation, og_mux_header, custom_disp */
static u8 mock_limit_blocked;
static u8 mock_rec_active;
static u32 mock_budget;
static u8 mock_rec_config[256];
static u8 mock_rec_parent[256];
static u8 mock_rec_format[32];
static u8 mock_ui_cfg0[256];
static u8 mock_ui_cfg1[256];
static u8 mock_movie_phase;
static u32 mock_movie_elapsed_ms;
static u32 mock_bitrate_on;
static u32 mock_req_index;
static u32 mock_mux_ctrl_slot = Z72_MUX_CONTROL;
static u32 mock_mux_ctrl[0x400];
static u32 mock_pose;
static u32 mock_rot_open_file = 1u;
static u32 mock_rot_split_file = 2u;
static u8 mock_track_matrix[36];
static u32 mock_track_matrix_ctx;
static int mock_track_matrix_writes;
static int mock_ml_ui_publish_calls;
static int mock_ml_ui_refresh_calls;
static int mock_ml_mutex_held;
static int mock_native_record_calls;
static u32 mock_last_record_events;
static char mock_last_countup_text[32];
static u32 mock_countup_calls;
static u32 mock_calc_duration_val = 7200000u;
static u32 mock_last_calc_lo, mock_last_calc_hi;

/* Open Gate state for z72_open_gate_matches_bitrate_rate + og_mux_header */
static u32 mock_og_state = 3u; /* WIDE */
static u32 mock_og_stock_req = 0u;
static u32 mock_og_codec_rate = 3u; /* 25p=3, 30p=2, 50p=1 */
static u32 mock_og_live_configured = 1u;
static u8 mock_og_mux_work[0x1000];
static u32 mock_og_mux_work_ptr[2];
static u32 mock_og_mux_header_trace;

/* custom_disp state */
static u8 mock_disp_state[0x300];
static u32 mock_disp_desc_table[64];
static u32 mock_disp_widget23_desc[16];
static u8 mock_disp_widget23_ctrl[16 * 0x30];
static int mock_native_time_row_calls;

/* Call order trace */
static char mux_order[8][24];
static int mux_order_len;
static void note_order(const char *s)
{
    if (mux_order_len < 8) {
        strncpy(mux_order[mux_order_len], s, 23);
        mux_order[mux_order_len][23] = '\0';
        ++mux_order_len;
    }
}

/* SDK mock hooks */
u32 z72_bitrate_profile(void) { return mock_bitrate_on; }
int z72_bitrate_save_profile(u32 v) { mock_bitrate_on = v; return 1; }
char z72_bitrate_settings_drive(void) { return 'A'; }
const struct extension_settings_profile z72_bitrate_profiles[1] = {{0}};
void z72_movie_menu_switch_status(u32 *s, u32 r, u32 on) { (void)s; (void)r; (void)on; }
void setup_switch_prepare(struct setup_switch_menu *m, u32 id, const z72_menu_callback *a, void (*init)(const u32 *))
{ (void)m; (void)id; (void)a; (void)init; }
void setup_switch_page_init(const u32 *p, u32 t, u32 id) { (void)p; (void)t; (void)id; }
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, u32 t)
{ (void)s; (void)t; return Z72_INLINE_READY; }
int extension_settings_save(struct extension_settings_file *f, u32 v) { (void)f; (void)v; return 1; }
void z72_diagnostics_text(struct z72_diagnostic_log *l, const char *k, const char *v) { (void)l; (void)k; (void)v; }
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, u32 v) { (void)l; (void)k; (void)v; }

/* Address router */
static void *harness_mem(u32 address)
{
    if (address >= 0x10918ad4u && address < 0x10918ad4u + sizeof(mock_mode_table))
        return (u8 *)mock_mode_table + (address - 0x10918ad4u);
    if (address == 0xb188abd2u) return &mock_limit_blocked;
    if (address == 0xb1811798u) return &mock_rec_active;
    if (address == 0xb18117dcu) return &mock_budget;
    if (address == 0xb1811788u) return &mock_movie_phase;
    if (address == 0xb202ddd0u + 0x1c0u) return &mock_movie_elapsed_ms;
    if (address == Z72_MUX_CONTROL_SLOT) return &mock_mux_ctrl_slot;
    if (address >= Z72_MUX_CONTROL && address < Z72_MUX_CONTROL + sizeof(mock_mux_ctrl))
        return (u8 *)mock_mux_ctrl + (address - Z72_MUX_CONTROL);
    if (address >= 0xb1f598c8u && address < 0xb1f598c8u + sizeof(mock_rec_config))
        return mock_rec_config + (address - 0xb1f598c8u);
    if (address >= 0xb1f59078u && address < 0xb1f59078u + sizeof(mock_rec_parent))
        return mock_rec_parent + (address - 0xb1f59078u);
    if (address >= 0xb1f59958u && address < 0xb1f59958u + sizeof(mock_rec_format))
        return mock_rec_format + (address - 0xb1f59958u);
    if (address >= 0xb2982160u && address < 0xb2982160u + sizeof(mock_ui_cfg0))
        return mock_ui_cfg0 + (address - 0xb2982160u);
    if (address >= 0xb2982518u && address < 0xb2982518u + sizeof(mock_ui_cfg1))
        return mock_ui_cfg1 + (address - 0xb2982518u);
    if (address >= 0xb202be70u && address < 0xb202be70u + sizeof(mock_disp_state))
        return mock_disp_state + (address - 0xb202be70u);
    if (address >= 0x1094aa24u && address < 0x1094aa24u + sizeof(mock_disp_desc_table))
        return (u8 *)mock_disp_desc_table + (address - 0x1094aa24u);
    if (address == 0xb1f58dc8u) return &mock_og_mux_work_ptr[0];
    if (address == 0xb1f58dccu) return &mock_og_mux_work_ptr[1];
    if (address >= (u32)mock_og_mux_work && address < (u32)mock_og_mux_work + sizeof(mock_og_mux_work))
        return (void *)address;
    if (address >= (u32)mock_disp_widget23_desc && address < (u32)mock_disp_widget23_desc + sizeof(mock_disp_widget23_desc))
        return (void *)address;
    if (address >= (u32)mock_disp_widget23_ctrl && address < (u32)mock_disp_widget23_ctrl + sizeof(mock_disp_widget23_ctrl))
        return (void *)address;
    static u32 dummy[16];
    return &dummy[(address >> 2) & 15u];
}

/* Mock native calls */
static void fn_mode_lookup(const void *req, u8 *out_idx) { (void)req; *out_idx = (u8)mock_req_index; }
static void *fn_memcpy(void *d, const void *s, u32 n) { return memcpy(d, s, n); }
static int fn_trylock(u32 m, u32 t) { (void)t; if (m == 0xb188abd8u) mock_ml_mutex_held = 1; return 1; }
static int fn_lock(u32 m) { if (m == 0xb188abd8u) mock_ml_mutex_held = 1; return 1; }
static void fn_unlock(u32 m) { if (m == 0xb188abd8u) mock_ml_mutex_held = 0; }
static u32 fn_calc_duration(u32 req_addr)
{
    const u32 *r = (const u32 *)req_addr;
    mock_last_calc_lo = r[2];
    mock_last_calc_hi = r[3];
    return mock_calc_duration_val;
}
static unsigned long long fn_udiv64(unsigned long long a, unsigned long long b) { return b ? a / b : 0; }
static void fn_native_record(u32 ev) { ++mock_native_record_calls; mock_last_record_events = ev; }
static void fn_publish_ui(u32 cfg) { (void)cfg; ++mock_ml_ui_publish_calls; }
static void fn_refresh_ui(void) { ++mock_ml_ui_refresh_calls; }
static u32 fn_format(char *buf, u32 sz, const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(buf, sz, fmt, ap);
    va_end(ap);
    return n > 0 ? (u32)n : 0;
}
static void fn_submit_time_native(u32 kind, u32 w, u32 p, const char *text, u32 style)
{
    (void)kind; (void)w; (void)p; (void)style;
    ++mock_countup_calls;
    strncpy(mock_last_countup_text, text ? text : "", sizeof(mock_last_countup_text) - 1);
}
static u32 fn_rot_get_pose(void) { return mock_pose; }
static u32 fn_rot_open(void) { return mock_rot_open_file; }
static u32 fn_rot_split(void) { return mock_rot_split_file; }
static u32 fn_rot_track(u32 ctx) { (void)ctx; note_order("rot_track_native"); return 0; }
static void fn_rot_write_matrix(u32 dst, const u8 *src, u32 n)
{
    mock_track_matrix_ctx = dst - 0x109u;
    memcpy(mock_track_matrix, src, n > 36u ? 36u : n);
    ++mock_track_matrix_writes;
    note_order("rot_matrix");
}
static u32 fn_native_time_row(void) { ++mock_native_time_row_calls; return 7u; }

static void *harness_call(u32 address)
{
    switch (address) {
    case 0x10520f9du: return (void *)fn_mode_lookup;
    case 0x10360f44u: return (void *)fn_memcpy;
    case 0x10360f2fu: return (void *)fn_trylock;
    case 0x10360f19u: return (void *)fn_lock;
    case 0x10360f13u: return (void *)fn_unlock;
    case 0x1048fcfdu: return (void *)fn_calc_duration;
    case 0x10436e40u: return (void *)fn_udiv64;
    case Z72_MOVIE_RECORD_NATIVE: return (void *)fn_native_record;
    case 0x104572f5u: return (void *)fn_publish_ui;
    case 0x10457c27u: return (void *)fn_refresh_ui;
    case 0x103fd621u: return (void *)fn_format;
    case 0x10523b8du: return (void *)fn_submit_time_native;
    case 0x103d4097u: return (void *)fn_rot_get_pose;
    case 0x104df30du: return (void *)fn_rot_open;
    case 0x104dec8du: return (void *)fn_rot_split;
    case 0x10538d55u: return (void *)fn_rot_track;
    case 0x10620c49u: return (void *)fn_rot_write_matrix;
    case 0x105590bdu: return (void *)fn_native_time_row;
    default:
        fprintf(stderr, "Unexpected allowed-stack call 0x%08x\n", address);
        abort();
    }
}

/* Open Gate bitrate predicate + mux header (same exact logic from open_gate_live_codec.h) */
static int og_matches_rate(u32 rate)
{
    return mock_og_state == 3u && !mock_og_stock_req && rate == mock_og_codec_rate;
}

static u16 og_be16(const u8 *p) { return (u16)(((u16)p[0] << 8) | p[1]); }
static void og_set_be16(u8 *p, u16 v) { p[0] = (u8)(v >> 8); p[1] = (u8)v; }

/* Real movie_capture.c + real plugin sources (isolated static namespaces) */
volatile z72_u32 *z72_frame_target_slot(z72_u32 slot, z72_u32 expected)
{ (void)expected; return (volatile z72_u32 *)harness_mem(slot); }
#include "movie_capture_under_test.c"
#define choice br_choice
#define open_page br_open_page
#define parent_status br_parent_status
#define parent_row br_parent_row
#define open_choice br_open_choice
#define status br_status
#define menu br_menu
#define ON_ID br_ON_ID
#include "bitrate_under_test.c"
#undef choice
#undef open_page
#undef parent_status
#undef parent_row
#undef open_choice
#undef status
#undef menu
#undef ON_ID
#undef WORD
#undef HALF
#undef CALL
#include "movie_limit_under_test.c"
#define choice cu_choice
#define open_page cu_open_page
#define parent_status cu_parent_status
#define parent_row cu_parent_row
#define open_choice cu_open_choice
#define status cu_status
#define menu cu_menu
#define ON_ID cu_ON_ID
#define time_text cu_time_text
#define enabled cu_enabled
#include "countup_under_test.c"
#undef choice
#undef open_page
#undef parent_status
#undef parent_row
#undef open_choice
#undef status
#undef menu
#undef ON_ID
#undef time_text
#undef enabled
#include "movie_rotation_under_test.c"

/* Services table pointing to real plugin callbacks */
static struct z72_services combo_services;
const struct z72_services *const z72_services = &combo_services;
const struct z72_movie_timing *z72_active_movie_timing(void) { return 0; }

/* Include real open_gate og_mux_header snippet via harness wrapper */
#include "og_mux_header_under_test.h"

/* Real custom_disp disp_movie_time_row snippet via harness wrapper */
#include "custom_disp_time_row_under_test.h"

static void setup_valid_ui_cfg(u8 *cfg, u8 fat32_is_exfat, u8 selected_vol)
{
    memset(cfg, 0, 256);
    *(u32 *)(cfg + 0x00) = 1u;
    *(u32 *)(cfg + 0x40) = 1u; /* volumes present */
    cfg[0x88] = selected_vol;
    *(u32 *)(cfg + 0xd0) = ML_STOCK_MS;
    for (u32 v = 0; v < 2u; ++v) {
        u8 *vol = cfg + 0x40 + 32u * v;
        vol[0x08] = 5u; /* ready */
        *(u32 *)(vol + 0x10) = 0x100000u; /* lo */
        *(u32 *)(vol + 0x14) = 2u + v;    /* hi */
        vol[0x1c] = fat32_is_exfat;
        *(u32 *)(vol + 0x20) = 100u;      /* free files */
    }
}

static void reset_stack(void)
{
    z72_movie_mode_release((enum z72_movie_mode)(Z72_MOVIE_RAW | Z72_MOVIE_SLOW | Z72_MOVIE_OPEN_GATE | Z72_MOVIE_NLOG));
    memset(&combo_services, 0, sizeof(combo_services));
    combo_services.open_gate_rate = og_matches_rate;
    combo_services.movie_record = movie_limit_record;
    combo_services.movie_open = movie_rot_open;
    combo_services.movie_split = movie_rot_split;
    combo_services.movie_track = movie_rot_track;
    mock_bitrate_on = 1u;
    mock_limit_blocked = 0;
    mock_rec_active = 0;
    mock_budget = 0;
    mock_movie_phase = 1u;
    mock_movie_elapsed_ms = 0;
    mock_mux_ctrl_slot = Z72_MUX_CONTROL;
    memset(mock_mux_ctrl, 0, sizeof(mock_mux_ctrl));
    memset(movie_rot_record, 0, sizeof(movie_rot_record));
    mock_track_matrix_writes = 0;
    mock_track_matrix_ctx = 0;
    mock_ml_ui_publish_calls = 0;
    mock_ml_ui_refresh_calls = 0;
    mock_native_record_calls = 0;
    mock_countup_calls = 0;
    mock_calc_duration_val = 7200000u;
    mock_og_state = 3u;
    mock_og_stock_req = 0u;
    mock_og_live_configured = 1u;
    mock_og_mux_header_trace = 0u;
    memset(mock_og_mux_work, 0, sizeof(mock_og_mux_work));
    mock_og_mux_work_ptr[0] = (u32)mock_og_mux_work;
    mock_og_mux_work_ptr[1] = sizeof(mock_og_mux_work);
    memset(mock_rec_config, 0, sizeof(mock_rec_config));
    memset(mock_rec_parent, 0, sizeof(mock_rec_parent));
    memset(mock_rec_format, 0, sizeof(mock_rec_format));
    *(u32 *)(mock_rec_config + 0x5c) = ML_STOCK_MS;
    *(u32 *)(mock_rec_parent + 0x5c) = ML_STOCK_MS;
    setup_valid_ui_cfg(mock_ui_cfg0, 1u, 0u);
    setup_valid_ui_cfg(mock_ui_cfg1, 1u, 0u);
    mux_order_len = 0;
}

static void prepare_fake_avc_mux_ctx(u32 *out_ctx, u8 **out_entry)
{
    u8 *work = mock_og_mux_work;
    u8 *ctx = work + 0x800u;
    u8 *entry = ctx + 0x600u;
    ctx[0] = 0; /* track 0 = video */
    *(u32 *)(ctx + 0x1f0u) = (u32)entry;
    *(u32 *)(ctx + 0x430u) = 1920u;
    *(u32 *)(ctx + 0x434u) = 1080u;
    *(u32 *)(ctx + 0x464u) = 1u;
    og_set_be16(entry + 0x20u, 1920u);
    og_set_be16(entry + 0x22u, 1080u);
    /* Minimal avcC marker accepted by stubbed live_mux_sps */
    memcpy(entry + 0x52u, "avcC", 4);
    *out_ctx = (u32)ctx;
    *out_entry = entry;
}

Z72_TEST(test_og_bitrate_limit_countup_rotation_allowed_stack)
{
    reset_stack();
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));

    /* Test 1372P 25p (idx 16, rate 3), 29.97p (idx 14, rate 2), 50p (idx 12, rate 1) */
    const struct { u32 idx, rate, stock_p, stock_a, exp_p, exp_a; } cases[3] = {
        { 16u, 3u, 28u, 24u, 48u, 40u },
        { 14u, 2u, 28u, 24u, 48u, 40u },
        { 12u, 1u, 56u, 48u, 72u, 60u },
    };
    for (int i = 0; i < 3; ++i) {
        mock_og_codec_rate = cases[i].rate;
        mock_req_index = cases[i].idx;
        u8 req[4] = { 1u, (u8)cases[i].rate, 0u, 0u };
        struct video_mode out = {0};

        /* Recording lookup caller MUST raise bitrate */
        copy_profile(req, &out, RECORD_LOOKUP_RETURN);
        Z72_ASSERT_EQ(out.peak, cases[i].exp_p * 1000000u);
        Z72_ASSERT_EQ(out.average, cases[i].exp_a * 1000000u);

        /* Non-recording estimate caller MUST stay stock */
        memset(&out, 0, sizeof(out));
        copy_profile(req, &out, 0x10485000u);
        Z72_ASSERT_EQ(out.peak, cases[i].stock_p * 1000000u);
        Z72_ASSERT_EQ(out.average, cases[i].stock_a * 1000000u);
    }

    /* Unsupported 24p (idx 18, rate 4) while 25p Open Gate active MUST stay stock */
    mock_og_codec_rate = 3u;
    mock_req_index = 18u;
    {
        u8 req[4] = { 1u, 4u, 0u, 0u };
        struct video_mode out = {0};
        copy_profile(req, &out, RECORD_LOOKUP_RETURN);
        Z72_ASSERT_EQ(out.peak, 28000000u);
        Z72_ASSERT_EQ(out.average, 24000000u);
    }

    /* movie_limit extends Open Gate recording duration past 29:59 */
    movie_limit_record(1u);
    Z72_ASSERT_EQ(*(u32 *)(mock_rec_config + 0x5c), 7200000u);
    Z72_ASSERT_EQ(*(u32 *)(mock_rec_parent + 0x5c), 7200000u);
    Z72_ASSERT_EQ(mock_native_record_calls, 1);
    movie_limit_ui();
    Z72_ASSERT_EQ(*(u32 *)(mock_ui_cfg0 + 0xd0), 7200000u);
    Z72_ASSERT_EQ(*(u32 *)(mock_ui_cfg1 + 0xd0), 7200000u);
    Z72_ASSERT_EQ(mock_ml_ui_publish_calls, 1);

    /* movie_record_countup formats <60 min, >60 min (with movie_limit!), and keeps placeholder */
    __atomic_store_n(&cu_enabled, 1u, __ATOMIC_RELAXED);
    mock_movie_phase = 1u;
    mock_movie_elapsed_ms = 125000u;
    submit_time(0, 0, 0, "29:59", 0);
    Z72_ASSERT_STR_EQ(mock_last_countup_text, "02:05");
    mock_movie_elapsed_ms = 4205000u;
    submit_time(0, 0, 0, "1:59:59", 0);
    Z72_ASSERT_STR_EQ(mock_last_countup_text, "1:10:05");
    submit_time(0, 0, 0, "--:--", 0);
    Z72_ASSERT_STR_EQ(mock_last_countup_text, "--:--");

    /* movie_rotation + og_mux_header ordering across open and FAT32 split */
    u32 ctx1 = 0x90001000u, ctx2 = 0;
    u8 *entry2 = 0;
    prepare_fake_avc_mux_ctx(&ctx2, &entry2);

    /* File 1 opens with pose 1 (90 deg) */
    mock_mux_ctrl[(MROT_FILE_BASE + 1u * MROT_FILE_STRIDE + MROT_FILE_CONTEXT) / 4] = ctx1;
    mock_pose = 1u;
    Z72_ASSERT_EQ(movie_rot_open(), 1u);

    /* File 2 splits (FAT32 split) with pose 2 (270 deg) */
    mock_mux_ctrl[(MROT_FILE_BASE + 2u * MROT_FILE_STRIDE + MROT_FILE_CONTEXT) / 4] = ctx2;
    mock_pose = 2u;
    Z72_ASSERT_EQ(movie_rot_split(), 2u);

    /* Dispatch order: og_mux_header FIRST, then movie_rot_track */
    note_order("og_mux_header");
    og_mux_header(ctx2);
    Z72_ASSERT_EQ(*(u32 *)(ctx2 + 0x430u), 2058u);
    Z72_ASSERT_EQ(*(u32 *)(ctx2 + 0x434u), 1372u);
    Z72_ASSERT_EQ(og_be16(entry2 + 0x20u), 2058u);
    Z72_ASSERT_EQ(og_be16(entry2 + 0x22u), 1372u);
    Z72_ASSERT_EQ(mock_og_mux_header_trace, 1u);

    Z72_ASSERT_EQ(movie_rot_track(ctx2), 0u);
    Z72_ASSERT_EQ(mock_track_matrix_writes, 1);
    Z72_ASSERT_EQ(mock_track_matrix_ctx, ctx2);
    Z72_ASSERT_EQ(mock_track_matrix[5], 1u);    /* 270 deg matrix signature */
    Z72_ASSERT_EQ(mock_track_matrix[12], 0xffu);
    Z72_ASSERT_STR_EQ(mux_order[0], "og_mux_header");
    Z72_ASSERT_STR_EQ(mux_order[1], "rot_track_native");
    Z72_ASSERT_STR_EQ(mux_order[2], "rot_matrix");

    z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);
}

Z72_TEST(test_rotation_split_failure_and_cleared_mux_control)
{
    reset_stack();
    const u32 ctx = 0x55550000u;
    mock_mux_ctrl[(MROT_FILE_BASE + 2u * MROT_FILE_STRIDE + MROT_FILE_CONTEXT) / 4] = ctx;
    mock_pose = 3u;
    /* Pre-populate stale pose from previous clip */
    movie_rot_record[2].context = ctx;
    movie_rot_record[2].pose = 1u;
    /* Split fails (reply+4 != 0): MUST clear context and NOT latch new pose */
    mock_mux_ctrl[(MROT_SPLIT_REPLY + 8u * 2u + 4u) / 4] = 5u;
    movie_rot_split();
    Z72_ASSERT_EQ(movie_rot_record[2].context, 0u);
    Z72_ASSERT_EQ(movie_rot_pose(ctx), 0u);

    /* Cleared Z72_MUX_CONTROL_SLOT MUST return pose 0 safely */
    mock_mux_ctrl[(MROT_SPLIT_REPLY + 8u * 2u + 4u) / 4] = 0u;
    movie_rot_split();
    Z72_ASSERT_EQ(movie_rot_pose(ctx), 3u);
    mock_mux_ctrl_slot = 0u;
    Z72_ASSERT_EQ(movie_rot_pose(ctx), 0u);
}

Z72_TEST(test_custom_disp_movie_time_row_coexists_with_countup)
{
    reset_stack();
    /* Verify inline sites and trampoline islands are strictly disjoint */
    Z72_ASSERT(cu_time_text.site != movie_time_site.site);
    Z72_ASSERT(cu_time_text.island != movie_time_site.island);

    memset(mock_disp_state, 0, sizeof(mock_disp_state));
    memset(mock_disp_widget23_ctrl, 0, sizeof(mock_disp_widget23_ctrl));
    mock_disp_widget23_desc[0x2c / 4] = (u32)mock_disp_widget23_ctrl;
    mock_disp_desc_table[23] = (u32)mock_disp_widget23_desc;
    mock_disp_state[0x40] = 2u; /* DISP_MOVIE */
    mock_disp_state[0x19e] = 2u; /* page 2 */

    /* Both row sets cleared -> disp_movie_time_row restores standard set (0..7) */
    Z72_ASSERT_EQ(disp_movie_time_row(), 1u);
    for (u32 i = 0; i < 8u; ++i) {
        Z72_ASSERT_EQ(mock_disp_widget23_ctrl[i * 0x30u + 1u], 1u);
        Z72_ASSERT_EQ(mock_disp_widget23_ctrl[(8u + i) * 0x30u + 1u], 0u);
    }

    /* Countup still formats cleanly alongside visible row */
    __atomic_store_n(&cu_enabled, 1u, __ATOMIC_RELAXED);
    mock_movie_phase = 1u;
    mock_movie_elapsed_ms = 65000u;
    submit_time(0, 23, 0, "29:59", 0);
    Z72_ASSERT_STR_EQ(mock_last_countup_text, "01:05");
}

int main(void)
{
    Z72_RUN(test_og_bitrate_limit_countup_rotation_allowed_stack);
    Z72_RUN(test_rotation_split_failure_and_cleared_mux_control);
    Z72_RUN(test_custom_disp_movie_time_row_coexists_with_countup);
    return z72_test_summary();
}

/* ============================================================================
 * SUITE 3: MOVIE_LIMIT INTERACTIONS WITH RAW, N-LOG, SLOW SHUTTER, FAT32, CARD SWITCH
 * ============================================================================ */
#elif defined(COMBO_SUITE_LIMIT_INTERACTIONS)

#include "features.h"
#include "services.h"
#include "movie_timing.h"
#include "inline_call.h"
#include "diagnostics.h"
#include "extension_settings.h"
#include "setup_switch.h"

struct host_video_mode {
    u32 dimensions, timescale, frame_duration, reserved, gop, peak, average, flags;
};
static struct host_video_mode mock_mode_table[20] = {
    [4]  = { (2160u << 16) | 3840u, 30000u, 1001u, 0, 983041u,  144000000u, 120000000u, 0 },
    [6]  = { (2160u << 16) | 3840u, 25000u, 1000u, 0, 786433u,  144000000u, 120000000u, 0 },
    [10] = { (1080u << 16) | 1920u, 60000u, 1001u, 0, 1966083u,  56000000u,  48000000u, 0 },
    [14] = { (1080u << 16) | 1920u, 30000u, 1001u, 0, 983043u,   28000000u,  24000000u, 0 },
};

static u8 mock_limit_blocked, mock_rec_active, mock_movie_phase;
static u32 mock_budget, mock_movie_elapsed_ms, mock_bitrate_on, mock_req_index;
static u8 mock_rec_config[256], mock_rec_parent[256], mock_rec_format[32];
static u8 mock_ui_cfg0[256], mock_ui_cfg1[256];
static u32 mock_calc_duration_val, mock_last_calc_lo, mock_last_calc_hi;
static u32 mock_last_record_events, mock_native_record_calls;
static u32 mock_ml_ui_publish_calls, mock_ml_ui_refresh_calls;
static u32 mock_countup_calls;
static char mock_last_countup_text[32];
static u32 mock_mux_ctrl_slot, mock_mux_task_slot, mock_ui_slot, mock_record_slot;
static int mock_vfr_active_flag, mock_vfr_record_calls, mock_native_ui_calls;

u32 z72_bitrate_profile(void) { return mock_bitrate_on; }
int z72_bitrate_save_profile(u32 v) { mock_bitrate_on = v; return 1; }
char z72_bitrate_settings_drive(void) { return 'A'; }
const struct extension_settings_profile z72_bitrate_profiles[1] = {{0}};
void z72_movie_menu_switch_status(u32 *s, u32 r, u32 on) { (void)s; (void)r; (void)on; }
void setup_switch_prepare(struct setup_switch_menu *m, u32 id, const z72_menu_callback *a, void (*init)(const u32 *))
{ (void)m; (void)id; (void)a; (void)init; }
void setup_switch_page_init(const u32 *p, u32 t, u32 id) { (void)p; (void)t; (void)id; }
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, u32 t)
{ (void)s; (void)t; return Z72_INLINE_READY; }
int extension_settings_save(struct extension_settings_file *f, u32 v) { (void)f; (void)v; return 1; }
void z72_diagnostics_text(struct z72_diagnostic_log *l, const char *k, const char *v) { (void)l; (void)k; (void)v; }
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, u32 v) { (void)l; (void)k; (void)v; }

static void *harness_mem(u32 address)
{
    if (address >= 0x10918ad4u && address < 0x10918ad4u + sizeof(mock_mode_table))
        return (u8 *)mock_mode_table + (address - 0x10918ad4u);
    if (address == 0xb188abd2u) return &mock_limit_blocked;
    if (address == 0xb1811798u) return &mock_rec_active;
    if (address == 0xb18117dcu) return &mock_budget;
    if (address == 0xb1811788u) return &mock_movie_phase;
    if (address == 0xb202ddd0u + 0x1c0u) return &mock_movie_elapsed_ms;
    if (address == Z72_MUX_CONTROL_SLOT) return &mock_mux_ctrl_slot;
    if (address == 0xb1f2d84cu) return &mock_mux_task_slot;
    if (address == 0xb2982114u) return &mock_ui_slot;
    if (address == 0xb1f5926cu) return &mock_record_slot;
    if (address >= 0xb1f598c8u && address < 0xb1f598c8u + sizeof(mock_rec_config))
        return mock_rec_config + (address - 0xb1f598c8u);
    if (address >= 0xb1f59078u && address < 0xb1f59078u + sizeof(mock_rec_parent))
        return mock_rec_parent + (address - 0xb1f59078u);
    if (address >= 0xb1f59958u && address < 0xb1f59958u + sizeof(mock_rec_format))
        return mock_rec_format + (address - 0xb1f59958u);
    if (address >= 0xb2982160u && address < 0xb2982160u + sizeof(mock_ui_cfg0))
        return mock_ui_cfg0 + (address - 0xb2982160u);
    if (address >= 0xb2982518u && address < 0xb2982518u + sizeof(mock_ui_cfg1))
        return mock_ui_cfg1 + (address - 0xb2982518u);
    static u32 dummy[16];
    return &dummy[(address >> 2) & 15u];
}

static void fn_mode_lookup(const void *req, u8 *out_idx) { (void)req; *out_idx = (u8)mock_req_index; }
static void *fn_memcpy(void *d, const void *s, u32 n) { return memcpy(d, s, n); }
static int fn_trylock(u32 m, u32 t) { (void)m; (void)t; return 1; }
static int fn_lock(u32 m) { (void)m; return 1; }
static void fn_unlock(u32 m) { (void)m; }
static u32 fn_calc_duration(u32 req_addr)
{
    const u32 *r = (const u32 *)req_addr;
    mock_last_calc_lo = r[2];
    mock_last_calc_hi = r[3];
    return mock_calc_duration_val;
}
static unsigned long long fn_udiv64(unsigned long long a, unsigned long long b) { return b ? a / b : 0; }
static void fn_native_record(u32 ev) { ++mock_native_record_calls; mock_last_record_events = ev; }
static void fn_publish_ui(u32 cfg) { (void)cfg; ++mock_ml_ui_publish_calls; }
static void fn_refresh_ui(void) { ++mock_ml_ui_refresh_calls; }
static void fn_native_ui(u32 ev) { (void)ev; ++mock_native_ui_calls; }
static u32 fn_format(char *buf, u32 sz, const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(buf, sz, fmt, ap);
    va_end(ap);
    return n > 0 ? (u32)n : 0;
}
static void fn_submit_time_native(u32 k, u32 w, u32 p, const char *text, u32 s)
{
    (void)k; (void)w; (void)p; (void)s;
    ++mock_countup_calls;
    strncpy(mock_last_countup_text, text ? text : "", sizeof(mock_last_countup_text) - 1);
}

static void *harness_call(u32 address)
{
    switch (address) {
    case 0x10520f9du: return (void *)fn_mode_lookup;
    case 0x10360f44u: return (void *)fn_memcpy;
    case 0x10360f2fu: return (void *)fn_trylock;
    case 0x10360f19u: return (void *)fn_lock;
    case 0x10360f13u: return (void *)fn_unlock;
    case 0x1048fcfdu: return (void *)fn_calc_duration;
    case 0x10436e40u: return (void *)fn_udiv64;
    case Z72_MOVIE_RECORD_NATIVE: return (void *)fn_native_record;
    case 0x104572f5u: return (void *)fn_publish_ui;
    case 0x10457c27u: return (void *)fn_refresh_ui;
    case 0x104584cfu: return (void *)fn_native_ui;
    case 0x103fd621u: return (void *)fn_format;
    case 0x10523b8du: return (void *)fn_submit_time_native;
    default:
        fprintf(stderr, "Unexpected limit-interactions call 0x%08x\n", address);
        abort();
    }
}

static int mock_vfr_active(void) { return mock_vfr_active_flag; }
static void mock_vfr_record(u32 ev) { (void)ev; ++mock_vfr_record_calls; }
static u32 mock_vfr_finish(u32 c, u32 f, z72_movie_finish n) { return n(c, f); }
static u32 mock_rot_header_finish(u32 ctx, u32 flags) { (void)ctx; (void)flags; return 0; }
volatile z72_u32 *z72_frame_target_slot(z72_u32 slot, z72_u32 expected)
{ (void)expected; return (volatile z72_u32 *)harness_mem(slot); }
static const struct z72_movie_timing mock_slow_timing = {
    .active = mock_vfr_active, .record = mock_vfr_record, .finish = mock_vfr_finish,
};

static struct z72_feature f_slow, f_limit, f_empty;
const struct z72_feature *z72_feature_registry[Z72_FEATURE_COUNT] = { &f_slow, &f_limit, &f_empty, &f_empty };
static struct z72_services combo_services;
const struct z72_services *const z72_services = &combo_services;

const struct z72_movie_timing *z72_active_movie_timing(void)
{
    return mock_vfr_active_flag ? &mock_slow_timing : 0;
}
void z72_movie_before_mux_header(u32 ctx) { (void)ctx; }

#include "movie_capture_under_test.c"
#include "movie_dispatch_under_test.c"
#include "movie_ui_under_test.c"
#undef WORD
#include "movie_limit_under_test.c"
#define choice br_choice
#define open_page br_open_page
#define parent_status br_parent_status
#define parent_row br_parent_row
#define open_choice br_open_choice
#define status br_status
#define menu br_menu
#define ON_ID br_ON_ID
#include "bitrate_under_test.c"
#undef choice
#undef open_page
#undef parent_status
#undef parent_row
#undef open_choice
#undef status
#undef menu
#undef ON_ID
#undef WORD
#undef HALF
#undef CALL
#define choice cu_choice
#define open_page cu_open_page
#define parent_status cu_parent_status
#define parent_row cu_parent_row
#define open_choice cu_open_choice
#define status cu_status
#define menu cu_menu
#define ON_ID cu_ON_ID
#define enabled cu_enabled
#include "countup_under_test.c"
#undef choice
#undef open_page
#undef parent_status
#undef parent_row
#undef open_choice
#undef prepare
#undef status
#undef menu
#undef ON_ID
#undef enabled

static void setup_cfg(u8 *cfg, u8 exfat, u8 selected_vol)
{
    memset(cfg, 0, 256);
    *(u32 *)(cfg + 0x00) = 1u;
    *(u32 *)(cfg + 0x40) = 1u;
    cfg[0x88] = selected_vol;
    *(u32 *)(cfg + 0xd0) = ML_STOCK_MS;
    for (u32 v = 0; v < 2u; ++v) {
        u8 *vol = cfg + 0x40 + 32u * v;
        vol[0x08] = 5u;
        *(u32 *)(vol + 0x10) = 0x100000u + v * 0x200000u;
        *(u32 *)(vol + 0x14) = 2u + v;
        vol[0x1c] = exfat;
        *(u32 *)(vol + 0x20) = 100u;
    }
}

static void reset_limit_suite(void)
{
    z72_movie_mode_release((enum z72_movie_mode)(Z72_MOVIE_RAW | Z72_MOVIE_SLOW | Z72_MOVIE_OPEN_GATE | Z72_MOVIE_NLOG));
    memset(&combo_services, 0, sizeof(combo_services));
    combo_services.movie_record = movie_limit_record;
    memset(&f_slow, 0, sizeof(f_slow));
    memset(&f_limit, 0, sizeof(f_limit));
    f_slow.movie_timing = &mock_slow_timing;
    f_limit.after_movie_ui = movie_limit_ui;
    mock_limit_blocked = 0;
    mock_rec_active = 0;
    mock_budget = 0;
    mock_movie_phase = 0;
    mock_movie_elapsed_ms = 0;
    mock_bitrate_on = 1u;
    mock_calc_duration_val = 7200000u;
    mock_last_calc_lo = mock_last_calc_hi = 0;
    mock_last_record_events = 0;
    mock_native_record_calls = 0;
    mock_ml_ui_publish_calls = mock_ml_ui_refresh_calls = 0;
    mock_vfr_active_flag = 0;
    mock_vfr_record_calls = 0;
    mock_native_ui_calls = 0;
    mock_countup_calls = 0;
    mock_mux_ctrl_slot = Z72_MUX_CONTROL;
    mock_mux_task_slot = MUX_TASK_NATIVE;
    mock_ui_slot = UI_NATIVE;
    mock_record_slot = Z72_MOVIE_RECORD_NATIVE;
    memset(mock_rec_config, 0, sizeof(mock_rec_config));
    memset(mock_rec_parent, 0, sizeof(mock_rec_parent));
    memset(mock_rec_format, 0, sizeof(mock_rec_format));
    *(u32 *)(mock_rec_config + 0x5c) = ML_STOCK_MS;
    *(u32 *)(mock_rec_parent + 0x5c) = ML_STOCK_MS;
    setup_cfg(mock_ui_cfg0, 1u, 0u);
    setup_cfg(mock_ui_cfg1, 1u, 0u);
}

Z72_TEST(test_raw_limit_countup_no_corruption)
{
    reset_limit_suite();
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_RAW));

    /* FAT32 (exfat=0, hi!=0): MUST clamp lo=0xffffffff, hi=0 (4 GiB-1) */
    setup_cfg(mock_ui_cfg1, 0u, 0u);
    movie_limit_record(1u);
    Z72_ASSERT_EQ(mock_last_calc_lo, 0xffffffffu);
    Z72_ASSERT_EQ(mock_last_calc_hi, 0u);

    /* Card switch (selected volume 0 -> 1, exFAT): MUST read volume 1 space */
    setup_cfg(mock_ui_cfg1, 1u, 1u);
    *(u32 *)(mock_rec_config + 0x5c) = ML_STOCK_MS;
    *(u32 *)(mock_rec_parent + 0x5c) = ML_STOCK_MS;
    movie_limit_record(1u);
    Z72_ASSERT_EQ(mock_last_calc_lo, 0x300000u);
    Z72_ASSERT_EQ(mock_last_calc_hi, 3u);

    /* Mid-recording stop/error events (no bit 0): MUST NOT touch config+0x5c or drop bits */
    *(u32 *)(mock_rec_config + 0x5c) = ML_STOCK_MS;
    *(u32 *)(mock_rec_parent + 0x5c) = ML_STOCK_MS;
    const u32 stop_err = 0x2u | 0x4u | 0x80u;
    movie_limit_record(stop_err);
    Z72_ASSERT_EQ(*(u32 *)(mock_rec_config + 0x5c), ML_STOCK_MS);
    Z72_ASSERT_EQ(*(u32 *)(mock_rec_parent + 0x5c), ML_STOCK_MS);
    Z72_ASSERT_EQ(mock_last_record_events, stop_err);

    /* Blocked UI flag (0xb188abd2==1): movie_limit_ui MUST leave config+0xd0 untouched */
    mock_limit_blocked = 1u;
    movie_limit_ui();
    Z72_ASSERT_EQ(*(u32 *)(mock_ui_cfg0 + 0xd0), ML_STOCK_MS);
    Z72_ASSERT_EQ(*(u32 *)(mock_ui_cfg1 + 0xd0), ML_STOCK_MS);
    Z72_ASSERT_EQ(mock_ml_ui_publish_calls, 0);

    /* When MOVIE_PHASE==0 (RAW standby / N-Log), countup MUST NOT rewrite timer text */
    __atomic_store_n(&cu_enabled, 1u, __ATOMIC_RELAXED);
    mock_movie_phase = 0u;
    mock_movie_elapsed_ms = 99000u;
    submit_time(0, 0, 0, "00:12", 0);
    Z72_ASSERT_STR_EQ(mock_last_countup_text, "00:12");

    z72_movie_mode_release(Z72_MOVIE_RAW);
}

Z72_TEST(test_slow_shutter_hd_with_limit_and_bitrate)
{
    reset_limit_suite();
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_SLOW));
    Z72_ASSERT(z72_movie_dispatch_prepare());
    z72_movie_dispatch_install();

    /* Bitrate MUST raise 1080 30p (idx 14) and 4K 25p (idx 6) under Z72_MOVIE_SLOW */
    mock_req_index = 14u;
    {
        u8 req[4] = { 1u, 2u, 0u, 0u };
        struct video_mode out = {0};
        copy_profile(req, &out, RECORD_LOOKUP_RETURN);
        Z72_ASSERT_EQ(out.peak, 48000000u);
        Z72_ASSERT_EQ(out.average, 40000000u);
    }
    mock_req_index = 6u;
    {
        u8 req[4] = { 0u, 3u, 0u, 0u };
        struct video_mode out = {0};
        copy_profile(req, &out, RECORD_LOOKUP_RETURN);
        Z72_ASSERT_EQ(out.peak, 156000000u);
        Z72_ASSERT_EQ(out.average, 130000000u);
    }

    /* Non-VFR slow shutter: dispatch routes to movie_limit_record */
    mock_vfr_active_flag = 0;
    record(1u);
    Z72_ASSERT_EQ(*(u32 *)(mock_rec_config + 0x5c), 7200000u);
    Z72_ASSERT_EQ(*(u32 *)(mock_rec_parent + 0x5c), 7200000u);
    Z72_ASSERT_EQ(mock_vfr_record_calls, 0);

    z72_movie_mode_release(Z72_MOVIE_SLOW);
}

Z72_TEST(test_nlog_limit_countup_no_corruption)
{
    reset_limit_suite();
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_NLOG));

    /* N-Log keeps MOVIE_PHASE==0 while recording its own .NLC clock */
    __atomic_store_n(&cu_enabled, 1u, __ATOMIC_RELAXED);
    mock_movie_phase = 0u;
    mock_movie_elapsed_ms = 55000u;
    submit_time(0, 0, 0, "00:07", 0);
    Z72_ASSERT_STR_EQ(mock_last_countup_text, "00:07");

    /* When native recorder already active (0xb1811798==1), movie_limit_record ignores packet */
    mock_rec_active = 1u;
    movie_limit_record(1u);
    Z72_ASSERT_EQ(*(u32 *)(mock_rec_config + 0x5c), ML_STOCK_MS);
    Z72_ASSERT_EQ(*(u32 *)(mock_rec_parent + 0x5c), ML_STOCK_MS);

    /* Non-normal movie config (e.g. config[0] != 1): movie_limit_ui leaves +0xd0 intact */
    mock_rec_active = 0u;
    *(u32 *)(mock_ui_cfg0 + 0x00) = 0u;
    *(u32 *)(mock_ui_cfg1 + 0x00) = 0u;
    movie_limit_ui();
    Z72_ASSERT_EQ(*(u32 *)(mock_ui_cfg0 + 0xd0), ML_STOCK_MS);
    Z72_ASSERT_EQ(*(u32 *)(mock_ui_cfg1 + 0xd0), ML_STOCK_MS);
    Z72_ASSERT_EQ(mock_ml_ui_publish_calls, 0);

    z72_movie_mode_release(Z72_MOVIE_NLOG);
}

Z72_TEST(test_bug_vfr_slow_shutter_limit_ui_mismatch)
{
    reset_limit_suite();
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_SLOW));
    Z72_ASSERT(z72_movie_dispatch_prepare());
    z72_movie_dispatch_install();
    Z72_ASSERT(z72_movie_ui_prepare());
    z72_movie_ui_install();

    /* VFR slow shutter active (UHD 24/25/30p) */
    mock_vfr_active_flag = 1;
    record(1u);
    movie_ui(0u);

    /* Invariant: UI limit (+0xd0) MUST match the effective recorder limit (+0x5c).
     * BUG 1: movie_dispatch.c:12-15 bypasses movie_limit_record() (leaving +0x5c at 1799000),
     * while movie_ui.c:14-15 unconditionally runs movie_limit_ui() (setting +0xd0 to 7200000)! */
    Z72_ASSERT_EQ(*(u32 *)(mock_ui_cfg0 + 0xd0), *(u32 *)(mock_rec_config + 0x5c));
}

int main(void)
{
#if defined(RUN_BUG_ONLY_VFR_LIMIT_UI)
    Z72_RUN(test_bug_vfr_slow_shutter_limit_ui_mismatch);
#else
    Z72_RUN(test_raw_limit_countup_no_corruption);
    Z72_RUN(test_slow_shutter_hd_with_limit_and_bitrate);
    Z72_RUN(test_nlog_limit_countup_no_corruption);
#endif
    return z72_test_summary();
}

/* ============================================================================
 * SUITE 4: MOVIE_RAW (mov_sink, raw_movie_ui, raw_apply_options, teardown bug)
 * ============================================================================ */
#elif defined(COMBO_SUITE_RAW_TEARDOWN)

#include "features.h"
#include "extension_settings.h"
#include "card_slots.h"
#include "task_wake.h"
#include "movie_raw_source.h"
#include "raw.h"

static u32 mock_mov_callbacks[6];
static u32 mock_raw_irq_slot;
static u8 mock_movie_phase;
static u8 mock_recorder_phase;
static u32 mock_shooting_mode = 1u;
static u8 mock_slot_override;
static u32 mock_slot_prop_c3a = 1u;
static u32 mock_pending_stop;
static int mock_movie_ui_next_calls;
static u32 mock_movie_ui_slot_during_next;
static int mock_raw_native_open_calls;
static int mock_raw_save_ok = 1;
static int mock_raw_start_workers_ok = 1;
static u32 mock_raw_mutex_held;
static u32 mock_raw_fmt_ok = 1u;

static int mock_z72_raw_identity_span(u32 a, u32 b) { (void)a; (void)b; return 1; }
static u32 mock_z72_source_fps_num_val = 25u;
static int mock_z72_raw_profile_matches_val = 1;
static u32 mock_z72_raw_slot_at_tail_val = 0u;

static void *harness_mem(u32 address)
{
    if (address >= 0xb1f2d598u && address < 0xb1f2d598u + sizeof(mock_mov_callbacks))
        return (u8 *)mock_mov_callbacks + (address - 0xb1f2d598u);
    if (address == 0xb2b5e098u) return &mock_raw_irq_slot;
    if (address == 0xb1811788u) return &mock_movie_phase;
    if (address == 0xb181176cu) return &mock_recorder_phase;
    if (address == 0xb25519b8u) return &mock_shooting_mode;
    if (address == 0xb298239cu) return &mock_slot_override;
    if (address == 0xb188abdcu) return &mock_raw_mutex_held;
    if (address == 0xb26b38c8u) return &mock_pending_stop;
    static u32 dummy[16];
    return &dummy[(address >> 2) & 15u];
}

static int fn_native_open(const void *c, u32 m) { (void)c; (void)m; ++mock_raw_native_open_calls; return 7; }
static int fn_native_close(int h) { (void)h; return 0; }
static int fn_native_write(int h, const void *d, u32 b, u32 *a) { (void)h; (void)d; if (a) *a = b; return 0; }
static int fn_native_seek(int h, long long o, u32 org) { (void)h; (void)o; (void)org; return 0; }
static int fn_native_flush(int h) { return h; }
static int fn_lock(u32 m) { if (m == 0xb188abdcu) mock_raw_mutex_held = 1; return 1; }
static void fn_unlock(u32 m) { if (m == 0xb188abdcu) mock_raw_mutex_held = 0; }
static u32 fn_get_prop(u32 k) { return k == 0xc3au ? mock_slot_prop_c3a : 0u; }
static void fn_noop(void) {}
static void fn_sleep(u32 ms) { (void)ms; }
static void fn_wake_signal(struct z72_task_wake *w) { (void)w; }

static void *harness_call(u32 address)
{
    switch (address) {
    case 0x105adbb7u: return (void *)fn_native_open;
    case 0x105adb6du: return (void *)fn_native_close;
    case 0x105adad7u: return (void *)fn_native_write;
    case 0x105ada8du: return (void *)fn_native_seek;
    case 0x105ada69u: return (void *)fn_native_flush;
    case 0x10360f19u: return (void *)fn_lock;
    case 0x10360f13u: return (void *)fn_unlock;
    case 0x10100491u: return (void *)fn_get_prop;
    case 0x103dc539u: return (void *)fn_sleep;
    case 0x10458277u: return (void *)fn_noop;
    case 0x10457045u: return (void *)fn_noop;
    default: return (void *)fn_noop;
    }
}

void z72_task_wake_init(struct z72_task_wake *w) { memset(w, 0, sizeof(*w)); }
void z72_task_wake_signal(struct z72_task_wake *w) { fn_wake_signal(w); }
int z72_task_wake_wait(struct z72_task_wake *w, u32 t) { (void)w; (void)t; return 0; }
volatile z72_u32 *z72_frame_target_slot(z72_u32 slot, z72_u32 expected)
{ (void)expected; return (volatile z72_u32 *)harness_mem(slot); }

/* Minimal globals for real movie_raw_mov_sink.h */
#define WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))
#define BYTE(a) (*(const volatile u8 *)harness_mem((u32)(a)))
#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))
#define load(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define publish(p,v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
#define MOVIE_PHASE 0xb1811788u
#define RECORDER_PHASE 0xb181176cu
#define RAW_IRQ_SLOT 0xb2b5e098u
#define RAW_IRQ_NATIVE 0x1020a9b3u
#define RAW_CFG_SYNC_OFF 0x04000000u

enum { IDLE = 0, WAIT_PROFILE, OPENING, ARMED, FINISHED };
enum { RAW_MOV_SYNC_ON = 0, RAW_MOV_SYNC_OFF = 1 };
static u32 state, raw_settings = 1u, raw_split_choice, raw_timeout_choice, raw_compression_choice, raw_mov_sync_choice;
static u32 stop_requested, raw_mode_claimed, consumed, card_error;
static struct z72_task_wake card_wake, capture_wake;
static struct { int started; } card_task;
static int movie_selected(void) { return mock_shooting_mode == 1u; }
static int raw_format_supported(void) { return (int)mock_raw_fmt_ok; }
static int waiting_for_rec(u32 s) { return s == WAIT_PROFILE; }
static int RECORD_ONLY(void) { return !(raw_settings & 0x10u); }
static void raw_latch_orientation(void) {}
static void raw_trace_request(void) {}
static u32 raw_irq_fn(u32 a, u32 b, u32 c, u32 d) { (void)a; (void)b; (void)c; (void)d; return 0; }
static u32 raw_irq = 0; /* assigned below */
int raw_irq_installed(void) { return WORD(RAW_IRQ_SLOT) == raw_irq; }
static int start_workers(void) { return mock_raw_start_workers_ok; }
static int raw_save_options(u32 o) { (void)o; return mock_raw_save_ok; }

#include "movie_capture_under_test.c"
#include "movie_raw_mov_sink.h"

/* Exact raw_enabled / raw_options / raw_apply_options / raw_movie_ui from record.c */
#include "raw_tail_under_test.h"

static void fn_movie_ui_next(u32 ev)
{
    (void)ev;
    ++mock_movie_ui_next_calls;
    mock_movie_ui_slot_during_next = mock_slot_override;
}

static void reset_raw(void)
{
    z72_movie_mode_release((enum z72_movie_mode)(Z72_MOVIE_RAW | Z72_MOVIE_SLOW | Z72_MOVIE_OPEN_GATE | Z72_MOVIE_NLOG));
    raw_irq = (u32)raw_irq_fn;
    static const u32 init_cb[6] = {
        0x105adbb7u, 0x105adb6du, 0x105adb23u, 0x105adad7u, 0x105ada8du, 0x105ada69u
    };
    memcpy(mock_mov_callbacks, init_cb, sizeof(init_cb));
    mock_raw_irq_slot = RAW_IRQ_NATIVE;
    mock_movie_phase = 0;
    mock_recorder_phase = 0;
    mock_shooting_mode = 1u;
    mock_slot_override = 0u;
    mock_slot_prop_c3a = 1u;
    mock_pending_stop = 0;
    mock_movie_ui_next_calls = 0;
    mock_raw_native_open_calls = 0;
    mock_raw_save_ok = 1;
    mock_raw_start_workers_ok = 1;
    mock_raw_mutex_held = 0;
    mock_raw_fmt_ok = 1u;
    state = IDLE;
    raw_settings = 1u; /* OFF */
    raw_split_choice = raw_timeout_choice = raw_compression_choice = raw_mov_sync_choice = 0;
    stop_requested = 0;
    raw_mode_claimed = 0;
    mov_sink_state = MOV_SINK_WAITING;
    mov_sink_installed = 0;
    mov_discarded_bytes = 0;
    card_task.started = 0;
}

Z72_TEST(test_raw_mov_sink_lifecycle_and_wrong_caller)
{
    reset_raw();
    Z72_ASSERT(mov_sink_install());
    Z72_ASSERT_EQ(mov_sink_installed, 1);

    /* Calling mov_sink_open directly (wrong return address) passes through to native open */
    state = WAIT_PROFILE;
    raw_settings = 0u; /* ON, record-only */
    int h = mov_sink_open(0, 1u);
    Z72_ASSERT_EQ(h, 7);
    Z72_ASSERT_EQ(mock_raw_native_open_calls, 1);

    /* Write/seek/flush on synthetic handle before active MUST return -1 */
    u32 actual = 0;
    Z72_ASSERT_EQ(mov_sink_write(MOV_SINK_HANDLE, "x", 1, &actual), -1);
    Z72_ASSERT_EQ(mov_sink_seek(MOV_SINK_HANDLE, 0, 0), -1);
    Z72_ASSERT_EQ(mov_sink_flush(MOV_SINK_HANDLE), -1);

    /* Active synthetic handle discards writes and closes cleanly */
    publish(&mov_sink_state, MOV_SINK_ACTIVE);
    Z72_ASSERT_EQ(mov_sink_write(MOV_SINK_HANDLE, "abcd", 4, &actual), 0);
    Z72_ASSERT_EQ(actual, 4u);
    Z72_ASSERT_EQ(mov_discarded_bytes, 4u);
    Z72_ASSERT_EQ(mov_sink_seek(MOV_SINK_HANDLE, 16, 0), 0);
    Z72_ASSERT_EQ(mov_sink_flush(MOV_SINK_HANDLE), MOV_SINK_HANDLE);
    Z72_ASSERT_EQ(mov_sink_close(MOV_SINK_HANDLE), 0);
    Z72_ASSERT_EQ(mov_sink_state, MOV_SINK_CLOSED);

    /* After close, write/seek/flush fail with -1 */
    Z72_ASSERT_EQ(mov_sink_write(MOV_SINK_HANDLE, "z", 1, &actual), -1);
    Z72_ASSERT_EQ(mov_sink_seek(MOV_SINK_HANDLE, 0, 0), -1);
    Z72_ASSERT_EQ(mov_sink_flush(MOV_SINK_HANDLE), -1);

    mov_sink_uninstall();
    Z72_ASSERT_EQ(mov_sink_installed, 0);
    Z72_ASSERT_EQ(mock_mov_callbacks[0], 0x105adbb7u);
}

Z72_TEST(test_raw_movie_ui_destination_override_restore)
{
    reset_raw();
    raw_settings = 0u; /* ON, dual=0, dest=0 (SD -> slot choice 1) */
    mock_slot_prop_c3a = 1u;
    mock_slot_override = 9u;
    raw_movie_ui(0x10u, fn_movie_ui_next);
    Z72_ASSERT_EQ(mock_movie_ui_next_calls, 1);
    Z72_ASSERT_EQ(mock_movie_ui_slot_during_next, 1u);
    Z72_ASSERT_EQ(mock_slot_override, 1u); /* restored from 0x10100491(0xc3a) */
    Z72_ASSERT_EQ(mock_raw_mutex_held, 0u);
}

Z72_TEST(test_raw_apply_options_claims_and_releases)
{
    reset_raw();
    /* Blocked when OPEN_GATE or NLOG holds claim */
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
    Z72_ASSERT(!raw_apply_options(0u, 1));
    z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);

    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_NLOG));
    Z72_ASSERT(!raw_apply_options(0u, 1));
    z72_movie_mode_release(Z72_MOVIE_NLOG);

    /* Enable succeeds & claims Z72_MOVIE_RAW */
    Z72_ASSERT(raw_apply_options(0u, 1));
    Z72_ASSERT(z72_movie_mode_claimed(Z72_MOVIE_RAW));
    Z72_ASSERT(raw_enabled());

    /* Cannot change while MOVIE_PHASE==1 */
    mock_movie_phase = 1u;
    Z72_ASSERT(!raw_apply_options(1u, 1));
    mock_movie_phase = 0u;

    /* Disable releases Z72_MOVIE_RAW when idle and unhooked */
    Z72_ASSERT(raw_apply_options(1u, 1));
    Z72_ASSERT(!raw_enabled());
    Z72_ASSERT(!z72_movie_mode_claimed(Z72_MOVIE_RAW));
}

Z72_TEST(test_bug_raw_mov_sink_uninstall_ignores_cas_failure)
{
    reset_raw();
    Z72_ASSERT(raw_apply_options(0u, 1));
    Z72_ASSERT(mov_sink_install());
    Z72_ASSERT_EQ(mov_sink_installed, 1);

    /* Foreign entity overwrites write slot (index 3) before teardown */
    mock_mov_callbacks[3] = 0xdeadbeefu;
    mov_sink_uninstall();

    /* Invariant: if a MOV_FILE_CALLBACKS slot failed CAS restore, mov_sink_installed
     * MUST remain 1 so card_worker does NOT release Z72_MOVIE_RAW with a torn table.
     * BUG 3: movie_raw_mov_sink.h:126-138 ignores CAS failure and clears mov_sink_installed=0. */
    Z72_ASSERT_EQ(mov_sink_installed, 1);
}

int main(void)
{
#if defined(RUN_BUG_ONLY_RAW_SINK_UNINSTALL)
    Z72_RUN(test_bug_raw_mov_sink_uninstall_ignores_cas_failure);
#else
    Z72_RUN(test_raw_mov_sink_lifecycle_and_wrong_caller);
    Z72_RUN(test_raw_movie_ui_destination_override_restore);
    Z72_RUN(test_raw_apply_options_claims_and_releases);
#endif
    return z72_test_summary();
}

/* ============================================================================
 * SUITE 5: MOVIE_OPEN_GATE (install rollback, og_size_pick, uninstall bug, owns_movie_capture)
 * ============================================================================ */
#elif defined(COMBO_SUITE_OPEN_GATE_TEARDOWN)

#include "features.h"
#include "services.h"
#include "task_wake.h"
#include "extension_settings.h"
#include "inline_call.h"

/* Real movie_open_gate hook table slots */
static u32 mock_slots[16];
static const u32 og_slot_addrs[16] = {
    0xb1887e84u, 0xb23ed64cu, 0xb1868534u, 0xb23ed64cu, /* note: RAW_IRQ_SLOT separate below */
};
/* Build direct slot map from real open_gate hooks[] */
static struct { u32 addr, val; } slot_map[20];
static u32 slot_map_count;
static u8 mock_raw_movie_phase, mock_raw_encoder_phase;
static u32 mock_shooting_mode = 1u;

static void register_slot(u32 addr, u32 val)
{
    for (u32 i = 0; i < slot_map_count; ++i)
        if (slot_map[i].addr == addr) { slot_map[i].val = val; return; }
    slot_map[slot_map_count].addr = addr;
    slot_map[slot_map_count].val = val;
    ++slot_map_count;
}

static u32 *find_slot(u32 addr)
{
    for (u32 i = 0; i < slot_map_count; ++i)
        if (slot_map[i].addr == addr) return &slot_map[i].val;
    return 0;
}

static void *harness_mem(u32 address)
{
    u32 *p = find_slot(address);
    if (p) return p;
    if (address == 0xb1811788u) return &mock_raw_movie_phase;
    if (address == 0xb181176cu) return &mock_raw_encoder_phase;
    if (address == 0xb25519b8u) return &mock_shooting_mode;
    static u32 dummy[16];
    return &dummy[(address >> 2) & 15u];
}

static void *harness_call(u32 address) { (void)address; return 0; }

/* Override z72_frame_target_slot to route to slot_map */
volatile z72_u32 *z72_frame_target_slot(z72_u32 slot, z72_u32 expected)
{
    (void)expected;
    return (volatile z72_u32 *)harness_mem(slot);
}

/* Mock globals for real og_mux_header snippet */

#include "movie_capture_under_test.c"
#include "og_teardown_under_test.h"

static void reset_og_slots(void)
{
    z72_movie_mode_release((enum z72_movie_mode)(Z72_MOVIE_RAW | Z72_MOVIE_SLOW | Z72_MOVIE_OPEN_GATE | Z72_MOVIE_NLOG));
    slot_map_count = 0;
    for (u32 i = 0; i < OG_HOOK_COUNT; ++i)
        register_slot(hooks[i].slot, hooks[i].native);
    mock_raw_movie_phase = 0;
    mock_raw_encoder_phase = 0;
    mock_shooting_mode = 1u;
    state = IDLE;
    wide_input = 0;
    og_record_busy = 0;
    og_full_showing = 0;
    live_codec_active = 0;
    hooks_pending = 0;
}

Z72_TEST(test_og_install_rollback_on_partial_hook_failure)
{
    reset_og_slots();
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
    /* Poison slot #6 (MIPU_WRITER_SLOT) so install() fails midway */
    *find_slot(hooks[6].slot) = 0xbad00006u;
    Z72_ASSERT(!install());
    /* Slots 0..5 MUST have been rolled back to native */
    for (u32 i = 0; i < 6u; ++i)
        Z72_ASSERT_EQ(*find_slot(hooks[i].slot), hooks[i].native);
    Z72_ASSERT_EQ(*find_slot(hooks[6].slot), 0xbad00006u);
    z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);
}

Z72_TEST(test_og_size_pick_and_burst_blocked_by_raw_or_nlog)
{
    reset_og_slots();
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_RAW));
    Z72_ASSERT_EQ(z72_movie_mode_available(Z72_MOVIE_OPEN_GATE), 0);
    Z72_ASSERT_EQ(og_size_pick_check(), 1);
    z72_movie_mode_release(Z72_MOVIE_RAW);

    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_NLOG));
    Z72_ASSERT_EQ(z72_movie_mode_available(Z72_MOVIE_OPEN_GATE), 0);
    Z72_ASSERT_EQ(og_size_pick_check(), 1);
    z72_movie_mode_release(Z72_MOVIE_NLOG);

    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_SLOW));
    Z72_ASSERT_EQ(z72_movie_mode_available(Z72_MOVIE_OPEN_GATE), 0);
    Z72_ASSERT_EQ(og_size_pick_check(), 1);
    z72_movie_mode_release(Z72_MOVIE_SLOW);
}

Z72_TEST(test_bug_og_uninstall_ignores_hook_restore_failure)
{
    reset_og_slots();
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
    Z72_ASSERT(install());
    state = RESTORED;
    wide_input = 0;

    /* Foreign handler takes NLOG_DONE_SLOT (index 11) before Open Gate restores */
    *find_slot(hooks[11].slot) = 0xfeedfaceu;
    worker_teardown_step();

    /* Invariant: Open Gate MUST NOT release Z72_MOVIE_OPEN_GATE or enter IDLE if any
     * hook failed to restore. BUG 2: movie_open_gate.c:933-938 ignores return value
     * of z72_movie_hook_replace(), and worker() at 981-986 unconditionally releases mode! */
    Z72_ASSERT(z72_movie_mode_claimed(Z72_MOVIE_OPEN_GATE));
}

Z72_TEST(test_bug_og_missing_owns_movie_capture)
{
    /* BUG 5a: movie_open_gate.c:1233-1243 defines z72_open_gate without .owns_movie_capture. */
    Z72_ASSERT(og_has_owns_movie_capture != 0);
}

int main(void)
{
#if defined(RUN_BUG_ONLY_OG_UNINSTALL)
    Z72_RUN(test_bug_og_uninstall_ignores_hook_restore_failure);
#elif defined(RUN_BUG_ONLY_OG_OWNS)
    Z72_RUN(test_bug_og_missing_owns_movie_capture);
#else
    Z72_RUN(test_og_install_rollback_on_partial_hook_failure);
    Z72_RUN(test_og_size_pick_and_burst_blocked_by_raw_or_nlog);
#endif
    return z72_test_summary();
}

/* ============================================================================
 * SUITE 6: MOVIE_SLOW_SHUTTER (set/release, poweroff, capture_owned, VFR mux ensure)
 * ============================================================================ */
#elif defined(COMBO_SUITE_SLOW_SHUTTER_TEARDOWN)

#include "features.h"
#include "movie_timing.h"
#include "task_wake.h"
#include "extension_settings.h"
#include "inline_call.h"

static u32 mock_encoder_slot;
static u32 mock_graph_slot;
static u32 mock_vfr_codec_slot;
static u32 mock_mux_task_slot;
static u32 mock_record_slot;
static u8 mock_raw_movie_phase, mock_raw_encoder_phase;
static u32 mock_poweroff;
static u32 mock_shooting_mode = 1u;
static int mock_capture_owned;
static int mock_worker_running = 1;
static int mock_slow_ready = 1;
static int mock_slow_save_ok = 1;

static void *harness_mem(u32 address)
{
    if (address == 0xb1f58dfcu) return &mock_encoder_slot;
    if (address == 0xb2bd0fa4u) return &mock_graph_slot;
    if (address == 0xb1d41b2cu) return &mock_vfr_codec_slot;
    if (address == 0xb1f2d84cu) return &mock_mux_task_slot;
    if (address == 0xb1f5926cu) return &mock_record_slot;
    if (address == 0xb1811788u) return &mock_raw_movie_phase;
    if (address == 0xb181176cu) return &mock_raw_encoder_phase;
    if (address == 0xb25519b8u) return &mock_shooting_mode;
    static u32 dummy[16];
    return &dummy[(address >> 2) & 15u];
}

int z72_movie_capture_owned(void) { return mock_capture_owned; }
int z72_movie_record_owned(void) { return mock_record_slot == 0x55550001u; }
int z72_movie_mux_owned(void) { return mock_mux_task_slot == 0x55550002u; }
int z72_movie_mux_ensure(void)
{
    if (mock_mux_task_slot == 0x104df59du) mock_mux_task_slot = 0x55550002u;
    return z72_movie_mux_owned();
}
void z72_task_wake_init(struct z72_task_wake *w) { memset(w, 0, sizeof(*w)); }
void z72_task_wake_signal(struct z72_task_wake *w) { (void)w; }
int z72_task_wake_wait(struct z72_task_wake *w, u32 t) { (void)w; (void)t; return 0; }
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, u32 t)
{ (void)s; (void)t; return Z72_INLINE_READY; }
static void vfr_aac_trim_notice(void) {}
static void vfr_aac_packet_budget_entry(void) {}
static int z72_slow_shutter_save_settings(u32 on) { (void)on; return mock_slow_save_ok; }
static int powering_off(void) { return (int)mock_poweroff; }
static int slow_shutter_ready(void) { return mock_slow_ready; }
static int start_worker(void) { return mock_worker_running; }

volatile z72_u32 *z72_frame_target_slot(z72_u32 slot, z72_u32 expected)
{
    (void)expected;
    return (volatile z72_u32 *)harness_mem(slot);
}

/* Mock globals for real og_mux_header snippet */

#include "movie_capture_under_test.c"
#include "slow_teardown_under_test.h"

static void reset_slow(void)
{
    z72_movie_mode_release((enum z72_movie_mode)(Z72_MOVIE_RAW | Z72_MOVIE_SLOW | Z72_MOVIE_OPEN_GATE | Z72_MOVIE_NLOG));
    mock_encoder_slot = ENCODER_NATIVE;
    mock_graph_slot = GRAPH_NATIVE;
    mock_vfr_codec_slot = VFR_CODEC_NATIVE;
    mock_mux_task_slot = 0x55550002u;
    mock_record_slot = 0x55550001u;
    mock_raw_movie_phase = 0;
    mock_raw_encoder_phase = 0;
    mock_poweroff = 0;
    mock_shooting_mode = 1u;
    mock_capture_owned = 0;
    mock_worker_running = 1;
    mock_slow_ready = 1;
    mock_slow_save_ok = 1;
    enabled = 0;
    slow_mode_claimed = 0;
    preview_rate = 0;
    stock_count = 0;
    capture = CAPTURE_IDLE;
    capture_fault = 0;
    graph_installed = 0;
    vfr_codec_installed = 0;
    output.codec_slot = 0;
}

Z72_TEST(test_slow_shutter_blocked_by_open_gate_and_poweroff)
{
    reset_slow();
    /* Blocked when OPEN_GATE holds pipeline */
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
    Z72_ASSERT(!z72_slow_shutter_set(1u, 1));
    Z72_ASSERT(!z72_movie_mode_claimed(Z72_MOVIE_SLOW));
    z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);

    /* Blocked during power-off */
    mock_poweroff = 1u;
    Z72_ASSERT(!z72_slow_shutter_set(1u, 1));
    Z72_ASSERT(!z72_movie_mode_claimed(Z72_MOVIE_SLOW));
}

Z72_TEST(test_bug_slow_shutter_vfr_missing_mux_ensure)
{
    reset_slow();
    /* Simulate native task registration resetting MUX_TASK_SLOT back to MUX_TASK_NATIVE */
    mock_mux_task_slot = 0x104df59du;
    /* Invariant: VFR arming should call z72_movie_mux_ensure() like movie_open_gate does.
     * BUG 8: movie_slow_shutter_vfr.h:444 only checks z72_movie_mux_owned() and fails. */
    Z72_ASSERT(vfr_prepare_check(0u));
}

Z72_TEST(test_bug_slow_shutter_release_ignores_graph_codec_vfr_hooks)
{
    reset_slow();
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_SLOW));
    slow_mode_claimed = 1u;
    enabled = 0;
    mock_encoder_slot = ENCODER_NATIVE;
    /* Simulate GRAPH_SLOT and VFR_CODEC_SLOT stuck on slow-shutter hooks after failed restore */
    mock_graph_slot = 0xaaaa0001u;
    mock_vfr_codec_slot = 0xaaaa0002u;

    slow_release_if_clean();

    /* Invariant: MUST NOT release Z72_MOVIE_SLOW while GRAPH_SLOT or VFR_CODEC_SLOT is still hooked.
     * BUG 4: movie_slow_shutter.c:328-336 checks only ENCODER_SLOT. */
    Z72_ASSERT(z72_movie_mode_claimed(Z72_MOVIE_SLOW));
}

Z72_TEST(test_bug_slow_shutter_set_ignores_capture_owned)
{
    reset_slow();
    /* RAW owns movie capture */
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_RAW));
    mock_capture_owned = 1;

    Z72_ASSERT(!z72_slow_shutter_set(1u, 1));

    /* Own .owns_movie_capture must NOT block self when no other owner holds capture */
    z72_movie_mode_release(Z72_MOVIE_RAW);
    mock_capture_owned = 0;
    enabled = 1;
    slow_mode_claimed = 1;
    Z72_ASSERT(z72_slow_shutter_owns_capture());
    Z72_ASSERT(!other_movie_capture_owned());
    Z72_ASSERT(z72_slow_shutter_set(1u, 1));
}

Z72_TEST(test_bug_slow_shutter_missing_owns_movie_capture)
{
    /* BUG 5b: movie_slow_shutter/menu.c:74-80 defines z72_slow_shutter without .owns_movie_capture. */
    Z72_ASSERT(slow_has_owns_movie_capture != 0);
}

int main(void)
{
#if defined(RUN_BUG_ONLY_SLOW_VFR_MUX)
    Z72_RUN(test_bug_slow_shutter_vfr_missing_mux_ensure);
#elif defined(RUN_BUG_ONLY_SLOW_RELEASE)
    Z72_RUN(test_bug_slow_shutter_release_ignores_graph_codec_vfr_hooks);
#elif defined(RUN_BUG_ONLY_SLOW_SET_OWNED)
    Z72_RUN(test_bug_slow_shutter_set_ignores_capture_owned);
#elif defined(RUN_BUG_ONLY_SLOW_OWNS)
    Z72_RUN(test_bug_slow_shutter_missing_owns_movie_capture);
#else
    Z72_RUN(test_slow_shutter_blocked_by_open_gate_and_poweroff);
#endif
    return z72_test_summary();
}

/* ============================================================================
 * SUITE 7: MOVIE_NLOG (mutual exclusion, FAT32 split cap, failure rollback)
 * ============================================================================ */
#elif defined(COMBO_SUITE_NLOG_TEARDOWN)

#include "features.h"
#include "movie_options.h"
#include "task_wake.h"
#include "extension_settings.h"
#include "inline_call.h"

static u32 mock_nlog_done_slot, mock_hd_done_slot;
static u32 mock_graph_word4, mock_pending_stop;
static u8 mock_movie_phase, mock_recorder_phase;
static u8 mock_vol_exfat[2];
static int mock_install_ok = 1;
static int mock_uninstall_ok = 1;
static int mock_save_ok = 1;

static void *harness_mem(u32 address)
{
    if (address == 0xb2bd0f98u) return &mock_nlog_done_slot;
    if (address == 0xb2bcf490u) return &mock_hd_done_slot;
    if (address == 0xb238ba44u) return &mock_graph_word4;
    if (address == 0xb26b38c8u) return &mock_pending_stop;
    if (address == 0xb1811788u) return &mock_movie_phase;
    if (address == 0xb181176cu) return &mock_recorder_phase;
    if (address == 0xb2b464c0u + 0x3au) return &mock_vol_exfat[0];
    if (address == 0xb2b464c0u + 136u + 0x3au) return &mock_vol_exfat[1];
    static u32 dummy[16];
    return &dummy[(address >> 2) & 15u];
}

volatile z72_u32 *z72_frame_target_slot(z72_u32 slot, z72_u32 expected)
{
    (void)expected;
    return (volatile z72_u32 *)harness_mem(slot);
}

/* Mock globals for real og_mux_header snippet */

#include "movie_capture_under_test.c"
#include "nlog_teardown_under_test.h"

static void reset_nlog(void)
{
    z72_movie_mode_release((enum z72_movie_mode)(Z72_MOVIE_RAW | Z72_MOVIE_SLOW | Z72_MOVIE_OPEN_GATE | Z72_MOVIE_NLOG));
    mock_nlog_done_slot = 0x10269d37u;
    mock_hd_done_slot = 0x10269d37u;
    mock_graph_word4 = 0;
    mock_pending_stop = 0;
    mock_movie_phase = 0;
    mock_recorder_phase = 0;
    mock_vol_exfat[0] = 0; /* FAT32 */
    mock_vol_exfat[1] = 4; /* exFAT */
    mock_install_ok = 1;
    mock_uninstall_ok = 1;
    mock_save_ok = 1;
    nlog_done_enabled = 0;
    mode_claimed = 0;
    encoder_pending = 0;
    split_choice = 0;
    session = 0;
    stage = 0;
}

Z72_TEST(test_nlog_blocked_by_open_gate_and_raw)
{
    reset_nlog();
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
    Z72_ASSERT(!enable_capture());
    Z72_ASSERT(!z72_movie_mode_claimed(Z72_MOVIE_NLOG));
    z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);

    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_RAW));
    Z72_ASSERT(!enable_capture());
    Z72_ASSERT(!z72_movie_mode_claimed(Z72_MOVIE_NLOG));
    z72_movie_mode_release(Z72_MOVIE_RAW);
}

Z72_TEST(test_nlog_fat32_split_cap_and_exfat_split)
{
    reset_nlog();
    /* FAT32 (vol 0, exfat byte 0 != 4) with 16 GiB split -> clamped to 0xfffff000 */
    split_choice = 3u; /* 16 GiB = 1ull << 34 */
    Z72_ASSERT_EQ(compute_nlog_file_cap('A', split_choice), 0xfffff000ull);
    /* FAT32 with no splitting (split=0) -> STILL clamped to 0xfffff000 */
    Z72_ASSERT_EQ(compute_nlog_file_cap('A', 0u), 0xfffff000ull);
    /* exFAT (vol 1, exfat byte == 4) with 16 GiB split -> exact 16 GiB */
    Z72_ASSERT_EQ(compute_nlog_file_cap('B', 3u), 1ull << 34);
    /* exFAT with no splitting -> 0 (unlimited) */
    Z72_ASSERT_EQ(compute_nlog_file_cap('B', 0u), 0ull);
}

Z72_TEST(test_nlog_enable_failure_clean_rollback)
{
    reset_nlog();
    mock_install_ok = 0;
    mock_uninstall_ok = 1;
    Z72_ASSERT(!enable_capture());
    Z72_ASSERT(!z72_movie_mode_claimed(Z72_MOVIE_NLOG));
    Z72_ASSERT_EQ(mode_claimed, 0u);
    Z72_ASSERT_EQ(mode_active(), 0);
}

Z72_TEST(test_bug_nlog_partial_uninstall_failure_reports_active)
{
    reset_nlog();
    mock_install_ok = 0;
    mock_uninstall_ok = 0;
    Z72_ASSERT(!enable_capture());

    /* Keeping Z72_MOVIE_NLOG claimed prevents hook clobbering, which is safe.
     * BUG 7: movie_nlog/controls.h:28,52-57,138 leaves mode_claimed=1 with nlog_done_enabled=0,
     * so value() reports ON and mode_active() reports 1 even though enabling failed! */
    Z72_ASSERT_EQ(mode_active(), 0);
}

int main(void)
{
#if defined(RUN_BUG_ONLY_NLOG_PARTIAL)
    Z72_RUN(test_bug_nlog_partial_uninstall_failure_reports_active);
#else
    Z72_RUN(test_nlog_blocked_by_open_gate_and_raw);
    Z72_RUN(test_nlog_fat32_split_cap_and_exfat_split);
    Z72_RUN(test_nlog_enable_failure_clean_rollback);
#endif
    return z72_test_summary();
}

/* ============================================================================
 * SUITE 8: C_SERIES (free_camera, install_movie vs RAW sink, OG burst timeout/poweroff)
 * ============================================================================ */
#elif defined(COMBO_SUITE_C_SERIES)

#include "features.h"
#include "movie_timing.h"

static u32 mock_mov_callbacks[6];
static int mock_photo_owned;
static int mock_raw_owns_capture;
static int mock_nlog_owns_capture;
static int mock_og_claimed_no_owner;
static int mock_slow_claimed_no_owner;
static int mock_poweroff;
static int mock_og_burst_retire_calls;
static int mock_og_burst_ready_val;

static void *harness_mem(u32 address)
{
    if (address >= 0xb1f2d598u && address < 0xb1f2d598u + sizeof(mock_mov_callbacks))
        return (u8 *)mock_mov_callbacks + (address - 0xb1f2d598u);
    static u32 dummy[16];
    return &dummy[(address >> 2) & 15u];
}

volatile z72_u32 *z72_frame_target_slot(z72_u32 slot, z72_u32 expected)
{
    (void)expected;
    return (volatile z72_u32 *)harness_mem(slot);
}

/* Mock globals for real og_mux_header snippet */

static int raw_owns_cb(void) { return mock_raw_owns_capture; }
static int nlog_owns_cb(void) { return mock_nlog_owns_capture; }
static int og_owns_cb(void) { return z72_movie_mode_claimed(Z72_MOVIE_OPEN_GATE); }
static int slow_owns_cb(void) { return z72_movie_mode_claimed(Z72_MOVIE_SLOW); }
static struct z72_feature f_raw = { .owns_movie_capture = raw_owns_cb };
static struct z72_feature f_nlog = { .owns_movie_capture = nlog_owns_cb };
/* Mirror real movie_open_gate.c and movie_slow_shutter/menu.c descriptors. */
static struct z72_feature f_og = { 0 };
static struct z72_feature f_slow = { 0 };
const struct z72_feature *z72_feature_registry[Z72_FEATURE_COUNT] = { &f_raw, &f_nlog, &f_og, &f_slow };

int z72_movie_capture_owned(void)
{
    for (u32 i = 0; i < 4u; ++i)
        if (z72_feature_registry[i]->owns_movie_capture &&
            z72_feature_registry[i]->owns_movie_capture()) return 1;
    return 0;
}

int z72_photo_capture_owned(const struct z72_feature *self) { (void)self; return mock_photo_owned; }
static int z72_photo_powering_off(void) { return mock_poweroff; }
static int z72_og_burst_retire(void) { ++mock_og_burst_retire_calls; return 1; }
static int z72_og_burst_ready(void) { return mock_og_burst_ready_val; }
static void wait_ms(u32 ms) { (void)ms; }
#define WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))
struct mock_c_mode { u32 format[2]; };
static const struct mock_c_mode default_c_mode = {{ 1u, 1u }};
static const struct mock_c_mode *mode = &default_c_mode;

#include "movie_capture_under_test.c"
#include "c_series_under_test.h"

static void reset_c_series(void)
{
    z72_movie_mode_release((enum z72_movie_mode)(Z72_MOVIE_RAW | Z72_MOVIE_SLOW | Z72_MOVIE_OPEN_GATE | Z72_MOVIE_NLOG));
    static const u32 init_cb[6] = {
        0x105adbb7u, 0x105adb6du, 0x105adb23u, 0x105adad7u, 0x105ada8du, 0x105ada69u
    };
    memcpy(mock_mov_callbacks, init_cb, sizeof(init_cb));
    mock_photo_owned = 0;
    mock_raw_owns_capture = 0;
    mock_nlog_owns_capture = 0;
    mock_og_claimed_no_owner = 0;
    mock_slow_claimed_no_owner = 0;
    mock_poweroff = 0;
    mock_og_burst_retire_calls = 0;
    mock_og_burst_ready_val = 0;
    f_og.owns_movie_capture = OG_HAS_OWNS_MOVIE_CAPTURE ? og_owns_cb : 0;
    f_slow.owns_movie_capture = SLOW_HAS_OWNS_MOVIE_CAPTURE ? slow_owns_cb : 0;
    mux = 0;
}

Z72_TEST(test_c_series_free_camera_respects_owns_movie_capture)
{
    reset_c_series();
    Z72_ASSERT(free_camera());

    mock_raw_owns_capture = 1;
    Z72_ASSERT(!free_camera());
    mock_raw_owns_capture = 0;

    mock_nlog_owns_capture = 1;
    Z72_ASSERT(!free_camera());
    mock_nlog_owns_capture = 0;

    mock_photo_owned = 1;
    Z72_ASSERT(!free_camera());
}

Z72_TEST(test_c_series_install_movie_rejects_raw_mov_sink)
{
    reset_c_series();
    /* Simulate movie_raw's mov_sink installed in MUX table */
    mock_mov_callbacks[0] = 0xdead1111u;
    Z72_ASSERT(!install_movie());
    Z72_ASSERT_EQ(mock_mov_callbacks[0], 0xdead1111u);
    Z72_ASSERT_EQ(mock_mov_callbacks[3], 0x105adad7u);

    /* With native table restored, install_movie() succeeds and restore_movie() reverts cleanly */
    mock_mov_callbacks[0] = 0x105adbb7u;
    Z72_ASSERT(install_movie());
    Z72_ASSERT(mock_mov_callbacks[0] != 0x105adbb7u);
    restore_movie();
    Z72_ASSERT_EQ(mock_mov_callbacks[0], 0x105adbb7u);
}

Z72_TEST(test_c_series_fx_og_burst_retires_normally)
{
    reset_c_series();
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
    c_series_save_retire_step(30u);
    /* c_series/burst.c:617-618 calls z72_og_burst_retire() once in loop check and once in error check */
    Z72_ASSERT(mock_og_burst_retire_calls >= 1);
    z72_movie_mode_release(Z72_MOVIE_OPEN_GATE);
}

Z72_TEST(test_bug_c_series_ignores_unowned_open_gate_and_slow_shutter)
{
    reset_c_series();
    /* Open Gate claimed, but z72_open_gate.owns_movie_capture == NULL */
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
    /* Invariant: free_camera() MUST return 0 while Open Gate owns the pipeline!
     * BUG 5c: c_series/burst.c:459-462 checks only z72_movie_capture_owned(),
     * which returns 0 because neither movie_open_gate nor movie_slow_shutter registers it. */
    Z72_ASSERT(!free_camera());
}

Z72_TEST(test_bug_c_series_poweroff_skips_og_burst_retire)
{
    reset_c_series();
    Z72_ASSERT(z72_movie_mode_claim(Z72_MOVIE_OPEN_GATE));
    mock_poweroff = 1;
    c_series_save_retire_step(30u);
    /* BUG 11: c_series/burst.c:616 skips z72_og_burst_retire() when z72_photo_powering_off() is 1,
     * leaving burst_owned=1 and Z72_MOVIE_OPEN_GATE claimed during shutdown teardown. */
    Z72_ASSERT_EQ(mock_og_burst_retire_calls, 1);
}

int main(void)
{
#if defined(RUN_BUG_ONLY_CSERIES_FREE_CAM)
    Z72_RUN(test_bug_c_series_ignores_unowned_open_gate_and_slow_shutter);
#elif defined(RUN_BUG_ONLY_CSERIES_POWEROFF)
    Z72_RUN(test_bug_c_series_poweroff_skips_og_burst_retire);
#else
    Z72_RUN(test_c_series_free_camera_respects_owns_movie_capture);
    Z72_RUN(test_c_series_install_movie_rejects_raw_mov_sink);
    Z72_RUN(test_c_series_fx_og_burst_retires_normally);
#endif
    return z72_test_summary();
}

#else
#error "Define a COMBO_SUITE_* macro"
#endif
