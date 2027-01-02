# SPDX-License-Identifier: MIT
"""Red -> Green tests for Item 5c: extensions/sdk/core/photo_release.c (trap_timer).

Verifies that trap_timer:
1. Blocks at 0 Hz via task_wake.h (Z72_WAKE_FOREVER) when Trap Focus & maintenance are inactive
   (zero tk_dly_tsk / 0x103dc539u sleeps, zero trap_poll_input posts).
2. Blocks at 0 Hz when Trap Focus is enabled but camera is NOT in photo view (menus/playback/standby).
3. Wakes immediately on enable, focus report, burst request, and half-press hold, and uses
   bounded 10ms wait ONLY while actively armed in photo view or maintaining a burst/hold.
"""

from __future__ import annotations

from pathlib import Path
import re
import sys
import tempfile
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402
import z72_host_harness  # noqa: E402


def _prepare_photo_release_source(dest: Path) -> None:
    def _append_reset(text: str) -> str:
        extra_reset = []
        if re.search(r"\btrap_wake\b", text):
            extra_reset.append("trap_wake.event = 0;")
        if re.search(r"\btrap_sleeping\b", text):
            extra_reset.append("trap_sleeping = 0;")
        return text + "static void harness_reset_trap_extra(void) { " + " ".join(extra_reset) + " }\n"

    z72_host_harness.write_wrapped_source(
        "extensions/sdk/core/photo_release.c",
        dest,
        transforms=[
            ("#define WORD(a) (*(volatile z72_u32 *)(a))", "#define WORD(a) (*harness_word(a))"),
            ("#define BYTE(a) (*(volatile unsigned char *)(a))", "#define BYTE(a) (*harness_byte(a))"),
            ("#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))"),
            (
                "static void trap_timer(void *arg)\n{\n    (void)arg;\n    for (;;) {",
                "static void trap_timer(void *arg)\n{\n    (void)arg;\n    for (; !g_timer_stop;) {",
            ),
            (
                "static void trap_timer(void *arg)\n{\n    (void)arg;\n    z72_u32 was_active=0;\n    for (;;) {",
                "static void trap_timer(void *arg)\n{\n    (void)arg;\n    z72_u32 was_active=0;\n    for (; !g_timer_stop;) {",
            ),
            _append_reset,
        ],
    )


