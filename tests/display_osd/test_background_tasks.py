# SPDX-License-Identifier: MIT
"""Red -> Green tests for Items 1, 3 (screenshots), 4, and 7:
- Item 1 [P0 Bug]: shoulder_countdown/countdown.c raw C return from T-Kernel task -> z72_native_task_exit()
- Item 7b [P0 Power]: shoulder_countdown 20Hz/50Hz polling -> 0Hz task_wake idle + 1s boundary wait
- Item 7c [P0 Power]: control_panel_battery 4Hz forever even when OFF + 2s BATTERY_INFO in standby
- Item 4 [P1 Bug] + 7a [P0 Power] + Item 3 [P1 Bug]: screenshots input-task offload, 0Hz idle, 0x14426 cache inv
"""

from __future__ import annotations

from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import harness_common as hc  # noqa: E402


class TestShoulderCountdown(unittest.TestCase):
    def test_arm_worker_uses_task_exit_no_return(self) -> None:
        res = hc.compile_arm("extensions/plugins/shoulder_countdown/countdown.c")
        self.assertIn("worker", res.functions)
        insns = res.instructions("worker")
        # A T-Kernel task entry must NEVER return via bx lr or pop {..., pc}.
        returns = [i for i in insns if re.search(r"\bbx\s+lr\b|\bpop(?:\.w)?\s+\{[^}]*\bpc\b", i)]
        self.assertEqual(
            returns, [],
            f"shoulder_countdown worker() has raw C return(s) that crash T-Kernel: {returns}\n"
            f"{res.function_disasm('worker')}",
        )
        # Must call tk_exd_tsk (0x101045f1) on hook-install failure via z72_native_task_exit().
        disasm = res.function_disasm("worker")
        self.assertRegex(
            disasm, r"101045f1|45f1",
            f"worker() must call z72_native_task_exit() (0x101045f1) when hooks fail:\n{disasm}",
        )
        self.assertLessEqual(res.stack_usage["worker"].bytes, 256)

    def test_host_exit_zero_idle_and_active_wakeups(self) -> None:
        def _transform_countdown(src: str) -> str:
            # Allow the worker infinite loop to exit cleanly in host test when g_stop_worker is set.
            src = src.replace("for (;;) {", "for (; !g_stop_worker;) {", 1)
            # Allow testing start_output caller check cleanly on i686 host.
            src = src.replace("(u32)__builtin_return_address(0)", "g_mock_caller")
            # If worker calls z72_native_task_exit(), ensure it doesn't fall into the for loop in host test.
            src = src.replace("if (!install_output_hooks()) z72_native_task_exit();",
                              "if (!install_output_hooks()) { z72_native_task_exit(); return; }")
            return src

        def _transform_task_wake(task_wake_src: str) -> str:
            def _repl(match: re.Match[str]) -> str:
                nl = match.group(0).count("\n")
                repl = "static inline void z72_native_task_exit(void) { ((void (*)(void))harness_call(0x101045f1u))(); g_stop_worker = 1; }"
                return repl + ("\n" * nl)

            return re.sub(
                r"(?s)static inline __attribute__\(\(noreturn\)\) void z72_native_task_exit\(void\)\r?\n\{.*?\r?\n\}",
                _repl,
                task_wake_src,
            )

        harness = r"""
#include "vmem_harness.h"

static volatile int g_stop_worker = 0;
static z72_u32 g_mock_caller = 0;
static z72_u32 g_now_us = 1000000u;
static int g_inline_fail = 0;
static z72_u32 g_remaining_log[64];
static z72_u32 g_remaining_count = 0;
static z72_u32 g_display_mode_calls = 0;
static z72_u32 g_photo_props[0x2000];
static int g_powering_off = 0;

/* Stubs for SDK helpers used by countdown.c */
enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1, Z72_INLINE_MISMATCH = 2 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
enum z72_host { Z72_HOST_UNKNOWN = 0, Z72_HOST_R5 = 1 };
enum z72_host z72_host_detect(void) { return Z72_HOST_R5; }
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return g_inline_fail ? Z72_INLINE_MISMATCH : Z72_INLINE_READY; }
enum z72_inline_result z72_inline_entry_install(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return g_inline_fail ? Z72_INLINE_MISMATCH : Z72_INLINE_READY; }
enum z72_inline_result z72_inline_call_restore(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }
enum z72_inline_result z72_inline_entry_restore(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }
struct z72_diagnostic_log;
void z72_diagnostics_text(struct z72_diagnostic_log *log, const char *k, const char *v) { (void)log; (void)k; (void)v; }
int z72_photo_powering_off(void) { return g_powering_off; }
z72_u32 z72_photo_property(z72_u32 id) { return id < 0x2000u ? g_photo_props[id] : 0; }

/* Firmware mocks */
static void mock_now_us(z72_u32 *stamp) { stamp[0] = g_now_us; stamp[1] = 0; }
static void mock_sleep_ms(z72_u32 ms)
{
    z72_mock_rtos_sleep(ms);
    g_now_us += ms * 1000u;
    if (!z72_mock_rtos.on_sleep && z72_mock_rtos.sleep_calls >= 10u) g_stop_worker = 1;
}
static void mock_task_exit(void) { z72_mock_rtos_task_exit(); }
static void mock_event_create(z72_u32 *ev) { *ev = (z72_u32)z72_mock_event_create(0); }
static void mock_event_set(z72_u32 *ev, z72_u32 bits) { z72_mock_event_set((int)*ev, bits); }
static void mock_event_clear(z72_u32 *ev, z72_u32 bits) { z72_mock_event_clear_bits((int)*ev, bits); }
static void mock_event_wait_forever(z72_u32 *ev, z72_u32 bits, z72_u32 *out)
{
    z72_mock_event_wait((int)*ev, bits, 1, 0, out);
}
static int mock_event_wait_timeout(z72_u32 *ev, z72_u32 bits, z72_u32 *out, z72_u32 ms)
{
    int rc = z72_mock_event_wait((int)*ev, bits, 0, ms, out);
    if (rc == Z72_MOCK_RTOS_E_TMOUT) g_now_us += ms * 1000u;
    return rc == Z72_MOCK_RTOS_E_OK;
}
static void mock_display_mode(z72_u32 mode, z72_u32 val)
{
    (void)mode;
    g_display_mode_calls++;
    VMEM_WORD(0xb25d8ae4u) = val;
}
static void mock_set_remaining(z72_u32 prop, z72_u32 val)
{
    if (prop < 0x2000u) g_photo_props[prop] = val;
    if (g_remaining_count < 64u) g_remaining_log[g_remaining_count++] = val;
}
static void mock_start_output_native(void *ctx, z72_u32 out) { (void)ctx; (void)out; }
static void mock_stop_output_native(void *ctx, z72_u32 out) { (void)ctx; (void)out; }
static void mock_finish_a_native(z72_u32 e, z72_u32 f) { (void)e; (void)f; }
static void mock_finish_b_native(z72_u32 e, z72_u32 f) { (void)e; (void)f; }

static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x103a30f1u: return (void *)mock_now_us;
    case 0x103dc539u: return (void *)mock_sleep_ms;
    case 0x101045f1u: return (void *)mock_task_exit;
    case 0x10361083u: return (void *)mock_event_create;
    case 0x103610cdu: return (void *)mock_event_set;
    case 0x103610d3u: return (void *)mock_event_clear;
    case 0x103610dbu: return (void *)mock_event_wait_forever;
    case 0x10361117u: return (void *)mock_event_wait_timeout;
    case 0x106cf611u: return (void *)mock_display_mode;
    case 0x1034ffadu: return (void *)mock_set_remaining;
    case 0x102962ebu: return (void *)mock_start_output_native;
    case 0x10296325u: return (void *)mock_stop_output_native;
    case 0x102e854bu: return (void *)mock_finish_a_native;
    case 0x102e8209u: return (void *)mock_finish_b_native;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#define Z72_INLINE_CALL_H
#define Z72_HOST_VERSION_H
#define Z72_PHOTO_CAPTURE_STATE_H
#include "countdown_under_test.c"

static void stop_on_forever_wait(int id, uint32_t bits, int forever, uint32_t ms, uint32_t idx, void *ctx)
{
    (void)id; (void)bits; (void)ms; (void)idx; (void)ctx;
    if (forever) g_stop_worker = 1;
}

static void reset_env(void)
{
    vmem_reset();
    z72_mock_rtos_reset();
    g_stop_worker = 0;
    g_inline_fail = 0;
    g_now_us = 1000000u;
    g_remaining_count = 0;
    g_display_mode_calls = 0;
    memset(g_photo_props, 0, sizeof(g_photo_props));
    exposure = 0;
    status = 0;
    wake.event = 0;
}

Z72_TEST(test_hook_fail_calls_native_task_exit)
{
    reset_env();
    g_inline_fail = 1;
    worker(0);
    Z72_ASSERT_EQ(z72_mock_rtos.task_exit_calls, 1u);
}

Z72_TEST(test_idle_zero_hz_blocking_wait)
{
    reset_env();
    z72_mock_rtos.on_wait_block = stop_on_forever_wait;
    worker(0);
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
    Z72_ASSERT_GE(z72_mock_rtos.event_wait_forever_calls, 1u);
}

static int g_clear_early = 0;
static void active_wait_hook(int id, uint32_t bits, int forever, uint32_t ms, uint32_t idx, void *ctx)
{
    (void)id; (void)bits; (void)ms; (void)ctx;
    if (forever) {
        g_stop_worker = 1;
        return;
    }
    if (g_clear_early && idx == 2u) {
        clear_output(OUTPUT_B);
    }
    if (idx > 60u) g_stop_worker = 1;
}

static void active_sleep_hook(uint32_t ms, uint32_t idx, void *ctx)
{
    (void)ms; (void)ctx;
    /* Let old polling run through full 5s exposure (250+ sleeps) to measure wakeups accurately. */
    if (idx >= 300u) g_stop_worker = 1;
}

Z72_TEST(test_active_5s_exposure_wakeups_and_boundaries)
{
    reset_env();
    g_clear_early = 0;
    z72_mock_rtos.on_wait_block = active_wait_hook;
    z72_mock_rtos.on_sleep = active_sleep_hook;

    /* Program 5.000s exposure on COMPARE_B (5,000,000 * 72 = 360,000,000 ticks). */
    u32 ticks = 5000000u * 72u;
    VMEM_HALF(COMPARE_B + 0x1au) = (uint16_t)(ticks & 0xffffu);
    VMEM_WORD(COMPARE_B + 0x20u) = ticks >> 16;
    VMEM_HALF(COMPARE_B + 0x1cu) = 0xffffu;
    VMEM_WORD(COMPARE_B + 0x24u) = 0xffffffu;
    VMEM_HALF(COMPARE_B + 0x28u) = 0;
    VMEM_HALF(COMPARE_B + 0x2au) = 0xffffu;
    g_mock_caller = START_B;
    start_output(0, OUTPUT_B);

    worker(0);

    /* Must emit 5s, 4s, 3s, 2s, 1s, 0s cleanly. */
    Z72_ASSERT_GE(g_remaining_count, 6u);
    Z72_ASSERT_EQ(g_remaining_log[0], 5000000u);
    Z72_ASSERT_EQ(g_remaining_log[1], 4000000u);
    Z72_ASSERT_EQ(g_remaining_log[2], 3000000u);
    Z72_ASSERT_EQ(g_remaining_log[3], 2000000u);
    Z72_ASSERT_EQ(g_remaining_log[4], 1000000u);
    Z72_ASSERT_EQ(g_remaining_log[5], 0u);

    /* Total timed waits/sleeps for a 5s exposure must be <= 35 (vs ~250 at 50 Hz!). */
    u32 total_waits = z72_mock_rtos.sleep_calls + z72_mock_rtos.event_wait_calls;
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
    Z72_ASSERT_LE(total_waits, 35u);
    Z72_ASSERT_GE(z72_mock_rtos.event_wait_forever_calls, 1u);
}

Z72_TEST(test_clear_output_wakes_worker_immediately)
{
    reset_env();
    g_clear_early = 1;
    z72_mock_rtos.on_wait_block = active_wait_hook;

    u32 ticks = 10000000u * 72u;
    VMEM_HALF(COMPARE_B + 0x1au) = (uint16_t)(ticks & 0xffffu);
    VMEM_WORD(COMPARE_B + 0x20u) = ticks >> 16;
    VMEM_HALF(COMPARE_B + 0x1cu) = 0xffffu;
    VMEM_WORD(COMPARE_B + 0x24u) = 0xffffffu;
    VMEM_HALF(COMPARE_B + 0x28u) = 0;
    VMEM_HALF(COMPARE_B + 0x2au) = 0xffffu;
    g_mock_caller = START_B;
    start_output(0, OUTPUT_B);

    worker(0);
    /* Early clear_output should have woken worker and cleared countdown to 0 well before 10s. */
    Z72_ASSERT_LT(g_now_us, 3000000u);
    Z72_ASSERT_GE(g_remaining_count, 2u);
    Z72_ASSERT_EQ(g_remaining_log[g_remaining_count - 1u], 0u);
    Z72_ASSERT_GE(z72_mock_rtos.event_set_calls, 1u);
}

int main(void)
{
    Z72_RUN(test_hook_fail_calls_native_task_exit);
    Z72_RUN(test_idle_zero_hz_blocking_wait);
    Z72_RUN(test_active_5s_exposure_wakeups_and_boundaries);
    Z72_RUN(test_clear_output_wakes_worker_immediately);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            wrapped_files={
                "countdown_under_test.c": ("extensions/plugins/shoulder_countdown/countdown.c", (_transform_countdown,)),
                "task_wake.h": ("extensions/sdk/core/task_wake.h", (_transform_task_wake,)),
            },
        )
        self.assertTrue(ok, f"shoulder_countdown host test failed:\n{out}")


class TestControlPanelBattery(unittest.TestCase):
    def test_arm_compile(self) -> None:
        res = hc.compile_arm(
            "extensions/plugins/control_panel_battery/panel.c",
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/control_panel_battery",),
        )
        self.assertIn("worker", res.stack_usage)
        self.assertLessEqual(res.stack_usage["worker"].bytes, 256)

    def test_host_lazy_start_zero_idle_and_standby_skip(self) -> None:
        def _transform_panel(panel_src: str) -> str:
            return panel_src.replace("for (;;) {", "for (; !g_stop_worker;) {", 1)

        harness = r"""
