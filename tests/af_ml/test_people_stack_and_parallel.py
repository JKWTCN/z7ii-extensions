# SPDX-License-Identifier: MIT
"""Red -> Green tests for People AF:
- Item 1: 8 KB worker stack overflow risk in people_af/people.c (ARM -fstack-usage).
- Item 2: Permanent dual-core disable on 32ms timeout + immediate 1ms join sleep
          in people_af/parallel.h (host execution + ARM disassembly).
"""

from __future__ import annotations

import ctypes
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import threading
import time
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import z72_test_arm  # noqa: E402


def _compile_host_dll(c_source: str, work: Path, name: str,
                      include_dirs: tuple[Path, ...] = ()) -> Path:
    clang = str(z72_test_arm.find_tool("clang"))
    src = work / f"{name}.c"
    dll = work / (f"{name}.dll" if os.name == "nt" else f"{name}.so")
    src.write_text(c_source, encoding="utf-8")
    if os.name == "nt":
        cmd = [
            clang, "--target=x86_64-pc-windows-msvc",
            "-ffreestanding", "-nostdlibinc", "-fno-builtin", "-O2",
            "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
            "-fuse-ld=lld", "-nostdlib", "-Wl,/dll,/noentry",
            *[f"-I{d}" for d in include_dirs],
            str(src), "-o", str(dll),
        ]
    else:
        cmd = [
            clang, "-ffreestanding", "-fno-builtin", "-O2",
            "-fPIC", "-shared", "-nostdlib",
            "-D__declspec(x)=__attribute__((visibility(\"default\")))",
            "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
            *[f"-iquote{d}" for d in include_dirs],
            str(src), "-o", str(dll),
        ]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0:
        raise AssertionError(f"Host DLL compile failed:\n{' '.join(cmd)}\n{proc.stderr}")
    return dll


def _free_dll(dll: ctypes.CDLL) -> None:
    if os.name == "nt":
        k32 = ctypes.WinDLL("kernel32", use_last_error=True)
        k32.FreeLibrary.argtypes = [ctypes.c_void_p]
        k32.FreeLibrary.restype = ctypes.c_int
        k32.FreeLibrary(dll._handle)


