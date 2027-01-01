# SPDX-License-Identifier: MIT
"""Host C + ARM tests for burst_playback (Items 1, 2, 4)."""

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


def _prepare_burst_sources(work: Path) -> None:
    src_dir = REPO_ROOT / "extensions/plugins/burst_playback"
    for name in ("burst.h", "badge.h", "navigation.h", "delete.h", "index.h"):
        text = (src_dir / name).read_text(encoding="utf-8")
        if name == "index.h":
            text = text.replace("*(volatile u32 *)0xb18698e8u", "mock_capture_busy_word")
            text = text.replace("*(volatile unsigned char *)0xb1869364u", "mock_capture_busy_byte")
            text = text.replace(
                "for (;;) {",
                "for (; !mock_worker_stop;) {",
            )
        (work / name).write_text(text, encoding="utf-8")

    # Provide host-redirected task_wake.h in work/ (prepended via include dir)
    task_wake = (REPO_ROOT / "extensions/sdk/core/task_wake.h").read_text(encoding="utf-8")
    for addr in ("0x10361083u", "0x103610cdu", "0x103610dbu", "0x10361117u", "0x103610d3u", "0x103dc539u"):
        task_wake = task_wake.replace(addr, f"mock_card_call({addr})")
    (work / "task_wake.h").write_text(task_wake, encoding="utf-8")

    burst_c = (src_dir / "burst.c").read_text(encoding="utf-8")
    # Allow host stack/heap pointers in ram() during host tests
    burst_c = re.sub(
        r"static int ram\(u32 address,u32 bytes\)\s*\{[^}]*\}",
        "static int ram(u32 address,u32 bytes) { (void)bytes; return address!=0 && !(address&3u); }",
        burst_c,
        count=1,
    )

    # Inject deterministic preemption probe in burst_snapshot right when photos[i] is rewritten
    # on a reused key: simulates store reordering where new notice becomes visible before new group.
    probe = (
        "        if (mock_preempt_armed && key==mock_preempt_key) {\n"
        "            mock_preempt_armed=0;\n"
        "            u32 saved_grp=photos[i].group;\n"
        "            photos[i].notice=notice;\n"
        "            if (mock_preempt_cb) mock_preempt_cb();\n"
        "            photos[i].group=saved_grp;\n"
        "        }\n"
    )
    if "photos[i].group=g;" in burst_c:
        burst_c = burst_c.replace("        photos[i].group=g;", probe + "        photos[i].group=g;", 1)
    elif "__atomic_store_n(&photos[i].group,g" in burst_c:
        burst_c = burst_c.replace(
            "        __atomic_store_n(&photos[i].group,g",
            probe + "        __atomic_store_n(&photos[i].group,g",
            1,
        )
    else:
        raise AssertionError("Could not locate photos[i].group store in burst.c")

    # Reset any extra statics added by fixes
    resets = []
    for sym in ("index_seq", "index_loaded", "index_wake"):
        if re.search(rf"\b{sym}\b", burst_c + (work / "index.h").read_text(encoding="utf-8")):
            if sym == "index_wake":
                resets.append("    memset(&index_wake, 0, sizeof(index_wake));")
            else:
                resets.append(f"    {sym} = 0;")
    burst_c += "\nstatic void harness_reset_extra(void)\n{\n" + "\n".join(resets) + "\n}\n"
    (work / "burst_under_test.c").write_text(burst_c, encoding="utf-8")


class TestBurstPlayback(unittest.TestCase):
    def test_host_c_burst_items_1_2_4(self) -> None:
        toolchain = run_tests.detect_host_toolchain(default_arch="i686")
        with tempfile.TemporaryDirectory(prefix="z72-burst-test-") as tmp:
            work = Path(tmp)
            (work / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            _prepare_burst_sources(work)
            harness = Path(__file__).resolve().parent / "burst_harness.c"
            gen = work / "test_burst_gen.c"
            gen.write_text(harness.read_text(encoding="utf-8"), encoding="utf-8")

            shim_cache = (
                run_tests.WindowsUcrtShimCache(toolchain, work)
                if toolchain.kind == "llvm-ucrt"
                else None
            )
            ok, _dt, out = run_tests.run_c_test(
                gen, toolchain, shim_cache, work, timeout=30, arch_override="i686"
            )
            self.assertTrue(ok, f"burst_playback host C harness failed:\n{out}")

    def test_arm_compile_and_seqlock_barrier(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-burst-arm-") as tmp:
            inc = Path(tmp)
            (inc / "feature_registry.h").write_text(
                "#define Z72_FEATURE_COUNT 1u\n#define Z72_MODULE_COUNT 1u\n",
                encoding="ascii",
            )
            res = z72_test_arm.compile_arm_object(
                "extensions/plugins/burst_playback/burst.c",
                target="main",
                include_dirs=(inc,),
            )
            self.assertIn("burst_snapshot", res.stack_usage)
            self.assertIn("burst_visible", res.stack_usage)
            # Seqlock reader (photo_snapshot if out-of-line, else burst_visible) must emit >=2 DMB barriers
            reader_fn = "photo_snapshot" if "photo_snapshot" in res.functions else "burst_visible"
            dmbs = res.find_instructions(r"\bdmb\b", reader_fn)
            self.assertGreaterEqual(
                len(dmbs), 2,
                f"Expected seqlock acquire barriers in {reader_fn}, got {dmbs}",
            )


if __name__ == "__main__":
    unittest.main()