#include "vmem_harness.h"

static volatile int g_stop_worker = 0;
static uint64_t g_now_us = 1000000ull;
static uint32_t g_battery_info_calls = 0;
static uint32_t g_saved_value = 0;
static int g_ext_select_value = 0;
static void (*g_spawned_entry)(void *) = 0;
static uint32_t g_template_words[7] = {0, 0, 4096, 0, 0, 0, 0};

enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1, Z72_INLINE_MISMATCH = 2 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
enum z72_host { Z72_HOST_UNKNOWN = 0, Z72_HOST_R5 = 1 };
enum z72_host z72_host_detect(void) { return Z72_HOST_R5; }
enum z72_inline_result z72_inline_call_install(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }
enum z72_inline_result z72_inline_call_restore(const struct z72_inline_site *s, z72_u32 d) { (void)s; (void)d; return Z72_INLINE_READY; }
struct z72_diagnostic_log;
void z72_diagnostics_text(struct z72_diagnostic_log *log, const char *k, const char *v) { (void)log; (void)k; (void)v; }
void z72_diagnostics_u32(struct z72_diagnostic_log *log, const char *k, z72_u32 v) { (void)log; (void)k; (void)v; }
int z72_photo_powering_off(void) { return 0; }
int z72_photo_capture_idle(void) { return 1; }

