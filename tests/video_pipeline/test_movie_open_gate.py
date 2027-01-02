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
        def prep_transforms(naked_fns: tuple[str, ...] = (), extra: list[tuple[str, str]] = ()) -> list:
            items: list = [vp_host_util.strip_arm_asm]
            if naked_fns:
                items.append(lambda s, fns=naked_fns: vp_host_util.rewrite_naked_functions(s, fns))
            items.extend(extra)
            return items

        main_transforms = prep_transforms(
            naked_fns=("sensor_notice", "capture_notify"),
            extra=[
                ('#include "../c_series/c_series.h"', "/* c_series mocked by harness */"),
                ('#include "movie_nlog_completion.h"', '#include "test_stub_og_completion.h"'),
                ('#include "open_gate_isp_aux.h"', '#include "test_stub_og_isp_aux.h"'),
                ('#include "open_gate_band.h"', '#include "test_stub_og_band.h"'),
                ("#define WORD(a) (*(volatile u32 *)(a))", "#define WORD(a) (*(volatile u32 *)harness_mem((u32)(a)))"),
                ("#define HALF(a) (*(volatile unsigned short *)(a))", "#define HALF(a) (*(volatile unsigned short *)harness_mem((u32)(a)))"),
                ("#define BYTE(a) (*(volatile u8 *)(a))", "#define BYTE(a) (*(volatile u8 *)harness_mem((u32)(a)))"),
                ("#define CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))", "#define CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))"),
                ("for (;;)", "for (; !worker_stop;)"),
                (
                    "        if ((address&3u) || !((address>=0x10020000u && address<=0x12497b78u-sizeof(task_descriptor)) ||\n"
                    "            known_ram(address,sizeof(task_descriptor)))) return 0;",
                    "        if (!address) return 0;\n"
                    "        /* host pointer accepted */",
                ),
            ],
        )

        # Redirect movie_raw_source.h hardware macros + z72_raw_identity_span for host pointers.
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
        ]

        # In open_gate_sensor_start.h, relax known_ram() to accept host pointers while preserving size/align checks,
        # and make packet_address() return mock_sensor_packet_ptr.
        sensor_start_transforms = prep_transforms(
            extra=[
                (
                    "static int known_ram(u32 address,u32 bytes)\n{\n"
                    "    return !(address&3u) && address>=0xb1800000u && address<=0xb6000000u-bytes &&\n"
                    "        z72_raw_identity_span(address,bytes);\n"
                    "}",
                    "static int known_ram(u32 address,u32 bytes)\n{\n"
                    "    return !(address&3u) && address &&\n"
                    "        z72_raw_identity_span(address,bytes);\n"
                    "}",
                ),
                (
                    "static u32 packet_address(void)\n{",
                    "static u32 mock_sensor_packet_ptr; static u32 packet_address(void)\n{ if (mock_sensor_packet_ptr) return mock_sensor_packet_ptr;",
                ),
            ],
        )

        og_pfx = "extensions/plugins/movie_open_gate/"
        wrapped = [
            vp_host_util.WrappedFileSpec(og_pfx + "movie_open_gate.c", "open_gate_under_test.c", transforms=main_transforms),
            vp_host_util.WrappedFileSpec("extensions/sdk/movie/movie_raw_source.h", "movie_raw_source.h", transforms=mrs_transforms),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate.h", "open_gate.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_sensor_start.h", "open_gate_sensor_start.h", transforms=sensor_start_transforms),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_window_transport.h", "open_gate_window_transport.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_apply_shadows.h", "open_gate_apply_shadows.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_diagnostics.h", "open_gate_diagnostics.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_standby.h", "open_gate_standby.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_live_codec.h", "open_gate_live_codec.h", transforms=prep_transforms(naked_fns=("live_metadata_native",))),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_isp_input.h", "open_gate_isp_input.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_isp_ring.h", "open_gate_isp_ring.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_mipu.h", "open_gate_mipu.h", transforms=prep_transforms(naked_fns=("mipu_seed_ring",))),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_native_writer.h", "open_gate_native_writer.h", transforms=prep_transforms(naked_fns=("native_writer_entry",))),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_native_record.h", "open_gate_native_record.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_raster_pair.h", "open_gate_raster_pair.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(
                og_pfx + "open_gate_full_preview.h",
                "open_gate_full_preview.h",
                transforms=prep_transforms(extra=[
                    (
                        "store(&og_full_job,ready ? OG_FULL_SCALED : OG_FULL_IDLE);",
                        "store(&og_full_job,ready ? OG_FULL_SCALED : OG_FULL_IDLE); mock_after_og_full_process();",
                    ),
                ]),
            ),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_record_menu.h", "open_gate_record_menu.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_mode_icons.h", "open_gate_mode_icons.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_icon_assets.h", "open_gate_icon_assets.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_1372p_icon.h", "open_gate_1372p_icon.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_1372p_high_icons.h", "open_gate_1372p_high_icons.h", transforms=prep_transforms()),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_i_picker.h", "open_gate_i_picker.h", transforms=prep_transforms(naked_fns=("og_i_page_redraw_hook",))),
            vp_host_util.WrappedFileSpec(og_pfx + "open_gate_i_wheel.h", "open_gate_i_wheel.h", transforms=prep_transforms()),
        ]

        extra_headers = {
            "test_stub_og_completion.h": "/* mocked by open_gate_harness.c */\n",
            "test_stub_og_isp_aux.h": "static void install_isp_aux_hooks(void) {}\n",
            "test_stub_og_band.h": (
                "static int og_band_gain_filtered;\n"
                "static void og_band_build_lut(void) {}\n"
                "static int og_band_correct(u32 y) { (void)y; return 1; }\n"
            ),
        }

        ok, out = vp_host_util.run_plugin_harness(
            files_to_copy={},
            wrapped_files=wrapped,
            extra_headers=extra_headers,
            harness_path=HERE / "open_gate_harness.c",
            extra_srcs=("extensions/sdk/movie/movie_capture.c",),
        )
        self.assertTrue(ok, f"movie_open_gate host C tests failed:\n{out}")


if __name__ == "__main__":
    unittest.main()
