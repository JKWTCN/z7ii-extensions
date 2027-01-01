# SPDX-License-Identifier: MIT
"""Automated build, hot-TU compiler flags, size, and -fstack-usage budget test (Item 8)."""

from __future__ import annotations

import inspect
from pathlib import Path
import sys
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
for p in (str(TESTS_DIR), str(REPO_ROOT)):
    if p not in sys.path:
        sys.path.insert(0, p)

import z72_test_arm  # noqa: E402
from extensions import build_modules  # noqa: E402
from extensions.tools import module  # noqa: E402
from tools import build_ad_card_host  # noqa: E402

EXPECTED_SLAVE_HOT_TUS = (
    "bird_af/slave.c",
    "aircraft_af/detector.c",
    "vehicle_af/detect.c",
    "people_af/slave.c",
    "pet_af/head.c",
    "pixel_merge/post_slave.c",
    "live_lut/still_jpeg.c",
    "pixel_merge/core/ps_merge.c",
    "pixel_merge/core/ps_align.c",
)

EXPECTED_MAIN_HOT_TUS = (
    "unified_af/unified_af.c",
    "bird_af/bird_af.c",
    "people_af/people.c",
    "aircraft_af/detector.c",
    "vehicle_af/detect.c",
    "core/subject_af.c",
    "pixel_merge/core/ps_merge.c",
    "pixel_merge/core/ps_align.c",
    "pixel_merge/core/ps_dng.c",
    "pixel_merge/output.c",
    "live_lut/master_grain.c",
    "skin_softening/filter.c",
    "movie_open_gate/movie_open_gate.c",
)

# Tight per-function stack budgets audited against -Os baselines (zero dynamic stack).
# All hot compute TU functions stay <= 1280 B except two pre-existing large worker frames
# whose -O3 stack size is identical to -Os (people.c:worker=3048B, ps_merge.c:mg_peer_worker=5768B).
DEFAULT_HOT_TU_STACK_LIMIT = 1280
EXPLICIT_FUNC_STACK_LIMITS = {
    ("MAIN", "people_af/people.c", "worker"): 3200,
    ("SLAVE", "pixel_merge/core/ps_merge.c", "mg_peer_worker"): 6000,
}


class TestBuildHotTus(unittest.TestCase):
    def test_module_build_supports_stack_usage_report(self) -> None:
        sig = inspect.signature(module.build)
        self.assertIn(
            "stack_usage",
            sig.parameters,
            "extensions/tools/module.py:build() should support optional stack_usage=True reporting",
        )

    def test_build_modules_declares_hot_tu_flags(self) -> None:
        self.assertTrue(
            hasattr(build_modules, "MAIN_HOT_SOURCE_FLAGS"),
            "extensions/build_modules.py must declare MAIN_HOT_SOURCE_FLAGS",
        )
        self.assertTrue(
            hasattr(build_modules, "SLAVE_HOT_SOURCE_FLAGS"),
            "extensions/build_modules.py must declare SLAVE_HOT_SOURCE_FLAGS",
        )

        main_flags = {
            Path(k).as_posix(): tuple(v)
            for k, v in dict(build_modules.MAIN_HOT_SOURCE_FLAGS).items()
        }
        slave_flags = {
            Path(k).as_posix(): tuple(v)
            for k, v in dict(build_modules.SLAVE_HOT_SOURCE_FLAGS).items()
        }

        for rel in EXPECTED_MAIN_HOT_TUS:
            matches = [v for k, v in main_flags.items() if k.endswith("/" + rel) or k == rel]
            self.assertTrue(matches, f"Missing MAIN hot TU flags for {rel}")
            flags = matches[0]
            self.assertIn("-mcpu=cortex-a7", flags, f"Main hot TU {rel} missing -mcpu=cortex-a7")
            self.assertTrue(
                "-O3" in flags or "-O2" in flags,
                f"Main hot TU {rel} must enable -O3 (or documented -O2 fallback), got {flags}",
            )
            if rel.endswith("movie_open_gate.c"):
                self.assertIn(
                    "-fomit-frame-pointer",
                    flags,
                    "movie_open_gate.c MUST preserve -fomit-frame-pointer for r7 register list",
                )

        for rel in EXPECTED_SLAVE_HOT_TUS:
            matches = [v for k, v in slave_flags.items() if k.endswith("/" + rel) or k == rel]
            self.assertTrue(matches, f"Missing SLAVE hot TU flags for {rel}")
            flags = matches[0]
            self.assertTrue(
                "-O3" in flags or "-O2" in flags,
                f"Slave hot TU {rel} must enable -O3 (or documented -O2 fallback), got {flags}",
            )

    def test_full_build_sizes_and_hot_tu_stack_budgets(self) -> None:
        # Ensure LLVM bin is on PATH for subprocess clang/ld.lld inside module.build
        import os
        old_path = os.environ.get("PATH", "")
        os.environ["PATH"] = z72_test_arm.llvm_env()["PATH"]
        try:
            main_img, main_rep = build_modules.build(stack_usage=True)
            slave_img, slave_rep = build_modules.build_slave(stack_usage=True)
            host_img, host_rep = build_ad_card_host.build_card_host()
        finally:
            os.environ["PATH"] = old_path

        # Size and RAM limits
        self.assertLessEqual(len(main_img), module.MAX_FILE)
        self.assertLessEqual(main_rep["image_bytes"] + main_rep["bss_bytes"], build_modules.MAIN_CARD_MEMORY)
        self.assertLessEqual(len(slave_img), module.MAX_FILE)
        slave_staging = (len(slave_img) + 63) & ~63
        self.assertLessEqual(
            slave_rep["image_bytes"] + slave_rep["bss_bytes"] + slave_staging,
            15 << 20,
        )
        self.assertLessEqual(len(host_img), module.MAX_FILE)
        self.assertGreater(host_rep["image_bytes"], 0)

        # Stack usage audit across every hot TU (Main & Slave)
        self.assertIn("stack_usage", main_rep)
        self.assertIn("stack_usage", slave_rep)

        def check_hot_stacks(report: dict, expected_rel_paths: tuple[str, ...], label: str) -> None:
            su_by_file: dict[str, dict[str, tuple[int, str]]] = report["stack_usage"]
            for rel in expected_rel_paths:
                matched_files = [
                    (k, v) for k, v in su_by_file.items()
                    if Path(k).as_posix().endswith("/" + rel) or Path(k).as_posix() == rel
                ]
                self.assertTrue(matched_files, f"[{label}] Missing -fstack-usage entry for hot TU {rel}")
                for fname, funcs in matched_files:
                    for fn, (nbytes, qual) in funcs.items():
                        self.assertNotIn(
                            "dynamic",
                            qual,
                            f"[{label}] {rel}:{fn} uses unbounded dynamic stack ({nbytes}B {qual})",
                        )
                        limit = EXPLICIT_FUNC_STACK_LIMITS.get((label, rel, fn), DEFAULT_HOT_TU_STACK_LIMIT)
                        self.assertLessEqual(
                            nbytes,
                            limit,
                            f"[{label}] {rel}:{fn} stack frame {nbytes}B exceeds {limit}B budget",
                        )

        check_hot_stacks(main_rep, EXPECTED_MAIN_HOT_TUS, "MAIN")
        check_hot_stacks(slave_rep, EXPECTED_SLAVE_HOT_TUS, "SLAVE")


if __name__ == "__main__":
    unittest.main()
