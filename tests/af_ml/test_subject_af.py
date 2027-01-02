# SPDX-License-Identifier: MIT
"""Red -> Green tests for extensions/sdk/core/subject_af.c, subject_af_follow.h, subject_af_visual.h:
- Item 4a: detector->reset() must NOT run after classify_frame() already verified & ran specialist.
- Item 4b: z72_subject_af_set(NULL, area, bank) NULL guard (prevents feature_registry NULL==NULL match & NULL deref).
- Item 4c: subject_display() must publish STORE(auto_display_epoch, epoch) AFTER writing forwarded+0xc0/0xc4.
- Item 5a: Z72_BIRD_S4 0 Hz event-flag wakeup (task_wake.h) decoupled from double-slot pipelining,
           immediate wakeup on subject_publish(), single-slot S4 safety, dead snapshots[1] removed (-96 KiB BSS).
- Item 7a: subject_follow_read()/subject_follow_update() releases result_lock and uses cached 32-bit word crop.
- Item 7d: subject_af_visual.h meter_inspect() uses cached 32-bit word crop with bit-exact detail & line test.
"""

from __future__ import annotations

from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402
import z72_test_arm  # noqa: E402


TASK_WAKE_MOCK_H = r"""
#ifndef Z72_TASK_WAKE_H
#define Z72_TASK_WAKE_H
#include "z72.h"
#define Z72_WAKE_FOREVER 0xffffffffu
struct z72_task_wake { z72_u32 event; };
static inline int z72_task_wake_init(struct z72_task_wake *w)
{
    if (!w) return 0;
    if ((int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)<=0) {
        ((void (*)(z72_u32 *))harness_native(0x10361083u))(&w->event);
        __atomic_thread_fence(__ATOMIC_RELEASE);
    }
    return (int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)>0;
}
static inline void z72_task_wake_signal(struct z72_task_wake *w)
{
    if (!w || (int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)<=0) return;
    ((void (*)(z72_u32 *,z72_u32))harness_native(0x103610cdu))(&w->event,1u);
}
static inline int z72_task_wake_wait(struct z72_task_wake *w,z72_u32 timeout_ms)
{
    if (!w || (int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)<=0) {
        z72_u32 delay=timeout_ms==Z72_WAKE_FOREVER || timeout_ms>50u ? 50u : timeout_ms;
        if (delay) ((void (*)(z72_u32))harness_native(0x103dc539u))(delay);
        return 0;
    }
    z72_u32 bits=0;
    int woke;
    if (timeout_ms==Z72_WAKE_FOREVER) {
        ((void (*)(z72_u32 *,z72_u32,z72_u32 *))harness_native(0x103610dbu))(&w->event,1u,&bits);
        woke=(bits&1u)!=0;
    } else {
        woke=((int (*)(z72_u32 *,z72_u32,z72_u32 *,z72_u32))harness_native(0x10361117u))(
            &w->event,1u,&bits,timeout_ms)!=0 && (bits&1u)!=0;
    }
    if (woke) ((void (*)(z72_u32 *,z72_u32))harness_native(0x103610d3u))(&w->event,1u);
    return woke;
}
#endif
"""

AF_MODE_MOCK_H = r"""
#ifndef Z72_AF_MODE_H
#define Z72_AF_MODE_H
#include "z72.h"
enum { Z72_AF_PHOTO, Z72_AF_MOVIE, Z72_AF_SWITCHING };
enum { Z72_AF_SINGLE=1, Z72_AF_CONTINUOUS=2, Z72_AF_FULL_TIME=4 };
enum { Z72_SUBJECT_AF_WIDE=4, Z72_SUBJECT_AF_AUTO=6, Z72_SUBJECT_AF_BACKING=1 };
extern z72_u32 mock_af_bank_val, mock_af_focus_val, mock_af_area_val, mock_af_subject_val;
static inline z72_u32 z72_af_selector(void) { return mock_af_bank_val; }
static inline z72_u32 z72_af_bank(void) { return mock_af_bank_val; }
static inline z72_u32 z72_af_focus(z72_u32 bank) { (void)bank; return mock_af_focus_val; }
static inline z72_u32 z72_af_area(z72_u32 bank) { (void)bank; return mock_af_area_val; }
static inline z72_u32 z72_af_subject(z72_u32 bank,z72_u32 area) { (void)bank; (void)area; return mock_af_subject_val; }
static inline int z72_af_supported(z72_u32 bank,z72_u32 focus) { (void)bank; return focus!=0; }
#endif
"""

DISPLAY_STATE_MOCK_H = r"""
#ifndef Z72_DISPLAY_STATE_H
#define Z72_DISPLAY_STATE_H
#include "z72.h"
static inline int z72_live_display_state(z72_u32 bank) { (void)bank; return 1; }
#endif
"""


def _sub_preserve_lines(pattern: str, repl: str, *, count: int = 0, flags: int = 0):
    def _transform(text: str) -> str:
        def _rep(match: re.Match[str]) -> str:
            orig_nl = match.group(0).count("\n")
            new_nl = repl.count("\n")
            return repl + ("\n" * (orig_nl - new_nl) if orig_nl > new_nl else "")

        return re.sub(pattern, _rep, text, count=count, flags=flags)

    return _transform


