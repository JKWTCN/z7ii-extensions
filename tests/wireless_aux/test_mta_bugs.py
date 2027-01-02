# SPDX-License-Identifier: MIT
"""Executable host-C and ARM verification tests for android_mta & wireless-aux bug items 1-5.

Covers:
  1. [P0] android_mta/entropy.h: BLE stack mutex around LE_Rand & callback, in_flight
     tracking preventing double-enqueue on timeout/cancel and permanent lockout on late reply.
  2. [P1] android_mta/send_main.c & send_aux.c: early cancel waits for scan_reply,
     SEND_STOP handled in mta_sender_scan_start without falling through to stock scan,
     aligned stopping timeout avoiding restore_failed=1 brick, unconditional data->tls wipe,
     persistent ARM926 worker preventing static stack[16384] reuse.
  3. [P1] android_mta/send_gatt_read.c & send_gatt.c: keep read_complete discarding late
     ATT Read/Read Blob events after cancel/timeout until mta_send_gatt_close() confirms
     GATT closed, while still forwarding non-read events.
  4. [P1] android_mta/send_tls.c: check drain_download() return before awaiting record /
     mutating engine->obuf in main_gcm_encrypt, and restore engine->obuf on download_write error.
  5. [P2] TCP_DESCRIPTOR_TABLE fd <= 31 in browser_gallery/auxiliary.c & android_mta/send_job.c;
     WebSocket control frame length <= 125 (not CONTROL_BYTES - used) and numeric/boolean/null
     extra JSON fields in android_mta/send_wire.c.
"""

from __future__ import annotations

from pathlib import Path
import re
import sys
import tarfile
import tempfile
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402
import z72_host_harness  # noqa: E402
import z72_test_arm  # noqa: E402

MTA_DIR = REPO_ROOT / "extensions" / "plugins" / "android_mta"
GALLERY_DIR = REPO_ROOT / "extensions" / "plugins" / "browser_gallery"
NET_DIR = REPO_ROOT / "extensions" / "sdk" / "network"


def _extract_bearssl(dest: Path) -> Path:
    with tarfile.open(MTA_DIR / "third_party" / "bearssl-0.6-source.tar.gz") as archive:
        archive.extractall(dest, filter="data")
    return dest / "bearssl-0.6"


def _run_c_harness(
    work: Path,
    name: str,
    c_code: str,
    *,
    includes: list[Path] | None = None,
    defines: list[str] | None = None,
    extra_srcs: list[Path] | None = None,
    flags: list[str] | None = None,
) -> tuple[bool, str]:
    toolchain = run_tests.detect_host_toolchain(default_arch="i686")
    src = work / f"test_{name}.c"
    header_lines: list[str] = []
    if includes:
        for inc in includes:
            header_lines.append(f"/* z72-test: include={inc.as_posix()} */")
    if defines:
        for d in defines:
            header_lines.append(f"/* z72-test: define={d} */")
    if extra_srcs:
        for s in extra_srcs:
            header_lines.append(f"/* z72-test: extra-src={s.as_posix()} */")
    if flags:
        header_lines.append(f"/* z72-test: flags={' '.join(flags)} */")
    src.write_text("\n".join(header_lines) + "\n" + c_code, encoding="utf-8")
    shim_cache = (
        run_tests.WindowsUcrtShimCache(toolchain, work)
        if toolchain.kind == "llvm-ucrt"
        else None
    )
    ok, _dt, out = run_tests.run_c_test(
        src, toolchain, shim_cache, work, timeout=30, arch_override="i686"
    )
    return ok, out


