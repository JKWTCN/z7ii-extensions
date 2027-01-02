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
        capture_transforms = [
            lambda s: vp_host_util.rewrite_naked_functions(s, ("side_cadence_call", "update_call")),
            (
                '#include "completion.h"',
                '#include "test_stub_nlog_completion.h"',
            ),
            (
                "#define WORD(a) (*(volatile u32 *)(a))",
                "#define WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))",
            ),
            (
                "#define HALF(a) (*(volatile unsigned short *)(a))",
                "#define HALF(a) (*(volatile unsigned short *)harness_mem((u32)(a)))",
            ),
            (
                "#define BYTE(a) (*(volatile unsigned char *)(a))",
                "#define BYTE(a) (*(volatile unsigned char *)harness_mem((u32)(a)))",
            ),
            (
                "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
            ),
        ]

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

        wrapped = [
            vp_host_util.WrappedFileSpec(
                "extensions/plugins/movie_nlog/capture.c",
                "nlog_capture_under_test.c",
                transforms=capture_transforms,
            ),
            vp_host_util.WrappedFileSpec("extensions/plugins/movie_nlog/lossless.h", "lossless.h"),
            vp_host_util.WrappedFileSpec("extensions/plugins/movie_nlog/pcm.h", "pcm.h", transforms=pcm_replacements),
            vp_host_util.WrappedFileSpec("extensions/plugins/movie_nlog/record.h", "record.h", transforms=record_replacements),
            vp_host_util.WrappedFileSpec("extensions/plugins/movie_nlog/controls.h", "controls.h"),
            vp_host_util.WrappedFileSpec("extensions/plugins/movie_nlog/status_icons.h", "status_icons.h"),
        ]

        ok, out = vp_host_util.run_plugin_harness(
            files_to_copy={},
            wrapped_files=wrapped,
            extra_headers={
                "test_stub_nlog_completion.h": "/* mocked by nlog_harness.c */\n",
            },
            harness_path=HERE / "nlog_harness.c",
            extra_srcs=("extensions/sdk/movie/movie_capture.c",),
        )
        self.assertTrue(ok, f"movie_nlog host C tests failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
