# SPDX-License-Identifier: MIT
"""Host C + ARM tests for dng_playback deferred refresh & hook install (Item 5)."""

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


def _prepare_dng_source(work: Path) -> None:
    src = (REPO_ROOT / "extensions/plugins/dng_playback/dng.c").read_text(encoding="utf-8")
    (work / "dng_playback.h").write_text(
        (REPO_ROOT / "extensions/plugins/dng_playback/dng_playback.h").read_text(encoding="utf-8"),
        encoding="utf-8",
    )
    # Replace ARM naked trampolines with simple C stubs for host execution
    src = re.sub(
        r"__attribute__\(\(naked\)\)\s+static void (\w+)\(void\)\r?\n\{.*?\r?\n\}",
        r"static void \1(void) {}",
        src,
        flags=re.DOTALL,
    )
    src = src.replace(
        "#define NATIVE(a,r,...) ((r (*)(__VA_ARGS__))(a))",
        "#define NATIVE(a,r,...) ((r (*)(__VA_ARGS__))mock_dng_native(a))",
        1,
    )
    resets = []
    for sym in ("hook_failed", "hook_lock", "refreshed_cards"):
        if re.search(rf"\b{sym}\b", src):
            resets.append(f"    {sym} = 0;")
    src += "\nstatic void harness_reset_extra(void)\n{\n" + "\n".join(resets) + "\n}\n"
    (work / "dng_under_test.c").write_text(src, encoding="utf-8")


class TestDngPlayback(unittest.TestCase):
    def test_host_c_deferred_refresh(self) -> None:
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-dng-test-") as tmp:
            work = Path(tmp)
            (work / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            _prepare_dng_source(work)
            harness = Path(__file__).resolve().parent / "dng_harness.c"
            gen = work / "test_dng_gen.c"
            gen.write_text(harness.read_text(encoding="utf-8"), encoding="utf-8")

            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                gen, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"dng_playback host C harness failed:\n{out}")

    def test_arm_compile_dng_c(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-dng-arm-") as tmp:
            inc = Path(tmp)
            (inc / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            res = z72_test_arm.compile_arm_object(
                "extensions/plugins/dng_playback/dng.c",
                target="main",
                include_dirs=(inc,),
            )
            self.assertIn("dng_playback_refresh", res.defined_symbols())
            self.assertIn("dng_playback_ready", res.defined_symbols())


if __name__ == "__main__":
    unittest.main()