struct extension_settings_file { const char *name; z72_u32 magic; int (*valid)(z72_u32); };
#define Z72_EXTENSION_SETTINGS(n, m, v) { (n), (m), (v) }
int extension_settings_select(const struct extension_settings_file *f) { (void)f; return g_ext_select_value; }
int extension_settings_save(const struct extension_settings_file *f, z72_u32 v) { (void)f; g_saved_value = v; return 1; }

static void mock_us_clock(unsigned long long *stamp) { *stamp = g_now_us; }
static void mock_sleep_ms(z72_u32 ms)
{
    z72_mock_rtos_sleep(ms);
    g_now_us += (uint64_t)ms * 1000ull;
    if (z72_mock_rtos.sleep_calls >= 5u) g_stop_worker = 1;
}
static void mock_battery_info(z72_u32 *info)
{
    g_battery_info_calls++;
    memset(info, 0, 20u * sizeof(z72_u32));
    ((unsigned char *)info)[0x08 + 2] = 1;
    info[(0x08 + 16) / 4] = 85u;
}
static void mock_event_create(z72_u32 *ev) { *ev = (z72_u32)z72_mock_event_create(0); }
static void mock_event_set(z72_u32 *ev, z72_u32 bits) { z72_mock_event_set((int)*ev, bits); }
static void mock_event_clear(z72_u32 *ev, z72_u32 bits) { z72_mock_event_clear_bits((int)*ev, bits); }
static void mock_event_wait_forever(z72_u32 *ev, z72_u32 bits, z72_u32 *out)
{
    z72_mock_event_wait((int)*ev, bits, 1, 0, out);
}
static int mock_event_wait_timeout(z72_u32 *ev, z72_u32 bits, z72_u32 *out, z72_u32 ms)
{
    int rc = z72_mock_event_wait((int)*ev, bits, 0, ms, out);
    if (rc == Z72_MOCK_RTOS_E_TMOUT) g_now_us += (uint64_t)ms * 1000ull;
    return rc == Z72_MOCK_RTOS_E_OK;
}
static const unsigned char *mock_task_template(z72_u32 id)
{
    (void)id;
    return (const unsigned char *)(uintptr_t)0xb1801000u;
}
static int mock_task_create(void *ctrl, void (*fn)(void *), void *desc)
{
    (void)desc;
    ((z72_u32 *)ctrl)[0] = 1u;
    g_spawned_entry = fn;
    return 0;
}
static z72_u32 mock_task_start(void *ctrl)
{
    (void)ctrl;
    z72_mock_rtos_task_spawn();
    return 0;
}
static void mock_ex_event_set(z72_u32 a, z72_u32 b) { (void)a; (void)b; }
static z72_u32 mock_ex_queue(z72_u32 a, void *b, z72_u32 c, z72_u32 d) { (void)a; (void)b; (void)c; (void)d; return 1; }
static z72_u32 mock_ex_busy(z72_u32 r) { (void)r; return 0; }
static z72_u32 mock_send_pass(z72_u32 a, z72_u32 b, z72_u32 c, z72_u32 d) { (void)a; (void)b; (void)c; (void)d; return 0; }
static z72_u32 mock_model_service(void) { return 0; }

