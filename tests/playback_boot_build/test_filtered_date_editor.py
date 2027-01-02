# SPDX-License-Identifier: MIT
"""Host C + ARM tests for filtered_playback Date Editor i-menu event table (Item 3)."""

from __future__ import annotations

from pathlib import Path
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


def _prepare_filtered_menu_sources(work: Path) -> None:
    for name in ("filter.h", "title_glyphs.h", "date_editor.h"):
        transforms: list[tuple[str, str]] = []
        if name == "date_editor.h":
            transforms = [
                ("WORD(widget+0x88)=0x009202cbu;", "mock_word_write(widget+0x88,0x009202cbu);"),
                ("(const z72_u32 *)DATE_HEADER", "mock_date_header"),
            ]
        z72_host_harness.write_wrapped_source(
            f"extensions/plugins/filtered_playback/{name}",
            work / name,
            transforms=transforms,
        )

    z72_host_harness.write_wrapped_source(
        "extensions/plugins/filtered_playback/menu.c",
        work / "filtered_menu_under_test.c",
        transforms=[
            (
                "#define NATIVE Z72_SWITCH_CALL",
                "#define NATIVE(a,r,...) ((r (*)(__VA_ARGS__))mock_native_call(a))",
            ),
            (
                "#define WORD Z72_SWITCH_WORD",
                "#define WORD(a) mock_word_read(a)",
            ),
            ("(const z72_u32 *)0xb18545fcu", "mock_choice_header"),
        ],
    )


class TestFilteredDateEditor(unittest.TestCase):
    def test_host_c_i_date_events(self) -> None:
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-filter-date-test-") as tmp:
            work = Path(tmp)
            (work / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            _prepare_filtered_menu_sources(work)
            harness = Path(__file__).resolve().parent / "filtered_date_harness.c"
            gen = work / "test_filtered_date_gen.c"
            gen.write_text(harness.read_text(encoding="utf-8"), encoding="utf-8")

            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                gen, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"filtered_playback date_editor harness failed:\n{out}")

    def test_arm_compile_menu_c(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-filter-date-arm-") as tmp:
            inc = Path(tmp)
            (inc / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            res = z72_test_arm.compile_arm_object(
                "extensions/plugins/filtered_playback/menu.c",
                target="main",
                include_dirs=(inc,),
            )
            self.assertIn("filter_menu_ready", res.defined_symbols())


if __name__ == "__main__":
    unittest.main()