class TestMtaBugs(unittest.TestCase):
    # -----------------------------------------------------------------------
    # Item 1: android_mta/entropy.h (BLE mutex, in_flight, double-enqueue, lockout)
    # -----------------------------------------------------------------------
    def test_01_entropy_mutex_and_inflight(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-entropy-") as tmp:
            work = Path(tmp)
            harness = r"""
#include "z72_test.h"
#include <stdint.h>

typedef uint32_t u32;

static int ble_lock_depth = 0;
static int ble_lock_calls = 0;
static int ble_unlock_calls = 0;
static int ble_unlock_underflow = 0;

static int le_rand_calls = 0;
static int le_rand_called_locked = 0;
static int le_rand_double_enqueue = 0;
static int le_rand_hw_busy = 0;
static u32 le_rand_return_code = 2u;
static void *le_rand_last_op = NULL;

static int cb_saw_lock_acquired = 0;
static int auto_complete_on_delay = 0;
static int auto_complete_at_tick = -1;
static u32 fake_tick = 100u;
static int entropy_active_flag = 1;
static unsigned char fake_rand_byte = 0x41u;

static void mock_ble_lock(void) {
    ble_lock_depth++;
    ble_lock_calls++;
}

static void mock_ble_unlock(void) {
    ble_unlock_calls++;
    if (ble_lock_depth <= 0) {
        ble_unlock_underflow++;
    } else {
        ble_lock_depth--;
    }
}

static u32 mock_le_rand(void *op);

static void *mock_dispatch(u32 addr) {
    if (addr == 0xb101dedbu) return (void *)mock_ble_lock;
    if (addr == 0xb101dee7u) return (void *)mock_ble_unlock;
    if (addr == 0xb103e6ffu) return (void *)mock_le_rand;
    return NULL;
}

#define CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_dispatch(a))

static u32 tick(void) { return fake_tick; }
static int mta_entropy_active(void) { return entropy_active_flag; }
static void mta_wipe(void *p, u32 n) {
    volatile unsigned char *b = (volatile unsigned char *)p;
    for (u32 i = 0; i < n; ++i) b[i] = 0;
}

static void delay(void);

#include "entropy.h"

static void fire_le_rand_event(unsigned char status, unsigned char base_byte) {
    unsigned char ev[0x24];
    memset(ev, 0, sizeof(ev));
    u32 *words = (u32 *)ev;
    words[0] = 0x0e12u;
    words[2] = (u32)(uintptr_t)&mta_random_operation + 0x0cu;
    ev[0x0c] = status;
    for (u32 i = 0; i < 8u; ++i) ev[0x1c + i] = (unsigned char)(base_byte + i);
    le_rand_hw_busy = 0;
    int locks_before = ble_lock_calls;
    mta_random_complete(&mta_random_operation, ev);
    if (ble_lock_calls > locks_before) cb_saw_lock_acquired = 1;
}

static u32 mock_le_rand(void *op) {
    le_rand_calls++;
    if (ble_lock_depth > 0) le_rand_called_locked++;
    if (le_rand_hw_busy) le_rand_double_enqueue++;
    le_rand_last_op = op;
    if (le_rand_return_code == 2u) {
        /* Simulate BlueSDK clearing command on UART submit while HCI command
         * remains in flight in controller until LE_Rand Complete event arrives. */
        le_rand_hw_busy = 1;
        ((struct mta_random_operation *)op)->command = 0;
    }
    return le_rand_return_code;
}

static void delay(void) {
    fake_tick += 10u;
    if (auto_complete_on_delay && (int)fake_tick >= auto_complete_at_tick && le_rand_hw_busy) {
        fire_le_rand_event(0, fake_rand_byte);
        fake_rand_byte += 8u;
    }
}

Z72_TEST(test_entropy_locks_and_inflight_lifecycle) {
    unsigned char buf[16];
    memset(buf, 0xee, sizeof(buf));

    /* 1. Normal 16-byte entropy request: must acquire BLE mutex around 0xb103e6ffu and callback. */
    auto_complete_on_delay = 1;
    auto_complete_at_tick = 0;
    fake_rand_byte = 0x10u;
    int ok = mta_get_entropy(buf, sizeof(buf));
    Z72_ASSERT_EQ(ok, 1);
    Z72_ASSERT_EQ(le_rand_calls, 2);
    Z72_ASSERT_EQ(le_rand_called_locked, 2);
    Z72_ASSERT_EQ(cb_saw_lock_acquired, 1);
    Z72_ASSERT_EQ(ble_lock_depth, 0);
    Z72_ASSERT_EQ(ble_unlock_underflow, 0);
    Z72_ASSERT_EQ(buf[0], 0x10u);
    Z72_ASSERT_EQ(buf[15], 0x1fu);

    /* 2. Timeout while HCI LE_Rand is still in flight: must fail, wipe buf,
     * and NEVER allow double-enqueue on a second call before callback arrives. */
    auto_complete_on_delay = 0;
    int calls_before = le_rand_calls;
    ok = mta_get_entropy(buf, 8);
    Z72_ASSERT_EQ(ok, 0);
    Z72_ASSERT_EQ(le_rand_calls, calls_before + 1);
    Z72_ASSERT_EQ(le_rand_hw_busy, 1);
    Z72_ASSERT_EQ(ble_lock_depth, 0);
    for (int i = 0; i < 8; ++i) Z72_ASSERT_EQ(buf[i], 0u);

    /* Call again while previous LE_Rand is STILL in flight (command == 0). */
    ok = mta_get_entropy(buf, 8);
    Z72_ASSERT_EQ(ok, 0);
    Z72_ASSERT_EQ(le_rand_double_enqueue, 0);
    Z72_ASSERT_EQ(le_rand_calls, calls_before + 1);
    Z72_ASSERT_EQ(ble_lock_depth, 0);

    /* 3. Late completion arrives after caller timed out (mta_random_waiting == 0):
     * must clear in_flight so future calls are NOT permanently locked out! */
    fire_le_rand_event(0, 0x90u);
    Z72_ASSERT_EQ(ble_lock_depth, 0);

    auto_complete_on_delay = 1;
    auto_complete_at_tick = 0;
    fake_rand_byte = 0x50u;
    ok = mta_get_entropy(buf, 8);
    Z72_ASSERT_EQ(ok, 1);
    Z72_ASSERT_EQ(le_rand_double_enqueue, 0);
    Z72_ASSERT_EQ(buf[0], 0x50u);
    Z72_ASSERT_EQ(buf[7], 0x57u);
    Z72_ASSERT_EQ(ble_lock_depth, 0);

    /* 4. Immediate submission error (!= 2u): must NOT leave in_flight stuck! */
    le_rand_return_code = 1u;
    ok = mta_get_entropy(buf, 8);
    Z72_ASSERT_EQ(ok, 0);
    Z72_ASSERT_EQ(ble_lock_depth, 0);
    le_rand_return_code = 2u;
    ok = mta_get_entropy(buf, 8);
    Z72_ASSERT_EQ(ok, 1);
    Z72_ASSERT_EQ(ble_lock_depth, 0);
}

int main(void) {
    Z72_RUN(test_entropy_locks_and_inflight_lifecycle);
    return z72_test_summary();
}
"""
            ok, out = _run_c_harness(work, "entropy", harness, includes=[MTA_DIR])
            self.assertTrue(ok, f"Item 1 (entropy.h) test failed:\n{out}")

    # -----------------------------------------------------------------------
    # Item 2: send_main.c & send_aux.c (early cancel, SEND_STOP fallback,
    #         stopping timeout, unconditional tls wipe, persistent worker)
    # -----------------------------------------------------------------------
    def test_02a_send_aux_stop_and_persistent_worker(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-send-aux-") as tmp:
            work = Path(tmp)
            bearssl = _extract_bearssl(work)
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/android_mta/send_aux.c",
                work / "send_aux_under_test.c",
                transforms=[
                    (
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_aux_call(a))",
                    ),
                    (
                        "static u32 tick(void) { return *(const volatile u32 *)0xb1201de0u; }",
                        "static u32 tick(void) { return harness_tick; }",
                    ),
                    # Allow test to step persistent worker iterations safely without hanging forever
                    ("for (;;) {", "for (; harness_worker_steps-- > 0; ) {"),
                    ("for (;;) delay();", "return;"),
                ],
            )

            harness = r"""
#include "z72_test.h"
#include "send_ipc.h"
#include "send_job.h"

static u32 harness_tick = 1000u;
static int harness_worker_steps = 0;
static int stock_scan_calls = 0;
static int ipc_reply_calls = 0;
static u32 ipc_reply_status = 0xdeadbeefu;
static int task_spawn_calls = 0;
static void (*spawned_entry)(void *) = NULL;
static void *spawned_stack = NULL;
static int task_exit_calls = 0;
static int scan_start_calls = 0;
static int scan_stop_calls = 0;
static int ble_lock_depth = 0;

static void mock_delay(u32 ms) { harness_tick += ms; }
static void mock_ble_lock(void) { ble_lock_depth++; }
static void mock_ble_unlock(void) { ble_lock_depth--; }
static u32 mock_le_rand(void *op) { (void)op; return 1u; }

static u32 mock_stock_scan(u32 event, const u32 *req) {
    (void)event; (void)req;
    stock_scan_calls++;
    return 0;
}

static void mock_ipc_reply(u32 a, u32 b, u32 c, const u32 *resp) {
    (void)a; (void)b; (void)c;
    ipc_reply_calls++;
    if (resp && resp[0]) ipc_reply_status = *(const u32 *)(uintptr_t)resp[0];
}

struct aux_task_desc {
    unsigned short attributes, pad0;
    u32 argument, entry;
    unsigned short priority, pad1;
    u32 stack_bytes, stack;
};

static int mock_spawn_task(const void *desc) {
    const struct aux_task_desc *t = (const struct aux_task_desc *)desc;
    task_spawn_calls++;
    spawned_entry = (void (*)(void *))(uintptr_t)t->entry;
    spawned_stack = (void *)(uintptr_t)t->stack;
    return 10 + task_spawn_calls;
}

static void mock_ext_tsk(void) {
    task_exit_calls++;
}

static void *harness_aux_call(u32 addr) {
    if (addr == 0xb10a5f68u) return (void *)mock_delay;
    if (addr == 0xb10a6d40u) return (void *)mock_spawn_task;
    if (addr == 0xb10a74c4u) return (void *)mock_ext_tsk;
    if (addr == 0xb1070b81u) return (void *)mock_stock_scan;
    if (addr == 0xb1079283u) return (void *)mock_ipc_reply;
    if (addr == 0xb101dedbu) return (void *)mock_ble_lock;
    if (addr == 0xb101dee7u) return (void *)mock_ble_unlock;
    if (addr == 0xb103e6ffu) return (void *)mock_le_rand;
    return NULL;
}

/* Stubs for send_scan / send_gatt / send_job / session used by send_aux.c */
int mta_send_scan_start(void) { scan_start_calls++; return 1; }
int mta_send_scan_stop(void) { scan_stop_calls++; return 1; }
u32 mta_send_scan_peers(struct mta_send_peer out[MTA_SEND_PEERS]) { (void)out; return 0; }
u32 mta_send_scan_reports(void) { return 0; }
u32 mta_send_scan_params(void) { return 0; }
int mta_send_gatt_open(const unsigned char address[7], int (*active)(void *), void *ctx,
                       volatile struct mta_send_gatt_report *rep) {
    (void)address; (void)active; (void)ctx; (void)rep; return 0;
}
int mta_send_gatt_status(void *ctx, unsigned char *data, u32 cap) {
    (void)ctx; (void)data; (void)cap; return -1;
}
int mta_send_gatt_group(void *ctx, const char *data, u32 bytes) {
    (void)ctx; (void)data; (void)bytes; return 0;
}
int mta_send_gatt_close(volatile struct mta_send_gatt_report *rep) { (void)rep; return 1; }
enum mta_send_outcome mta_send_run(struct mta_send_job *job, volatile struct mta_send_job_report *rep) {
    (void)job; (void)rep; return MTA_SEND_CANCELLED;
}
void mta_wipe(void *p, u32 n) {
    volatile unsigned char *b = (volatile unsigned char *)p;
    for (u32 i = 0; i < n; ++i) b[i] = 0;
}

#include "send_aux_under_test.c"

Z72_TEST(test_send_stop_does_not_fall_through_to_stock_scan) {
    stock_scan_calls = 0;
    ipc_reply_calls = 0;
    ipc_reply_status = 0xdeadbeefu;
    task_spawn_calls = 0;
    scan_start_calls = 0;

    mta_sender_request.command = SEND_STOP;
    mta_sender_report.phase = SEND_STARTING;
    mta_sender_report.outcome = SEND_ERR_RADIO;
    u32 ipc_req[2] = { 0u, 0u };

    mta_sender_scan_start(0x0au, ipc_req);

    /* Must NOT fall through to native stock BLE scan 0xb1070b81u! */
    Z72_ASSERT_EQ(stock_scan_calls, 0);
    /* Must send explicit IPC reply and mark SEND_DONE / MTA_SEND_CANCELLED. */
    Z72_ASSERT_EQ(ipc_reply_calls, 1);
    Z72_ASSERT_EQ(mta_sender_report.phase, SEND_DONE);
    Z72_ASSERT_EQ(mta_sender_report.outcome, MTA_SEND_CANCELLED);
    Z72_ASSERT_EQ(scan_start_calls, 0);
    Z72_ASSERT_EQ(task_spawn_calls, 0);
}

Z72_TEST(test_persistent_worker_avoids_stack_reuse) {
    stock_scan_calls = 0;
    ipc_reply_calls = 0;
    task_spawn_calls = 0;
    scan_start_calls = 0;
    scan_stop_calls = 0;
    spawned_entry = NULL;

    /* First transfer */
    mta_sender_request.command = SEND_SCAN;
    mta_sender_report.phase = SEND_STARTING;
    u32 ipc_req[2] = { 0u, 0u };
    mta_sender_scan_start(0x0au, ipc_req);
    Z72_ASSERT_EQ(task_spawn_calls, 1);
    Z72_ASSERT_PTR_NE(spawned_entry, NULL);
    Z72_ASSERT_EQ(mta_sender_report.phase, SEND_SCANNING);

    /* Run worker 1 iteration: finishes scan (no peers -> SEND_ERR_EMPTY) and sets SEND_DONE. */
    harness_worker_steps = 1;
    spawned_entry(NULL);
    Z72_ASSERT_EQ(mta_sender_report.phase, SEND_DONE);

    /* Second transfer: MUST reuse persistent worker (NO second 0xb10a6d40u spawn on static stack!). */
    mta_sender_request.command = SEND_SCAN;
    mta_sender_report.phase = SEND_STARTING;
    mta_sender_scan_start(0x0au, ipc_req);
    Z72_ASSERT_EQ(task_spawn_calls, 1);
    Z72_ASSERT_EQ(mta_sender_report.phase, SEND_SCANNING);

    /* Worker picks up second trigger and completes cleanly. */
    harness_worker_steps = 1;
    spawned_entry(NULL);
    Z72_ASSERT_EQ(mta_sender_report.phase, SEND_DONE);
    Z72_ASSERT_EQ(scan_stop_calls, 2);
}

int main(void) {
    Z72_RUN(test_send_stop_does_not_fall_through_to_stock_scan);
    Z72_RUN(test_persistent_worker_avoids_stack_reuse);
    return z72_test_summary();
}
"""
            ok, out = _run_c_harness(
                work,
                "send_aux",
                harness,
                includes=[MTA_DIR, NET_DIR, bearssl / "inc"],
                flags=["-Wno-sign-compare"],
            )
            self.assertTrue(ok, f"Item 2a (send_aux.c) test failed:\n{out}")

    def test_02b_send_main_cancel_timeout_and_tls_wipe(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-send-main-") as tmp:
            work = Path(tmp)
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/android_mta/send_main.c",
                work / "send_main_under_test.c",
                strip_asm=True,
                transforms=[
                    (
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_main_call(a))",
                    ),
                    (
                        "#define WORD(a) (*(volatile u32 *)(a))",
                        "#define WORD(a) (*harness_main_word(a))",
                    ),
                    (
                        "#define BYTE(a) (*(const volatile unsigned char *)(a))",
                        "#define BYTE(a) (*harness_main_byte(a))",
                    ),
                ],
            )
            (work / "wireless_offsets.h").write_text(
                "#define Z72_AUX_MTA_SENDER_SCAN_START 0u\n"
                "#define Z72_AUX_MTA_SENDER_REQUEST 1u\n"
                "#define Z72_AUX_MTA_SENDER_REPORT 2u\n"
                "#define Z72_AUX_MTA_SENDER_DATA 3u\n",
                encoding="utf-8",
            )

            harness = r"""
#include "z72_test.h"
#include "send_main.h"
#include "send_outcome.h"
#include "send_peer.h"
#include "diagnostics.h"

static volatile struct mta_send_request g_req;
static volatile struct mta_send_report g_rep;
static struct mta_send_data g_data;

static u32 fake_now = 1000u;
static u32 fake_scan_route_prev = 5u;
static u32 fake_scan_route = 0xb1070b81u;
static u32 fake_wireless_users = 0u;
static unsigned char fake_wireless_mode = 0u;
static unsigned char fake_wireless_op = 0u;
static unsigned char fake_pairing_5dc = 0u;
static unsigned char fake_pairing_5dd = 0u;
static u32 fake_pairing_5e8 = 0u;
static u32 fake_pairing_5ec = 0u;
static u32 fake_zero_word = 0u;
static unsigned char fake_zero_byte = 0u;

static void (*saved_ble_started_cb)(u32) = NULL;
static void (*saved_ble_stopped_cb)(u32) = NULL;
static void (*saved_scan_cb)(u32, u32, u32) = NULL;

enum sim_scenario {
    SCEN_NONE,
    SCEN_EARLY_CANCEL,
    SCEN_SLOW_TEARDOWN_22S,
    SCEN_TIMEOUT_TLS_WIPE,
    SCEN_COMPLETE_TRANSFER
};
static enum sim_scenario g_scen = SCEN_NONE;
static int g_early_cancel_reply_sent = 0;
static int g_early_cancel_broke_before_reply = 0;
static u32 g_stop_seen_at = 0;

static volatile u32 *harness_main_word(u32 a) {
    if (a == 0xb10d651cu - 4u) return &fake_scan_route_prev;
    if (a == 0xb10d651cu) return &fake_scan_route;
    if (a == 0xb297ad6cu) return &fake_wireless_users;
    if (a == 0xb2aa2504u + 0x5e8u) return &fake_pairing_5e8;
    if (a == 0xb2aa2504u + 0x5ecu) return &fake_pairing_5ec;
    return &fake_zero_word;
}

static const volatile unsigned char *harness_main_byte(u32 a) {
    if (a == 0xb297ad58u) return &fake_wireless_mode;
    if (a == 0xb297ad71u) return &fake_wireless_op;
    if (a == 0xb2aa2504u + 0x5dcu) return &fake_pairing_5dc;
    if (a == 0xb2aa2504u + 0x5ddu) return &fake_pairing_5dd;
    return &fake_zero_byte;
}

static u32 mock_now(void) { return fake_now; }
static void mock_standby(void) {}
static void mock_clean(volatile void *p, u32 n) { (void)p; (void)n; }
static void mock_inval(const volatile void *p, u32 n) { (void)p; (void)n; }
static u32 mock_sync_route(u32 a, u32 b, void *c, u32 d) { (void)a;(void)b;(void)c;(void)d; return 0; }
static u32 mock_prop(u32 id) { (void)id; return 0; }
static u32 mock_radio_state(void) { return 0; }
static void mock_memcpy(void *d, const void *s, u32 n) { memcpy(d, s, n); }
static void mock_event_u32p(u32 e, const u32 *p) { (void)e; (void)p; }
static void mock_event_u32(u32 e, u32 v) { (void)e; (void)v; }

/* Task wake stubs (used after Item 9 fix, harmless before) */
static void mock_ev_create(z72_u32 *ev) { *ev = 1u; }
static void mock_ev_set(z72_u32 *ev, z72_u32 bits) { (void)ev; (void)bits; }
static void mock_ev_clr(z72_u32 *ev, z72_u32 bits) { (void)ev; (void)bits; }
static void mock_ev_wait(z72_u32 *ev, z72_u32 bits, z72_u32 *out) { (void)ev; if (out) *out = bits; }
static int mock_ev_twait(z72_u32 *ev, z72_u32 bits, z72_u32 *out, z72_u32 ms) {
    (void)ev; (void)ms; if (out) *out = bits; return 1;
}

static u32 mock_ble_start(void (*cb)(u32)) {
    saved_ble_started_cb = cb;
    cb(0u);
    return 0u;
}

static void mock_ble_stop(void (*cb)(u32)) {
    saved_ble_stopped_cb = cb;
    fake_wireless_mode = 0u;
    fake_wireless_users = 0u;
    cb(0u);
}

static u32 mock_scan_submit(void (*cb)(u32, u32, u32)) {
    saved_scan_cb = cb;
    if (g_scen == SCEN_EARLY_CANCEL) {
        /* User cancels IMMEDIATELY before ARM926 handles IPC! */
        mta_sender_cancel();
    } else if (g_scen == SCEN_SLOW_TEARDOWN_22S) {
        /* ARM926 entered SEND_LINKING and replied 0. User cancels immediately. */
        g_rep.phase = SEND_LINKING;
        cb(0x2004u, 0u, 0u);
        mta_sender_cancel();
    } else if (g_scen == SCEN_TIMEOUT_TLS_WIPE) {
        /* Fill data->tls with secret key material, enter SEND_STREAMING, then stall & hang ARM926. */
        memset(&g_data.tls, 0x5au, sizeof(g_data.tls));
        g_rep.phase = SEND_STREAMING;
        cb(0x2004u, 0u, 0u);
        mta_sender_cancel();
    } else if (g_scen == SCEN_COMPLETE_TRANSFER) {
        /* Normal BLE->AP->TLS transfer reaches SEND_STREAMING and completes cleanly. */
        g_rep.phase = SEND_STREAMING;
        cb(0x2004u, 0u, 0u);
    }
    return 2u; /* IPC_QUEUED */
}

static void mock_pause(u32 ms) {
    fake_now += ms;
    if (g_scen == SCEN_EARLY_CANCEL && g_req.command == SEND_STOP && !g_early_cancel_reply_sent) {
        if (!g_stop_seen_at) g_stop_seen_at = fake_now;
        if (fake_now - g_stop_seen_at >= 50u) {
            /* ARM926 handles SEND_STOP cleanly after 50 ms IPC latency */
            g_early_cancel_reply_sent = 1;
            g_rep.outcome = MTA_SEND_CANCELLED;
            g_rep.phase = SEND_DONE;
            if (saved_scan_cb) saved_scan_cb(0x2004u, 1u, 0u);
        }
    } else if (g_scen == SCEN_SLOW_TEARDOWN_22S && g_req.command == SEND_STOP) {
        if (!g_stop_seen_at) g_stop_seen_at = fake_now;
        if (fake_now - g_stop_seen_at >= 22000u) {
            /* ARM926 finishes worst-case socket + GATT close + AP stop in 22s */
            g_rep.outcome = MTA_SEND_CANCELLED;
            g_rep.phase = SEND_DONE;
        }
    } else if (g_scen == SCEN_COMPLETE_TRANSFER && g_rep.phase == SEND_STREAMING) {
        g_rep.outcome = MTA_SEND_OK;
        g_rep.phase = SEND_DONE;
    }
}

static void *harness_main_call(u32 addr) {
    if (addr == 0x1062e59du) return (void *)mock_now;
    if (addr == 0x103dc539u) return (void *)mock_pause;
    if (addr == 0x103db2c1u) return (void *)mock_standby;
    if (addr == 0x1034f9edu) return (void *)mock_clean;
    if (addr == 0x1034fa29u) return (void *)mock_inval;
    if (addr == 0x104ba045u) return (void *)mock_sync_route;
    if (addr == 0x1063c7d5u) return (void *)mock_prop;
    if (addr == 0x1062d77du) return (void *)mock_radio_state;
    if (addr == 0x1062d875u) return (void *)mock_ble_start;
    if (addr == 0x1062d8a9u) return (void *)mock_ble_stop;
    if (addr == 0x104a3b19u) return (void *)mock_scan_submit;
    if (addr == 0x10360facu) return (void *)mock_memcpy;
    if (addr == 0x1047aee3u) return (void *)mock_event_u32p;
    if (addr == 0x1043f87du) return (void *)mock_event_u32;
    if (addr == 0x10361083u) return (void *)mock_ev_create;
    if (addr == 0x103610cdu) return (void *)mock_ev_set;
    if (addr == 0x103610d3u) return (void *)mock_ev_clr;
    if (addr == 0x103610dbu) return (void *)mock_ev_wait;
    if (addr == 0x10361117u) return (void *)mock_ev_twait;
    return NULL;
}

void *z72_wireless_shared(z72_u32 offset) {
    if (offset == 0u) return (void *)(uintptr_t)0xb1600001u;
    if (offset == 1u) return (void *)&g_req;
    if (offset == 2u) return (void *)&g_rep;
    if (offset == 3u) return (void *)&g_data;
    return NULL;
}

int mta_photo_open(struct mta_photo_file *photo, u32 id, char name[MTA_SEND_NAME_BYTES + 1]) {
    (void)id;
    photo->remaining = 1024u;
    strcpy(name, "DSC_0001.JPG");
    return 1;
}
int mta_photo_read_chunk(struct mta_photo_file *photo, void *buf, u32 cap, u32 bytes) {
    (void)cap;
    memset(buf, 0x11, bytes);
    photo->remaining -= bytes;
    return (int)bytes;
}
int mta_photo_close(struct mta_photo_file *photo) { photo->remaining = 0; return 1; }
void mta_tls_peer_open(struct mta_tls_peer *p, u32 t) { (void)t; p->state = MTA_PEER_NO_ACK; }
void mta_tls_peer_poll(struct mta_tls_peer *p, u32 t) { (void)p; (void)t; }
void mta_tls_peer_close(struct mta_tls_peer *p) { (void)p; }
void mta_tls_dispatch(struct mta_tls_peer *p, struct mta_tls_mailbox *s, u32 l[MTA_TLS_SLOTS], u32 t) {
    (void)p; (void)s; (void)l; (void)t;
}
unsigned int mta_tls_crypto_ms(void) { return 0; }
void mta_tls_clear_records(void) {}
void z72_diagnostics_u32(struct z72_diagnostic_log *log, const char *k, z72_u32 v) {
    (void)log; (void)k; (void)v;
}

#include "send_main_under_test.c"

static void reset_send_state(void) {
    memset((void *)&g_req, 0, sizeof(g_req));
    memset((void *)&g_rep, 0, sizeof(g_rep));
    memset(&g_data, 0, sizeof(g_data));
    fake_now = 1000u;
    fake_scan_route = 0xb1070b81u;
    fake_wireless_mode = 0u;
    fake_wireless_users = 0u;
    restore_failed = 0u;
    request_stop = 0u;
    job_count = 1u;
    job_ids[0] = 1u;
    phase = SEND_STARTING;
    g_early_cancel_reply_sent = 0;
    g_early_cancel_broke_before_reply = 0;
    g_stop_seen_at = 0;
}

Z72_TEST(test_early_cancel_waits_for_scan_reply_and_no_brick) {
    reset_send_state();
    g_scen = SCEN_EARLY_CANCEL;
    u32 res = run_send();
    /* Master MUST have waited until ARM926 replied (not broken out immediately on SEND_STARTING!). */
    Z72_ASSERT_EQ(g_early_cancel_reply_sent, 1);
    Z72_ASSERT_EQ(res, MTA_SEND_CANCELLED);
    Z72_ASSERT_EQ(restore_failed, 0u);
}

Z72_TEST(test_22s_teardown_does_not_brick_restore_failed) {
    reset_send_state();
    g_scen = SCEN_SLOW_TEARDOWN_22S;
    u32 res = run_send();
    /* Worst-case ARM926 teardown (22s > old 18s timeout) must complete cleanly without bricking. */
    Z72_ASSERT_EQ(res, MTA_SEND_CANCELLED);
    Z72_ASSERT_EQ(restore_failed, 0u);
}

Z72_TEST(test_unconditional_tls_wipe_on_timeout_exit) {
    reset_send_state();
    g_scen = SCEN_TIMEOUT_TLS_WIPE;
    (void)run_send();
    /* Even though transfer() exited via timeout (NOT SEND_DONE), data->tls MUST be completely wiped! */
    const unsigned char *bytes = (const unsigned char *)&g_data.tls;
    u32 nonzero = 0;
    for (u32 i = 0; i < sizeof(g_data.tls); ++i) {
        if (bytes[i] != 0) nonzero++;
    }
    Z72_ASSERT_EQ(nonzero, 0u);
}

Z72_TEST(test_early_cancel_then_reconnect_and_consecutive_transfers_succeed) {
    reset_send_state();
    /* 1. First attempt: user cancels immediately during early scan IPC. */
    g_scen = SCEN_EARLY_CANCEL;
    Z72_ASSERT_EQ(run_send(), MTA_SEND_CANCELLED);
    Z72_ASSERT_EQ(restore_failed, 0u);
    Z72_ASSERT_EQ(fake_scan_route, 0xb1600001u);

    /* 2. Reconnect without resetting restore_failed/route: full transfer MUST succeed! */
    memset((void *)&g_req, 0, sizeof(g_req));
    memset((void *)&g_rep, 0, sizeof(g_rep));
    request_stop = 0u;
    job_count = 1u;
    job_ids[0] = 2u;
    phase = SEND_STARTING;
    g_scen = SCEN_COMPLETE_TRANSFER;
    Z72_ASSERT_EQ(run_send(), MTA_SEND_OK);
    Z72_ASSERT_EQ(restore_failed, 0u);
    Z72_ASSERT_EQ(fake_scan_route, 0xb1600001u);

    /* 3. Consecutive transfer immediately after: MUST also succeed cleanly! */
    memset((void *)&g_req, 0, sizeof(g_req));
    memset((void *)&g_rep, 0, sizeof(g_rep));
    request_stop = 0u;
    job_count = 1u;
    job_ids[0] = 3u;
    phase = SEND_STARTING;
    Z72_ASSERT_EQ(run_send(), MTA_SEND_OK);
    Z72_ASSERT_EQ(restore_failed, 0u);
    Z72_ASSERT_EQ(fake_scan_route, 0xb1600001u);
}

int main(void) {
    Z72_RUN(test_early_cancel_waits_for_scan_reply_and_no_brick);
    Z72_RUN(test_22s_teardown_does_not_brick_restore_failed);
    Z72_RUN(test_unconditional_tls_wipe_on_timeout_exit);
    Z72_RUN(test_early_cancel_then_reconnect_and_consecutive_transfers_succeed);
    return z72_test_summary();
}
"""
            ok, out = _run_c_harness(
                work,
                "send_main",
                harness,
                includes=[work, MTA_DIR, NET_DIR],
                flags=["-Wno-sign-compare"],
            )
            self.assertTrue(ok, f"Item 2b (send_main.c) test failed:\n{out}")

    # -----------------------------------------------------------------------
    # Item 3: send_gatt_read.c & send_gatt.c (dangling GATT client callback)
    # -----------------------------------------------------------------------
    def test_03_dangling_gatt_client_callback(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-gatt-read-") as tmp:
            work = Path(tmp)
            def patch_gatt_read(text: str) -> str:
                text = text.replace(
                    "enum { GATT_CONTEXT=0xb1379604u, GATT_CLIENT=GATT_CONTEXT+0xdcu };",
                    "enum { GATT_CLIENT_OFF=0xdcu };",
                )
                text = re.sub(r"\bGATT_CLIENT\b", "(((u32)(uintptr_t)mock_gatt_mem)+0xdcu)", text)
                text = re.sub(r"\bGATT_CONTEXT\b", "((u32)(uintptr_t)mock_gatt_mem)", text)
                return text

            def patch_gatt_main(text: str) -> str:
                text = text.replace(
                    "enum { GATT=0xb1379604u, CONNECTION=GATT+0x24u, CMGR_LINKS=0xb136f9f8u };",
                    "/* GATT/CONNECTION/CMGR_LINKS redirected to host mocks */",
                )
                text = re.sub(r"\bCMGR_LINKS\b", "((u32)(uintptr_t)&mock_cmgr_links)", text)
                text = re.sub(r"\bCONNECTION\b", "(((u32)(uintptr_t)mock_gatt_mem)+0x24u)", text)
                text = re.sub(r"\bGATT\b", "((u32)(uintptr_t)mock_gatt_mem)", text)
                return text

            common_gatt_transforms = [
                (
                    "#define NATIVE(address,result,...) ((result (*)(__VA_ARGS__))(address))",
                    "#define NATIVE(address,result,...) ((result (*)(__VA_ARGS__))harness_gatt_call(address))",
                ),
                ("0xb106ee5fu", "((u32)(uintptr_t)mock_orig_client_cb)"),
                ("0xb13673e4u", "((u32)(uintptr_t)&mock_ble_event_slot)"),
                ("0xb102fc49u", "((u32)(uintptr_t)mock_stock_ble_event)"),
                ("0xb136fa68u", "((u32)(uintptr_t)&mock_connect_profile)"),
                ("0xb136faa6u", "((u32)(uintptr_t)&mock_connect_timing)"),
                ("0xb136fa9cu", "((u32)(uintptr_t)&mock_filter_policy)"),
                ("0xb136fb16u", "((u32)(uintptr_t)&mock_selective_scan)"),
                (
                    "static u32 tick(void) { return *(const volatile u32 *)0xb1201de0u; }",
                    "static u32 tick(void) { return mock_tick; }",
                ),
            ]
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/android_mta/send_gatt_read.c",
                work / "send_gatt_read_under_test.c",
                transforms=[*common_gatt_transforms, patch_gatt_read],
            )
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/android_mta/send_gatt.c",
                work / "send_gatt_under_test.c",
                transforms=[*common_gatt_transforms, patch_gatt_main],
            )

            harness = r"""
#include "z72_test.h"
#include "send_gatt.h"
#include "send_gatt_read.h"

typedef void (*gatt_cb_fn)(void *, const u32 *);
typedef void (*ble_ev_fn)(u32, u32, u32);

static _Alignas(64) unsigned char mock_gatt_mem[512];
static u32 mock_tick = 100u;
static ble_ev_fn mock_ble_event_slot = NULL;
static u32 mock_cmgr_links = 0;
static unsigned char mock_connect_profile[32];
static unsigned short mock_connect_timing[6];
static unsigned char mock_filter_policy = 0;
static unsigned char mock_selective_scan = 0;

static int orig_cb_calls = 0;
static u32 orig_cb_last_event = 0;
static int active_flag = 1;
static int cancel_on_delay = 0;
static int complete_on_delay = 0;
static unsigned char mock_read_payload[4] = { 0x11, 0x22, 0x33, 0x44 };
static int ble_lock_depth = 0;

static void mock_orig_client_cb(void *ctx, const u32 *ev) {
    (void)ctx;
    orig_cb_calls++;
    orig_cb_last_event = ev[0];
}

static void mock_stock_ble_event(u32 e, u32 d, u32 a) { (void)e; (void)d; (void)a; }
static void mock_lock(void) { ble_lock_depth++; }
static void mock_unlock(void) { ble_lock_depth--; }
static void mock_noop_void(void) {}
static int mock_ready_true(void) { return 1; }
static u32 mock_zero_u32(void) { return 0; }
static u32 mock_att_read(u32 client) { (void)client; return 2u; /* ATT_QUEUED */ }
static u32 mock_att_read_blob(u32 client) { (void)client; return 2u; /* ATT_QUEUED */ }

static u32 mock_gatt_unlink(u32 a) {
    (void)a;
    /* Clear CONNECTED & BUSY flags cleanly */
    *(volatile u32 *)(mock_gatt_mem + 4u) = 0u;
    return 0u;
}

static u32 mock_delay(u32 ms) {
    mock_tick += ms;
    if (cancel_on_delay) {
        active_flag = 0;
    } else if (complete_on_delay) {
        complete_on_delay = 0;
        *(volatile unsigned short *)(mock_gatt_mem + 0xdcu + 0x2cu) = 4u;
        *(const unsigned char *volatile *)(mock_gatt_mem + 0xdcu + 0x30u) = mock_read_payload;
        *(volatile u32 *)(mock_gatt_mem + 0xdcu + 0x34u) = 0u;
        gatt_cb_fn cb = *(gatt_cb_fn volatile *)(mock_gatt_mem + 0xdcu + 0x0cu);
        u32 ev[2] = { 0x0f08u, 0u };
        cb(mock_gatt_mem, ev);
    }
    return 0u;
}

static void *harness_gatt_call(u32 addr) {
    if (addr == 0xb101dedbu) return (void *)mock_lock;
    if (addr == 0xb101dee7u) return (void *)mock_unlock;
    if (addr == 0xb101dfe1u) return (void *)mock_noop_void;
    if (addr == 0xb1030663u) return (void *)mock_ready_true;
    if (addr == 0xb10307f3u) return (void *)mock_zero_u32;
    if (addr == 0xb1049c97u) return (void *)mock_att_read;
    if (addr == 0xb1049cf3u) return (void *)mock_att_read_blob;
    if (addr == 0xb102ff8bu) return (void *)mock_gatt_unlink;
    if (addr == 0xb10a5f68u) return (void *)mock_delay;
    return NULL;
}

void mta_wipe(void *p, u32 n) {
    volatile unsigned char *b = (volatile unsigned char *)p;
    for (u32 i = 0; i < n; ++i) b[i] = 0;
}

#include "send_gatt_read_under_test.c"

/* Rename static symbols in send_gatt.c that collide with send_gatt_read.c */
#define tick gatt_tick_renamed
#define expected gatt_expected_renamed
#include "send_gatt_under_test.c"
#undef tick
#undef expected

static int is_active(void *ctx) { (void)ctx; return active_flag; }

Z72_TEST(test_cancel_keeps_callback_discards_late_att_and_close_restores) {
    memset(mock_gatt_mem, 0, sizeof(mock_gatt_mem));
    mock_cmgr_links = (u32)(uintptr_t)&mock_cmgr_links;
    mock_ble_event_slot = receive_event;
    owns_link = 1;
    configured_link = 0;
    *(volatile u32 *)(mock_gatt_mem + 4u) = 0x20u; /* CONNECTED */
    *(gatt_cb_fn volatile *)(mock_gatt_mem + 0xdcu + 0x0cu) = mock_orig_client_cb;

    orig_cb_calls = 0;
    active_flag = 1;
    cancel_on_delay = 1;
    complete_on_delay = 0;

    unsigned char out[16];
    int r = mta_send_read_characteristic(0x0012u, out, sizeof(out), is_active, NULL);
    Z72_ASSERT_EQ(r, -1);

    /* ATT Read is still in flight on cancel: CLIENT_CALLBACK must NOT be restored yet! */
    gatt_cb_fn cur = *(gatt_cb_fn volatile *)(mock_gatt_mem + 0xdcu + 0x0cu);
    Z72_ASSERT_PTR_EQ((const void *)(uintptr_t)cur, (const void *)(uintptr_t)read_complete);

    /* Late ATT_READ (0x0f08) arrives: read_complete MUST discard it (NOT call ORIGINAL_CLIENT_CALLBACK). */
    u32 late_read[2] = { 0x0f08u, 0u };
    cur(mock_gatt_mem, late_read);
    Z72_ASSERT_EQ(orig_cb_calls, 0);

    /* Late ATT_READ_BLOB (0x0f0a) arrives: must also be discarded. */
    u32 late_blob[2] = { 0x0f0au, 0u };
    cur(mock_gatt_mem, late_blob);
    Z72_ASSERT_EQ(orig_cb_calls, 0);

    /* Non-read GATT event (e.g. disconnect 0x0f02) MUST still forward to ORIGINAL_CLIENT_CALLBACK. */
    u32 other_ev[2] = { 0x0f02u, 0u };
    cur(mock_gatt_mem, other_ev);
    Z72_ASSERT_EQ(orig_cb_calls, 1);
    Z72_ASSERT_EQ(orig_cb_last_event, 0x0f02u);

    /* Now mta_send_gatt_close confirms GATT is closed -> restores ORIGINAL_CLIENT_CALLBACK! */
    volatile struct mta_send_gatt_report rep = {0};
    int closed = mta_send_gatt_close(&rep);
    Z72_ASSERT_EQ(closed, 1);
    cur = *(gatt_cb_fn volatile *)(mock_gatt_mem + 0xdcu + 0x0cu);
    Z72_ASSERT_PTR_EQ((const void *)(uintptr_t)cur, (const void *)(uintptr_t)mock_orig_client_cb);

    /* Normal non-cancelled read restores ORIGINAL_CLIENT_CALLBACK immediately on completion. */
    *(volatile u32 *)(mock_gatt_mem + 4u) = 0x20u;
    active_flag = 1;
    cancel_on_delay = 0;
    complete_on_delay = 1;
    r = mta_send_read_characteristic(0x0012u, out, sizeof(out), is_active, NULL);
    Z72_ASSERT_EQ(r, 4);
    Z72_ASSERT_MEM_EQ(out, mock_read_payload, 4);
    cur = *(gatt_cb_fn volatile *)(mock_gatt_mem + 0xdcu + 0x0cu);
    Z72_ASSERT_PTR_EQ((const void *)(uintptr_t)cur, (const void *)(uintptr_t)mock_orig_client_cb);
    Z72_ASSERT_EQ(ble_lock_depth, 0);
}

int main(void) {
    Z72_RUN(test_cancel_keeps_callback_discards_late_att_and_close_restores);
    return z72_test_summary();
}
"""
            ok, out = _run_c_harness(
                work,
                "gatt_read",
                harness,
                includes=[work, MTA_DIR],
                flags=["-Wno-sign-compare"],
            )
            self.assertTrue(ok, f"Item 3 (send_gatt_read.c) test failed:\n{out}")

    # -----------------------------------------------------------------------
    # Item 4: send_tls.c (drain_download return check & download_write obuf restore)
    # -----------------------------------------------------------------------
    def test_04_send_tls_drain_and_obuf_restore(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-send-tls-") as tmp:
            work = Path(tmp)
            bearssl = _extract_bearssl(work)
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/android_mta/send_tls.c",
                work / "send_tls_under_test.c",
                transforms=[
                    (
                        "void (*copy)(void *,const void *,size_t)=(void *)0xb10ce558u;",
                        "void *(*copy)(void *,const void *,size_t)=memcpy;",
                    ),
                    (
                        "const volatile u32 *tick=(const volatile u32 *)0xb1201de0u;",
                        "const volatile u32 *tick=&mock_tls_tick;",
                    ),
                    (
                        "((void (*)(u32))0xb10a5f68u)(1);",
                        "mock_tls_sleep(1);",
                    ),
                    # Track whether await_record was called (single-line to preserve line count)
                    (
                        "static unsigned char *await_record(",
                        "static int mock_await_calls; static unsigned char *await_record(",
                    ),
                    (
                        "const u32 started=*tick;",
                        "++mock_await_calls; const u32 started=*tick;",
                    ),
                ],
            )

            harness = r"""
#include "z72_test.h"
#include "send_tls.h"

static volatile u32 mock_tls_tick = 100u;
static void mock_tls_sleep(u32 ms) { mock_tls_tick += ms; }

/* Minimal BearSSL vtable stubs needed to link send_tls.c on host */
static int fallback_encrypt_calls = 0;
static unsigned char *stub_gcm_encrypt(const br_sslrec_out_class **ctx, int type, unsigned version,
                                       void *data, size_t *len) {
    (void)ctx; (void)type; (void)version;
    fallback_encrypt_calls++;
    *len += 29u;
    return (unsigned char *)data - 13;
}
static void stub_gcm_max_pt(const br_sslrec_out_class *const *ctx, size_t *s, size_t *e) {
    (void)ctx; (void)s; (void)e;
}
static void stub_gcm_init(const br_sslrec_out_gcm_class **ctx, const br_block_ctr_class *bc,
                          const void *key, size_t kl, br_ghash gh, const void *iv) {
    (void)ctx; (void)bc; (void)key; (void)kl; (void)gh; (void)iv;
}
const br_sslrec_out_gcm_class br_sslrec_out_gcm_vtable = {
    { sizeof(br_sslrec_gcm_context), stub_gcm_max_pt, stub_gcm_encrypt },
    stub_gcm_init
};
const br_sslrec_in_gcm_class br_sslrec_in_gcm_vtable = { {0, 0, 0}, 0 };
const br_ec_impl br_ec_p256_m31 = { 0 };
const br_hash_class br_sha256_vtable = { 0 };
void br_hmac_drbg_init(br_hmac_drbg_context *c, const br_hash_class *h, const void *s, size_t l) {
    (void)c;(void)h;(void)s;(void)l;
}
void br_hmac_drbg_generate(br_hmac_drbg_context *c, void *o, size_t l) { (void)c;(void)o;(void)l; }
size_t br_ec_keygen(const br_prng_class **r, const br_ec_impl *i, br_ec_private_key *k, void *b, int c) {
    (void)r;(void)i;(void)k;(void)b;(void)c; return 0;
}
size_t br_ec_compute_pub(const br_ec_impl *i, br_ec_public_key *p, void *b, const br_ec_private_key *k) {
    (void)i;(void)p;(void)b;(void)k; return 0;
}
void br_sha256_init(br_sha256_context *c) { (void)c; }
void br_sha256_update(br_sha256_context *c, const void *d, size_t l) { (void)c;(void)d;(void)l; }
void br_sha256_out(const br_sha256_context *c, void *o) { (void)c;(void)o; }
size_t br_ecdsa_i31_sign_asn1(const br_ec_impl *i, const br_hash_class *h, const void *v,
                              const br_ec_private_key *k, void *s) {
    (void)i;(void)h;(void)v;(void)k;(void)s; return 0;
}
void br_ssl_server_init_minf2g(br_ssl_server_context *c, const br_x509_certificate *x, size_t n,
                               const br_ec_private_key *k) { (void)c;(void)x;(void)n;(void)k; }
void br_ssl_engine_set_buffer(br_ssl_engine_context *c, void *b, size_t l, int bi) {
    (void)c;(void)b;(void)l;(void)bi;
}
void br_ssl_engine_inject_entropy(br_ssl_engine_context *c, const void *d, size_t l) {
    (void)c;(void)d;(void)l;
}
int br_ssl_server_reset(br_ssl_server_context *c) { (void)c; return 1; }
void br_sslio_init(br_sslio_context *c, br_ssl_engine_context *e,
                   int (*r)(void *, unsigned char *, size_t), void *rc,
                   int (*w)(void *, const unsigned char *, size_t), void *wc) {
    (void)c;(void)e;(void)r;(void)rc;(void)w;(void)wc;
}
int br_sslio_flush(br_sslio_context *c) { (void)c; return 0; }
int br_sslio_write_all(br_sslio_context *c, const void *s, size_t l) { (void)c;(void)s;(void)l; return 0; }
unsigned br_ssl_engine_current_state(const br_ssl_engine_context *c) { (void)c; return 0; }
void mta_wipe(void *p, u32 n) { memset(p, 0, n); }

#include "send_tls_under_test.c"

static int mock_write_fail(void *sock, const unsigned char *buf, size_t n) {
    (void)sock; (void)buf; (void)n;
    return -1;
}

static struct mta_tls_mailbox mock_mailboxes[MTA_TLS_SLOTS];
static br_ssl_engine_context mock_engine;
static unsigned char orig_obuf[256];
static unsigned char pending_buf[64];

Z72_TEST(test_main_gcm_encrypt_checks_drain_download_before_await_and_obuf) {
    memset(mock_mailboxes, 0, sizeof(mock_mailboxes));
    memset(&mock_engine, 0, sizeof(mock_engine));
    mock_engine.obuf = orig_obuf;
    mock_await_calls = 0;
    fallback_encrypt_calls = 0;

    /* Pre-populate mailbox reply so await_record WOULD succeed immediately if erroneously called! */
    mock_mailboxes[0].reply.generation = 1u;
    mock_mailboxes[0].reply.bytes = 64u + MTA_TLS_HEADER_BYTES + MTA_TLS_TAG_BYTES;
    mock_mailboxes[0].reply.integrity = 0u;

    pipeline = (struct mta_tls_pipeline){
        .mailboxes = mock_mailboxes,
        .engine = &mock_engine,
        .write = mock_write_fail,
        .pending = pending_buf,
        .pending_bytes = sizeof(pending_buf),
    };

    br_sslrec_gcm_context ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.vtable.out = &main_gcm;
    unsigned char pt_buf[128];
    size_t len = 64u;

    (void)main_gcm_encrypt((const br_sslrec_out_class **)&ctx, 23, BR_TLS12, pt_buf + 16, &len);

    /* drain_download() failed -> MUST NOT await record, MUST NOT mutate engine->obuf! */
    Z72_ASSERT_EQ(mock_await_calls, 0);
    Z72_ASSERT_PTR_EQ(mock_engine.obuf, orig_obuf);
    Z72_ASSERT_PTR_EQ(pipeline.original_buffer, NULL);
    Z72_ASSERT_EQ(fallback_encrypt_calls, 1);
}

Z72_TEST(test_download_write_restores_obuf_on_errors) {
    unsigned char borrowed[128];
    /* Case A: drain_download() fails while pipeline.original_buffer is set */
    mock_engine.obuf = borrowed;
    pipeline = (struct mta_tls_pipeline){
        .engine = &mock_engine,
        .write = mock_write_fail,
        .original_buffer = orig_obuf,
        .record_bytes = 64u,
        .pending = pending_buf,
        .pending_bytes = sizeof(pending_buf),
    };
    int r = download_write(NULL, borrowed, 64u);
    Z72_ASSERT_EQ(r, -1);
    Z72_ASSERT_PTR_EQ(mock_engine.obuf, orig_obuf);
    Z72_ASSERT_PTR_EQ(pipeline.original_buffer, NULL);

    /* Case B: buffer/bytes mismatch while pipeline.original_buffer is set */
    mock_engine.obuf = borrowed;
    pipeline = (struct mta_tls_pipeline){
        .engine = &mock_engine,
        .write = mock_write_fail,
        .original_buffer = orig_obuf,
        .record_bytes = 64u,
        .pending = NULL,
        .pending_bytes = 0u,
    };
    r = download_write(NULL, borrowed, 32u);
    Z72_ASSERT_EQ(r, -1);
    Z72_ASSERT_PTR_EQ(mock_engine.obuf, orig_obuf);
    Z72_ASSERT_PTR_EQ(pipeline.original_buffer, NULL);
}

int main(void) {
    Z72_RUN(test_main_gcm_encrypt_checks_drain_download_before_await_and_obuf);
    Z72_RUN(test_download_write_restores_obuf_on_errors);
    return z72_test_summary();
}
"""
            ok, out = _run_c_harness(
                work,
                "send_tls",
                harness,
                includes=[work, MTA_DIR, bearssl / "inc", bearssl / "src"],
            )
            self.assertTrue(ok, f"Item 4 (send_tls.c) test failed:\n{out}")

    # -----------------------------------------------------------------------
    # Item 5a: TCP_DESCRIPTOR_TABLE fd <= 31 in browser_gallery/auxiliary.c & send_job.c
    # -----------------------------------------------------------------------
    def test_05a_tcp_fd_upper_bound_31(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-fd31-") as tmp:
            work = Path(tmp)
            bearssl = _extract_bearssl(work)

            # Wrap browser_gallery/auxiliary.c (strip #embed blobs while preserving line count)
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/browser_gallery/auxiliary.c",
                work / "gallery_aux_under_test.c",
                transforms=[
                    (
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                        "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_sock_call(a))",
                    ),
                    lambda t: re.sub(r'#embed\s+"[^"]+"', "0", t),
                ],
            )

            # Wrap android_mta/send_job.c
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/android_mta/send_job.c",
                work / "send_job_under_test.c",
                transforms=[
                    (
                        "#define NATIVE(address,result,...) ((result (*)(__VA_ARGS__))(address))",
                        "#define NATIVE(address,result,...) ((result (*)(__VA_ARGS__))harness_sock_call(address))",
                    ),
                ],
            )

            harness = r"""
#include "z72_test.h"

static int mock_next_fd = 32;
static int mock_bind_calls = 0;
static int mock_close_calls = 0;
static int mock_last_closed_fd = -1;

static int mock_socket(int a, int b, int c) { (void)a;(void)b;(void)c; return mock_next_fd; }
static int mock_bind(int fd, const void *addr, unsigned int len) { (void)fd;(void)addr;(void)len; mock_bind_calls++; return 0; }
static int mock_listen(int fd, int backlog) { (void)fd;(void)backlog; return 0; }
static int mock_close(int fd) { mock_close_calls++; mock_last_closed_fd = fd; return 0; }
static int mock_noop_int(void) { return 0; }

static void *harness_sock_call(unsigned int addr) {
    if (addr == 0xb10930cfu) return (void *)mock_socket;
    if (addr == 0xb10931c7u) return (void *)mock_bind;
    if (addr == 0xb1093245u) return (void *)mock_listen;
    if (addr == 0xb10937d9u) return (void *)mock_close;
    return (void *)mock_noop_int;
}

unsigned int z72_aux_network_mode(void) { return 1u; }

#include "gallery_aux_under_test.c"

/* Now include send_job.c in a separate namespace for listen_on */
#undef CALL
#define tick job_tick_renamed
#define close_socket job_close_socket_renamed
#include "send_job.h"
#include "send_tls.h"
#include "group_owner.h"
#include "send_ipc.h"
struct mta_send_data mta_sender_data;
int mta_identity_create(struct mta_identity *i, const unsigned char s[MTA_ENTROPY_BYTES]) { (void)i;(void)s; return 0; }
void mta_identity_clear(struct mta_identity *i) { (void)i; }
u32 mta_group_seal(const struct mta_identity *i, const unsigned char *s, u32 l, const struct mta_group *g,
                   const unsigned char m[6], u32 f, const char *id, char *o) {
    (void)i;(void)s;(void)l;(void)g;(void)m;(void)f;(void)id;(void)o; return 0;
}
void mta_wipe(void *p, u32 n) { memset(p, 0, n); }
int mta_sender_certificate(struct mta_sender_tls_identity *i, const unsigned char e[MTA_ENTROPY_BYTES]) {
    (void)i;(void)e; return 0;
}
int mta_sender_tls_accept(struct mta_sender_tls_channel *c, const struct mta_sender_tls_identity *i,
                          const unsigned char e[MTA_ENTROPY_BYTES], void *s,
                          int (*r)(void *, unsigned char *, size_t),
                          int (*w)(void *, const unsigned char *, size_t),
                          struct mta_tls_mailbox *m, const volatile u32 *p) {
    (void)c;(void)i;(void)e;(void)s;(void)r;(void)w;(void)m;(void)p; return 0;
}
int mta_sender_tls_finish_download(int c) { (void)c; return 0; }
u32 mta_tls_main_records(void) { return 0; }
u32 mta_tls_pipelined_records(void) { return 0; }
u32 mta_tls_reply_wait_ms(void) { return 0; }
u32 mta_tls_parallel_pairs(void) { return 0; }
u32 mta_tls_parallel_state(void) { return 0; }
u32 mta_tls_integrity(u32 *o) { *o = 0; return 0; }
int mta_go_start(struct mta_group_owner *o, const struct mta_group *g, int p, volatile struct mta_send_job_report *r) {
    (void)o;(void)g;(void)p;(void)r; return 0;
}
int mta_go_stop(struct mta_group_owner *o) { (void)o; return 1; }
int mta_send_invite(br_sslio_context *c, const struct mta_send_batch *b) { (void)c;(void)b; return 0; }
int mta_send_download(br_sslio_context *s, const struct mta_send_batch *b, mta_photo_read r,
                      mta_photo_consumed c, void *ctx) { (void)s;(void)b;(void)r;(void)c;(void)ctx; return 0; }
int mta_send_confirmed(br_sslio_context *c, const struct mta_send_batch *b) { (void)c;(void)b; return 0; }

#include "send_job_under_test.c"

Z72_TEST(test_gallery_and_mta_reject_fd_32_accept_fd_31) {
    /* fd == 32 is out of bounds for 32-entry TCP_DESCRIPTOR_TABLE (0..31) */
    mock_next_fd = 32;
    mock_bind_calls = 0;
    mock_close_calls = 0;
    Z72_ASSERT_EQ(gallery_open_listener(), -1);
    Z72_ASSERT_EQ(mock_bind_calls, 0);
    Z72_ASSERT_EQ(mock_close_calls, 1);
    Z72_ASSERT_EQ(mock_last_closed_fd, 32);

    mock_next_fd = 32;
    mock_bind_calls = 0;
    mock_close_calls = 0;
    Z72_ASSERT_EQ(listen_on(56000u), -1);
    Z72_ASSERT_EQ(mock_bind_calls, 0);
    Z72_ASSERT_EQ(mock_close_calls, 1);
    Z72_ASSERT_EQ(mock_last_closed_fd, 32);

    /* fd == 31 MUST succeed on both */
    mock_next_fd = 31;
    mock_bind_calls = 0;
    mock_close_calls = 0;
    Z72_ASSERT_EQ(gallery_open_listener(), 31);
    Z72_ASSERT_EQ(mock_bind_calls, 1);
    Z72_ASSERT_EQ(mock_close_calls, 0);

    mock_next_fd = 31;
    mock_bind_calls = 0;
    mock_close_calls = 0;
    Z72_ASSERT_EQ(listen_on(56000u), 31);
    Z72_ASSERT_EQ(mock_bind_calls, 1);
    Z72_ASSERT_EQ(mock_close_calls, 0);
}

int main(void) {
    Z72_RUN(test_gallery_and_mta_reject_fd_32_accept_fd_31);
    return z72_test_summary();
}
"""
            ok, out = _run_c_harness(
                work,
                "fd31",
                harness,
                includes=[work, GALLERY_DIR, MTA_DIR, NET_DIR, bearssl / "inc", bearssl / "src"],
                flags=["-Wno-sign-compare"],
            )
            self.assertTrue(ok, f"Item 5a (fd <= 31) test failed:\n{out}")

    # -----------------------------------------------------------------------
    # Item 5b: send_wire.c (WebSocket control frame <= 125 & JSON numeric/bool fields)
    # -----------------------------------------------------------------------
    def test_05b_send_wire_ws_control_and_json_fields(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-send-wire-") as tmp:
            work = Path(tmp)
            bearssl = _extract_bearssl(work)
            harness = r"""
#include "z72_test.h"
#include "send_wire.h"

static unsigned char rx_buf[2048];
static size_t rx_len = 0, rx_pos = 0;
static unsigned char tx_buf[2048];
static size_t tx_len = 0;

static void io_reset(void) { rx_len = rx_pos = tx_len = 0; }

static void rx_append(const void *p, size_t n) {
    memcpy(rx_buf + rx_len, p, n);
    rx_len += n;
}

static void rx_append_ws_frame(unsigned opcode, int fin, const void *payload, size_t len) {
    unsigned char mask[4] = { 0x37, 0xfa, 0x21, 0x3d };
    unsigned char h[4];
    h[0] = (unsigned char)((fin ? 0x80u : 0u) | (opcode & 15u));
    if (len < 126u) {
        h[1] = (unsigned char)(0x80u | len);
        rx_append(h, 2);
    } else {
        h[1] = 0x80u | 126u;
        h[2] = (unsigned char)(len >> 8);
        h[3] = (unsigned char)(len & 255u);
        rx_append(h, 4);
    }
    rx_append(mask, 4);
    const unsigned char *src = (const unsigned char *)payload;
    for (size_t i = 0; i < len; ++i) {
        unsigned char b = (unsigned char)(src[i] ^ mask[i & 3u]);
        rx_append(&b, 1);
    }
}

int br_sslio_read_all(br_sslio_context *ctx, void *dst, size_t len) {
    (void)ctx;
    if (rx_pos + len > rx_len) return -1;
    memcpy(dst, rx_buf + rx_pos, len);
    rx_pos += len;
    return 0;
}
int br_sslio_write_all(br_sslio_context *ctx, const void *src, size_t len) {
    (void)ctx;
    if (tx_len + len > sizeof(tx_buf)) return -1;
    memcpy(tx_buf + tx_len, src, len);
    tx_len += len;
    return 0;
}
int br_sslio_flush(br_sslio_context *ctx) { (void)ctx; return 0; }
void br_sha1_init(br_sha1_context *c) { (void)c; }
void br_sha1_update(br_sha1_context *c, const void *d, size_t l) { (void)c;(void)d;(void)l; }
void br_sha1_out(const br_sha1_context *c, void *o) { (void)c; memset(o, 0, 20); }
int mta_sender_tls_write_photo(br_sslio_context *io, const void *d, size_t n, const u32 *c) {
    (void)io;(void)d;(void)n;(void)c; return 1;
}

#include "send_wire.c"

Z72_TEST(test_ws_interleaved_ping_100_bytes_after_450_bytes_used) {
    io_reset();
    br_sslio_context io = {0};

    /* Fragment 1: 450 bytes of text (fin = 0) -> used = 450, CONTROL_BYTES - used = 62 */
    char frag1[450];
    memset(frag1, 'A', sizeof(frag1));
    rx_append_ws_frame(1u, 0, frag1, sizeof(frag1));

    /* Interleaved Ping (op = 9, fin = 1) with 100 bytes (> 62, <= 125) */
    unsigned char ping[100];
    for (size_t i = 0; i < sizeof(ping); ++i) ping[i] = (unsigned char)(0x20u + (i % 64u));
    rx_append_ws_frame(9u, 1, ping, sizeof(ping));

    /* Continuation fragment (op = 0, fin = 1) with 10 bytes -> total 460 < 512 */
    const char frag2[] = "0123456789";
    rx_append_ws_frame(0u, 1, frag2, 10u);

    char out[CONTROL_BYTES];
    int ok = read_text(&io, out);
    Z72_ASSERT_EQ(ok, 1);
    Z72_ASSERT_EQ(strlen(out), 460u);
    Z72_ASSERT_EQ(out[0], 'A');
    Z72_ASSERT_EQ(out[459], '9');
    /* Pong (0x8a, 100, payload...) must have been sent */
    Z72_ASSERT_EQ(tx_len, 102u);
    Z72_ASSERT_EQ(tx_buf[0], 0x8au);
    Z72_ASSERT_EQ(tx_buf[1], 100u);
    Z72_ASSERT_MEM_EQ(tx_buf + 2, ping, 100u);
}

Z72_TEST(test_confirmed_tolerates_numeric_boolean_null_fields) {
    struct mta_send_batch batch;
    memset(&batch, 0, sizeof(batch));
    strcpy(batch.task, "0123456789abcdef01234567");
    br_sslio_context io = {0};

    /* 1. Extra integer, negative float/exponent, true, false, null fields */
    const char *msg =
        "action:42:status?{\"taskId\":\"0123456789abcdef01234567\","
        "\"reason\":0,\"progress\":100,\"delta\":-1.5e2,"
        "\"ok\":true,\"retry\":false,\"err\":null,\"type\":1}";
    io_reset();
    rx_append_ws_frame(1u, 1, msg, strlen(msg));
    Z72_ASSERT_EQ(mta_send_confirmed(&io, &batch), 1);

    /* 2. Reject invalid type value (type:2) */
    const char *bad_type =
        "action:43:status?{\"taskId\":\"0123456789abcdef01234567\",\"type\":2,\"reason\":0}";
    io_reset();
    rx_append_ws_frame(1u, 1, bad_type, strlen(bad_type));
    Z72_ASSERT_EQ(mta_send_confirmed(&io, &batch), 0);

    /* 3. Reject malformed token value */
    const char *bad_val =
        "action:44:status?{\"taskId\":\"0123456789abcdef01234567\",\"bad\":trueish,\"type\":1}";
    io_reset();
    rx_append_ws_frame(1u, 1, bad_val, strlen(bad_val));
    Z72_ASSERT_EQ(mta_send_confirmed(&io, &batch), 0);
}

int main(void) {
    Z72_RUN(test_ws_interleaved_ping_100_bytes_after_450_bytes_used);
    Z72_RUN(test_confirmed_tolerates_numeric_boolean_null_fields);
    return z72_test_summary();
}
"""
            ok, out = _run_c_harness(
                work,
                "send_wire",
                harness,
                includes=[MTA_DIR, bearssl / "inc", bearssl / "src"],
            )
            self.assertTrue(ok, f"Item 5b (send_wire.c) test failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