static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x103a30f1u: return (void *)mock_us_clock;
    case 0x103dc539u: return (void *)mock_sleep_ms;
    case 0x103f9a2bu: return (void *)mock_battery_info;
    case 0x10361083u: return (void *)mock_event_create;
    case 0x103610cdu: return (void *)mock_event_set;
    case 0x103610d3u: return (void *)mock_event_clear;
    case 0x103610dbu: return (void *)mock_event_wait_forever;
    case 0x10361117u: return (void *)mock_event_wait_timeout;
    case 0x103d3dffu: return (void *)mock_task_template;
    case 0x103dc46bu: return (void *)mock_task_create;
    case 0x103606dfu: return (void *)mock_task_start;
    case 0x1061d3b7u: return (void *)mock_ex_event_set;
    case 0x10205699u: return (void *)mock_ex_queue;
    case 0x10205633u: return (void *)mock_ex_busy;
    case 0x1061d463u: return (void *)mock_send_pass;
    case 0x1052e48du: return (void *)mock_model_service;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#define Z72_INLINE_CALL_H
#define Z72_HOST_VERSION_H
#define Z72_PHOTO_CAPTURE_STATE_H
#define Z72_EXTENSION_SETTINGS_H
#include "diagnostics.h"

#include "menu_under_test.c"
#include "panel_under_test.c"

static void stop_on_forever(int id, uint32_t bits, int forever, uint32_t ms, uint32_t idx, void *ctx)
{
    (void)id; (void)bits; (void)ms; (void)idx; (void)ctx;
    if (forever) g_stop_worker = 1;
}

Z72_TEST(test_disabled_at_boot_no_task_spawn)
{
    vmem_reset();
    z72_mock_rtos_reset();
    vmem_map_region(0xb1801000u, sizeof(g_template_words), g_template_words);
    g_ext_select_value = 0; /* OFF */
    g_spawned_entry = 0;
    panel_load_settings();
    start();
    /* When OFF at boot, must NOT spawn a 4 Hz polling worker task! */
    Z72_ASSERT_EQ(z72_mock_rtos.task_spawn_calls, 0u);
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
}