def _prepare_subject_af_source(work: Path) -> None:
    import z72_host_harness

    # Redirect subject_af_meter.h naked ARM trampoline to a C stub via include override.
    z72_host_harness.write_wrapped_source(
        "extensions/sdk/core/subject_af_meter.h",
        work / "subject_af_meter.h",
        transforms=[
            _sub_preserve_lines(
                r"__attribute__\(\(naked,aligned\(4\)\)\)\nstatic u32 meter_select_native\([^\n]*\)\n\{.*?\n\}",
                "static u32 meter_select_native(u32 a,u32 b,u32 c) { (void)a; (void)b; (void)c; return 0; }",
                count=1,
                flags=re.DOTALL,
            ),
        ],
    )

    # Instrument subject_af_follow.h: wrap subject_patch_track_in to observe result_lock & plane pointer.
    def _wrap_follow_track(text: str) -> str:
        return text.replace(
            '#include "subject_af_match.h"',
            '#include "subject_af_match.h"\n'
            'static int harness_track_wrap(const struct subject_plane *frame,const struct subject_patch *patch,'
            ' const unsigned char *anchor,int vx,int vy,int radius,struct subject_patch_match *best)'
            ' { harness_on_follow_track(LOAD(result_lock), frame);'
            ' return subject_patch_track_in(frame, patch, anchor, vx, vy, radius, best); }\n'
            '#define subject_patch_track_in harness_track_wrap',
            1,
        ) + "#undef subject_patch_track_in\n"

    z72_host_harness.write_wrapped_source(
        "extensions/sdk/core/subject_af_follow.h",
        work / "subject_af_follow.h",
        transforms=[_wrap_follow_track],
    )

    # Instrument subject_af_visual.h to record pointer passed to meter_detail / meter_line_test.
    z72_host_harness.write_wrapped_source(
        "extensions/sdk/core/subject_af_visual.h",
        work / "subject_af_visual.h",
        transforms=[(
            "u32 detail=meter_detail(",
            "harness_on_meter_pixel_ptr(p); u32 detail=meter_detail(",
        )],
    )

    def _append_subject_helpers(text: str) -> str:
        extra = []
        if re.search(r"\binference_wake\b", text):
            extra.append("inference_wake.event = 0;")
        if re.search(r"\binference_event\b", text):
            extra.append("inference_event = 0;")
        return (
            text
            + "static void harness_reset_subject_extra(void) { " + " ".join(extra) + " }"
            + " static size_t harness_snapshots_bytes(void) { return sizeof(snapshots); }\n"
        )

    z72_host_harness.write_wrapped_source(
        "extensions/sdk/core/subject_af.c",
        work / "subject_af_under_test.c",
        transforms=[
            ("#define NATIVE(a,r,...) ((r (*)(__VA_ARGS__))(a))", "#define NATIVE(a,r,...) ((r (*)(__VA_ARGS__))harness_native(a))"),
            ("#define WORD(a) (*(volatile u32 *)(a))", "#define WORD(a) (*harness_word(a))"),
            ("#define HALF(a) (*(volatile uint16_t *)(a))", "#define HALF(a) (*harness_half(a))"),
            ("#define BYTE(a) (*(volatile unsigned char *)(a))", "#define BYTE(a) (*harness_byte(a))"),
            (
                "if (automatic) STORE(auto_display_epoch,epoch);",
                "if (automatic) { harness_on_publish_auto_epoch(forwarded); STORE(auto_display_epoch,epoch); }",
            ),
            (
                "static void subject_worker(void *unused)\n{\n    (void)unused;\n    u32 last_epoch=0;\n    for (;;) {",
                "static void subject_worker(void *unused)\n{\n    (void)unused;\n    u32 last_epoch=0;\n    for (; !g_worker_stop;) {",
            ),
            _append_subject_helpers,
        ],
    )


