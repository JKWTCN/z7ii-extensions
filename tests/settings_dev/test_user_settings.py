# SPDX-License-Identifier: MIT
"""Host C + ARM tests for extensions/sdk/settings/user_settings.c."""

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


def _transform_user_settings(src: str) -> str:
    old_call = "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))"
    assert old_call in src, "Expected CALL macro in user_settings.c"
    src = src.replace(old_call, "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))", 1)

    # Replace naked ARM trampoline with a C call through harness_call(0x103e3e38u),
    # preserving newline count so line attribution stays 1:1.
    asm_re = re.compile(
        r"__attribute__\(\(naked\)\)\s+static u32 native_reset_other\([^\n]*\)\r?\n\{.*?\r?\n\}",
        re.DOTALL,
    )

    def _repl_trampoline(match: re.Match[str]) -> str:
        nl = match.group(0).count("\n")
        return "static u32 native_reset_other(u32 slot) { return CALL(0x103e3e38u,u32,u32)(slot); }" + ("\n" * nl)

    src, count = asm_re.subn(_repl_trampoline, src, count=1)
    assert count == 1, "Expected native_reset_other naked asm trampoline in user_settings.c"

    # Allow event-driven flush_worker (when present) to exit cleanly on blocking wait in host tests.
    if "static void flush_worker(void *unused)" in src:
        src = src.replace(
            "    for (;;) {\n        u32 bits=0;\n        CALL(0x103610dbu,void,u32 *,u32,u32 *)(&flush_event,1u,&bits);",
            "    for (; !worker_stop_requested;) {\n        u32 bits=0;\n        CALL(0x103610dbu,void,u32 *,u32,u32 *)(&flush_event,1u,&bits); if (worker_stop_requested) break;",
            1,
        )

    # Append helper to reset extra statics after the real file lines so lines 1..N stay aligned.
    resets = []
    for sym in (
        "pending_count",
        "reset_retry_after",
        "has_regular_snapshot",
        "flush_event",
        "flush_worker_state",
    ):
        if re.search(rf"\b{sym}\b", src):
            resets.append(f"    {sym} = 0;")
    if "flush_control" in src:
        resets.append("    memset(flush_control, 0, sizeof(flush_control));")
    src += "\nstatic void harness_reset_extra(void)\n{\n" + "\n".join(resets) + "\n}\n"
    return src


def _prepare_user_settings_source(dest: Path) -> None:
    z72_host_harness.write_wrapped_source(
        "extensions/sdk/settings/user_settings.c",
        dest,
        transforms=(_transform_user_settings,),
    )


class TestUserSettings(unittest.TestCase):
    def test_host_c_behavior(self) -> None:
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-user-settings-test-") as tmp:
            work = Path(tmp)
            (work / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 2u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            _prepare_user_settings_source(work / "user_settings_under_test.c")
            harness_src = (Path(__file__).resolve().parent / "user_settings_harness.c").read_text(
                encoding="utf-8"
            )
            harness_file = work / "test_user_settings_gen.c"
            harness_file.write_text(harness_src, encoding="utf-8")

            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                harness_file, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"user_settings host C harness failed:\n{out}")

    def test_arm_compile_and_stack_usage(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-user-settings-arm-") as tmp:
            inc = Path(tmp)
            (inc / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            res = z72_test_arm.compile_arm_object(
                "extensions/sdk/settings/user_settings.c",
                target="main",
                include_dirs=(inc,),
            )
            self.assertIn("z72_user_settings_update", res.stack_usage)
            self.assertIn("z72_user_settings_finish_resets", res.stack_usage)
            self.assertLessEqual(res.stack_usage["z72_user_settings_update"].bytes, 256)


if __name__ == "__main__":
    unittest.main()
