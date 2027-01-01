# SPDX-License-Identifier: MIT
"""Host C + ARM disassembly tests for host/dev_restart.c and host/dev_pair.c."""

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
import z72_test_arm  # noqa: E402


def _run_preprocessed_harness(
    source_rel: str,
    under_test_name: str,
    harness_name: str,
    replacements: list[tuple[str, str]],
) -> tuple[bool, str]:
    toolchain = run_tests.detect_host_toolchain(default_arch="i686")
    with tempfile.TemporaryDirectory(prefix="z72-dev-host-test-") as tmp:
        work = Path(tmp)
        src = (REPO_ROOT / source_rel).read_text(encoding="utf-8")
        for old, new in replacements:
            if old in src:
                src = src.replace(old, new)
        (work / under_test_name).write_text(src, encoding="utf-8")
        harness_src = (Path(__file__).resolve().parent / harness_name).read_text(encoding="utf-8")
        harness_file = work / f"test_{harness_name}"
        harness_file.write_text(harness_src, encoding="utf-8")

        shim_cache = (
            run_tests.WindowsUcrtShimCache(toolchain, work)
            if toolchain.kind == "llvm-ucrt"
            else None
        )
        ok, _dt, out = run_tests.run_c_test(
            harness_file, toolchain, shim_cache, work, timeout=30, arch_override="i686"
        )
        return ok, out


class TestDevHost(unittest.TestCase):
    def test_dev_restart_host_c(self) -> None:
        ok, out = _run_preprocessed_harness(
            "host/dev_restart.c",
            "dev_restart_under_test.c",
            "dev_restart_harness.c",
            [
                (
                    "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                    "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
                ),
                (
                    "#define WORD(a) (*(volatile u32 *)(a))",
                    "#define WORD(a) (*(volatile u32 *)harness_memory((uintptr_t)(a)))",
                ),
                (
                    "#define BYTE(a) (*(volatile u8 *)(a))",
                    "#define BYTE(a) (*(volatile u8 *)harness_memory((uintptr_t)(a)))",
                ),
                (
                    "for (;;)",
                    "for (; !worker_stop_code;)",
                ),
            ],
        )
        self.assertTrue(ok, f"dev_restart host C harness failed:\n{out}")

    def test_dev_pair_host_c(self) -> None:
        ok, out = _run_preprocessed_harness(
            "host/dev_pair.c",
            "dev_pair_under_test.c",
            "dev_pair_harness.c",
            [
                (
                    "#define NATIVE(a,result,...) ((result (*)(__VA_ARGS__))(a))",
                    "#define NATIVE(a,result,...) ((result (*)(__VA_ARGS__))harness_call(a))",
                ),
                (
                    "#define WORD(a) (*(volatile u32 *)(a))",
                    "#define WORD(a) (*(volatile u32 *)harness_memory(a))",
                ),
            ],
        )
        self.assertTrue(ok, f"dev_pair host C harness failed:\n{out}")

    def test_dev_pair_usb_active_fast_path_arm(self) -> None:
        """Verify z72_dev_usb_active branches around ldrex/strex when RESET_UPLOAD is clear."""
        res = z72_test_arm.compile_arm_object("host/dev_pair.c", target="card_host")
        asm = res.function_disasm("z72_dev_usb_active")
        self.assertTrue(asm, "Missing z72_dev_usb_active disassembly")
        # A branch must precede ldrex so common PTP events do not execute exclusive RMW.
        ldrex_pos = asm.find("ldrex")
        self.assertNotEqual(ldrex_pos, -1, f"Expected ldrex in slow path:\n{asm}")
        prefix = asm[:ldrex_pos]
        self.assertRegex(
            prefix,
            re.compile(r"\b(b(?:eq|ne|pl|mi)|cbz|cbnz)\b"),
            f"Expected conditional branch before ldrex in z72_dev_usb_active:\n{asm}",
        )

    def test_dev_restart_arm_stack_and_symbols(self) -> None:
        res = z72_test_arm.compile_arm_object("host/dev_restart.c", target="card_host")
        self.assertIn("z72_restart_ready", res.stack_usage)
        self.assertIn("z72_restart_request", res.stack_usage)
        self.assertLessEqual(res.stack_usage["z72_restart_ready"].bytes, 128)


if __name__ == "__main__":
    unittest.main()
