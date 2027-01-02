# SPDX-License-Identifier: MIT
"""Host C tests executing real movie_raw, movie_slow_shutter, and movie_limit code.

Covers:
- Item 5A-raw: FAT32 4 GiB auto-cap & ZEND auto-split (movie_raw/record.c, movie_raw_size_segments.h)
- Item 6A: Deferred Z72_MOVIE_RAW release until close_clip() + mov_sink_uninstall()
- Item 6B: Deferred Z72_MOVIE_SLOW release inside sync_range() after preview/range/encoder restore
- Item 8: Mutex 0xb188abd8 around 64-bit UI capacity read in movie_limit_record()
- Item 9: 0 Hz idle/standby polling elimination for movie_raw (3 workers) & movie_slow_shutter (1 worker)
- Item 11: Zero-copy PCM ring cursor bit-identical stream verification across wrap-arounds
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import vp_host_util  # noqa: E402


class TestMovieRawSlowLimit(unittest.TestCase):
    def test_08_movie_limit_host_c(self) -> None:
        wrapped = [
            vp_host_util.WrappedFileSpec(
                "extensions/plugins/movie_limit/movie_limit.c",
                "movie_limit_under_test.c",
                transforms=[
                    (
                        "#define ML_WORD(a) (*(volatile z72_u32 *)(a))",
                        "#define ML_WORD(a) (*(volatile z72_u32 *)harness_mem((z72_u32)(a)))",
                    ),
                    (
                        "#define ML_BYTE(a) (*(volatile unsigned char *)(a))",
                        "#define ML_BYTE(a) (*(volatile unsigned char *)harness_mem((z72_u32)(a)))",
                    ),
                    (
                        "#define ML_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                        "#define ML_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
                    ),
                ],
            ),
        ]
        ok, out = vp_host_util.run_plugin_harness(
            files_to_copy={},
            wrapped_files=wrapped,
            harness_path=HERE / "movie_limit_harness.c",
        )
        self.assertTrue(ok, f"movie_limit host C test failed:\n{out}")

    def test_06b_09_slow_shutter_host_c(self) -> None:
        ss_pfx = "extensions/plugins/movie_slow_shutter/"
        ss_transforms = [
            (
                '#include "movie_slow_shutter_diagnostics.h"',
                '#include "test_stub_ss_diagnostics.h"',
            ),
            (
                '#include "movie_slow_shutter_isp_early.h"',
                '#include "test_stub_ss_isp_early.h"',
            ),
            (
                '#include "movie_slow_shutter_frames.h"',
                '#include "test_stub_ss_frames.h"',
            ),
            (
                '#include "movie_slow_shutter_vfr.h"',
                '#include "test_stub_ss_vfr.h"',
            ),
            (
                '#include "movie_slow_shutter_hud.h"',
                '#include "test_stub_ss_hud.h"',
            ),
            (
                "#define WORD(a) (*(volatile u32 *)(a))",
                "#define WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))",
            ),
            (
                "#define HALF(a) (*(const volatile unsigned short *)(a))",
                "#define HALF(a) (*(const volatile unsigned short *)harness_mem((u32)(a)))",
            ),
            (
                "#define BYTE(a) (*(const volatile unsigned char *)(a))",
                "#define BYTE(a) (*(const volatile unsigned char *)harness_mem((u32)(a)))",
            ),
            (
                "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
            ),
            (
                "u32 (*setting)(u32)=(void *)0x1063c7d5u;",
                "u32 (*setting)(u32)=(u32 (*)(u32))harness_call(0x1063c7d5u);",
            ),
            ("for (;;)", "for (; !worker_stop;)"),
            (
                "        if ((address&3u) || !((address>=0x10020000u && address<=0x12497b78u-sizeof(task_descriptor)) ||\n"
                "            (address>=0xb1800000u && address<=0xb5f00000u-sizeof(task_descriptor)))) return 0;",
                "        if (!address) return 0;\n"
                "        /* host pointer accepted */",
            ),
        ]

        mrs_transforms = [
            (
                "#define Z72_RAW_WORD(a) (*(const volatile z72_u32 *)(a))",
                "#define Z72_RAW_WORD(a) (*(const volatile z72_u32 *)harness_mem((z72_u32)(a)))",
            ),
            (
                "#define Z72_RAW_HALF(a) (*(const volatile unsigned short *)(a))",
                "#define Z72_RAW_HALF(a) (*(const volatile unsigned short *)harness_mem((z72_u32)(a)))",
            ),
            (
                "#define Z72_RAW_BYTE(a) (*(const volatile unsigned char *)(a))",
                "#define Z72_RAW_BYTE(a) (*(const volatile unsigned char *)harness_mem((z72_u32)(a)))",
            ),
        ]

        wrapped = [
            vp_host_util.WrappedFileSpec(ss_pfx + "movie_slow_shutter.c", "slow_shutter_under_test.c", transforms=ss_transforms),
            vp_host_util.WrappedFileSpec(ss_pfx + "slow_shutter.h", "slow_shutter.h"),
            vp_host_util.WrappedFileSpec("extensions/sdk/movie/movie_raw_source.h", "movie_raw_source.h", transforms=mrs_transforms),
        ]

        # Minimal stubs for capture-only sub-headers (we test sync_range, sync_preview, worker, set)
        extra_headers = {
            "test_stub_ss_diagnostics.h": (
                "enum { REC_START, REC_ARMED, REC_TARGET, REC_GRAPH, REC_READY, REC_ALLOCATE, REC_BUFFERS, REC_CODEC, REC_TIMING_POST, REC_TIMING_APPLIED };\n"
                "enum { MUX_NOT_REACHED };\n"
                "enum { LIVE_SENSOR, LIVE_QUEUE, LIVE_HOOKS, LIVE_STALLED, LIVE_TIMING };\n"
                "static struct { u32 clip_number, timing_retries, startup_posts; } trace;\n"
                "#define TRACE(k, v) ((void)(v))\n"
            ),
            "test_stub_ss_isp_early.h": (
                "static struct { u32 paused; } isp_early;\n"
                "static void isp_early_begin(void) {}\n"
                "static void isp_early_end(void) {}\n"
                "static void isp_early_poll(void) {}\n"
                "static void isp_early_retire_row(void) {}\n"
            ),
            "test_stub_ss_frames.h": (
                "enum { GRAPH_SLOT = 0xb2bd0fa4u, GRAPH_NATIVE = 0x10269f0du, CODEC_STATE = 0xb1808d48u, CODEC_INPUT_MODE = 0xb1d41c5cu, CODEC_NOTICE = 0x104a22f5u };\n"
                "static struct { u32 enabled, active, failed, graph_frames, last_frame_ms, codec_slot; } output;\n"
                "static u32 repeat_count;\n"
                "static void video_graph(void) {}\n"
                "static int install_graph(void) { return 1; }\n"
                "static int uninstall_graph(void) { return 1; }\n"
                "static int install_codec(void) { return 1; }\n"
                "static int uninstall_codec(void) { return 1; }\n"
                "static int owns_codec(void) { return 1; }\n"
                "static int codec_accepts_input(void) { return 1; }\n"
                "static u32 codec_handler_slot(void) { return 0; }\n"
                "static int allocate_repeats(void) { return 1; }\n"
                "static int release_repeats(void) { return 1; }\n"
            ),
            "test_stub_ss_vfr.h": (
                "enum { VFR_AUDIO_VIDEO_COUNT = 0xb1f58f48u, VFR_CODEC_SLOT = 0xb1d41b2cu, VFR_CODEC_NATIVE = 0x1075bb95u };\n"
                "static struct { u32 active, preview_start, audio_mode, stop_ms, video_written, prefix_ready, mux_written; } vfr;\n"
                "static int vfr_active(void) { return 0; }\n"
                "static int vfr_arm(u32 a) { (void)a; return 0; }\n"
                "static void vfr_encoder_task(u32 e) { (void)e; }\n"
                "static int vfr_owns_hooks(void) { return 1; }\n"
                "static void vfr_release_tables(void) {}\n"
                "static void vfr_audio_task(u32 e) { (void)e; }\n"
                "static z72_u32 z72_slow_shutter_mux(z72_u32 c, z72_u32 f, z72_movie_finish n) { return n(c, f); }\n"
            ),
            "test_stub_ss_hud.h": (
                "static int install_shutter_hud(void) { return 1; }\n"
                "static int shutter_hud_ready(void) { return 1; }\n"
            ),
        }

        ok, out = vp_host_util.run_plugin_harness(
            files_to_copy={},
            wrapped_files=wrapped,
            extra_headers=extra_headers,
            harness_path=HERE / "slow_shutter_harness.c",
            extra_srcs=("extensions/sdk/movie/movie_capture.c",),
        )
        self.assertTrue(ok, f"movie_slow_shutter host C tests failed:\n{out}")

    def test_05a_06a_09_11_movie_raw_host_c(self) -> None:
        raw_pfx = "extensions/plugins/movie_raw/"

        def raw_spec(name: str, dest: str | None = None, extra: list[tuple[str, str]] = ()) -> vp_host_util.WrappedFileSpec:
            return vp_host_util.WrappedFileSpec(
                raw_pfx + name,
                dest or name,
                transforms=[vp_host_util.strip_arm_asm, *extra],
            )

        rec_extra = [
            ("#define WORD(a) (*(volatile u32 *)(a))", "#define WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))"),
            ("#define BYTE(a) (*(const volatile unsigned char *)(a))", "#define BYTE(a) (*(const volatile unsigned char *)harness_mem((u32)(a)))"),
            ("#define HALF(a) (*(const volatile unsigned short *)(a))", "#define HALF(a) (*(const volatile unsigned short *)harness_mem((u32)(a)))"),
            ("#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))"),
            ("u32 (*setting)(u32)=(void *)0x1063c7d5u;", "u32 (*setting)(u32)=(u32 (*)(u32))harness_call(0x1063c7d5u);"),
            ("    for (;;) {\n        if (!STAGED_NEF_LIVE", "    for (; !worker_stop;) {\n        if (!STAGED_NEF_LIVE"),
            ("    u32 last_check=0;\n    for (;;) {", "    u32 last_check=0;\n    for (; !worker_stop;) {"),
            (
                "        if ((address&3u) || !((address>=0x10020000u && address<=0x12497b78u-sizeof(task->descriptor)) ||\n"
                "            (address>=0xb1800000u && address<=0xb5f00000u-sizeof(task->descriptor)))) return 0;",
                "        if (!address) return 0;\n"
                "        /* host pointer accepted */",
            ),
        ]

        # Redirect movie_raw_source.h for host pointers & controllable profile_matches
        mrs_transforms = [
            (
                "#define Z72_RAW_WORD(a) (*(const volatile z72_u32 *)(a))",
                "#define Z72_RAW_WORD(a) (*(const volatile z72_u32 *)harness_mem((z72_u32)(a)))",
            ),
            (
                "#define Z72_RAW_HALF(a) (*(const volatile unsigned short *)(a))",
                "#define Z72_RAW_HALF(a) (*(const volatile unsigned short *)harness_mem((z72_u32)(a)))",
            ),
            (
                "#define Z72_RAW_BYTE(a) (*(const volatile unsigned char *)(a))",
                "#define Z72_RAW_BYTE(a) (*(const volatile unsigned char *)harness_mem((z72_u32)(a)))",
            ),
            (
                "static inline int z72_raw_identity_span(z72_u32 address,z72_u32 bytes)\n{\n"
                "    for (z72_u32 section=address>>20;section<=(address+bytes-1u)>>20;++section) {\n"
                "        z72_u32 entry=Z72_RAW_WORD(PAGE_TABLE+4u*section)^(section<<20);\n"
                "        if (entry!=0x14422u && entry!=0x14426u) return 0;\n"
                "    }\n"
                "    return 1;\n"
                "}",
                "static inline int z72_raw_identity_span(z72_u32 address,z72_u32 bytes)\n{\n"
                "    return mock_z72_raw_identity_span(address, bytes);\n\n\n\n\n"
                "}",
            ),
            (
                "static inline z72_u32 z72_source_fps_num(void)\n{\n    return z72_raw_mode_fps_num(z72_mode,Z72_RAW_WORD(0xb1f5995cu),Z72_RAW_WORD(0xb1f59960u));\n}",
                "static inline z72_u32 z72_source_fps_num(void)\n{\n    return mock_z72_source_fps_num_val;\n}",
            ),
            (
                "static inline int z72_raw_profile_matches(void)\n{",
                "static inline int z72_raw_profile_matches(void)\n{ return mock_z72_raw_profile_matches_val;",
            ),
            (
                "static inline z72_u32 z72_raw_slot_at_tail(z72_u32 tail_offset)\n{",
                "static inline z72_u32 z72_raw_slot_at_tail(z72_u32 tail_offset)\n{ (void)tail_offset; return mock_z72_raw_slot_at_tail_val;",
            ),
        ]

        wrapped = [
            raw_spec("record.c", "raw_record_under_test.c", extra=rec_extra),
            vp_host_util.WrappedFileSpec("extensions/sdk/movie/movie_raw_source.h", "movie_raw_source.h", transforms=mrs_transforms),
            raw_spec("raw.h"),
            raw_spec("movie_raw_dma.h"),
            raw_spec("movie_raw_mode_profile.h"),
            raw_spec("movie_raw_diagnostics.h"),
            raw_spec("movie_raw_mov_sink.h", extra=[("u32 *const slots=(u32 *)MOV_FILE_CALLBACKS;", "u32 *const slots=(u32 *)harness_mem(MOV_FILE_CALLBACKS);")]),
            raw_spec("movie_raw_mov_sync.h"),
            raw_spec("movie_raw_hd_live.h"),
            raw_spec("movie_raw_raster_copy.h"),
            raw_spec("movie_raw_nef_stream.h"),
            raw_spec("movie_raw_prefetch.h", extra=[("for (;;) {\n        prefetch_step();", "for (; !worker_stop;) {\n        prefetch_step();")]),
            raw_spec("movie_raw_directory.h"),
            raw_spec("movie_raw_pcm.h", extra=[("base>=0xb7d00000u && base<=0xbaa00000u-total && !(base&63u) &&", "base && !(base&63u) &&")]),
            raw_spec("movie_raw_volume_timing.h"),
            raw_spec("movie_raw_pci_cache.h", extra=[('__asm__ volatile("mov %0, sp":"=r"(sp));', "sp = 0;")]),
            raw_spec("movie_raw_nvme_timing.h"),
            raw_spec("movie_raw_exfat_prefetch.h"),
            raw_spec("movie_raw_mov_contention.h"),
            raw_spec("movie_raw_mxic_record.h"),
            raw_spec("movie_raw_nvme_admin_snapshot.h"),
            raw_spec("movie_raw_size_segments.h"),
        ]

        ok, out = vp_host_util.run_plugin_harness(
            files_to_copy={},
            wrapped_files=wrapped,
            harness_path=HERE / "raw_harness.c",
            extra_srcs=("extensions/sdk/movie/movie_capture.c",),
        )
        self.assertTrue(ok, f"movie_raw host C tests failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