Z72_TEST(test_enable_then_disable_sleeps_forever_zero_hz)
{
    /* Enable feature -> spawns task lazily. */
    Z72_ASSERT_EQ(panel_set_enabled(1), 1);
    Z72_ASSERT_EQ(z72_mock_rtos.task_spawn_calls, 1u);
    Z72_ASSERT_PTR_NE(g_spawned_entry, 0);

    /* Run one active service pass with LCD on -> reads battery & installs hooks. */
    VMEM_WORD(0xb181d3a4u) = 1u; /* LCD active */
    VMEM_BYTE(0xb23f6a80u) = 2u; /* Live view active */
    service();
    Z72_ASSERT_EQ(hooks_active, 1u);
    Z72_ASSERT_EQ(resend_available, 1u);
    Z72_ASSERT_EQ(g_battery_info_calls, 1u);

    /* Disable feature -> worker restores hooks and blocks in Z72_WAKE_FOREVER (0 Hz). */
    Z72_ASSERT_EQ(panel_set_enabled(0), 1);
    shown = 0;
    g_stop_worker = 0;
    z72_mock_rtos.sleep_calls = 0;
    z72_mock_rtos.event_wait_forever_calls = 0;
    z72_mock_rtos.on_wait_block = stop_on_forever;
    g_spawned_entry(0);

    Z72_ASSERT_EQ(hooks_active, 0u);
    Z72_ASSERT_EQ(resend_available, 0u);
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
    Z72_ASSERT_GE(z72_mock_rtos.event_wait_forever_calls, 1u);
}

Z72_TEST(test_standby_skips_battery_info_reads)
{
    /* Re-enable, put camera in display standby: ACTIVE_OUTPUT_BITS == 0 and CAPTURE_PHASE == PHASE_STOPPED (4). */
    Z72_ASSERT_EQ(panel_set_enabled(1), 1);
    VMEM_WORD(0xb181d3a4u) = 0u; /* All displays off (standby) */
    VMEM_BYTE(0xb23f6a80u) = 4u; /* PHASE_STOPPED */
    g_battery_info_calls = 0;

    /* Simulate 10 seconds passing in standby. */
    for (int i = 0; i < 40; ++i) {
        g_now_us += 250000ull;
        service();
    }
    Z72_ASSERT_EQ(g_battery_info_calls, 0u);

    /* Wake display -> immediately resumes reading battery. */
    VMEM_WORD(0xb181d3a4u) = 1u;
    VMEM_BYTE(0xb23f6a80u) = 2u;
    g_now_us += 250000ull;
    service();
    Z72_ASSERT_EQ(g_battery_info_calls, 1u);
}

int main(void)
{
    Z72_RUN(test_disabled_at_boot_no_task_spawn);
    Z72_RUN(test_enable_then_disable_sleeps_forever_zero_hz);
    Z72_RUN(test_standby_skips_battery_info_reads);
    return z72_test_summary();
}
"""
        def _transform_native_task(nt_src: str) -> str:
            return nt_src.replace(
                "descriptor[i]=original[i];",
                "descriptor[i]=((const unsigned char *)vmem_ptr((uint32_t)(uintptr_t)original))[i];",
            )

        ok, out = hc.run_host_harness(
            harness,
            wrapped_files={
                "panel_under_test.c": ("extensions/plugins/control_panel_battery/panel.c", (_transform_panel,)),
                "menu_under_test.c": "extensions/plugins/control_panel_battery/menu.c",
                "native_task.h": ("extensions/sdk/core/native_task.h", (_transform_native_task,)),
            },
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/control_panel_battery",),
        )
        self.assertTrue(ok, f"control_panel_battery host test failed:\n{out}")


class TestScreenshots(unittest.TestCase):
    def test_arm_compile(self) -> None:
        for rel in ("extensions/plugins/screenshots/capture.c", "extensions/plugins/screenshots/viewport.c"):
            res = hc.compile_arm(
                rel,
                extra_includes=(hc.REPO_ROOT / "extensions/plugins/screenshots",),
            )
            self.assertGreater(len(res.stack_usage), 0)

    def test_host_input_offload_zero_idle_and_cached_dma_inv(self) -> None:
        def _transform_capture(cap_src: str) -> str:
            cap_src = cap_src.replace("for (;;) {", "for (; !g_stop_worker;) {", 1)
            cap_src = cap_src.replace(
                "descriptor[i]=original[i];",
                "descriptor[i]=((const u32 *)vmem_ptr((uint32_t)(uintptr_t)original))[i];",
            )
            cap_src = cap_src.replace("(const void *)before.y", "(const void *)(uintptr_t)before.y")
            cap_src = cap_src.replace("(const void *)before.uv", "(const void *)(uintptr_t)before.uv")
            return cap_src

        def _transform_viewport(vp_src: str) -> str:
            # Redirect viewport's frame/alias pointer derefs in screenshots_frame_info / copy_layer.
            vp_src = vp_src.replace("const void *)(layer->color", "const void *)vmem_ptr(layer->color")
            vp_src = vp_src.replace("const void *)(layer->alpha_or_chroma", "const void *)vmem_ptr(layer->alpha_or_chroma")
            return vp_src

        harness = r"""
#include "vmem_harness.h"

static volatile int g_stop_worker = 0;
static z72_u32 g_now_ms = 1000u;
static z72_u32 g_raw_input_install_calls = 0;
static z72_u32 g_live_frame_install_calls = 0;
static z72_u32 g_buffer_acquire_calls = 0;
static z72_u32 g_snapshot_calls = 0;
static z72_u32 g_in_input_task = 0;
static z72_u32 g_snapshot_in_input_task = 0;
static z72_u32 g_alloc_in_input_task = 0;
static z72_u32 g_patch_in_input_task = 0;
static z72_u32 g_compose_calls = 0;
static z72_u32 g_save_jpeg_calls = 0;
static unsigned char g_pool[4][256 * 1024];
static uint32_t g_pool_idx = 0;
static uint32_t g_template_words[7] = {0, 0, 4096, 0, 0, 0, 0};

