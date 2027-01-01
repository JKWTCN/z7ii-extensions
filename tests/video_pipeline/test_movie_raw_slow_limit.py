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
        ml_src = (
            vp_host_util.REPO_ROOT / "extensions/plugins/movie_limit/movie_limit.c"
        ).read_text(encoding="utf-8")
        ml_src = (
            ml_src.replace(
                "#define ML_WORD(a) (*(volatile z72_u32 *)(a))",
                "#define ML_WORD(a) (*(volatile z72_u32 *)harness_mem((z72_u32)(a)))",
            )
            .replace(
                "#define ML_BYTE(a) (*(volatile unsigned char *)(a))",
                "#define ML_BYTE(a) (*(volatile unsigned char *)harness_mem((z72_u32)(a)))",
            )
            .replace(
                "#define ML_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                "#define ML_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
            )
        )
        ok, out = vp_host_util.run_plugin_harness(
            files_to_copy={},
            extra_headers={"movie_limit_under_test.c": ml_src},
            harness_path=HERE / "movie_limit_harness.c",
        )
        self.assertTrue(ok, f"movie_limit host C test failed:\n{out}")

    def test_06b_09_slow_shutter_host_c(self) -> None:
        ss_dir = vp_host_util.REPO_ROOT / "extensions/plugins/movie_slow_shutter"
        ss_src = (ss_dir / "movie_slow_shutter.c").read_text(encoding="utf-8")
        ss_src = (
            ss_src.replace(
                "#define WORD(a) (*(volatile u32 *)(a))",
                "#define WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))",
            )
            .replace(
                "#define HALF(a) (*(const volatile unsigned short *)(a))",
                "#define HALF(a) (*(const volatile unsigned short *)harness_mem((u32)(a)))",
            )
            .replace(
                "#define BYTE(a) (*(const volatile unsigned char *)(a))",
                "#define BYTE(a) (*(const volatile unsigned char *)harness_mem((u32)(a)))",
            )
            .replace(
                "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
            )
            .replace(
                "u32 (*setting)(u32)=(void *)0x1063c7d5u;",
                "u32 (*setting)(u32)=(u32 (*)(u32))harness_call(0x1063c7d5u);",
            )
            .replace("for (;;)", "for (; !worker_stop;)")
            .replace(
                "        if ((address&3u) || !((address>=0x10020000u && address<=0x12497b78u-sizeof(task_descriptor)) ||\n"
                "            (address>=0xb1800000u && address<=0xb5f00000u-sizeof(task_descriptor)))) return 0;",
                "        if (!address) return 0;",
            )
        )

        # Minimal stubs for capture-only sub-headers (we test sync_range, sync_preview, worker, set)
        mrs_src = (vp_host_util.REPO_ROOT / "extensions/sdk/movie/movie_raw_source.h").read_text(encoding="utf-8")
        mrs_src = (
            mrs_src.replace(
                "#define Z72_RAW_WORD(a) (*(const volatile z72_u32 *)(a))",
                "#define Z72_RAW_WORD(a) (*(const volatile z72_u32 *)harness_mem((z72_u32)(a)))",
            )
            .replace(
                "#define Z72_RAW_HALF(a) (*(const volatile unsigned short *)(a))",
                "#define Z72_RAW_HALF(a) (*(const volatile unsigned short *)harness_mem((z72_u32)(a)))",
            )
            .replace(
                "#define Z72_RAW_BYTE(a) (*(const volatile unsigned char *)(a))",
                "#define Z72_RAW_BYTE(a) (*(const volatile unsigned char *)harness_mem((z72_u32)(a)))",
            )
        )

        extra_headers = {
            "slow_shutter_under_test.c": ss_src,
            "slow_shutter.h": (ss_dir / "slow_shutter.h").read_text(encoding="utf-8"),
            "movie_raw_source.h": mrs_src,
            "movie_slow_shutter_diagnostics.h": (
                "enum { REC_START, REC_ARMED, REC_TARGET, REC_GRAPH, REC_READY, REC_ALLOCATE, REC_BUFFERS, REC_CODEC, REC_TIMING_POST, REC_TIMING_APPLIED };\n"
                "enum { MUX_NOT_REACHED };\n"
                "enum { LIVE_SENSOR, LIVE_QUEUE, LIVE_HOOKS, LIVE_STALLED, LIVE_TIMING };\n"
                "static struct { u32 clip_number, timing_retries, startup_posts; } trace;\n"
                "#define TRACE(k, v) ((void)(v))\n"
            ),
            "movie_slow_shutter_isp_early.h": (
                "static struct { u32 paused; } isp_early;\n"
                "static void isp_early_begin(void) {}\n"
                "static void isp_early_end(void) {}\n"
                "static void isp_early_poll(void) {}\n"
                "static void isp_early_retire_row(void) {}\n"
            ),
            "movie_slow_shutter_frames.h": (
                "enum { GRAPH_SLOT = 0xb238ba44u, CODEC_STATE = 0xb1808d48u, CODEC_INPUT_MODE = 0xb1d41c5cu, CODEC_NOTICE = 0x104a22f5u };\n"
                "static struct { u32 enabled, active, failed, graph_frames, last_frame_ms; } output;\n"
                "static u32 repeat_count;\n"
                "static void video_graph(void) {}\n"
                "static int install_graph(void) { return 1; }\n"
                "static void uninstall_graph(void) {}\n"
                "static int install_codec(void) { return 1; }\n"
                "static void uninstall_codec(void) {}\n"
                "static int owns_codec(void) { return 1; }\n"
                "static int codec_accepts_input(void) { return 1; }\n"
                "static u32 codec_handler_slot(void) { return 0; }\n"
                "static int allocate_repeats(void) { return 1; }\n"
                "static int release_repeats(void) { return 1; }\n"
            ),
            "movie_slow_shutter_vfr.h": (
                "enum { VFR_AUDIO_VIDEO_COUNT = 0xb1f58f48u };\n"
                "static struct { u32 active, preview_start, audio_mode, stop_ms, video_written, prefix_ready, mux_written; } vfr;\n"
                "static int vfr_active(void) { return 0; }\n"
                "static int vfr_arm(u32 a) { (void)a; return 0; }\n"
                "static void vfr_encoder_task(u32 e) { (void)e; }\n"
                "static int vfr_owns_hooks(void) { return 1; }\n"
                "static void vfr_release_tables(void) {}\n"
                "static void vfr_audio_task(u32 e) { (void)e; }\n"
                "static z72_u32 z72_slow_shutter_mux(z72_u32 c, z72_u32 f, z72_movie_finish n) { return n(c, f); }\n"
            ),
            "movie_slow_shutter_hud.h": (
                "static int install_shutter_hud(void) { return 1; }\n"
                "static int shutter_hud_ready(void) { return 1; }\n"
            ),
        }

        ok, out = vp_host_util.run_plugin_harness(
            files_to_copy={},
            extra_headers=extra_headers,
            harness_path=HERE / "slow_shutter_harness.c",
            extra_srcs=("extensions/sdk/movie/movie_capture.c",),
        )
        self.assertTrue(ok, f"movie_slow_shutter host C tests failed:\n{out}")

    def test_05a_06a_09_11_movie_raw_host_c(self) -> None:
        raw_dir = vp_host_util.REPO_ROOT / "extensions/plugins/movie_raw"

        def prep_raw(name: str, extra: list[tuple[str, str]] = ()) -> str:
            text = (raw_dir / name).read_text(encoding="utf-8")
            text = vp_host_util.strip_arm_asm(text)
            for old, new in extra:
                text = text.replace(old, new)
            return text

        rec_src = prep_raw(
            "record.c",
            extra=[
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
                    "        if (!address) return 0;",
                ),
            ],
        )

        # Redirect movie_raw_source.h for host pointers & controllable profile_matches
        mrs_src = (vp_host_util.REPO_ROOT / "extensions/sdk/movie/movie_raw_source.h").read_text(encoding="utf-8")
        mrs_src = (
            mrs_src.replace(
                "#define Z72_RAW_WORD(a) (*(const volatile z72_u32 *)(a))",
                "#define Z72_RAW_WORD(a) (*(const volatile z72_u32 *)harness_mem((z72_u32)(a)))",
            )
            .replace(
                "#define Z72_RAW_HALF(a) (*(const volatile unsigned short *)(a))",
                "#define Z72_RAW_HALF(a) (*(const volatile unsigned short *)harness_mem((z72_u32)(a)))",
            )
            .replace(
                "#define Z72_RAW_BYTE(a) (*(const volatile unsigned char *)(a))",
                "#define Z72_RAW_BYTE(a) (*(const volatile unsigned char *)harness_mem((z72_u32)(a)))",
            )
            .replace(
                "static inline int z72_raw_identity_span(z72_u32 address,z72_u32 bytes)\n{\n"
                "    for (z72_u32 section=address>>20;section<=(address+bytes-1u)>>20;++section) {\n"
                "        z72_u32 entry=Z72_RAW_WORD(PAGE_TABLE+4u*section)^(section<<20);\n"
                "        if (entry!=0x14422u && entry!=0x14426u) return 0;\n"
                "    }\n"
                "    return 1;\n"
                "}",
                "static inline int z72_raw_identity_span(z72_u32 address,z72_u32 bytes)\n{ return mock_z72_raw_identity_span(address, bytes); }",
            )
            .replace(
                "static inline z72_u32 z72_source_fps_num(void)\n{\n    return z72_raw_mode_fps_num(z72_mode,Z72_RAW_WORD(0xb1f5995cu),Z72_RAW_WORD(0xb1f59960u));\n}",
                "static inline z72_u32 z72_source_fps_num(void)\n{ return mock_z72_source_fps_num_val; }",
            )
            .replace(
                "static inline int z72_raw_profile_matches(void)\n{",
                "static inline int z72_raw_profile_matches(void)\n{ return mock_z72_raw_profile_matches_val;",
            )
            .replace(
                "static inline z72_u32 z72_raw_slot_at_tail(z72_u32 tail_offset)\n{",
                "static inline z72_u32 z72_raw_slot_at_tail(z72_u32 tail_offset)\n{ (void)tail_offset; return mock_z72_raw_slot_at_tail_val;",
            )
        )

        # In mov_sink.h, redirect u32 *slots=(u32 *)MOV_FILE_CALLBACKS to harness_mem(MOV_FILE_CALLBACKS)
        mov_sink_src = prep_raw(
            "movie_raw_mov_sink.h",
            extra=[
                ("u32 *const slots=(u32 *)MOV_FILE_CALLBACKS;", "u32 *const slots=(u32 *)harness_mem(MOV_FILE_CALLBACKS);"),
            ],
        )

        # In pcm.h, relax physical RAM bounds check ONLY for host heap pointers while keeping size/align/bounds!
        pcm_src = prep_raw(
            "movie_raw_pcm.h",
            extra=[
                (
                    "base>=0xb7d00000u && base<=0xbaa00000u-total && !(base&63u) &&",
                    "base && !(base&63u) &&",
                ),
            ],
        )

        prefetch_src = prep_raw(
            "movie_raw_prefetch.h",
            extra=[
                ("for (;;) {\n        prefetch_step();", "for (; !worker_stop;) {\n        prefetch_step();"),
            ],
        )

        pci_src = prep_raw(
            "movie_raw_pci_cache.h",
            extra=[
                ('__asm__ volatile("mov %0, sp":"=r"(sp));', "sp = 0;"),
            ],
        )

        extra_headers = {
            "raw_record_under_test.c": rec_src,
            "movie_raw_source.h": mrs_src,
            "raw.h": prep_raw("raw.h"),
            "movie_raw_dma.h": prep_raw("movie_raw_dma.h"),
            "movie_raw_mode_profile.h": prep_raw("movie_raw_mode_profile.h"),
            "movie_raw_diagnostics.h": prep_raw("movie_raw_diagnostics.h"),
            "movie_raw_mov_sink.h": mov_sink_src,
            "movie_raw_mov_sync.h": prep_raw("movie_raw_mov_sync.h"),
            "movie_raw_hd_live.h": prep_raw("movie_raw_hd_live.h"),
            "movie_raw_raster_copy.h": prep_raw("movie_raw_raster_copy.h"),
            "movie_raw_nef_stream.h": prep_raw("movie_raw_nef_stream.h"),
            "movie_raw_prefetch.h": prefetch_src,
            "movie_raw_directory.h": prep_raw("movie_raw_directory.h"),
            "movie_raw_pcm.h": pcm_src,
            "movie_raw_volume_timing.h": prep_raw("movie_raw_volume_timing.h"),
            "movie_raw_pci_cache.h": pci_src,
            "movie_raw_nvme_timing.h": prep_raw("movie_raw_nvme_timing.h"),
            "movie_raw_exfat_prefetch.h": prep_raw("movie_raw_exfat_prefetch.h"),
            "movie_raw_mov_contention.h": prep_raw("movie_raw_mov_contention.h"),
            "movie_raw_mxic_record.h": prep_raw("movie_raw_mxic_record.h"),
            "movie_raw_nvme_admin_snapshot.h": prep_raw("movie_raw_nvme_admin_snapshot.h"),
            "movie_raw_size_segments.h": prep_raw("movie_raw_size_segments.h"),
        }

        ok, out = vp_host_util.run_plugin_harness(
            files_to_copy={},
            extra_headers=extra_headers,
            harness_path=HERE / "raw_harness.c",
            extra_srcs=("extensions/sdk/movie/movie_capture.c",),
        )
        self.assertTrue(ok, f"movie_raw host C tests failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
