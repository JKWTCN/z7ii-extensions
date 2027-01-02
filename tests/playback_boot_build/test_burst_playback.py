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
import z72_host_harness  # noqa: E402
import z72_test_arm  # noqa: E402


def _sub_preserve_lines(pattern: str, repl: str, *, count: int = 0, flags: int = 0):
    def _transform(text: str) -> str:
        def _rep(match: re.Match[str]) -> str:
            orig_nl = match.group(0).count("\n")
            new_nl = repl.count("\n")
            return repl + ("\n" * (orig_nl - new_nl) if orig_nl > new_nl else "")

        return re.sub(pattern, _rep, text, count=count, flags=flags)

    return _transform


def _prepare_burst_sources(work: Path) -> None:
    for name in ("burst.h", "badge.h", "navigation.h", "delete.h", "index.h"):
        transforms: list[tuple[str, str]] = []
        if name == "index.h":
            transforms = [
                ("*(volatile u32 *)0xb18698e8u", "mock_capture_busy_word"),
                ("*(volatile unsigned char *)0xb1869364u", "mock_capture_busy_byte"),
                ("for (;;) {", "for (; !mock_worker_stop;) {"),
            ]
        elif name == "badge.h":
            transforms = [
                ("#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_pb_call(a))"),
                ("*(volatile unsigned char *)0xb208f562u", "mock_grid_layout"),
            ]
        elif name == "navigation.h":
            transforms = [
                ("((u32 (*)(void))0x1062e59du)()", "((u32 (*)(void))mock_pb_call(0x1062e59du))()"),
                ("((const unsigned short *(*)(void))0x1063c2b3u)()", "((const unsigned short *(*)(void))mock_pb_call(0x1063c2b3u))()"),
                ("*(volatile unsigned char *)0xb188b57bu", "mock_stick_mode"),
                ("*(volatile u32 *)0xb2029d2cu", "mock_stick_id"),
                ("(void *)0x10655e19u", "mock_pb_call(0x10655e19u)"),
            ]
        elif name == "delete.h":
            transforms = [
                ("#define DEL_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "#define DEL_CALL(a,r,...) ((r (*)(__VA_ARGS__))mock_pb_call(a))"),
                ("(volatile u32 *)DELETE_PAGE", "mock_delete_popup"),
                ("(const volatile u32 *)DELETE_PAGE", "mock_delete_popup"),
                ("*(volatile unsigned char *)0xb208f562u", "mock_grid_layout"),
                ("(void *)0x10655e19u", "mock_pb_call(0x10655e19u)"),
                ("(void *)0x1063ab75u", "mock_pb_call(0x1063ab75u)"),
                ("(const u32 *)DELETE_HEADER", "mock_del_stock_header"),
                ("(const u32 *)0x10971d14u", "mock_del_stock_callbacks"),
                ("(const void *)0x118a6a14u", "mock_del_stock_events"),
                ("(void *)0x10360facu", "mock_pb_call(0x10360facu)"),
            ]
        z72_host_harness.write_wrapped_source(
            f"extensions/plugins/burst_playback/{name}",
            work / name,
            transforms=transforms,
        )

    # Provide host-redirected task_wake.h in work/ (prepended via include dir)
    wake_transforms = [
        (addr, f"mock_card_call({addr})")
        for addr in ("0x10361083u", "0x103610cdu", "0x103610dbu", "0x10361117u", "0x103610d3u", "0x103dc539u")
    ]
    z72_host_harness.write_wrapped_source(
        "extensions/sdk/core/task_wake.h",
        work / "task_wake.h",
        transforms=wake_transforms,
    )

    burst_src = (REPO_ROOT / "extensions/plugins/burst_playback/burst.c").read_text(encoding="utf-8")
    # Inject deterministic preemption probe on a single line to preserve line numbers
    probe = (
        "if (mock_preempt_armed && key==mock_preempt_key) { "
        "mock_preempt_armed=0; u32 saved_grp=photos[i].group; "
        "photos[i].notice=notice; if (mock_preempt_cb) mock_preempt_cb(); "
        "photos[i].group=saved_grp; } "
    )
    burst_transforms: list[object] = [
        _sub_preserve_lines(
            r"static int ram\(u32 address,u32 bytes\)\s*\{[^}]*\}",
            "static int ram(u32 address,u32 bytes) { (void)bytes; return address!=0 && !(address&3u); }",
            count=1,
        ),
        ("*(volatile unsigned char *)0xb1824f0cu", "mock_menu_state"),
        ("*(volatile unsigned char *)0xb1828174u", "mock_play_state"),
        ("*(volatile unsigned char *)0xb1821b18u", "mock_review_state"),
        ("*(volatile unsigned char *)0xb188b57bu", "mock_stick_mode"),
        ("(void *)0x105681bbu", "mock_pb_call(0x105681bbu)"),
    ]
    if "photos[i].group=g;" in burst_src:
        burst_transforms.append(("        photos[i].group=g;", "        " + probe + "photos[i].group=g;"))
    elif "__atomic_store_n(&photos[i].group,g" in burst_src:
        burst_transforms.append((
            "        __atomic_store_n(&photos[i].group,g",
            "        " + probe + "__atomic_store_n(&photos[i].group,g",
        ))
    else:
        raise AssertionError("Could not locate photos[i].group store in burst.c")

    # index_wake lives in index.h; check both burst.c and index.h via a closure.
    index_text = (REPO_ROOT / "extensions/plugins/burst_playback/index.h").read_text(encoding="utf-8")
    def _append_burst_reset(text: str) -> str:
        resets = []
        for sym in ("index_seq", "index_loaded", "index_wake"):
            if re.search(rf"\b{sym}\b", text + index_text):
                if sym == "index_wake":
                    resets.append("memset(&index_wake, 0, sizeof(index_wake));")
                else:
                    resets.append(f"{sym} = 0;")
        return text + "static void harness_reset_extra(void) { " + " ".join(resets) + " }\n"

    burst_transforms.append(_append_burst_reset)
    z72_host_harness.write_wrapped_source(
        "extensions/plugins/burst_playback/burst.c",
        work / "burst_under_test.c",
        transforms=burst_transforms,  # type: ignore[arg-type]
    )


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