/* Mock buffers for Y/UV planes at virtual address 0x48000000 (section 0x480). */
static unsigned char g_dma_frame[65536];

enum z72_inline_result { Z72_INLINE_BUSY = 0, Z72_INLINE_READY = 1, Z72_INLINE_MISMATCH = 2 };
struct z72_inline_site { z72_u32 site, original, continuation, island; };
struct z72_diagnostic_log;
void z72_diagnostics_u32(struct z72_diagnostic_log *l, const char *k, z72_u32 v) { (void)l; (void)k; (void)v; }

enum { Z72_LOCAL_ONLY = 0, Z72_ALLOW_NATIVE = 1, Z72_NATIVE_ONLY = 2 };
enum z72_buffer_source { Z72_BUFFER_NONE = 0, Z72_BUFFER_LOCAL = 1 };
struct z72_buffer { unsigned char *data; void *owner; enum z72_buffer_source source; };

int z72_buffer_acquire(struct z72_buffer *b, z72_u32 size, z72_u32 flags)
{
    (void)size; (void)flags;
    g_buffer_acquire_calls++;
    if (g_in_input_task) g_alloc_in_input_task++;
    b->data = g_pool[g_pool_idx++ & 3u];
    b->owner = b->data;
    b->source = Z72_BUFFER_LOCAL;
    return 1;
}
void z72_buffer_release(struct z72_buffer *b) { memset(b, 0, sizeof(*b)); }

enum z72_inline_result z72_raw_input_install(void)
{
    g_raw_input_install_calls++;
    if (g_in_input_task) g_patch_in_input_task++;
    return Z72_INLINE_READY;
}
enum z72_inline_result z72_live_frame_install(void)
{
    g_live_frame_install_calls++;
    if (g_in_input_task) g_patch_in_input_task++;
    return Z72_INLINE_READY;
}
int z72_f2_pressed(z72_u32 packet, z72_u32 button) { return packet != 0 && button == 0; }
int z72_f2_photo_context(void) { return 1; }
int z72_photo_powering_off(void) { return 0; }
int z72_photo_capture_owned(z72_u32 a) { (void)a; return 0; }
z72_u32 screenshots_buttons(void) { return 1u; }
z72_u32 screenshots_formats(void) { return 1u; /* JPEG */ }
int screenshots_button_active(z72_u32 b) { return b == 0; }
void screenshots_storage_collect(struct z72_diagnostic_log *l) { (void)l; }
void screenshots_jpeg_collect(struct z72_diagnostic_log *l) { (void)l; }
int screenshots_save(unsigned char *d, z72_u32 w, z72_u32 h, int g) { (void)d; (void)w; (void)h; (void)g; return 1; }
int screenshots_save_jpeg(unsigned char *d, z72_u32 w, z72_u32 h, int g) { (void)d; (void)w; (void)h; (void)g; g_save_jpeg_calls++; return 1; }
struct zoom_plan { int scale, x, y; };
enum { ZOOM_UNIT = 100 };
const struct zoom_plan *z72_zoom_boxes(z72_u32 out) { (void)out; return 0; }

/* Firmware mocks */
static z72_u32 mock_now_ms(void) { return g_now_ms; }
static void mock_sleep_ms(z72_u32 ms)
{
    z72_mock_rtos_sleep(ms);
    g_now_ms += ms;
    if (z72_mock_rtos.sleep_calls >= 5u) g_stop_worker = 1;
}
static void mock_event_create(z72_u32 *ev) { *ev = (z72_u32)z72_mock_event_create(0); }
static void mock_event_set(z72_u32 *ev, z72_u32 bits) { z72_mock_event_set((int)*ev, bits); }
static void mock_event_clear(z72_u32 *ev, z72_u32 bits) { z72_mock_event_clear_bits((int)*ev, bits); }
static void mock_event_wait_forever(z72_u32 *ev, z72_u32 bits, z72_u32 *out)
{
    z72_mock_event_wait((int)*ev, bits, 1, 0, out);
}
static int mock_event_wait_timeout(z72_u32 *ev, z72_u32 bits, z72_u32 *out, z72_u32 ms)
{
    int rc = z72_mock_event_wait((int)*ev, bits, 0, ms, out);
    if (rc == Z72_MOCK_RTOS_E_TMOUT) g_now_ms += ms;
    return rc == Z72_MOCK_RTOS_E_OK;
}
static void mock_dcache_invalidate(const void *p, z72_u32 bytes)
{
    uintptr_t a = (uintptr_t)p;
    for (z72_u32 off = 0; off < bytes; off += 32u) {
        z72_mock_cache_record(Z72_CACHE_OP_INVALIDATE, a + off);
    }
}
static void mock_memcpy(void *dst, const void *src, z72_u32 bytes)
{
    memcpy(dst, vmem_ptr((uint32_t)(uintptr_t)src), bytes);
}
static z72_u32 mock_screen_out(void) { return 1u; /* LCD */ }
static const z72_u32 *mock_task_template(z72_u32 id) { (void)id; return (const z72_u32 *)(uintptr_t)0xb1802000u; }
static int mock_task_create(void *t, void (*fn)(void *), void *d) { (void)fn; (void)d; ((z72_u32 *)t)[0] = 1u; return 0; }
static int mock_task_start(void *t) { (void)t; z72_mock_rtos_task_spawn(); return 0; }

