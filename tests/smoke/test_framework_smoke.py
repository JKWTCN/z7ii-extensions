# SPDX-License-Identifier: MIT
"""Self-test for z72_test_arm.py (ARM compile/objdump/nm/-fstack-usage) and run_tests.py."""

from __future__ import annotations

import os
from pathlib import Path
import sys
import tempfile
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402
import z72_test_arm  # noqa: E402


class TestFrameworkSmoke(unittest.TestCase):
    def test_llvm_discovery(self) -> None:
        llvm_bin = z72_test_arm.find_llvm_bin()
        self.assertTrue(llvm_bin.is_dir())
        for tool in ("clang", "ld.lld", "llvm-objdump", "llvm-nm"):
            self.assertTrue(z72_test_arm.find_tool(tool).is_file())

    def test_arm_compile_disasm_symbols_and_stack_usage(self) -> None:
        snippet = r"""
#include "z72.h"

void smoke_clean_only(const void *ptr) {
    z72_u32 addr = (z72_u32)ptr;
    __asm__ volatile("mcr p15,0,%0,c7,c10,1" :: "r"(addr) : "memory");
}

void smoke_clean_inval(const void *ptr) {
    z72_u32 addr = (z72_u32)ptr;
    __asm__ volatile("mcr p15,0,%0,c7,c14,1" :: "r"(addr) : "memory");
}

void smoke_inval_only(const void *ptr) {
    z72_u32 addr = (z72_u32)ptr;
    __asm__ volatile("mcr p15,0,%0,c7,c6,1" :: "r"(addr) : "memory");
}

void smoke_burst_store(z72_u32 *out) {
    __asm__ volatile("stmia.w %0!, {r3-r6,r8-r10,r12}"
                     : "+r"(out) :: "r3","r4","r5","r6","r8","r9","r10","r12","memory");
}
"""
        res = z72_test_arm.compile_arm_object(snippet, is_code=True, target="slave")

        # Symbols via llvm-nm
        defined = res.defined_symbols()
        for fn in ("smoke_clean_only", "smoke_clean_inval", "smoke_inval_only", "smoke_burst_store"):
            self.assertIn(fn, defined)

        # -fstack-usage extraction
        self.assertIn("smoke_clean_only", res.stack_usage)
        self.assertEqual(res.stack_usage["smoke_clean_only"].bytes, 0)
        self.assertIn("smoke_burst_store", res.stack_usage)
        self.assertGreater(res.stack_usage["smoke_burst_store"].bytes, 0)

        # Per-function CP15 cache-op and burst-store assertions
        self.assertTrue(res.has_instruction(z72_test_arm.ARM_DCCMVAC_RE, "smoke_clean_only"))
        self.assertFalse(res.has_instruction(z72_test_arm.ARM_DCIMVAC_RE, "smoke_clean_only"))

        self.assertTrue(res.has_instruction(z72_test_arm.ARM_DCCIMVAC_RE, "smoke_clean_inval"))
        self.assertFalse(res.has_instruction(z72_test_arm.ARM_DCIMVAC_RE, "smoke_clean_inval"))

        self.assertTrue(res.has_instruction(z72_test_arm.ARM_DCIMVAC_RE, "smoke_inval_only"))
        self.assertTrue(res.has_instruction(z72_test_arm.ARM_STMIA_RE, "smoke_burst_store"))

    def test_arm_main_preset_cortex_a9(self) -> None:
        snippet = """
#include "z72.h"
z72_u32 smoke_add(z72_u32 a, z72_u32 b) { return a + b; }
"""
        res = z72_test_arm.compile_arm_object(snippet, is_code=True, target="main")
        self.assertIn("-mcpu=cortex-a9", res.command)
        self.assertIn("smoke_add", res.defined_symbols())

    def test_c_runner_catches_failing_assertion_and_supports_x86_64(self) -> None:
        toolchain = run_tests.detect_host_toolchain()
        with tempfile.TemporaryDirectory(prefix="z72-smoke-neg-") as tmp:
            work = Path(tmp)
            shim = run_tests.WindowsUcrtShimCache(toolchain, work) if toolchain.kind == "llvm-ucrt" else None

            failing = work / "test_must_fail.c"
            failing.write_text(
                '#include "z72_test.h"\n'
                "Z72_TEST(deliberate_fail) { Z72_ASSERT_EQ(2 + 2, 5); }\n"
                "int main(void) { Z72_RUN(deliberate_fail); return z72_test_summary(); }\n",
                encoding="ascii",
            )
            ok, _, out = run_tests.run_c_test(failing, toolchain, shim, work, timeout=30, arch_override=None)
            self.assertFalse(ok, "Expected failing assertion to return non-zero exit code")
            self.assertIn("FAIL", out)
            self.assertIn("test_must_fail.c:2", out)

            if os.name == "nt" and toolchain.kind == "llvm-ucrt":
                x64_test = work / "test_x64_opt_in.c"
                x64_test.write_text(
                    "/* z72-test: arch=x86_64 */\n"
                    '#include "z72_test.h"\n'
                    "Z72_TEST(ptr64) { Z72_ASSERT_EQ(sizeof(void *), 8u); }\n"
                    "int main(void) { Z72_RUN(ptr64); return z72_test_summary(); }\n",
                    encoding="ascii",
                )
                ok64, _, out64 = run_tests.run_c_test(x64_test, toolchain, shim, work, timeout=30, arch_override=None)
                self.assertTrue(ok64, f"x86_64 opt-in test failed:\n{out64}")

    def test_py_runner_handles_unittest_without_main_and_c_directives(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-smoke-py-") as tmp:
            work = Path(tmp)
            py_no_main = work / "test_no_main.py"
            py_no_main.write_text(
                "import unittest\n"
                "class T(unittest.TestCase):\n"
                "    def test_ok(self):\n"
                "        self.assertEqual(2 * 3, 6)\n",
                encoding="ascii",
            )
            ok, _, out = run_tests.run_py_test(py_no_main, run_tests.build_py_env(), timeout=30)
            self.assertTrue(ok, f"unittest without __main__ failed:\n{out}")

            helper_c = work / "helper.c"
            helper_c.write_text("int z72_helper_add(int a, int b) { return a + b + EXTRA_VAL; }\n", encoding="ascii")
            multi_c = work / "test_multi_tu.c"
            multi_c.write_text(
                "/* z72-test: extra-src=helper.c */\n"
                "/* z72-test: define=EXTRA_VAL=10 */\n"
                '#include "z72_test.h"\n'
                "extern int z72_helper_add(int a, int b);\n"
                "Z72_TEST(multi_tu) { Z72_ASSERT_EQ(z72_helper_add(2, 3), 15); }\n"
                "int main(void) { Z72_RUN(multi_tu); return z72_test_summary(); }\n",
                encoding="ascii",
            )
            toolchain = run_tests.detect_host_toolchain()
            shim = run_tests.WindowsUcrtShimCache(toolchain, work) if toolchain.kind == "llvm-ucrt" else None
            ok_c, _, out_c = run_tests.run_c_test(multi_c, toolchain, shim, work, timeout=30, arch_override=None)
            self.assertTrue(ok_c, f"multi-TU C directive test failed:\n{out_c}")


if __name__ == "__main__":
    unittest.main()
