# SPDX-License-Identifier: MIT
"""Host C tests executing real extensions/plugins/movie_nlog/* + sdk/movie/movie_capture.c.

Covers:
- Item 2: Partial uninstall deadlock & retry release (capture.c, controls.h)
- Item 5A: FAT32 4 GiB auto-cap in movie_nlog/record.h
- Item 5B: Segment boundary PCM capacity check / no audio drop (movie_nlog/pcm.h)
- Item 7A: Late-completion reaper for encoder_pending (movie_nlog/lossless.h)
- Item 9: 0 Hz idle capture_worker/card_worker + event-driven encode_plane
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import vp_host_util  # noqa: E402


class TestMovieNlog(unittest.TestCase):
    def test_movie_nlog_host_suite(self) -> None:
        capture_src = (
            vp_host_util.REPO_ROOT / "extensions/plugins/movie_nlog/capture.c"
        ).read_text(encoding="utf-8")
        capture_src = vp_host_util.rewrite_naked_functions(
            capture_src, ("side_cadence_call", "update_call")
        )
        capture_src = (
            capture_src.replace(
                "#define WORD(a) (*(volatile u32 *)(a))",
                "#define WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))",
            )
            .replace(
                "#define HALF(a) (*(volatile unsigned short *)(a))",
                "#define HALF(a) (*(volatile unsigned short *)harness_mem((u32)(a)))",
            )
            .replace(
                "#define BYTE(a) (*(volatile unsigned char *)(a))",
                "#define BYTE(a) (*(volatile unsigned char *)harness_mem((u32)(a)))",
            )
            .replace(
                "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
            )
        )

        # In pcm.h, relax the hardcoded physical RAM window check ONLY for host heap pointers
        # (preserving every other invariant: pool size/slot count/alignment/bounds!).
        pcm_replacements = [
            (
                "base>=0xb7d00000u && base<=0xbaa00000u-size && !(base&63u) &&",
                "base && !(base&63u) &&",
            ),
        ]

        record_replacements = [
            ("for (;;)", "for (; !worker_stop;)"),
        ]

        ok, out = vp_host_util.run_plugin_harness(
            files_to_copy={
                "extensions/plugins/movie_nlog/lossless.h": ("lossless.h", []),
                "extensions/plugins/movie_nlog/pcm.h": ("pcm.h", pcm_replacements),
                "extensions/plugins/movie_nlog/record.h": ("record.h", record_replacements),
                "extensions/plugins/movie_nlog/controls.h": ("controls.h", []),
                "extensions/plugins/movie_nlog/status_icons.h": ("status_icons.h", []),
            },
            extra_headers={
                "nlog_capture_under_test.c": capture_src,
                "completion.h": "/* mocked by nlog_harness.c */\n",
            },
            harness_path=HERE / "nlog_harness.c",
            extra_srcs=("extensions/sdk/movie/movie_capture.c",),
        )
        self.assertTrue(ok, f"movie_nlog host C tests failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