static void *harness_call(uint32_t addr)
{
    switch (addr) {
    case 0x1062e59du: return (void *)mock_now_ms;
    case 0x103dc539u: return (void *)mock_sleep_ms;
    case 0x10361083u: return (void *)mock_event_create;
    case 0x103610cdu: return (void *)mock_event_set;
    case 0x103610d3u: return (void *)mock_event_clear;
    case 0x103610dbu: return (void *)mock_event_wait_forever;
    case 0x10361117u: return (void *)mock_event_wait_timeout;
    case 0x1034fa29u: return (void *)mock_dcache_invalidate;
    case 0x10360facu: return (void *)mock_memcpy;
    case 0x10631947u: return (void *)mock_screen_out;
    case 0x103d3dffu: return (void *)mock_task_template;
    case 0x103dc46bu: return (void *)mock_task_create;
    case 0x103606dfu: return (void *)mock_task_start;
    default:
        fprintf(stderr, "Unexpected firmware call 0x%08x\n", addr);
        abort();
    }
}

#define Z72_WORK_BUFFER_H
#define Z72_SLAVE_PEER_H
static inline void z72_slave_peer_clean(const void *p, z72_u32 b) { (void)p; (void)b; }
#define Z72_DIAGNOSTICS_H
#define Z72_F2_MENU_H
enum { Z72_F2_UP_BUTTON = 16 };
#define Z72_FEATURES_H
#define Z72_LIVE_FRAME_H
#define Z72_MOVIE_RAW_SOURCE_H
enum { RAW_SHOOTING_MODE = 0xb25519b8u, RAW_MOVIE_PHASE = 0xb1868b03u, RAW_ENCODER_PHASE = 0xb1868b04u, PENDING_STOP = 0xb1868b08u };
#define Z72_PHOTO_CAPTURE_STATE_H
#define Z72_RAW_INPUT_H
#define Z72_ZOOM_PLAN_H

#include "screenshots.h"

void screenshots_notice(enum shot_result r) { (void)r; }

/* Intercept screenshots_snapshot & screenshots_compose so we can observe which task calls them. */
int screenshots_snapshot(z72_u32 output, enum shot_screen screen, struct shot_display *display, const struct shot_buffers *bufs)
{
    (void)output; (void)screen; (void)bufs;
    g_snapshot_calls++;
    if (g_in_input_task) g_snapshot_in_input_task++;
    memset(&display->viewport, 0, sizeof(display->viewport));
    display->viewport.width = 1024;
    display->viewport.height = 682;
    return 1;
}
int screenshots_compose(const struct shot_buffers *bufs, const struct shot_display *d, const struct shot_frame *f)
{
    (void)bufs; (void)d; (void)f;
    g_compose_calls++;
    return 1;
}

#include "capture_under_test.c"

/* Pull screenshots_frame_info (and view_span) from real viewport.c without duplicating screenshots_snapshot/compose. */
#define screenshots_snapshot real_screenshots_snapshot_unused
#define screenshots_compose real_screenshots_compose_unused
#include "viewport_under_test.c"
#undef screenshots_snapshot
#undef screenshots_compose

static void stop_on_forever(int id, uint32_t bits, int forever, uint32_t ms, uint32_t idx, void *ctx)
{
    (void)id; (void)bits; (void)ms; (void)idx; (void)ctx;
    if (forever) g_stop_worker = 1;
}

static void setup_live_state(void)
{
    vmem_reset();
    z72_mock_rtos_reset();
    z72_mock_cache_reset();
    vmem_map_region(0xb1802000u, sizeof(g_template_words), g_template_words);
    vmem_map_region(0x48000000u, sizeof(g_dma_frame), g_dma_frame);
    VMEM_WORD(RAW_SHOOTING_MODE) = 0u;
    VMEM_BYTE(0xb23f6a80u) = 2u; /* Photo live view */
    VMEM_WORD(Z72_ACTIVE_OUTPUT_BITS) = 1u; /* LCD */
    VMEM_BYTE(0xb1824f0cu) = 0u;
    VMEM_BYTE(0xb1828174u) = 0u;
    g_stop_worker = 0;
    g_raw_input_install_calls = 0;
    g_live_frame_install_calls = 0;
    g_buffer_acquire_calls = 0;
    g_snapshot_calls = 0;
    g_snapshot_in_input_task = 0;
    g_alloc_in_input_task = 0;
    g_patch_in_input_task = 0;
    g_compose_calls = 0;
    g_save_jpeg_calls = 0;
    job = SHOT_IDLE;
    frame_state = FRAME_NONE;
    worker_state = WORKER_NOT_STARTED;
    worker_retry_at = 0;
    frame_hook = 0;
    wake.event = 0;
}

