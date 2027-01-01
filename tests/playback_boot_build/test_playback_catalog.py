# SPDX-License-Identifier: MIT
"""Host C + ARM tests for playback_catalog.c count_filtered caching (Item 6)."""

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


def _prepare_catalog_source(work: Path) -> None:
    src = (REPO_ROOT / "extensions/sdk/playback/playback_catalog.c").read_text(encoding="utf-8")
    src = src.replace(
        "#define NATIVE(a,r,...) ((r (*)(__VA_ARGS__))(a))",
        "#define NATIVE(a,r,...) ((r (*)(__VA_ARGS__))mock_catalog_native(a))",
        1,
    )
    src = src.replace("#define WORD(a) (*(volatile z72_u32 *)(a))", "#define WORD(a) mock_word(a)", 1)
    src = src.replace("#define BYTE(a) (*(volatile unsigned char *)(a))", "#define BYTE(a) mock_byte(a)", 1)
    src = re.sub(
        r"__attribute__\(\(naked\)\)\s+static z72_u32 initial_ordinal\([^\n]*\)\s*\{[^}]*\}",
        "static z72_u32 initial_ordinal(z72_u32 id) { return ordinal_in_mode(id, 1); }",
        src,
        count=1,
    )
    resets = []
    for sym in ("count_cache", "count_cache_next", "count_request_gen", "count_mutation_gen"):
        if re.search(rf"\b{sym}\b", src):
            if sym == "count_cache":
                resets.append("    memset(count_cache, 0, sizeof(count_cache));")
            else:
                resets.append(f"    {sym} = 0;")
    src += "\nstatic void harness_reset_extra(void)\n{\n" + "\n".join(resets) + "\n}\n"
    (work / "catalog_under_test.c").write_text(src, encoding="utf-8")


class TestPlaybackCatalog(unittest.TestCase):
    def test_host_c_count_filtered_cache(self) -> None:
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-catalog-test-") as tmp:
            work = Path(tmp)
            _prepare_catalog_source(work)
            harness = Path(__file__).resolve().parent / "catalog_harness.c"
            gen = work / "test_catalog_gen.c"
            gen.write_text(harness.read_text(encoding="utf-8"), encoding="utf-8")

            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                gen, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"playback_catalog host C harness failed:\n{out}")

    def test_arm_compile_playback_catalog(self) -> None:
        res = z72_test_arm.compile_arm_object(
            "extensions/sdk/playback/playback_catalog.c",
            target="main",
        )
        self.assertIn("z72_catalog_snapshot", res.defined_symbols())


if __name__ == "__main__":
    unittest.main()