class TestPeopleStackAndParallel(unittest.TestCase):
    def test_item1_people_worker_arm_stack_usage(self) -> None:
        """Item 1: worker/portrait_refresh/localize must not put 2312B eye input on 8KB stack."""
        res = z72_test_arm.compile_arm_object(
            "extensions/plugins/people_af/people.c",
            target="main",
            defines=("Z72_BIRD_S4",),
            include_dirs=(
                REPO_ROOT / "extensions/plugins/people_af",
                REPO_ROOT / "extensions/plugins/bird_af",
            ),
        )
        # Sum worst-case worker call chain (worker -> portrait_refresh -> localize,
        # accounting for compiler inlining at -Os).
        worker_chain = {}
        for fn in ("search_worker", "eye_worker", "worker", "portrait_refresh", "localize", "find_person"):
            if fn in res.stack_usage:
                worker_chain[fn] = res.stack_usage[fn].bytes
        total_chain = sum(
            worker_chain.get(fn, 0)
            for fn in ("worker", "portrait_refresh", "localize")
        )
        max_frame = max(worker_chain.values()) if worker_chain else 0
        # Unfixed: localize alone is >= 2344 B (and worker chain >= 2850 B) on an 8192 B stack!
        # Fixed: eye_input lives in struct people_lane (BSS), keeping every worker-chain frame <= 512 B
        # and total worker -> portrait_refresh -> localize stack <= 1024 B.
        self.assertLessEqual(
            max_frame, 512,
            f"people_af worker stack frame too large for 8KB task stack: {worker_chain}",
        )
        self.assertLessEqual(
            total_chain, 1024,
            f"people_af worker call-chain stack too large: total={total_chain}B, frames={worker_chain}",
        )

    def test_item2_parallel_timeout_recovery_and_spin_before_sleep(self) -> None:
        """Item 2: 32ms timeout must NOT poison people_rows.id=-1, and join must spin before sleeping 1ms."""
        import z72_host_harness

        def _stub_people_half(text: str) -> str:
            repl = "static void people_half(unsigned layer, unsigned lower, const unsigned char *pixels) { mock_people_half(layer, lower, pixels); }"
            def _rep(match: re.Match[str]) -> str:
                return repl + ("\n" * match.group(0).count("\n"))

            return re.sub(
                r"static void people_half\(unsigned layer, unsigned lower, const unsigned char \*pixels\)\s*\{.*?\n\}",
                _rep,
                text,
                count=1,
                flags=re.DOTALL,
            )

        with tempfile.TemporaryDirectory(prefix="z72-people-parallel-") as tmp:
            work = Path(tmp)
            # Minimal 64-bit-friendly stub for subject_af_slave_task.h (only used for task descriptor).
            (work / "subject_af_slave_task.h").write_text(
                "#ifndef Z72_SUBJECT_AF_SLAVE_TASK_H\n"
                "#define Z72_SUBJECT_AF_SLAVE_TASK_H\n"
                "struct z72_af_slave_task { void (*entry)(void); unsigned affinity; };\n"
                "#define Z72_AF_SLAVE_TASK(fn, aff) { (fn), (aff) }\n"
                "#endif\n",
                encoding="utf-8",
            )
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/people_af/parallel.h",
                work / "parallel_under_test.h",
                transforms=[
                    (
                        "#define PEOPLE_RTOS(addr,...) ((int (*)(__VA_ARGS__))(addr))",
                        "#define PEOPLE_RTOS(addr,...) mock_rtos_##addr",
                    ),
                    (
                        '        __asm__ volatile("" ::: "memory");',
                        "        mock_on_spin_yield();",
                    ),
                    _stub_people_half,
                ],
            )

            harness = r"""
#include <stdint.h>

enum { FACE_IMAGE_WIDTH = 384, FACE_IMAGE_HEIGHT = 256 };
typedef uint32_t bird_word;
static struct {
    struct {
        struct { int16_t s4_a[64 * 96 * 16]; } scratch;
        struct { int16_t s4_b[64 * 96 * 16]; } main;
    } s1;
} people_ts_ws;
uint32_t z72_subject_af_slave_ws_busy = 0;

static volatile int g_wup_calls = 0;
static volatile int g_last_wup_id = 0;
static volatile int g_dly_calls = 0;
static volatile int g_spin_yields = 0;
static volatile int g_release_on_spin = 0;
static volatile int g_half0_done = 0;
static volatile int g_helper_ready = 0;
static volatile int g_helper_claimed = 0;

static void mock_people_half(unsigned layer, unsigned lower, const unsigned char *pixels)
{
    (void)layer; (void)pixels;
    if (lower == 0u) {
        /* Wait until helper thread has deterministically claimed ROWS_RUNNING
         * (simulating Core 1 picking up work while Core 0 computes upper half). */
        if (__atomic_load_n(&g_helper_ready, __ATOMIC_ACQUIRE)) {
            while (!__atomic_load_n(&g_helper_claimed, __ATOMIC_ACQUIRE)) {}
        }
        __atomic_store_n(&g_half0_done, 1, __ATOMIC_RELEASE);
    }
}

static void mock_on_spin_yield(void);
static int mock_rtos_0x1003edd0u(int tmout) { (void)tmout; return 0; }
static int mock_rtos_0x1003bc3cu(const void *task) { (void)task; return 7; }
static int mock_rtos_0x1003c2f0u(int id, unsigned arg) { (void)id; (void)arg; return 0; }
static int mock_rtos_0x1003f000u(int id)
{
    g_wup_calls++;
    g_last_wup_id = id;
    return 0;
}
static int mock_rtos_0x10036009u(unsigned ms)
{
    (void)ms;
    __atomic_add_fetch(&g_dly_calls, 1, __ATOMIC_RELAXED);
    return 0;
}

#include "parallel_under_test.h"

static void mock_on_spin_yield(void)
{
    int n = __atomic_add_fetch(&g_spin_yields, 1, __ATOMIC_RELAXED);
    if (__atomic_load_n(&g_release_on_spin, __ATOMIC_ACQUIRE) && n == 16) {
        __atomic_store_n(&z72_subject_af_slave_ws_busy, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&people_rows.state, ROWS_IDLE, __ATOMIC_RELEASE);
    }
}

__declspec(dllexport) void reset_state(int id, unsigned state)
{
    people_rows.id = id;
    people_rows.state = state;
    people_rows.layer = 0;
    z72_subject_af_slave_ws_busy = 0;
    g_wup_calls = 0;
    g_last_wup_id = 0;
    g_dly_calls = 0;
    g_spin_yields = 0;
    g_release_on_spin = 0;
    g_half0_done = 0;
    g_helper_ready = 0;
    g_helper_claimed = 0;
}

__declspec(dllexport) void set_release_on_spin(int enable)
{
    __atomic_store_n(&g_spin_yields, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_release_on_spin, enable, __ATOMIC_RELEASE);
}

__declspec(dllexport) void set_helper_running(void)
{
    __atomic_store_n(&g_helper_ready, 1, __ATOMIC_RELEASE);
    unsigned expected = ROWS_READY;
    while (!__atomic_compare_exchange_n(&people_rows.state, &expected, ROWS_RUNNING, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        expected = ROWS_READY;
    }
    __atomic_store_n(&g_helper_claimed, 1, __ATOMIC_RELEASE);
}

__declspec(dllexport) void wait_helper_ready(void)
{
    while (!__atomic_load_n(&g_helper_ready, __ATOMIC_ACQUIRE)) {}
}

__declspec(dllexport) void run_fast_helper(void)
{
    set_helper_running();
    while (!__atomic_load_n(&g_half0_done, __ATOMIC_ACQUIRE)) {}
}

__declspec(dllexport) void force_helper_idle(void)
{
    __atomic_store_n(&z72_subject_af_slave_ws_busy, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&people_rows.state, ROWS_IDLE, __ATOMIC_RELEASE);
}

static unsigned char g_pixels[FACE_IMAGE_WIDTH * FACE_IMAGE_HEIGHT];

__declspec(dllexport) int run_split(void)
{
    g_wup_calls = 0;
    g_dly_calls = 0;
    g_half0_done = 0;
    int rc = people_parallel_split(1u, g_pixels);
    __atomic_store_n(&g_helper_ready, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&g_helper_claimed, 0, __ATOMIC_RELEASE);
    return rc;
}

__declspec(dllexport) int get_rows_id(void) { return people_rows.id; }
__declspec(dllexport) unsigned get_rows_state(void) { return __atomic_load_n(&people_rows.state, __ATOMIC_ACQUIRE); }
__declspec(dllexport) int get_wup_calls(void) { return g_wup_calls; }
__declspec(dllexport) int get_dly_calls(void) { return g_dly_calls; }
__declspec(dllexport) int get_spin_yields(void) { return g_spin_yields; }
__declspec(dllexport) uint32_t get_ws_busy(void) { return __atomic_load_n(&z72_subject_af_slave_ws_busy, __ATOMIC_ACQUIRE); }
"""
            dll_path = _compile_host_dll(
                harness, work, "people_parallel_test",
                include_dirs=(work, REPO_ROOT / "extensions/sdk/core", REPO_ROOT / "extensions/sdk/abi"),
            )
            dll = ctypes.CDLL(str(dll_path))
            try:
                # --- Subtest 2a: 32ms timeout must NOT poison people_rows.id = -1 ---
                dll.reset_state(7, 0)
                t = threading.Thread(target=dll.set_helper_running)
                t.start()
                dll.wait_helper_ready()
                rc = dll.run_split()
                t.join(timeout=2.0)
                self.assertEqual(rc, 0, "Expected split to time out and return 0")
                self.assertEqual(dll.get_dly_calls(), 32, "Expected 32 x 1ms sleeps before timeout")
                self.assertEqual(dll.get_spin_yields(), 4096, "Expected full PEOPLE_JOIN_SPINS before sleeping")
                self.assertEqual(
                    dll.get_rows_id(), 7,
                    f"Bug 2a reproduced: 32ms timeout permanently poisoned people_rows.id={dll.get_rows_id()}!",
                )
                self.assertEqual(dll.get_ws_busy(), 1, "Timed-out helper must keep unified workspace busy")

                # Helper finishes late -> state returns to ROWS_IDLE -> next frame resumes dual-core!
                dll.force_helper_idle()
                self.assertEqual(dll.get_rows_state(), 0)
                self.assertEqual(dll.get_ws_busy(), 0)

                # --- Subtest 2b: Deterministic spin-before-sleep join (zero scheduling flake) ---
                dll.set_release_on_spin(1)
                t2 = threading.Thread(target=dll.run_fast_helper)
                t2.start()
                dll.wait_helper_ready()
                rc2 = dll.run_split()
                t2.join(timeout=2.0)
                self.assertEqual(rc2, 1, "Expected split to succeed after recovery")
                self.assertGreaterEqual(dll.get_wup_calls(), 1, "Dual-core helper must still be woken after recovery")
                self.assertEqual(dll.get_spin_yields(), 16, "Expected deterministic join on spin #16")
                self.assertEqual(
                    dll.get_dly_calls(), 0,
                    f"Perf 2b reproduced: join immediately called tk_dly_tsk(1) ({dll.get_dly_calls()} times) "
                    "instead of spinning briefly!",
                )
            finally:
                _free_dll(dll)

    def test_item2_arm_emits_yield_in_slave(self) -> None:
        """Item 2 ARM check: people_af/slave.c must emit yield in spin-join before sleeping."""
        res = z72_test_arm.compile_arm_object(
            "extensions/plugins/people_af/slave.c",
            target="slave",
            defines=("Z72_BIRD_S4",),
            include_dirs=(
                REPO_ROOT / "extensions/plugins/people_af",
                REPO_ROOT / "extensions/plugins/bird_af",
            ),
        )
        self.assertTrue(
            res.has_instruction(r"\byield\b"),
            "Expected ARM 'yield' instruction in people_parallel_split brief spin loop",
        )


if __name__ == "__main__":
    unittest.main()