HARNESS_C = r"""
/* SPDX-License-Identifier: MIT */
#include "z72_test.h"
#include "z72.h"
#include "services.h"
#include "features.h"
#include "shutter_input.h"
#include "f2_menu.h"

/* Mock task_wake.h calls via a local override placed in temp include dir. */
static volatile int g_timer_stop = 0;
static int g_max_timer_waits = 4;
static int g_timer_waits = 0;
static int g_poll_posts = 0;
static int g_input_posts = 0;
static int g_shutter_notify_calls = 0;
static z72_u32 g_trap_opts = 0;
static int g_auto_armed = 0;
static z72_u32 g_mf_sess = 0;
static enum mf_range_state g_mf_state = MF_RANGE_UNKNOWN;

/* Mocked camera MMIO state */
static z72_u32 g_mmio_shutter_half = 0;
static z72_u32 g_mmio_shutter_full = 0;
static z72_u32 g_mmio_af_on = 0;
static z72_u32 g_mmio_mode = 0;       /* 0xb25519b8u: 0=photo, 1=movie */
static z72_u32 g_mmio_output = 1;     /* 0xb181d3a4u: 1=LCD */
static z72_u32 g_mmio_inhibit = 0;    /* 0xb23f7e70u */
static z72_u32 g_mmio_half_busy = 0;  /* 0xb18698ecu */
static z72_u32 g_mmio_full_busy = 0;  /* 0xb18698f0u */
static z72_u32 g_mmio_afon_gate = 0;  /* 0xb23f7ee0u */
static z72_u32 g_mmio_release_slot = 0x103ed471u;
static z72_u32 g_mmio_af_slot = 0x1022bb69u;
static z72_u32 g_mmio_dummy_w = 0;

static unsigned char g_mmio_menu = 0;       /* 0xb1824f0cu: 0=off, 1=menu */
static unsigned char g_mmio_scene = 0;      /* 0xb181da91u: 0=photo live */
static unsigned char g_mmio_review = 0;     /* 0xb1828174u: 0=off, 1=playback */
static unsigned char g_mmio_blank = 0;      /* 0xb1821b18u */
static unsigned char g_mmio_shot_phase = 2; /* 0xb23f6a80u: 2=idle */
static unsigned char g_mmio_shot_busy = 0;  /* 0xb23f6a81u */
static unsigned char g_mmio_subs = 1;       /* 0xb18698cdu */
static unsigned char g_mmio_dummy_b = 0;

static volatile z72_u32 *harness_word(z72_u32 a)
{
    switch (a) {
    case 0xb18698e4u: return &g_mmio_shutter_half;
    case 0xb18698e8u: return &g_mmio_shutter_full;
    case 0xb18698f4u: return &g_mmio_af_on;
    case 0xb25519b8u: return &g_mmio_mode;
    case 0xb181d3a4u: return &g_mmio_output;
    case 0xb23f7e70u: return &g_mmio_inhibit;
    case 0xb18698ecu: return &g_mmio_half_busy;
    case 0xb18698f0u: return &g_mmio_full_busy;
    case 0xb23f7ee0u: return &g_mmio_afon_gate;
    case 0xb1869908u: return &g_mmio_release_slot;
    case 0xb1861434u: return &g_mmio_af_slot;
    default: return &g_mmio_dummy_w;
    }
}

static volatile unsigned char *harness_byte(z72_u32 a)
{
    switch (a) {
    case 0xb1824f0cu: return &g_mmio_menu;
    case 0xb181da91u: return &g_mmio_scene;
    case 0xb1828174u: return &g_mmio_review;
    case 0xb1821b18u: return &g_mmio_blank;
    case 0xb23f6a80u: return &g_mmio_shot_phase;
    case 0xb23f6a81u: return &g_mmio_shot_busy;
    case 0xb18698cdu: return &g_mmio_subs;
    default: return &g_mmio_dummy_b;
    }
}

static z72_u32 svc_trap_options(void) { return g_trap_opts; }
static int svc_auto_armed(void) { return g_auto_armed; }
static z72_u32 svc_mf_session(void) { return g_mf_sess; }
static enum mf_range_state svc_mf_range(z72_u32 t) { (void)t; return g_mf_state; }

static struct z72_services g_services_storage = {
    .trap_options = svc_trap_options,
    .auto_armed = svc_auto_armed,
    .mf_session = svc_mf_session,
    .mf_range = svc_mf_range,
};
const struct z72_services *const z72_services = &g_services_storage;

static const struct z72_feature g_empty_feature;
__attribute__((visibility("hidden"))) const struct z72_feature z72_auto_capture = {0};
const struct z72_feature *z72_feature_registry[Z72_FEATURE_COUNT] = { &g_empty_feature };
int z72_photo_capture_owned(const struct z72_feature *except) { (void)except; return 0; }
int z72_shutter_input_ready(void) { return 1; }
int z72_shutter_input_install(void) { return 1; }
void z72_shutter_notify(z72_u32 cb) { (void)cb; g_shutter_notify_calls++; }
int z72_f2_photo_context(void) { return !g_mmio_mode && !(g_mmio_menu >= 1 && g_mmio_menu <= 3); }

static z72_u32 mock_tick(void) { return z72_mock_rtos.now_ms; }
static void mock_noop_void(void) {}
static void mock_release_native(z72_u32 e, const void *a) { (void)e; (void)a; }
static void mock_af_native(z72_u32 e, const unsigned char *r) { (void)e; (void)r; }
static void mock_post_input_arg(void (*fn)(const void *), const void *arg, z72_u32 sz)
{
    (void)sz;
    g_input_posts++;
    if (fn) fn(arg);
}
static void mock_post_poll(void (*fn)(void *), const void *arg, z72_u32 sz)
{
    (void)arg; (void)sz;
    g_poll_posts++;
    if (fn) fn(NULL);
}
static void mock_sleep(z72_u32 ms)
{
    z72_mock_rtos_sleep(ms);
    if (++g_timer_waits >= g_max_timer_waits) g_timer_stop = 1;
}
static unsigned char g_stock_desc[28] = {0};
static const unsigned char *mock_get_desc(z72_u32 id) { (void)id; return g_stock_desc; }
static int mock_create_task(void *task, void (*entry)(void *), void *desc)
{
    (void)entry; (void)desc;
    ((z72_u32 *)task)[0] = 11u;
    z72_mock_rtos_task_spawn();
    return 0;
}
static z72_u32 mock_start_task(void *task) { (void)task; return 0; }

static void mock_event_create(z72_u32 *ev)
{
    int id = z72_mock_event_create(0u);
    *ev = (z72_u32)id;
}
static void mock_event_set(z72_u32 *ev, z72_u32 bits)
{
    z72_mock_event_set((int)*ev, bits);
}
static void mock_event_clear(z72_u32 *ev, z72_u32 bits)
{
    z72_mock_event_clear_bits((int)*ev, bits);
}
static void mock_event_wait_forever(z72_u32 *ev, z72_u32 bits, z72_u32 *out)
{
    z72_mock_event_wait((int)*ev, bits, 1, 0u, out);
    if (++g_timer_waits >= g_max_timer_waits) g_timer_stop = 1;
}
static int mock_event_wait_timed(z72_u32 *ev, z72_u32 bits, z72_u32 *out, z72_u32 ms)
{
    int rc = z72_mock_event_wait((int)*ev, bits, 0, ms, out);
    if (++g_timer_waits >= g_max_timer_waits) g_timer_stop = 1;
    return rc == Z72_MOCK_RTOS_E_OK;
}

static void *harness_call(z72_u32 addr)
{
    switch (addr) {
    case 0x1062e59du: return (void *)mock_tick;
    case 0x1022aa83u:
    case 0x1022a9edu:
    case 0x1022aa5du:
    case 0x1022aa25u:
    case 0x1022d0a7u:
    case 0x1022d08fu: return (void *)mock_noop_void;
    case 0x103ed471u: return (void *)mock_release_native;
    case 0x1022bb69u: return (void *)mock_af_native;
    case 0x10228d3bu: return (void *)mock_post_input_arg;
    case 0x10228d59u: return (void *)mock_post_poll;
    case 0x103dc539u: return (void *)mock_sleep;
    case 0x103d3dffu: return (void *)mock_get_desc;
    case 0x103dc46bu: return (void *)mock_create_task;
    case 0x103606dfu: return (void *)mock_start_task;
    case 0x10361083u: return (void *)mock_event_create;
    case 0x103610cdu: return (void *)mock_event_set;
    case 0x103610d3u: return (void *)mock_event_clear;
    case 0x103610dbu: return (void *)mock_event_wait_forever;
    case 0x10361117u: return (void *)mock_event_wait_timed;
    default: return (void *)mock_noop_void;
    }
}

#include "photo_release_under_test.c"

static void reset_all(void)
{
    z72_mock_rtos_reset();
    g_timer_stop = 0;
    g_max_timer_waits = 4;
    g_timer_waits = 0;
    g_poll_posts = 0;
    g_input_posts = 0;
    g_shutter_notify_calls = 0;
    g_trap_opts = 0;
    g_auto_armed = 0;
    g_mf_sess = 0;
    g_mf_state = MF_RANGE_UNKNOWN;
    g_mmio_shutter_half = g_mmio_shutter_full = g_mmio_af_on = 0;
    g_mmio_mode = 0; g_mmio_output = 1; g_mmio_menu = 0; g_mmio_scene = 0;
    g_mmio_review = 0; g_mmio_blank = 0; g_mmio_shot_phase = 2; g_mmio_shot_busy = 0;
    g_mmio_release_slot = 0x103ed471u;
    g_mmio_af_slot = 0x1022bb69u;
    g_mmio_subs = 1;
    trap_ready = 0;
    trap_maintenance = 0;
    trap_remaining = 0;
    trap_release_pending = 0;
    trap_half_owned = 0;
    trap_half_hold = 0;
    trap_afon_owned = 0;
    trap_auto_batch = 0;
    trap_full_owned = 0;
    harness_reset_trap_extra();
    trap_focus_install();
}

Z72_TEST(test_5c_idle_disabled_zero_hz)
{
    reset_all();
    g_trap_opts = 0;
    g_max_timer_waits = 2;
    trap_timer(NULL);

    /* Must block forever via event flag with ZERO tk_dly_tsk sleeps and ZERO poll posts! */
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
    Z72_ASSERT_GE(z72_mock_rtos.event_wait_forever_calls, 1u);
    Z72_ASSERT_EQ(g_poll_posts, 0);
}

Z72_TEST(test_5c_enabled_in_menu_zero_hz)
{
    reset_all();
    g_trap_opts = TRAP_ENABLED | (TRAP_CONTINUOUS << TRAP_START_SHIFT);
    g_mmio_menu = 1; /* In menu -> NOT in photo view! */
    g_max_timer_waits = 2;
    trap_timer(NULL);

    /* Even with TRAP_ENABLED, in menu/playback with no active maintenance it must block at 0 Hz! */
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
    Z72_ASSERT_GE(z72_mock_rtos.event_wait_forever_calls, 1u);
}

static void wake_on_block_enable(int id, uint32_t bits, int forever, uint32_t ms, uint32_t idx, void *ctx)
{
    (void)id; (void)bits; (void)forever; (void)ms; (void)ctx;
    if (idx == 0u) {
        /* User enables Trap Focus (menu refreshes status -> calls trap_available()). */
        g_trap_opts = TRAP_ENABLED | (TRAP_CONTINUOUS << TRAP_START_SHIFT);
        g_mmio_menu = 0; /* In photo view */
        (void)trap_available();
    }
}

Z72_TEST(test_5c_wakes_on_enable_and_polls_bounded_only_in_photo_view)
{
    reset_all();
    g_trap_opts = 0;
    z72_mock_rtos.on_wait_block = wake_on_block_enable;
    g_max_timer_waits = 3;
    trap_timer(NULL);

    /* Wait #0 blocked forever while disabled; enable woke it; waits #1,#2 were bounded 10ms in photo view! */
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
    Z72_ASSERT_GE(z72_mock_rtos.event_wait_forever_calls, 1u);
    Z72_ASSERT_GE(z72_mock_rtos.event_set_calls, 1u);
    Z72_ASSERT_GE(g_poll_posts, 1);
}

static void wake_on_block_burst_or_hold(int id, uint32_t bits, int forever, uint32_t ms, uint32_t idx, void *ctx)
{
    (void)id; (void)bits; (void)forever; (void)ms;
    int kind = *(int *)ctx;
    if (idx == 0u) {
        if (kind == 0) {
            g_auto_armed = 1;
            trap_hold_half(1, trap_manual_epoch());
        } else if (kind == 1) {
            g_auto_armed = 1;
            trap_request_burst(1, trap_manual_epoch());
        } else {
            g_trap_opts = TRAP_ENABLED | (TRAP_CONTINUOUS << TRAP_START_SHIFT);
            unsigned char report[0xc0];
            memset(report, 0, sizeof(report));
            report[0] = 2; /* AF_RESULT_IN_FOCUS */
            trap_native_focus_result(0x04270011u, report);
        }
    }
}

Z72_TEST(test_5c_wakes_on_hold_burst_and_focus_report)
{
    for (int kind = 0; kind < 3; ++kind) {
        reset_all();
        g_trap_opts = 0;
        z72_mock_rtos.on_wait_block = wake_on_block_burst_or_hold;
        z72_mock_rtos.on_wait_block_ctx = &kind;
        g_max_timer_waits = 3;
        trap_timer(NULL);

        Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
        Z72_ASSERT_GE(z72_mock_rtos.event_wait_forever_calls, 1u);
        Z72_ASSERT_GE(z72_mock_rtos.event_set_calls, 1u);
        Z72_ASSERT_GE(g_poll_posts, 1);
    }
}

static int g_reactivate_in_poll;
static void wake_drop_inactive(int id, uint32_t bits, int forever, uint32_t ms, uint32_t idx, void *ctx)
{
    (void)id; (void)bits; (void)forever; (void)ms; (void)ctx;
    if (idx == 0u) {
        /* Drop out of photo view so next loop iteration hits was_active drain (L480-484). */
        g_trap_opts = 0;
        g_reactivate_in_poll = 1;
    }
}

Z72_TEST(test_5c_sleep_wakeup_helpers_and_active_to_idle_transition)
{
    reset_all();
    g_trap_opts = TRAP_ENABLED | (TRAP_CONTINUOUS << TRAP_START_SHIFT);
    trap_sleeping = 1;
    z72_mock_rtos.event_set_calls = 0u;
    trap_update_live();
    Z72_ASSERT_GE(z72_mock_rtos.event_set_calls, 1u);

    z72_mock_rtos.event_set_calls = 0u;
    trap_sleeping = 1;
    trap_half_hold = 1;
    trap_shutter_event(0u);
    Z72_ASSERT_GE(z72_mock_rtos.event_set_calls, 1u);

    z72_mock_rtos.event_set_calls = 0u;
    trap_sleeping = 1;
    trap_cancel_burst();
    Z72_ASSERT_GE(z72_mock_rtos.event_set_calls, 1u);

    /* Transition active -> inactive (was_active=1 drain path) -> sleep forever. */
    reset_all();
    g_trap_opts = TRAP_ENABLED | (TRAP_CONTINUOUS << TRAP_START_SHIFT);
    z72_mock_rtos.on_wait_block = wake_drop_inactive;
    g_max_timer_waits = 3;
    trap_timer(NULL);
    Z72_ASSERT_GE(g_poll_posts, 2);
}

int main(void)
{
    Z72_RUN(test_5c_idle_disabled_zero_hz);
    Z72_RUN(test_5c_enabled_in_menu_zero_hz);
    Z72_RUN(test_5c_wakes_on_enable_and_polls_bounded_only_in_photo_view);
    Z72_RUN(test_5c_wakes_on_hold_burst_and_focus_report);
    Z72_RUN(test_5c_sleep_wakeup_helpers_and_active_to_idle_transition);
    return Z72_TEST_SUMMARY();
}
"""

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
        ((void (*)(z72_u32 *))harness_call(0x10361083u))(&w->event);
        __atomic_thread_fence(__ATOMIC_RELEASE);
    }
    return (int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)>0;
}
static inline void z72_task_wake_signal(struct z72_task_wake *w)
{
    if (!w || (int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)<=0) return;
    ((void (*)(z72_u32 *,z72_u32))harness_call(0x103610cdu))(&w->event,1u);
}
static inline int z72_task_wake_wait(struct z72_task_wake *w,z72_u32 timeout_ms)
{
    if (!w || (int)__atomic_load_n(&w->event,__ATOMIC_ACQUIRE)<=0) {
        z72_u32 delay=timeout_ms==Z72_WAKE_FOREVER || timeout_ms>50u ? 50u : timeout_ms;
        if (delay) ((void (*)(z72_u32))harness_call(0x103dc539u))(delay);
        return 0;
    }
    z72_u32 bits=0;
    int woke;
    if (timeout_ms==Z72_WAKE_FOREVER) {
        ((void (*)(z72_u32 *,z72_u32,z72_u32 *))harness_call(0x103610dbu))(&w->event,1u,&bits);
        woke=(bits&1u)!=0;
    } else {
        woke=((int (*)(z72_u32 *,z72_u32,z72_u32 *,z72_u32))harness_call(0x10361117u))(
            &w->event,1u,&bits,timeout_ms)!=0 && (bits&1u)!=0;
    }
    if (woke) ((void (*)(z72_u32 *,z72_u32))harness_call(0x103610d3u))(&w->event,1u);
    return woke;
}
#endif
"""


class TestPhotoRelease(unittest.TestCase):
    def test_item5c_photo_release_zero_hz_idle_and_event_wakes(self) -> None:
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-photo-release-test-") as tmp:
            work = Path(tmp)
            (work / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/core/task_wake.h",
                work / "task_wake.h",
                transforms=[
                    (addr, f"harness_call({addr})")
                    for addr in (
                        "0x10361083u", "0x103610cdu", "0x103610dbu",
                        "0x10361117u", "0x103610d3u", "0x103dc539u",
                    )
                ],
            )
            _prepare_photo_release_source(work / "photo_release_under_test.c")
            harness_file = work / "test_photo_release_gen.c"
            harness_file.write_text(HARNESS_C, encoding="utf-8")

            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                harness_file, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"photo_release host C test failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