Z72_TEST(test_input_task_never_patches_allocs_or_copies_vram)
{
    setup_live_state();

    /* Case 1: worker not started yet when button pressed -> Input task must NOT run inline patching! */
    g_in_input_task = 1;
    screenshots_input(0x1234u);
    g_in_input_task = 0;
    Z72_ASSERT_EQ(g_patch_in_input_task, 0u);
    Z72_ASSERT_EQ(g_alloc_in_input_task, 0u);
    Z72_ASSERT_EQ(g_snapshot_in_input_task, 0u);

    /* Start worker properly on GUI/install path. */
    screenshots_update();
    Z72_ASSERT_EQ(worker_state, WORKER_READY);

    /* Case 2: worker ready, button pressed in Input task -> Input task must NOT alloc or copy VRAM! */
    g_in_input_task = 1;
    screenshots_input(0x1234u);
    g_in_input_task = 0;
    Z72_ASSERT_EQ(g_patch_in_input_task, 0u);
    Z72_ASSERT_EQ(g_alloc_in_input_task, 0u);
    Z72_ASSERT_EQ(g_snapshot_in_input_task, 0u);
    /* Must have queued the request for the worker and signaled wake. */
    Z72_ASSERT_NE(job, SHOT_IDLE);
    Z72_ASSERT_GE(z72_mock_rtos.event_set_calls, 1u);

    /* Worker executes the allocation and snapshot copy on its own task! */
    step();
    Z72_ASSERT_EQ(g_buffer_acquire_calls, 4u);
    Z72_ASSERT_EQ(g_snapshot_calls, 1u);
}

Z72_TEST(test_worker_zero_hz_idle_wait)
{
    setup_live_state();
    screenshots_update();
    z72_mock_rtos.on_wait_block = stop_on_forever;
    worker(0);
    Z72_ASSERT_EQ(z72_mock_rtos.sleep_calls, 0u);
    Z72_ASSERT_GE(z72_mock_rtos.event_wait_forever_calls, 1u);
}

static void setup_dma_frame_descriptor(u32 frame_addr, u32 section_attr)
{
    /* LCD root = 0xb1d697dc, slot 0 = root + 0xf8 = 0xb1d698d4. */
    VMEM_WORD(frame_addr + 0x00u) = 1u; /* type = 1 */
    VMEM_HALF(frame_addr + 0x04u) = 2u; /* format = 2 (NV12) */
    VMEM_HALF(frame_addr + 0x06u) = 128u; /* pitch */
    VMEM_HALF(frame_addr + 0x0cu) = 64u;  /* rows */
    VMEM_HALF(frame_addr + 0x0eu) = 128u; /* width */
    VMEM_HALF(frame_addr + 0x10u) = 64u;  /* height */
    VMEM_HALF(frame_addr + 0x12u) = 0u;   /* left */
    VMEM_HALF(frame_addr + 0x14u) = 0u;   /* top */
    VMEM_WORD(frame_addr + 0x18u) = 0x48000000u; /* Y plane (8192 B) */
    VMEM_WORD(frame_addr + 0x1cu) = 0x48002000u; /* UV plane (4096 B) */
    VMEM_HALF(frame_addr + 0x70u) = 0u;
    VMEM_HALF(frame_addr + 0x72u) = 0u;
    VMEM_HALF(frame_addr + 0x74u) = 720u;
    VMEM_HALF(frame_addr + 0x76u) = 480u;
    /* Page table entry for section 0x480 (0x48000000). */
    VMEM_WORD(0xb2b74000u + 4u * 0x480u) = (0x480u << 20) | section_attr;
}

Z72_TEST(test_cached_0x14426_dma_frame_invalidates_dcache)
{
    setup_live_state();
    screenshots_update();
    screenshots_input(0x1234u);
    step(); /* moves job to SHOT_QUEUED and frame_state to FRAME_WAIT */
    Z72_ASSERT_EQ(job, SHOT_QUEUED);
    Z72_ASSERT_EQ(frame_state, FRAME_WAIT);

    u32 frame_addr = 0xb1d697dcu + 0xf8u;
    setup_dma_frame_descriptor(frame_addr, 0x14426u); /* WB-WA CACHED! */
    z72_mock_cache_reset();

    screenshots_frame(0u, frame_addr);
    Z72_ASSERT_EQ(frame_state, FRAME_READY);
    /* Every byte of Y (0x48000000..+8192) and UV (0x48002000..+4096) MUST be invalidated! */
    Z72_ASSERT_CACHE_COVERED(Z72_CACHE_MASK_INVALIDATE, 0x48000000u, 8192u, 32u);
    Z72_ASSERT_CACHE_COVERED(Z72_CACHE_MASK_INVALIDATE, 0x48002000u, 4096u, 32u);
}

Z72_TEST(test_uncached_0x14422_dma_frame_skips_invalidation)
{
    setup_live_state();
    screenshots_update();
    screenshots_input(0x1234u);
    step();
    u32 frame_addr = 0xb1d697dcu + 0xf8u;
    setup_dma_frame_descriptor(frame_addr, 0x14422u); /* UNCACHED */
    z72_mock_cache_reset();

    screenshots_frame(0u, frame_addr);
    Z72_ASSERT_EQ(frame_state, FRAME_READY);
    Z72_ASSERT_EQ(z72_mock_cache_count(Z72_CACHE_MASK_INVALIDATE), 0u);
}

int main(void)
{
    Z72_RUN(test_input_task_never_patches_allocs_or_copies_vram);
    Z72_RUN(test_worker_zero_hz_idle_wait);
    Z72_RUN(test_cached_0x14426_dma_frame_invalidates_dcache);
    Z72_RUN(test_uncached_0x14422_dma_frame_skips_invalidation);
    return z72_test_summary();
}
"""
        ok, out = hc.run_host_harness(
            harness,
            wrapped_files={
                "capture_under_test.c": ("extensions/plugins/screenshots/capture.c", (_transform_capture,)),
                "viewport_under_test.c": ("extensions/plugins/screenshots/viewport.c", (_transform_viewport,)),
            },
            extra_includes=(hc.REPO_ROOT / "extensions/plugins/screenshots",),
        )
        self.assertTrue(ok, f"screenshots host test failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
