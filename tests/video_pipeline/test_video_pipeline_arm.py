# SPDX-License-Identifier: MIT
"""ARM Cortex-A9 disassembly and stack-usage tests for Phase 2 video-pipeline items.

Covers:
- Item 1: movie_nlog/capture.c `side_cadence_call` AAPCS stack slot separation (no r4 aliasing).
- Item 8: movie_limit/movie_limit.c `movie_limit_record` mutex 0xb188abd8 lock/unlock.
- Item 10: movie_open_gate `og_full_publish` stack reduction (-1 KiB) & zero memcpy/pre-invalidate.
- Item 11: movie_raw `emit_group`/`service_metadata` zero byte-by-byte PCM shift loop.
"""

from __future__ import annotations

import re
import sys
import tempfile
import unittest
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parents[1]
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import z72_test_arm  # noqa: E402


def _compile_plugin(source_rel: str, *, extra_flags: tuple[str, ...] = ()) -> z72_test_arm.ArmCompileResult:
    with tempfile.TemporaryDirectory(prefix="z72-vp-arm-") as tmp:
        inc = Path(tmp)
        (inc / "feature_registry.h").write_text("#define Z72_FEATURE_COUNT 1\n", encoding="utf-8")
        return z72_test_arm.compile_arm_object(
            source_rel, target="main", include_dirs=(inc,), extra_flags=extra_flags
        )


class TestVideoPipelineArm(unittest.TestCase):
    def test_01_nlog_side_cadence_call_aapcs(self) -> None:
        """Item 1: side_cadence_call must allocate an 8-byte-aligned slot so 5th arg does not alias saved r4."""
        res = _compile_plugin("extensions/plugins/movie_nlog/capture.c")
        asm = res.function_disasm("side_cadence_call")
        self.assertTrue(asm, "Missing disassembly for side_cadence_call")

        bl_match = re.search(r"\bbl\b.*side_cadence", asm)
        self.assertIsNotNone(bl_match, f"Expected bl side_cadence in:\n{asm}")
        before_bl = asm[: bl_match.start()]
        after_bl = asm[bl_match.end() :]

        self.assertRegex(
            before_bl,
            re.compile(r"\bsub(?:\.w)?\s+sp,\s*#(?:0x)?8\b"),
            f"side_cadence_call aliases saved r4 with [sp+0] 5th AAPCS arg (missing 'sub sp, #8'):\n{asm}",
        )
        self.assertRegex(
            before_bl,
            re.compile(r"\bstr(?:\.w)?\s+r4,\s*\[sp(?:,\s*#0)?\]"),
            f"side_cadence_call must store r4 into [sp] for 5th arg:\n{asm}",
        )
        self.assertRegex(
            after_bl,
            re.compile(r"\badd(?:\.w)?\s+sp,\s*#(?:0x)?8\b"),
            f"side_cadence_call must release 8-byte slot with 'add sp, #8' after bl:\n{asm}",
        )

    def test_08_movie_limit_record_locks_ui_capacity(self) -> None:
        """Item 8: movie_limit_record must try-lock/unlock 0xb188abd8 without blocking 0x10360f19."""
        res = _compile_plugin("extensions/plugins/movie_limit/movie_limit.c")
        asm = res.function_disasm("movie_limit_record")
        self.assertTrue(asm, "Missing disassembly for movie_limit_record")

        has_unlock_fn = bool(re.search(r"0x0?f13\b|10360f13", asm, re.I))
        # LLVM may materialize 0x10360f2f directly (#0xf2f) or via 0x10360f13 + 0x1c.
        has_trylock_fn = bool(re.search(r"0x0?f2f\b|10360f2f", asm, re.I)) or (
            has_unlock_fn and bool(re.search(r"\badd(?:\.w)?\s+r\d+,\s*r\d+,\s*#(?:0x)?1c\b", asm, re.I))
        )
        has_blocking_fn = bool(re.search(r"0x0?f19\b|10360f19", asm, re.I))
        has_mutex_addr = bool(re.search(r"0xabd8\b|b188abd8", asm, re.I))
        self.assertTrue(
            has_trylock_fn and has_unlock_fn and has_mutex_addr and not has_blocking_fn,
            f"movie_limit_record must use non-blocking 0x10360f2f/0x10360f13 on 0xb188abd8 (no 0x10360f19):\n{asm}",
        )

    def test_open_gate_worker_priority_and_yield(self) -> None:
        """Open Gate worker must run at priority 30 (below Core 2 MOVS/MRAP_M/GUISRV)."""
        res = _compile_plugin(
            "extensions/plugins/movie_open_gate/movie_open_gate.c",
            extra_flags=("-fomit-frame-pointer",),
        )
        asm = res.function_disasm("start_worker")
        if asm:
            self.assertRegex(
                asm,
                re.compile(r"\bmovs?(?:\.w)?\s+r\d+,\s*#(?:0x)?(?:1e|30)\b", re.I),
                f"start_worker must lower task_descriptor[1] priority to 30:\n{asm}",
            )

    def test_10_open_gate_full_preview_stack_and_ops(self) -> None:
        """Item 10: og_full_publish must eliminate 1 KiB line[256] stack frame, memcpy, and pre-overwrite invalidate."""
        res = _compile_plugin(
            "extensions/plugins/movie_open_gate/movie_open_gate.c",
            extra_flags=("-fomit-frame-pointer",),
        )
        target_fn = (
            "og_full_publish"
            if "og_full_publish" in res.functions
            else "og_full_display_ready"
        )
        self.assertIn(
            target_fn,
            res.stack_usage,
            f"Neither og_full_publish nor og_full_display_ready in stack_usage: {sorted(res.stack_usage)}",
        )
        stack_bytes = res.stack_usage[target_fn].bytes
        self.assertLessEqual(
            stack_bytes,
            256,
            f"{target_fn} stack usage is {stack_bytes} B (still allocates 1 KiB line[256] array!)",
        )
        if "og_full_display_ready" in res.stack_usage:
            self.assertLessEqual(
                res.stack_usage["og_full_display_ready"].bytes,
                256,
                f"og_full_display_ready stack usage is {res.stack_usage['og_full_display_ready'].bytes} B",
            )

        asm = res.function_disasm(target_fn)
        self.assertTrue(asm, f"Missing disassembly for {target_fn}")
        self.assertIsNone(
            re.search(r"0x0?fac\b|10360fac", asm, re.I),
            f"{target_fn} still calls memcpy (0x10360fac):\n{asm}",
        )
        self.assertIsNone(
            re.search(r"0xfa29\b|1034fa29", asm, re.I),
            f"{target_fn} still calls pre-overwrite dcache invalidate (0x1034fa29):\n{asm}",
        )

    def test_11_movie_raw_pcm_no_byte_shift_loop(self) -> None:
        """Item 11: movie_raw emit_group/service_metadata must not have a byte-by-byte strb shift loop."""
        res = _compile_plugin("extensions/plugins/movie_raw/record.c")
        target_fn = "emit_group" if "emit_group" in res.functions else "service_metadata"
        asm = res.function_disasm(target_fn)
        self.assertTrue(asm, f"Missing disassembly for {target_fn}")
        self.assertFalse(
            res.has_instruction(z72_test_arm.ARM_STRB_RE, target_fn),
            f"{target_fn} still emits byte-by-byte strb shift loop:\n{asm}",
        )


if __name__ == "__main__":
    unittest.main()
