# SPDX-License-Identifier: MIT
"""Host C + ARM + config tests for Card Loader speed (Item 7)."""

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


def _extract_host_c_subset(work: Path) -> None:
    """Extract read_module, copy, zero_memory (if present) from host/host.c for host execution."""
    src = (REPO_ROOT / "host/host.c").read_text(encoding="utf-8")
    # Cut off at card_api (after read_module) so host test exercises real copy, read_block, checksum, valid_header, read_module
    cut = src.index("#ifdef Z72_CARD_LOADER\nstatic struct z72_card_load_api card_api;")
    subset = src[:cut]

    # Provide stub headers for host-only compilation
    for hdr in ("card_load_metrics.h", "host_version.h", "menu.h", "card_slave.h", "dev_pair.h"):
        (work / hdr).write_text("/* host test stub */\n", encoding="ascii")

    # Provide host-safe platform.h redirecting FN() to mock_host_fn()
    plat = (REPO_ROOT / "host/platform.h").read_text(encoding="utf-8")
    plat = plat.replace(
        "#define FN(a, result, ...) ((result (*)(__VA_ARGS__))(a))",
        "#define FN(a, result, ...) ((result (*)(__VA_ARGS__))mock_host_fn(a))",
        1,
    )
    (work / "platform.h").write_text(plat, encoding="utf-8")

    # Provide minimal dual_host.h without ARM inline asm
    dual = (REPO_ROOT / "host/dual_host.h").read_text(encoding="utf-8")
    dual = re.sub(r"static inline void z72_clean_to_poc\(.*?\n\}", "", dual, flags=re.DOTALL)
    dual = re.sub(r"static inline void z72_invalidate_from_poc\(.*?\n\}", "", dual, flags=re.DOTALL)
    (work / "dual_host.h").write_text(dual, encoding="utf-8")

    # Strip compile-time address _Static_assert (host uses runtime buffer addresses)
    subset = re.sub(r"_Static_assert\(.*?\);\s*", "", subset, flags=re.DOTALL)

    # Strip ARM-only private_scratch and executable bodies (not called in host test)
    subset = re.sub(
        r"static u8 \*private_scratch\(void\)\s*\{.*?\n\}",
        "static u8 *private_scratch(void) { return (u8 *)Z72_PRIVATE_LOADER_SCRATCH; }",
        subset,
        count=1,
        flags=re.DOTALL,
    )
    subset = re.sub(
        r"static void executable\(u8 \*image, u32 size\)\s*\{.*?\n\}",
        "static void executable(u8 *image, u32 size) { (void)image; (void)size; }",
        subset,
        count=1,
        flags=re.DOTALL,
    )

    # Instrument copy() entry to record calls/bytes without changing behavior
    subset = subset.replace(
        "static void copy(u8 *dst, const u8 *src, u32 size)\n{",
        "static void copy(u8 *dst, const u8 *src, u32 size)\n{\n    ++stat_copy_calls; stat_copy_bytes += size;",
        1,
    )

    # Expose harness_zero_bss calling zero_memory if present, else byte loop matching unfixed host.c
    if "static void zero_memory(" in subset:
        subset += "\nstatic void harness_zero_bss(u8 *dst, u32 size) { zero_memory(dst, size); }\n"
    else:
        subset += "\nstatic void harness_zero_bss(u8 *dst, u32 size) { for (u32 i=0;i<size;++i) dst[i]=0; }\n"

    (work / "host_under_test.c").write_text(subset, encoding="utf-8")


class TestCardHostLoader(unittest.TestCase):
    def test_build_ad_card_host_enables_direct_image_read(self) -> None:
        script = (REPO_ROOT / "tools/build_ad_card_host.py").read_text(encoding="utf-8")
        self.assertIn(
            "Z72_DIRECT_IMAGE_READ=1",
            script,
            "tools/build_ad_card_host.py must enable Z72_DIRECT_IMAGE_READ=1",
        )

    def test_host_c_direct_read_and_copy_zero(self) -> None:
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-card-host-test-") as tmp:
            work = Path(tmp)
            _extract_host_c_subset(work)
            harness = Path(__file__).resolve().parent / "card_host_harness.c"
            gen = work / "test_card_host_gen.c"
            # Pass Z72_DIRECT_IMAGE_READ=1 only if build_ad_card_host.py enables it,
            # so on unfixed code this test also proves the default is 0 (RED).
            script = (REPO_ROOT / "tools/build_ad_card_host.py").read_text(encoding="utf-8")
            prefix = "#define Z72_DIRECT_IMAGE_READ 1\n" if "Z72_DIRECT_IMAGE_READ=1" in script else ""
            gen.write_text(prefix + harness.read_text(encoding="utf-8"), encoding="utf-8")

            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                gen, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"card_host C harness failed:\n{out}")

    def test_arm_card_loader_uses_burst_copy_and_zero(self) -> None:
        res = z72_test_arm.compile_arm_object(
            "host/host.c",
            target="card_host",
            defines=("Z72_DIRECT_IMAGE_READ=1", "Z72_READ_CHUNK=262144u", "Z72_MENU_EXTRA_ROWS=2"),
        )
        # Card loader copy() (or stage_slave if inlined) must use 32-byte LDMIA/STMIA bursts, not byte-only loops
        copy_fns = [fn for fn in ("copy", "stage_slave") if fn in res.functions]
        self.assertTrue(copy_fns, "Expected copy or stage_slave in host.c disassembly")
        has_ldm = any(res.has_instruction(z72_test_arm.ARM_LDMIA_RE, fn) for fn in copy_fns)
        has_stm = any(res.has_instruction(z72_test_arm.ARM_STMIA_RE, fn) for fn in copy_fns)
        self.assertTrue(
            has_ldm and has_stm,
            f"Card loader copy must emit LDMIA+STMIA bursts (got ldm={has_ldm}, stm={has_stm})",
        )

        # Card loader BSS zeroing (zero_memory or load) must emit STMIA bursts
        zero_fns = [fn for fn in ("zero_memory", "load") if fn in res.functions]
        self.assertTrue(zero_fns, "Expected zero_memory or load in host.c disassembly")
        has_zero_stm = any(res.has_instruction(z72_test_arm.ARM_STMIA_RE, fn) for fn in zero_fns)
        self.assertTrue(
            has_zero_stm,
            "Card loader BSS zeroing must emit STMIA bursts instead of byte-by-byte strb",
        )

    def test_flashed_host_still_compiles_cleanly(self) -> None:
        # Compile host/host.c WITHOUT Z72_CARD_LOADER (flashed host) to ensure zero regressions
        res = z72_test_arm.compile_arm_object(
            "host/host.c",
            target="card_slave",
            cpu="cortex-a9",
            include_dirs=(REPO_ROOT / "host", REPO_ROOT / "extensions/sdk/abi", REPO_ROOT / "extensions/sdk"),
            defines=("Z72_DUAL_HOST",),
        )
        self.assertIn("extension_boot", res.defined_symbols())


if __name__ == "__main__":
    unittest.main()
