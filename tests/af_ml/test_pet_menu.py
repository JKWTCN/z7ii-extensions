# SPDX-License-Identifier: MIT
"""Thin wrapper launching tests/af_ml/pet_menu_harness.c with line-mapped pet_af/menu.c."""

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


class TestPetMenu(unittest.TestCase):
    def test_host_c_pet_menu(self) -> None:
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-pet-menu-") as tmp:
            work = Path(tmp)
            z72_host_harness.write_wrapped_source(
                "extensions/plugins/pet_af/menu.c",
                work / "pet_menu_wrapped.c",
                transforms=[
                    ("const u32 *stock = (const void *)0xb18545fcu;", "const u32 *stock = g_stock_header;"),
                    ("copy(mode_page.callbacks, (const void *)0x10969c14u,", "copy(mode_page.callbacks, g_stock_callbacks,"),
                ],
            )
            harness = Path(__file__).resolve().parent / "pet_menu_harness.c"
            gen = work / "pet_menu_gen.c"
            gen.write_text(harness.read_text(encoding="utf-8"), encoding="utf-8")
            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                gen, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"pet_af/menu.c host C harness failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
