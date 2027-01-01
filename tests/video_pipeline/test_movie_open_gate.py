# SPDX-License-Identifier: MIT
"""Host C tests executing real extensions/plugins/movie_open_gate/* + sdk/movie/movie_capture.c.

Covers:
- Item 3: Missing D-Cache invalidation on DMA-written H.264 SPS (open_gate_live_codec.h)
- Item 4: Partial sensor transfer leaves wide_input = 1 & mode leaked (movie_open_gate.c)
- Item 7B: Proof that Raster lock release on timeout is NOT-A-BUG (FIFO queue + quarantine)
- Item 9: 0 Hz Open Gate worker in IDLE/photo and during C-series bursts
- Item 10: Direct og_full_publish (0 memcpy, 0 pre-invalidate, bit-exact) + !updated safety
"""

from __future__ import annotations

import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import vp_host_util  # noqa: E402


class TestMovieOpenGate(unittest.TestCase):
    def test_movie_open_gate_host_suite(self) -> None:
        og_dir = vp_host_util.REPO_ROOT / "extensions/plugins/movie_open_gate"

        def prep(filename: str, naked_fns: tuple[str, ...] = (), extra: list[tuple[str, str]] = ()) -> str:
            text = (og_dir / filename).read_text(encoding="utf-8")
            text = vp_host_util.strip_arm_asm(text)
            if naked_fns:
                text = vp_host_util.rewrite_naked_functions(text, naked_fns)
            for old, new in extra:
                text = text.replace(old, new)
            return text

        main_c = prep(
            "movie_open_gate.c",
            naked_fns=("sensor_notice", "capture_notify"),
            extra=[
                ('#include "../c_series/c_series.h"', '/* c_series mocked by harness */'),
                ("#define WORD(a) (*(volatile u32 *)(a))", "#define WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))"),
                ("#define HALF(a) (*(volatile unsigned short *)(a))", "#define HALF(a) (*(volatile unsigned short *)harness_mem((u32)(a)))"),
                ("#define BYTE(a) (*(volatile u8 *)(a))", "#define BYTE(a) (*(volatile u8 *)harness_mem((u32)(a)))"),
                ("#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))"),
                ("for (;;)", "for (; !worker_stop;)"),
                (
                    "        if ((address&3u) || !((address>=0x10020000u && address<=0x12497b78u-sizeof(task_descriptor)) ||\n"
                    "            known_ram(address,sizeof(task_descriptor)))) return 0;",
                    "        if (!address) return 0;",
                ),
            ],
        )

        # Redirect movie_raw_source.h hardware macros + z72_raw_identity_span for host pointers.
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
                "static inline int z72_raw_identity_span(z72_u32 address,z72_u32 bytes)\n"
                "{ return mock_z72_raw_identity_span(address, bytes); }",
            )
        )

        # In open_gate_sensor_start.h, relax known_ram() to accept host pointers while preserving size/align checks,
        # and make packet_address() return mock_sensor_packet_ptr.
        sensor_start_src = prep(
            "open_gate_sensor_start.h",
            extra=[
                (
                    "static int known_ram(u32 address,u32 bytes)\n{\n"
                    "    return !(address&3u) && address>=0xb1800000u && address<=0xb6000000u-bytes &&\n"
                    "        z72_raw_identity_span(address,bytes);\n"
                    "}",
                    "static int known_ram(u32 address,u32 bytes)\n{\n"
                    "    return !(address&3u) && address && z72_raw_identity_span(address,bytes);\n"
                    "}",
                ),
            ],
        )
        # Override packet_address() to use mock_sensor_packet_ptr when set
        sensor_start_src = sensor_start_src.replace(
            "static u32 packet_address(void)\n{",
            "static u32 mock_sensor_packet_ptr;\nstatic u32 packet_address(void)\n{\n    if (mock_sensor_packet_ptr) return mock_sensor_packet_ptr;",
        )

        extra_headers = {
            "open_gate_under_test.c": main_c,
            "movie_raw_source.h": mrs_src,
            "movie_nlog_completion.h": "/* mocked by open_gate_harness.c */\n",
            "open_gate.h": prep("open_gate.h"),
            "open_gate_sensor_start.h": sensor_start_src,
            "open_gate_window_transport.h": prep("open_gate_window_transport.h"),
            "open_gate_apply_shadows.h": prep("open_gate_apply_shadows.h"),
            "open_gate_diagnostics.h": prep("open_gate_diagnostics.h"),
            "open_gate_standby.h": prep("open_gate_standby.h"),
            "open_gate_live_codec.h": prep("open_gate_live_codec.h", naked_fns=("live_metadata_native",)),
            "open_gate_isp_input.h": prep("open_gate_isp_input.h"),
            "open_gate_isp_ring.h": prep("open_gate_isp_ring.h"),
            "open_gate_isp_aux.h": "static void install_isp_aux_hooks(void) {}\n",
            "open_gate_band.h": (
                "static int og_band_gain_filtered;\n"
                "static void og_band_build_lut(void) {}\n"
                "static int og_band_correct(u32 y) { (void)y; return 1; }\n"
            ),
            "open_gate_mipu.h": prep("open_gate_mipu.h", naked_fns=("mipu_seed_ring",)),
            "open_gate_native_writer.h": prep("open_gate_native_writer.h", naked_fns=("native_writer_entry",)),
            "open_gate_native_record.h": prep("open_gate_native_record.h"),
            "open_gate_raster_pair.h": prep("open_gate_raster_pair.h"),
            "open_gate_full_preview.h": prep("open_gate_full_preview.h"),
            "open_gate_record_menu.h": prep("open_gate_record_menu.h"),
            "open_gate_mode_icons.h": prep("open_gate_mode_icons.h"),
            "open_gate_icon_assets.h": prep("open_gate_icon_assets.h"),
            "open_gate_1372p_icon.h": prep("open_gate_1372p_icon.h"),
            "open_gate_1372p_high_icons.h": prep("open_gate_1372p_high_icons.h"),
            "open_gate_i_picker.h": prep("open_gate_i_picker.h", naked_fns=("og_i_page_redraw_hook",)),
            "open_gate_i_wheel.h": prep("open_gate_i_wheel.h"),
        }

        ok, out = vp_host_util.run_plugin_harness(
            files_to_copy={},
            extra_headers=extra_headers,
            harness_path=HERE / "open_gate_harness.c",
            extra_srcs=("extensions/sdk/movie/movie_capture.c",),
        )
        self.assertTrue(ok, f"movie_open_gate host C tests failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