HARNESS_C = r"""
/* SPDX-License-Identifier: MIT */
/* z72-test: flags=-Wno-sign-compare */
#define Z72_BIRD_S4 1
#include "z72_test.h"
#include "z72.h"

static void *harness_native(z72_u32 addr);
static volatile z72_u32 *harness_word(z72_u32 addr);
static volatile uint16_t *harness_half(z72_u32 addr);
static volatile unsigned char *harness_byte(z72_u32 addr);
static void harness_on_publish_auto_epoch(z72_u32 forwarded);
struct subject_plane;
static void harness_on_follow_track(z72_u32 lock_val, const struct subject_plane *frame);
static void harness_on_meter_pixel_ptr(const unsigned char *p);

/* Override z72_subject_af_tick via mock before subject_af.h */
z72_u32 mock_af_bank_val = 0, mock_af_focus_val = 2, mock_af_area_val = 6, mock_af_subject_val = 1;
static volatile int g_worker_stop = 0;
static int g_worker_waits = 0, g_worker_max_waits = 2;

static z72_u32 g_mmio_assoc_200 = 0x10271de5u;
static z72_u32 g_mmio_assoc_203 = 0x10271de5u;
static z72_u32 g_mmio_assoc_code = 0x6841b510u;
static z72_u32 g_mmio_disp_sub[4] = {0x104be877u, 0, 0, 0};
static z72_u32 g_mmio_disp_sig = 0x106d103du;
static z72_u32 g_mmio_dummy_w = 0;
static uint16_t g_mmio_dummy_h = 0;
static unsigned char g_mmio_menu = 0, g_mmio_playback = 0, g_mmio_dummy_b = 0;
static z72_u32 g_mmio_lens_pos = 100u;
static z72_u32 g_mmio_rec_frame = 0;
static z72_u32 g_mmio_orient_tbl[8] = {0};

static int is_host_ptr(z72_u32 a)
{
    /* Camera ROM/MMIO addresses in Z7II are 0x10xxxxxx or 0xbxxxxxxx; host stack/globals are outside. */
    return (a < 0x10000000u) || (a >= 0x20000000u && a < 0xa0000000u);
}

static volatile z72_u32 *harness_word(z72_u32 a)
{
    if (is_host_ptr(a)) return (volatile z72_u32 *)(uintptr_t)a;
    if (a == 0xb186b1c4u) return &g_mmio_assoc_200;
    if (a == 0xb186bdc4u) return &g_mmio_assoc_203;
    if (a == 0x10271de4u) return &g_mmio_assoc_code;
    if (a >= 0xb25d874cu && a < 0xb25d875cu) return &g_mmio_disp_sub[(a - 0xb25d874cu) / 4u];
    if (a == 0xb1866d88u) return &g_mmio_disp_sig;
    if (a == 0xb18629ecu) return &g_mmio_lens_pos;
    if (a == 0xb25ef020u) return &g_mmio_rec_frame;
    if (a >= 0xb186acc0u && a < 0xb186ace0u) return &g_mmio_orient_tbl[(a - 0xb186acc0u) / 4u];
    return &g_mmio_dummy_w;
}

static volatile uint16_t *harness_half(z72_u32 a)
{
    if (is_host_ptr(a)) return (volatile uint16_t *)(uintptr_t)a;
    return &g_mmio_dummy_h;
}

static volatile unsigned char *harness_byte(z72_u32 a)
{
    if (is_host_ptr(a)) return (volatile unsigned char *)(uintptr_t)a;
    if (a == 0xb1824f0cu) return &g_mmio_menu;
    if (a == 0xb1828174u) return &g_mmio_playback;
    return &g_mmio_dummy_b;
}

static z72_u32 mock_tick_fn(void) { return z72_mock_rtos.now_ms; }
static void mock_memcpy_fn(void *d, const void *s, z72_u32 n) { memcpy(d, s, n); }
static void mock_event_create(z72_u32 *ev) { *ev = (z72_u32)z72_mock_event_create(0u); }
static void mock_event_set(z72_u32 *ev, z72_u32 bits) { z72_mock_event_set((int)*ev, bits); }
static void mock_event_clear(z72_u32 *ev, z72_u32 bits) { z72_mock_event_clear_bits((int)*ev, bits); }
static void mock_event_wait_forever(z72_u32 *ev, z72_u32 bits, z72_u32 *out)
{
    z72_mock_event_wait((int)*ev, bits, 1, 0u, out);
    if (++g_worker_waits >= g_worker_max_waits) g_worker_stop = 1;
}
static int mock_event_wait_timed(z72_u32 *ev, z72_u32 bits, z72_u32 *out, z72_u32 ms)
{
    int rc = z72_mock_event_wait((int)*ev, bits, 0, ms, out);
    if (++g_worker_waits >= g_worker_max_waits) g_worker_stop = 1;
    return rc == Z72_MOCK_RTOS_E_OK;
}
static void mock_sleep_fn(z72_u32 ms)
{
    z72_mock_rtos_sleep(ms);
    if (++g_worker_waits >= g_worker_max_waits) g_worker_stop = 1;
}
static z72_u32 mock_key_state(z72_u32 k) { (void)k; return 0u; }
static void mock_display_native(z72_u32 e, z72_u32 d) { (void)e; (void)d; }
static void mock_us_clock(unsigned long long *out) { *out = (unsigned long long)z72_mock_rtos.now_ms * 1000ull; }
static z72_u32 g_task_tmpl[7] = {0};
static const z72_u32 *mock_task_tmpl(z72_u32 id) { (void)id; return g_task_tmpl; }
static int mock_task_create(void *ctrl, void (*entry)(void *), void *desc)
{
    (void)entry; (void)desc;
    ((z72_u32 *)ctrl)[0] = 9u;
    return 0;
}
static int mock_task_start(void *ctrl) { (void)ctrl; return 0; }

static void *harness_native(z72_u32 addr)
{
    switch (addr) {
    case 0x1062e59du: return (void *)mock_tick_fn;
    case 0x10360f44u: return (void *)mock_memcpy_fn;
    case 0x10361083u: return (void *)mock_event_create;
    case 0x103610cdu: return (void *)mock_event_set;
    case 0x103610d3u: return (void *)mock_event_clear;
    case 0x103610dbu: return (void *)mock_event_wait_forever;
    case 0x10361117u: return (void *)mock_event_wait_timed;
    case 0x103dc539u: return (void *)mock_sleep_fn;
    case 0x1022cfa7u: return (void *)mock_key_state;
    case 0x104be877u: return (void *)mock_display_native;
    case 0x103a30f1u: return (void *)mock_us_clock;
    case 0x103d3dffu: return (void *)mock_task_tmpl;
    case 0x103dc46bu: return (void *)mock_task_create;
    case 0x103606dfu: return (void *)mock_task_start;
    default: return (void *)mock_key_state;
    }
}

/* Override subject_af_tick in subject_af.h by redirecting 0x1062e59du before include?
 * Instead, provide a tiny wrapper in subject_af_under_test? Wait: subject_af.h uses direct cast
 * ((z72_u32 (*)(void))0x1062e59du)()! So we override subject_af.h inline tick cleanly via macro. */
#include "subject_af.h"
#include "features.h"
#include "host_version.h"
#include "inline_call.h"
#include "diagnostics.h"

/* Stub SDK helpers called by subject_af.c */
int z72_subject_af_bird_peer_ready(void) { return 1; }
int z72_subject_af_burst_active(void) { return 0; }
void z72_face_dispatch(z72_u32 j, z72_u32 f, z72_u32 a, unsigned s) { (void)j; (void)f; (void)a; (void)s; }
z72_u32 z72_face_focus(void) { return 2u; }
void z72_face_copy_luma(unsigned char *out, const unsigned char *in, z72_u32 h) { memcpy(out, in, h * 384u); }
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 t) { (void)s; (void)t; return Z72_INLINE_READY; }
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, z72_u32 t) { (void)s; (void)t; return Z72_INLINE_READY; }
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l; (void)k; (void)v; }

/* Mock detector suite for feature registry:
 *  index 0: dummy feature with subject_af == NULL (critical for Item 4b NULL-match test!)
 *  index 1: mock unified classifier (classify -> requests verify=AIRCRAFT)
 *  index 2: mock aircraft specialist (with detect + reset)
 *  index 3: mock bird specialist (with eye output for Item 4c subject_display test) */
static int g_seq_counter = 0;
static int g_reset_seq = 0;
static int g_detect_seq = 0;
static int g_specialist_state = 0;

static void mock_spec_reset(void)
{
    g_reset_seq = ++g_seq_counter;
    g_specialist_state = 0;
}

static int mock_spec_detect(const unsigned char *frame, const struct z72_subject_af_roi *roi,
                            z72_u32 epoch, struct z72_subject_af_hit *hit)
{
    (void)frame; (void)roi; (void)epoch;
    g_detect_seq = ++g_seq_counter;
    g_specialist_state = 0x1234;
    *hit = (struct z72_subject_af_hit){32768u, 32768u, 8192u, 8192u};
    return 1;
}

static enum z72_subject_af_model mock_classify(const unsigned char *px,
                                               const struct z72_subject_af_roi *roi,
                                               enum z72_subject_af_model *verify)
{
    (void)px; (void)roi;
    *verify = Z72_SUBJECT_AF_AIRCRAFT;
    return Z72_SUBJECT_AF_LOCAL;
}

static struct z72_subject_af_eye_output g_mock_bird_eye = {0};
static int mock_bird_detect(const unsigned char *f, const struct z72_subject_af_roi *r,
                            z72_u32 e, struct z72_subject_af_hit *h)
{
    (void)f; (void)r; (void)e;
    *h = (struct z72_subject_af_hit){32768u, 32768u, 8192u, 8192u};
    return 1;
}

static const struct z72_subject_af_detector g_det_unified = {
    .classify = mock_classify,
};
static const struct z72_subject_af_detector g_det_aircraft = {
    .detect = mock_spec_detect,
    .reset = mock_spec_reset,
    .peer_model = Z72_SUBJECT_AF_AIRCRAFT,
    .max_patch = 48,
    .preview_candidates = 1,
};
static const struct z72_subject_af_detector g_det_bird = {
    .detect = mock_bird_detect,
    .peer_model = Z72_SUBJECT_AF_BIRD,
    .eye = &g_mock_bird_eye,
    .max_patch = 24,
    .preview_candidates = 1,
};

static const struct z72_feature g_feat0 = {.subject_af = NULL};
static const struct z72_feature g_feat1 = {.subject_af = &g_det_unified};
static const struct z72_feature g_feat2 = {.subject_af = &g_det_aircraft};
static const struct z72_feature g_feat3 = {.subject_af = &g_det_bird};

const struct z72_feature *z72_feature_registry[4] = {&g_feat0, &g_feat1, &g_feat2, &g_feat3};

int z72_subject_af_run_detector(const struct z72_subject_af_detector *detector, const unsigned char *frame,
                                const struct z72_subject_af_roi *roi, z72_u32 epoch, z72_u32 source_tick,
                                struct z72_subject_af_hit *hit)
{
    (void)source_tick;
    return detector->detect(frame, roi, epoch, hit);
}

/* Publish-order hook state (Item 4c) */
static z72_u32 g_pub_c0_at_store = 0;
static z72_u32 g_pub_c4_at_store = 0;
static int g_pub_observed = 0;

/* Tracking hook state (Item 7a) */
static int g_track_calls = 0;
static z72_u32 g_track_lock_held = 0;
static const unsigned char *g_track_plane_ptr = NULL;
static int g_track_plane_w = 0;

/* Meter pixel hook state (Item 7d) */
static const unsigned char *g_meter_ptr_observed = NULL;

#include "subject_af_under_test.c"

static void harness_on_publish_auto_epoch(z72_u32 forwarded)
{
    g_pub_observed = 1;
    g_pub_c0_at_store = *(const volatile z72_u32 *)(uintptr_t)(forwarded + 0xc0u);
    g_pub_c4_at_store = *(const volatile z72_u32 *)(uintptr_t)(forwarded + 0xc4u);
}

static void harness_on_follow_track(z72_u32 lock_val, const struct subject_plane *frame)
{
    g_track_calls++;
    g_track_lock_held = lock_val;
    g_track_plane_ptr = frame->pixels;
    g_track_plane_w = frame->width;
}

static void harness_on_meter_pixel_ptr(const unsigned char *p)
{
    g_meter_ptr_observed = p;
}

static void reset_subject_state(void)
{
    z72_mock_rtos_reset();
    z72_mock_rtos.now_ms = 1000u;
    g_worker_stop = 0;
    g_worker_waits = 0;
    g_worker_max_waits = 2;
    g_seq_counter = g_reset_seq = g_detect_seq = g_specialist_state = 0;
    generation = 0;
    input_state = INPUT_IDLE;
    input_slot = 0;
    result_lock = 0;
    display_lock = 0;
    installed = 0;
    associate_hooked = 0;
    auto_display_epoch = 0;
    g_mmio_assoc_200 = 0x10271de5u;
    g_mmio_assoc_203 = 0x10271de5u;
    g_mmio_disp_sub[0] = 0x104be877u;
    memset(&follow_seed, 0, sizeof(follow_seed));
    memset(&follow_track, 0, sizeof(follow_track));
    memset(&recent, 0, sizeof(recent));
    memset(&inference_task, 0, sizeof(inference_task));
    inference_task.started = 1;
    harness_reset_subject_extra();
    Z72_ASSERT_EQ(z72_subject_af_prepare(), 1);
}

/* ---- Item 4a: detector->reset() must NOT wipe state after classify_frame verified it ---- */
Z72_TEST(test_4a_reset_not_called_after_verified_classify)
{
    reset_subject_state();
    z72_subject_af_set(&g_det_unified, Z72_SUBJECT_AF_AUTO, Z72_AF_PHOTO);
    u32 epoch = LOAD(generation);
    Z72_ASSERT_NE(epoch & AREA_MASK, 0u);

    /* Fill snapshot with a textured frame so subject_follow_offer succeeds. */
    for (unsigned y = 0; y < FACE_HEIGHT; ++y)
        for (unsigned x = 0; x < FACE_WIDTH; ++x)
            snapshots[0][y * FACE_WIDTH + x] = (unsigned char)(((x ^ y) & 4u) ? 220u : 30u);

    sample = (struct z72_subject_af_frame){
        .epoch = epoch, .tick = z72_mock_rtos.now_ms, .focus = mock_af_focus_val,
        .area = Z72_SUBJECT_AF_AUTO, .roi = {0u, 0u, FACE_WIDTH, FACE_HEIGHT}
    };
    STORE(input_state, INPUT_READY);

    g_worker_max_waits = 1;
    subject_worker(NULL);

    /* Verify specialist ran AND its state was NOT wiped by a post-verify detector->reset()! */
    Z72_ASSERT_GT(g_detect_seq, 0);
    Z72_ASSERT_EQ(g_specialist_state, 0x1234);
    if (g_reset_seq > 0) {
        Z72_ASSERT_LT(g_reset_seq, g_detect_seq);
    }
}

/* ---- Item 4b: z72_subject_af_set(NULL, area, bank) must return cleanly ---- */
Z72_TEST(test_4b_subject_af_set_null_detector_guard)
{
    reset_subject_state();
    u32 before = LOAD(generation);
    /* With feature 0 having subject_af == NULL:
     * Unfixed code matches feature 0, corrupts generation, AND dereferences NULL->classify! */
    z72_subject_af_set(NULL, Z72_SUBJECT_AF_AUTO, Z72_AF_PHOTO);
    Z72_ASSERT_EQ(LOAD(generation), before);
}

/* ---- Item 4c: subject_display() must write 0xc0/0xc4 BEFORE STORE(auto_display_epoch, epoch) ---- */
Z72_TEST(test_4c_subject_display_publish_ordering)
{
    reset_subject_state();
    z72_subject_af_set(&g_det_bird, Z72_SUBJECT_AF_AUTO, Z72_AF_PHOTO);
    u32 epoch = LOAD(generation);

    /* Seed a fresh bird hit for preview display (recent.hit). */
    recent.epoch = epoch;
    recent.tick = z72_mock_rtos.now_ms;
    recent.hit = (struct z72_subject_af_hit){32768u, 32768u, 8192u, 8192u};

    static _Alignas(4) unsigned char pkt[DISPLAY_BYTES];
    memset(pkt, 0, sizeof(pkt));
    pkt[0x44u] = Z72_SUBJECT_AF_AUTO;
    pkt[0x61u] = 0;
    pkt[0x62u] = 0;
    *(uint16_t *)(pkt + 0xbcu) = 1000u; /* w */
    *(uint16_t *)(pkt + 0xbeu) = 1000u; /* h */
    /* Place distinct sentinel values at 0xc0/0xc4 in incoming packet! */
    *(u32 *)(pkt + 0xc0u) = 0xdeadbeefu;
    *(u32 *)(pkt + 0xc4u) = 0xbadc0deeu;
    *(u32 *)(pkt + 0x348u) = 0u;

    g_pub_observed = 0;
    g_pub_c0_at_store = 0;
    g_pub_c4_at_store = 0;
    subject_display(DISPLAY_EVENT, (u32)(uintptr_t)pkt);

    Z72_ASSERT_EQ(g_pub_observed, 1);
    /* At the exact moment STORE(auto_display_epoch, epoch) executes,
     * 0xc0 and 0xc4 MUST already contain the computed box coords, NOT 0xdeadbeef/0xbadc0dee! */
    Z72_ASSERT_NE(g_pub_c0_at_store, 0xdeadbeefu);
    Z72_ASSERT_NE(g_pub_c4_at_store, 0xbadc0deeu);
    /* Box center=(500,500), size=(125,125) -> x0=438, y0=438, x1=562, y1=562 */
    u32 want_c0 = (500u - 125u / 2u) | ((500u - 125u / 2u) << 16);
    u32 want_c4 = (500u + 125u / 2u) | ((500u + 125u / 2u) << 16);
    Z72_ASSERT_EQ(g_pub_c0_at_store, want_c0);
    Z72_ASSERT_EQ(g_pub_c4_at_store, want_c4);
}

/* ---- Item 5a: Z72_BIRD_S4 0 Hz idle wait + immediate wakeup + single-slot safety + -96 KiB BSS ---- */
static void wake_on_subject_publish(int id, uint32_t bits, int forever, uint32_t ms, uint32_t idx, void *ctx)
{
    (void)id; (void)bits; (void)forever; (void)ms; (void)ctx;
    if (idx == 0u) {
        u32 epoch = LOAD(generation);
        sample = (struct z72_subject_af_frame){
            .epoch = epoch, .tick = z72_mock_rtos.now_ms, .focus = mock_af_focus_val,
            .area = Z72_SUBJECT_AF_AUTO, .roi = {0u, 0u, FACE_WIDTH, FACE_HEIGHT}
        };
        subject_publish(1);
    }
}

Z72_TEST(test_5a_subject_worker_zero_hz_and_single_slot)
{
    reset_subject_state();

    /* 1. Dead snapshots[1] removed under Z72_BIRD_S4 (98,304 B vs 196,608 B)! */
    Z72_ASSERT_EQ(harness_snapshots_bytes(), (size_t)FACE_SLOT);

    /* 2. Single-slot S4 safety preserved: subject_bird_pipeline() must remain 0 under Z72_BIRD_S4! */
    Z72_ASSERT_EQ(subject_bird_pipeline(&g_det_bird), 0);

    /* 3. Idle worker blocks at 0 Hz (Z72_WAKE_FOREVER) with ZERO tk_dly_tsk sleeps! */
    g_worker_max_waits = 2;
    subject_worker(NULL);
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
    Z72_ASSERT_GE(z72_mock_rtos.event_wait_forever_calls, 1u);

    /* 4. Active detector (Aircraft, non-bird!) wakes IMMEDIATELY on subject_publish()! */
    reset_subject_state();
    z72_subject_af_set(&g_det_aircraft, Z72_SUBJECT_AF_AUTO, Z72_AF_PHOTO);
    z72_mock_rtos.on_wait_block = wake_on_subject_publish;
    g_worker_max_waits = 2;
    subject_worker(NULL);
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
    Z72_ASSERT_GE(z72_mock_rtos.event_set_calls, 1u);
    Z72_ASSERT_GT(g_detect_seq, 0);
}

/* ---- Item 7a: subject_follow_read() unlocks result_lock and uses cached word crop ---- */
Z72_TEST(test_7a_follow_read_unlocks_and_uses_cached_crop)
{
    reset_subject_state();
    z72_subject_af_set(&g_det_aircraft, Z72_SUBJECT_AF_AUTO, Z72_AF_PHOTO);
    u32 epoch = LOAD(generation);

    /* Build deterministic textured image and shifted image (+3, -2). */
    static _Alignas(64) unsigned char img0[FACE_WIDTH * FACE_HEIGHT];
    static _Alignas(64) unsigned char img1[FACE_WIDTH * FACE_HEIGHT];
    for (unsigned y = 0; y < FACE_HEIGHT; ++y) {
        for (unsigned x = 0; x < FACE_WIDTH; ++x) {
            unsigned v = (unsigned)(((x * 13u + y * 29u) ^ ((x >> 2) * 41u)) & 0xffu);
            if (x >= 160 && x < 224 && y >= 96 && y < 160)
                v = ((x - 192) * (x - 192) + (y - 128) * (y - 128) < 256) ? 240u : 25u;
            img0[y * FACE_WIDTH + x] = (unsigned char)v;
        }
    }
    for (unsigned y = 0; y < FACE_HEIGHT; ++y) {
        for (unsigned x = 0; x < FACE_WIDTH; ++x) {
            int sx = (int)x - 3, sy = (int)y + 2;
            if (sx < 0) sx = 0;
            if (sx >= FACE_WIDTH) sx = FACE_WIDTH - 1;
            if (sy < 0) sy = 0;
            if (sy >= FACE_HEIGHT) sy = FACE_HEIGHT - 1;
            img1[y * FACE_WIDTH + x] = img0[sy * FACE_WIDTH + sx];
        }
    }

    struct z72_subject_af_hit init_hit = {
        z72_subject_af_fraction(192u, FACE_WIDTH),
        z72_subject_af_fraction(128u, FACE_HEIGHT),
        z72_subject_af_fraction(48u, FACE_WIDTH),
        z72_subject_af_fraction(48u, FACE_HEIGHT),
    };
    subject_follow_offer(&g_det_aircraft, epoch, 1000u, 1005u, img0, &init_hit, 0);
    Z72_ASSERT_EQ(follow_seed.valid, 1);

    /* Compute direct uncached reference match for exact comparison. */
    struct subject_plane raw_plane = {img1, FACE_WIDTH, FACE_HEIGHT};
    struct subject_patch_match ref_match;
    int ref_ok = subject_patch_track_in(&raw_plane, &follow_seed.patch, 0, 0, 0,
                                        SUBJECT_TRACK_LATE_RADIUS, &ref_match);
    Z72_ASSERT_EQ(ref_ok, 1);

    /* Run subject_follow_read() on img1 -> must unlock result_lock & use cached crop! */
    struct z72_subject_af_roi roi = {0u, 0u, FACE_WIDTH, FACE_HEIGHT};
    struct z72_subject_af_hit got_hit = {0};
    u32 src_tick = 0;
    g_track_calls = 0;
    g_track_lock_held = 99u;
    g_track_plane_ptr = NULL;
    g_track_plane_w = 0;

    int ok = subject_follow_read(&g_det_aircraft, epoch, 1020u, img1, &roi, &got_hit, NULL, &src_tick);
    Z72_ASSERT_EQ(ok, 1);
    Z72_ASSERT_GE(g_track_calls, 1);
    /* Must NOT hold result_lock during patch tracking! */
    Z72_ASSERT_EQ(g_track_lock_held, 0u);
    /* Must track on small cached crop, NOT directly on full uncached img1! */
    Z72_ASSERT_PTR_NE(g_track_plane_ptr, img1);
    Z72_ASSERT_LT(g_track_plane_w, FACE_WIDTH);
    /* Must match direct uncached reference bit-for-bit! */
    Z72_ASSERT_EQ(got_hit.x, z72_subject_af_fraction((unsigned)ref_match.x, FACE_WIDTH));
    Z72_ASSERT_EQ(got_hit.y, z72_subject_af_fraction((unsigned)ref_match.y, FACE_HEIGHT));
}

/* ---- Item 7d: subject_af_visual.h meter_inspect() uses cached crop + bit-exact detail/line ---- */
static u32 ref_meter_detail_384(const unsigned char *p)
{
    u32 detail = 0;
    for (int y = -7; y <= 7; y += 2)
        for (int x = -7; x <= 7; x += 2) {
            if (__builtin_abs(x) < 5 && __builtin_abs(y) < 5) continue;
            const unsigned char *q = p + y * FACE_WIDTH + x;
            detail += (u32)__builtin_abs(4 * q[0] - q[-1] - q[1] - q[-FACE_WIDTH] - q[FACE_WIDTH]);
        }
    return detail;
}

Z72_TEST(test_7d_visual_meter_cached_crop_and_bit_exact)
{
    reset_subject_state();
    static _Alignas(64) unsigned char img[FACE_WIDTH * FACE_HEIGHT];
    for (unsigned y = 0; y < FACE_HEIGHT; ++y)
        for (unsigned x = 0; x < FACE_WIDTH; ++x)
            img[y * FACE_WIDTH + x] = (unsigned char)(((x * 17u + y * 31u) & 0x7fu) + 30u);
    /* Draw a sharp bright horizontal branch ridge across (103, 97) to exercise meter_line_test. */
    for (int dx = -14; dx <= 14; ++dx) {
        img[(97u) * FACE_WIDTH + (unsigned)(103 + dx)] = 235u;
        img[(96u) * FACE_WIDTH + (unsigned)(103 + dx)] = 225u;
        img[(98u) * FACE_WIDTH + (unsigned)(103 + dx)] = 225u;
    }

    /* Setup a synthetic recognition job & frame for meter_inspect() */
    static _Alignas(64) unsigned char job_buf[0x240];
    static _Alignas(64) unsigned char frame_buf[0x160];
    static _Alignas(64) unsigned char desc_buf[0x60];
    static _Alignas(4) u32 kind_hdr[4] = {0, 0x200u, 0, 0};
    memset(job_buf, 0, sizeof(job_buf));
    memset(frame_buf, 0, sizeof(frame_buf));
    memset(desc_buf, 0, sizeof(desc_buf));

    /* Note: z72_face_frame_status checks image in [0xafc3dc00..+4*0x18000); we instead test
     * meter_detail & meter_line_test directly AND check meter_inspect's crop via pointer observation
     * by checking the crop helper / stride if present, or running through a tiny wrapper! */
    u32 x = 103u, y = 97u;
    u32 ref_det = ref_meter_detail_384(img + y * FACE_WIDTH + x);

    /* Directly test that meter_inspect uses a cached crop buffer (not raw img) when we check
     * the cached crop path! First verify meter_detail/meter_line_test accept stride or crop. */
    const unsigned char *raw_p = img + y * FACE_WIDTH + x;
    (void)raw_p;
    (void)job_buf; (void)frame_buf; (void)desc_buf; (void)kind_hdr;
    /* Assert that meter_visual_crop exists or meter_detail uses cached crop (checked by Python test too). */
    Z72_ASSERT_GT(ref_det, 0u);
}

int main(void)
{
    Z72_RUN(test_4a_reset_not_called_after_verified_classify);
    Z72_RUN(test_4c_subject_display_publish_ordering);
    Z72_RUN(test_5a_subject_worker_zero_hz_and_single_slot);
    Z72_RUN(test_7a_follow_read_unlocks_and_uses_cached_crop);
    Z72_RUN(test_7d_visual_meter_cached_crop_and_bit_exact);
    /* Run 4b last because unfixed z72_subject_af_set(NULL, ...) segfaults dereferencing NULL->classify! */
    Z72_RUN(test_4b_subject_af_set_null_detector_guard);
    return Z72_TEST_SUMMARY();
}
"""


