# SPDX-License-Identifier: MIT
"""Runner for standalone C harness panel_edges_harness.c using write_wrapped_source."""

from __future__ import annotations

from pathlib import Path
import sys
import tempfile
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402
import z72_host_harness  # noqa: E402


class TestPanelEdges(unittest.TestCase):
    def test_panel_worker_and_queue_hook_edges(self) -> None:
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-panel-edges-") as tmp:
            work = Path(tmp)
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/control_panel_battery/panel.c",
                work / "panel_wrapped.c",
                transforms=(
                    ("volatile u8 *s=(volatile u8 *)SNAPSHOT;", "volatile u8 *s=g_snap_mem;"),
                ),
                guard_macros=("WORD", "BYTE", "CALL"),
            )
            z72_host_harness.write_wrapped_source(
                "extensions/sdk/display/display_state.h",
                work / "display_state.h",
                guard_macros=("Z72_DISPLAY_WORD", "Z72_DISPLAY_BYTE"),
            )
            src = Path(__file__).resolve().parent / "panel_edges_harness.c"
            dst = work / "test_panel_edges_run.c"
            dst.write_text(src.read_text(encoding="utf-8"), encoding="utf-8")
            shim = run_tests.WindowsUcrtShimCache(toolchain, work) if toolchain.kind == "llvm-ucrt" else None
            ok, _dt, out = run_tests.run_c_test(
                dst, toolchain, shim, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"panel_edges_harness.c failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
