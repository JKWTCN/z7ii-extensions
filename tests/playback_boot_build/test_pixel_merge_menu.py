# SPDX-License-Identifier: MIT
"""Thin wrapper launching tests/playback_boot_build/pixel_merge_menu_harness.c."""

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


class TestPixelMergeMenu(unittest.TestCase):
    def test_host_c_pixel_merge_menu(self) -> None:
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-pm-menu-") as tmp:
            work = Path(tmp)
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/pixel_merge/menu.c",
                work / "pixel_merge_menu_w.c",
                transforms=[
                    ("const z72_u32 *modal=(const z72_u32 *)0xb1853fb4u,*choice=(const z72_u32 *)0xb18545fcu;",
                     "const z72_u32 *modal=g_stock_modal,*choice=g_stock_choice;"),
                    ("const z72_u32 *back=(const z72_u32 *)(Z72_PHOTO_PREVIEW_WIDGETS+6*32);",
                     "const z72_u32 *back=g_preview_widgets;"),
                    ("__aeabi_memcpy4(widget,(const void *)Z72_PHOTO_GRID_WIDGETS,8*sizeof(*widget));",
                     "__aeabi_memcpy4(widget,g_grid_widgets,8*sizeof(*widget));"),
                ],
            )
            harness = Path(__file__).resolve().parent / "pixel_merge_menu_harness.c"
            gen = work / "pixel_merge_menu_gen.c"
            gen.write_text(harness.read_text(encoding="utf-8"), encoding="utf-8")
            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                gen, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"pixel_merge/menu.c host C harness failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
