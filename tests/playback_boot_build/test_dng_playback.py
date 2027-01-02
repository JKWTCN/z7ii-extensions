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
import z72_host_harness  # noqa: E402
import z72_test_arm  # noqa: E402


def _prepare_dng_source(work: Path) -> None:
    z72_host_harness.write_wrapped_source(
        "extensions/plugins/dng_playback/dng_playback.h",
        work / "dng_playback.h",
    )

    def _strip_naked(text: str) -> str:
        def _rep(match: re.Match[str]) -> str:
            repl = f"static void {match.group(1)}(void) {{}}"
            orig_nl = match.group(0).count("\n")
            return repl + ("\n" * orig_nl)

        return re.sub(
            r"__attribute__\(\(naked\)\)\s+static void (\w+)\(void\)\n\{.*?\n\}",
            _rep,
            text,
            flags=re.DOTALL,
        )

    def _append_reset(text: str) -> str:
        resets = []
        for sym in ("hook_failed", "hook_lock", "refreshed_cards"):
            if re.search(rf"\b{sym}\b", text):
                resets.append(f"{sym} = 0;")
        return text + "static void harness_reset_extra(void) { " + " ".join(resets) + " }\n"

    z72_host_harness.write_wrapped_source(
        "extensions/plugins/dng_playback/dng.c",
        work / "dng_under_test.c",
        transforms=[
            _strip_naked,
            (
                "#define NATIVE(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                "#define NATIVE(a,r,...) ((r (*)(__VA_ARGS__))mock_dng_native(a))",
            ),
            ("(u32 (*)(u32,unsigned char *))NATIVE_ENTRY", "(u32 (*)(u32,unsigned char *))mock_dng_native(NATIVE_ENTRY)"),
            ("((u32 (*)(const u32 *))NATIVE_PARSE)", "((u32 (*)(const u32 *))mock_dng_native(NATIVE_PARSE))"),
            ("((void (*)(unsigned char *,u32))NATIVE_ADD_TYPE)", "((void (*)(unsigned char *,u32))mock_dng_native(NATIVE_ADD_TYPE))"),
            ("((u32 (*)(u32))NATIVE_FIRST)", "((u32 (*)(u32))mock_dng_native(NATIVE_FIRST))"),
            ("((const char *(*)(u32))NATIVE_NAME)", "((const char *(*)(u32))mock_dng_native(NATIVE_NAME))"),
            ("((u32 (*)(u32,void *,u32 *))0x105072ef)", "((u32 (*)(u32,void *,u32 *))mock_dng_native(0x105072efu))"),
            ("((u32 (*)(const u32 *))NATIVE_ROOT)", "((u32 (*)(const u32 *))mock_dng_native(NATIVE_ROOT))"),
            ("((int (*)(char *,const char *,...))NATIVE_PRINT)", "((int (*)(char *,const char *,...))mock_dng_native(NATIVE_PRINT))"),
            ("((u32 (*)(u32))NATIVE_BAR_HIDDEN)", "((u32 (*)(u32))mock_dng_native(NATIVE_BAR_HIDDEN))"),
            ("((void (*)(u32,u32,char *))NATIVE_SIZE_TEXT)", "((void (*)(u32,u32,char *))mock_dng_native(NATIVE_SIZE_TEXT))"),
            _append_reset,
        ],
    )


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