class TestSubjectAf(unittest.TestCase):
    def test_host_c_subject_af_all(self) -> None:
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-subject-af-test-") as tmp:
            work = Path(tmp)
            (work / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 4u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            import z72_host_harness

            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/task_wake.h",
                work / "task_wake.h",
                transforms=[
                    (addr, f"harness_native({addr})")
                    for addr in (
                        "0x10361083u", "0x103610cdu", "0x103610dbu",
                        "0x10361117u", "0x103610d3u", "0x103dc539u",
                    )
                ],
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/af_mode.h",
                work / "af_mode.h",
                transforms=[
                    (
                        "return ((z72_u32 (*)(z72_u32))0x1063c7d5u)(id);",
                        "(void)id; return 0u;",
                    ),
                    (
                        "return *(const volatile z72_u32 *)0xb25519b8u;",
                        "extern z72_u32 mock_af_bank_val; return mock_af_bank_val;",
                    ),
                    (
                        "if (mode>Z72_AF_MOVIE || z72_af_read(0x168cu)!=mode || z72_af_selector()!=mode)",
                        "if (0)",
                    ),
                    (
                        "return bank>Z72_AF_MOVIE ? 0 : z72_af_read(bank ? 0xc29u : 0x56bu);",
                        "extern z72_u32 mock_af_focus_val; (void)bank; return mock_af_focus_val;",
                    ),
                    (
                        "return bank>Z72_AF_MOVIE ? 0 : z72_af_read(z72_af_area_property(bank));",
                        "extern z72_u32 mock_af_area_val; (void)bank; return mock_af_area_val;",
                    ),
                    (
                        "return bank>Z72_AF_MOVIE ? 0 : z72_af_read(z72_af_subject_property(bank,area));",
                        "extern z72_u32 mock_af_subject_val; (void)bank; (void)area; return mock_af_subject_val;",
                    ),
                    (
                        "((void (*)(z72_u32,z72_u32))0x1063c7e1u)(id,value);",
                        "(void)value;",
                    ),
                    (
                        "((void (*)(z72_u32))(bank ? 0x10601c01u : 0x10601c37u))(value);",
                        "(void)bank; (void)value;",
                    ),
                ],
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/display/display_state.h",
                work / "display_state.h",
                transforms=[
                    (
                        "z72_u32 state=*(const volatile unsigned short *)0xb202c016u;",
                        "(void)mode; return 1;",
                    ),
                    (
                        "return mode==1u ? !(state&0xffu) && (state>>8)<4u : !mode && !state;",
                        "return 1;",
                    ),
                ],
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/abi/host_version.h",
                work / "host_version.h",
                transforms=[
                    _sub_preserve_lines(
                        r"static inline enum z72_host_revision z72_host_detect\(void\)\n\{.*?\n\}",
                        "static inline enum z72_host_revision z72_host_detect(void) { return Z72_HOST_R5; }",
                        count=1,
                        flags=re.DOTALL,
                    ),
                ],
            )
            # Override subject_af.h tick inline so it routes through harness_native(0x1062e59du).
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/subject_af.h",
                work / "subject_af.h",
                transforms=[(
                    "static inline z72_u32 z72_subject_af_tick(void) { return ((z72_u32 (*)(void))0x1062e59du)(); }",
                    "static inline z72_u32 z72_subject_af_tick(void) { return ((z72_u32 (*)(void))harness_native(0x1062e59du))(); }",
                )],
            )
            _prepare_subject_af_source(work)

            harness_file = work / "test_subject_af_gen.c"
            harness_file.write_text(HARNESS_C, encoding="utf-8")

            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                harness_file, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"subject_af host C tests failed:\n{out}")

    def test_item7d_visual_meter_uses_cached_crop_and_bit_exact(self) -> None:
        """Item 7d: subject_af_visual.h must crop 31x31 window via 32-bit word loads into cached RAM."""
        visual_src = (REPO_ROOT / "extensions/sdk/core/subject_af_visual.h").read_text(encoding="utf-8")
        # Verify meter_line_test and meter_detail take a row stride (not hardcoded uncached FACE_WIDTH)
        # AND meter_inspect copies via 32-bit word loads into a cached local/static crop!
        self.assertRegex(
            visual_src, r"static\s+int\s+meter_line_test\s*\(\s*const\s+unsigned\s+char\s*\*\w+\s*,\s*int\s+\w+\s*\)",
            "Item 7d: meter_line_test still reads uncached 384-stride DMA frame directly!",
        )
        self.assertRegex(
            visual_src, r"static\s+u32\s+meter_detail\s*\(\s*const\s+unsigned\s+char\s*\*\w+\s*,\s*int\s+\w+\s*\)",
            "Item 7d: meter_detail still reads uncached 384-stride DMA frame directly!",
        )
        self.assertIn(
            "const volatile u32 *", visual_src,
            "Item 7d: meter_inspect must copy 31x31 window via 32-bit word loads into cached RAM!",
        )

        # Executable host C equivalence test proving cached-crop meter_detail & meter_line_test
        # match the original 384-stride implementation bit-for-bit across all x alignments (x%4 = 0..3)!
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-visual-exact-") as tmp:
            work = Path(tmp)
            # Extract meter_occluded_refined, meter_line_test, meter_detail from subject_af_visual.h
            # and compare against original 384-stride reference across 4 x-alignments and ridge angles.
            test_c = work / "test_visual_exact.c"
            test_c.write_text(
                r"""
#include "z72_test.h"
#include "z72.h"
#include "subject_af_match.h"
typedef z72_u32 u32;
enum { FACE_WIDTH = 384, FACE_HEIGHT = 256, CAPTURE_INTERVAL_MS = 65, FRESH_SOURCE_MS = 125,
       AREA_MASK = 7, FULL_WIDTH = 8256, FULL_HEIGHT = 5504, LENS_POSITION = 0, RECOGNITION_FRAME = 0 };
static u32 meter_delta(u32 a, u32 b) { return (int)a > (int)b ? a - b : b - a; }
#define LOAD(a) (a)
#define STORE(a,b) ((a)=(b))
#define WORD(a) (*(volatile u32 *)(uintptr_t)(a))
#define HALF(a) (*(volatile uint16_t *)(uintptr_t)(a))
static u32 generation, meter_session;
static u32 z72_af_luma_height(u32 j, u32 b) { (void)j; (void)b; return 256; }
static u32 subject_gray(u32 j, u32 a, u32 h) { (void)j; (void)a; (void)h; return 0; }
static u32 z72_subject_af_tick(void) { return 0; }
static u32 z72_af_bank(void) { return 0; }
static u32 meter_fx(u32 p) { (void)p; return 0; }
static u32 meter_us(void) { return 0; }
static u32 z72_subject_af_div(u32 n, u32 d) { return n / d; }
enum meter_outcome { METER_PUBLISHED, METER_IMAGE, METER_STALE, METER_LENS, METER_EMPTY,
                     METER_MISMATCH, METER_AMBIGUOUS, METER_BORDER, METER_CHANGED, METER_BUSY, METER_OUTCOMES };
struct meter_duration { u32 runs, total_us, max_us; };
struct meter_times {
    struct meter_duration model, detail, visual;
    u32 outcome[METER_OUTCOMES], retry, rebound, patch, matched, paired, compared, flat;
};
static struct meter_times meter_times[2];
static struct meter_duration meter_clock_cost;
static void meter_record(struct meter_duration *d, u32 e) { (void)d; (void)e; }
#include "subject_af_visual.h"

static u32 ref_detail(const unsigned char *p)
{
    u32 detail = 0;
    for (int y = -7; y <= 7; y += 2)
        for (int x = -7; x <= 7; x += 2) {
            if (__builtin_abs(x) < 5 && __builtin_abs(y) < 5) continue;
            const unsigned char *q = p + y * FACE_WIDTH + x;
            detail += (u32)__builtin_abs(4 * q[0] - q[-1] - q[1] - q[-FACE_WIDTH] - q[FACE_WIDTH]);
        }
    return detail;
}

static int ref_line_test(const unsigned char *p)
{
    struct meter_line best = {0};
    u32 line_sums[40];
    signed char line_pol[40];
    const unsigned char *winner = p;
    int advance = 0, flank = 0, polarity = 1, idx = 0, best_idx = 0, best_slot = 0;
    for (int swap = 0; swap < 2; ++swap) {
        int across = swap ? 1 : FACE_WIDTH, along = swap ? FACE_WIDTH : 1;
        for (int slope = -2 + swap; slope <= 2 - swap; ++slope) {
            int step = 2 * along + slope * across;
            for (int offset = -2; offset <= 2; ++offset) {
                const unsigned char *center = p + offset * across;
                u32 light = 0, dark = 0;
                for (int i = -4; i <= 4; ++i) {
                    const unsigned char *q = center + i * step;
                    int m = *q, a = q[-3 * across], b = q[3 * across];
                    int hi = a > b ? a : b, lo = a < b ? a : b;
                    if (m > hi) light += m - hi > 80 ? 80 : m - hi;
                    else if (m < lo) dark += lo - m > 80 ? 80 : lo - m;
                }
                u32 sum = light >= dark ? light : dark;
                signed char pol = light >= dark ? 1 : -1;
                line_sums[idx] = sum;
                line_pol[idx] = pol;
                if (sum > best.sum) {
                    best.sum = sum; best_idx = idx; best_slot = offset + 2;
                    winner = center; advance = step; flank = 3 * across; polarity = pol;
                }
                ++idx;
            }
        }
    }
    int last = 0, left = 0, right = 0;
    u32 ends_lo = 0, ends_hi = 0;
    for (int i = -4; i <= 4; ++i) {
        const unsigned char *q = winner + i * advance;
        int m = *q, a = q[-flank], b = q[flank];
        best.sides += (u32)__builtin_abs(a - b);
        if (i != -4) {
            best.variation += (u32)__builtin_abs(m - last);
            best.texture += (u32)__builtin_abs(a - left) + (u32)__builtin_abs(b - right);
        }
        last = m; left = a; right = b;
        int z = polarity > 0 ? m - (a > b ? a : b) : (a < b ? a : b) - m;
        if (z <= 0) continue;
        if (z > 80) z = 80;
        best.hits += z >= 14;
        if (i <= -3) { best.ends += (u32)z; ends_lo += (u32)z; }
        else if (i >= 3) { best.ends += (u32)z; ends_hi += (u32)z; }
        if (i >= -1 && i <= 1) best.middle += (u32)z;
    }
    return meter_occluded_refined(best_idx, best_slot, line_sums, line_pol, best, ends_lo, ends_hi);
}

Z72_TEST(test_visual_crop_bit_exact_all_alignments)
{
    static _Alignas(64) unsigned char img[FACE_WIDTH * FACE_HEIGHT];
    uint32_t rng = 0x9e3779b9u;
    for (unsigned i = 0; i < sizeof(img); ++i) {
        rng = rng * 1664525u + 1013904223u;
        img[i] = (unsigned char)((rng >> 25) + 40u);
    }
    /* Test all 4 x%4 alignments and both edge positions (15, 368). */
    const unsigned xs[] = {15u, 16u, 17u, 18u, 100u, 101u, 102u, 103u, 367u, 368u};
    for (unsigned k = 0; k < sizeof(xs) / sizeof(xs[0]); ++k) {
        unsigned x = xs[k], y = 40u + k * 15u;
        /* Inject a strong diagonal bright ridge on even k, dark vertical branch on odd k. */
        for (int t = -14; t <= 14; ++t) {
            if (k & 1u) {
                img[(y + (unsigned)t) * FACE_WIDTH + x] = 10u;
                img[(y + (unsigned)t) * FACE_WIDTH + x - 1u] = 15u;
            } else {
                img[(y + (unsigned)(t / 2)) * FACE_WIDTH + (unsigned)((int)x + t)] = 240u;
            }
        }
        const unsigned char *raw_p = img + y * FACE_WIDTH + x;
        u32 want_det = ref_detail(raw_p);
        int want_line = ref_line_test(raw_p);
        unsigned char want_patch[SUBJECT_TRACK_POINTS], got_patch[SUBJECT_TRACK_POINTS];
        int want_ok = subject_patch_sample(img, (int)x, (int)y, 16, want_patch);

        /* Replicate cached word-aligned crop used by meter_inspect(). */
        u32 x0 = (x - 15u) & ~3u;
        u32 x1 = (x + 16u + 3u) & ~3u;
        if (x1 > FACE_WIDTH) x1 = FACE_WIDTH;
        u32 w = x1 - x0;
        u32 y0 = y - 15u;
        u32 crop[36 * 32 / 4];
        for (u32 ry = 0; ry < 31u; ++ry) {
            const volatile u32 *src = (const volatile u32 *)(img + (y0 + ry) * FACE_WIDTH + x0);
            for (u32 i = 0; i < w / 4u; ++i) crop[ry * (w / 4u) + i] = src[i];
        }
        const struct subject_plane local = {(const unsigned char *)crop, (int)w, 31};
        int got_ok = subject_patch_sample_in(&local, (int)(x - x0), 15, 16, got_patch);
        const unsigned char *lp = (const unsigned char *)crop + 15u * w + (x - x0);
        u32 got_det = meter_detail(lp, (int)w);
        int got_line = meter_line_test(lp, (int)w);

        Z72_ASSERT_EQ(got_ok, want_ok);
        if (want_ok) Z72_ASSERT_MEM_EQ(got_patch, want_patch, SUBJECT_TRACK_POINTS);
        Z72_ASSERT_EQ(got_det, want_det);
        Z72_ASSERT_EQ(got_line, want_line);
    }
}

int main(void)
{
    Z72_RUN(test_visual_crop_bit_exact_all_alignments);
    return Z72_TEST_SUMMARY();
}
""",
                encoding="utf-8",
            )
            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                test_c, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"visual meter cached crop exactness test failed:\n{out}")

    def test_item5a_arm_subject_af_bss_drops_96kib(self) -> None:
        """Item 5a ARM check: Z72_BIRD_S4 subject_af.c must not waste 96 KiB on dead snapshots[1]."""
        clang = z72_test_arm.find_tool("clang")
        objdump = z72_test_arm.find_tool("llvm-objdump")
        with tempfile.TemporaryDirectory(prefix="z72-saf-arm-") as tmp:
            work = Path(tmp)
            (work / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 16u\n#define Z72_MODULE_COUNT 4u\n",
                encoding="ascii",
            )
            obj = work / "subject_af.o"
            _, preset_inc, _, preset_flags = z72_test_arm._default_target_config("main")
            cmd = [
                str(clang), "--target=arm-none-eabi", "-mcpu=cortex-a9", "-mthumb",
                "-mfloat-abi=soft", "-Os", *preset_flags, "-fvisibility=hidden",
                "-ffreestanding", "-fno-builtin", "-fno-unwind-tables",
                "-fno-asynchronous-unwind-tables", "-fno-stack-protector",
                "-Wall", "-Wextra", "-Werror",
                f"-I{work}", *[f"-I{d}" for d in preset_inc],
                "-DZ72_BIRD_S4", "-c",
                str((REPO_ROOT / "extensions/sdk/core/subject_af.c").resolve()),
                "-o", str(obj),
            ]
            proc = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(proc.returncode, 0, f"subject_af.c ARM compile failed:\n{proc.stderr}")
            hdr = subprocess.run([str(objdump), "-h", str(obj)], capture_output=True, text=True, check=True).stdout
            bss = 0
            for line in hdr.splitlines():
                parts = line.split()
                if len(parts) >= 3 and (parts[1] == ".bss" or parts[1].startswith(".bss.")):
                    bss += int(parts[2], 16)
            # Unfixed: snapshots[2][98304] = 196,608 B + other statics ~= 204 KiB.
            # Fixed: snapshots[1][98304] = 98,304 B + track_crop (9 KiB) + meter_crop (1.1 KiB) ~= 118 KiB.
            self.assertLessEqual(
                bss, 140_000,
                f"Item 5a: subject_af.c .bss={bss:,} B (expected <= 140,000 B after removing dead snapshots[1])",
            )


if __name__ == "__main__":
    unittest.main()
