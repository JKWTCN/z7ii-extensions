# SPDX-License-Identifier: MIT
"""Host C (clang -m32) + ROM-backed combination tests for UI, Display/OSD,
Playback, and Wireless plugins on Nikon Z 7II C 1.70.
"""

from __future__ import annotations

from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))
if str(TESTS_DIR / "display_osd") not in sys.path:
    sys.path.insert(0, str(TESTS_DIR / "display_osd"))

import harness_common  # noqa: E402
import run_tests  # noqa: E402
import z72_host_harness  # noqa: E402

HARNESS_C = Path(__file__).resolve().parent / "ui_wireless_combo_harness.c"
ROM_PATH = Path("/home/dev/z72-qemu/.local/firmware/eg1840_mas_01700.bin")
ROM_BASE = 0x10020000
DATA_ROM = 0x12399F94
DATA_RAM = 0xB1800000
DATA_LEN = 0xAEDB8


def _strip_includes(names: tuple[str, ...]):
    def _fn(src: str) -> str:
        for name in names:
            src = re.sub(rf'^\s*#include\s+"{re.escape(name)}"\s*$', "", src, flags=re.MULTILINE)
        return src

    return _fn


def _strip_visibility(src: str) -> str:
    return src.replace('__attribute__((visibility("hidden")))', "")


def _redirect_word_byte(src: str) -> str:
    src = src.replace("#define ISO_WORD(a) (*(volatile z72_u32 *)(a))", "#define ISO_WORD(a) VMEM_WORD(a)")
    src = src.replace("#define ISO_BYTE(a) (*(volatile unsigned char *)(a))", "#define ISO_BYTE(a) VMEM_BYTE(a)")
    src = src.replace(
        "#define ISO_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
        "#define ISO_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call((z72_u32)(a)))",
    )
    src = re.sub(
        r"\*\(\s*const\s+volatile\s+unsigned\s+char\s*\*\s*\)\s*(\([^)]+\)|[A-Za-z_][A-Za-z0-9_]*)",
        r"VMEM_BYTE(\1)",
        src,
    )
    src = re.sub(
        r"\*\(\s*volatile\s+unsigned\s+char\s*\*\s*\)\s*(\([^)]+\)|0x[0-9a-fA-F]+u?|[A-Za-z_][A-Za-z0-9_]*)",
        r"VMEM_BYTE(\1)",
        src,
    )
    src = re.sub(
        r"\(\(\s*volatile\s+unsigned\s+char\s*\*\s*\)\s*(\([^)]+\)|0x[0-9a-fA-F]+u?)\)",
        r"vmem_u8(\1)",
        src,
    )
    src = re.sub(
        r"__atomic_compare_exchange_n\s*\(\s*\(u32\s*\*\)\s*([A-Z_]+)\s*,",
        r"__atomic_compare_exchange_n((u32 *)vmem_u32(\1),",
        src,
    )
    return src


def _transform_f2_native_input(src: str) -> str:
    src = src.replace(
        '__attribute__((naked)) static int native_my_menu(u32 packet __attribute__((unused)))\n'
        '{\n'
        '    __asm volatile("push.w {r4-r8,lr}\\n ldr.w pc, 1f\\n .p2align 2\\n"\n'
        '                   "1: .word 0x10654353");\n'
        '}',
        "static int native_my_menu(u32 packet) { return host_native_my_menu(packet); }",
    )
    src = src.replace(
        '__attribute__((naked)) static int real_property(u32 id __attribute__((unused)),\n'
        '                                               u32 *value __attribute__((unused)))\n'
        '{\n'
        '    __asm volatile("push {r3,r4,r5,lr}\\n mov r4,r1\\n ldr.w pc, 1f\\n .p2align 2\\n"\n'
        '                   "1: .word 0x101017dd");\n'
        '}',
        "static int real_property(uint32_t id, uint32_t *value) { return host_real_property(id, value); }",
    )
    src = re.sub(
        r'__attribute__\(\(naked\)\)\s*static\s+void\s+property_stage\(void\)\s*\{[^}]*\}',
        "static void property_stage(void) {}",
        src,
    )
    src = src.replace("u32 *out=(u32 *)packet;", "u32 *out=(u32 *)vmem_ptr(packet);")
    src = src.replace("z72_f2_clear_key((u32 *)packet,menu_button);", "z72_f2_clear_key((u32 *)vmem_ptr(packet),menu_button);")
    return src


def _transform_af_input(src: str) -> str:
    return src.replace("static u32 pending[Z72_F2_BUTTONS];", "static u32 af_pending_arr[Z72_F2_BUTTONS];").replace(
        "pending[", "af_pending_arr["
    )


def _transform_nlog_input(src: str) -> str:
    # Extract the real input() function from extensions/plugins/movie_nlog/controls.h
    m = re.search(r"(static void input\(u32 packet\)\s*\{.*?\n\})", src, flags=re.DOTALL)
    if not m:
        raise AssertionError("Could not find input() in movie_nlog/controls.h")
    fn = m.group(1)
    fn = fn.replace("static void input(u32 packet)", "static void nlog_input(u32 packet)")
    fn = fn.replace("claimed_key", "nlog_claimed_key")
    fn = fn.replace("stop_stream(", "nlog_stop_stream(")
    fn = fn.replace("load(&", "nlog_load(&")
    fn = fn.replace("publish(&", "nlog_publish(&")
    fn = fn.replace("enabled()", "s_nlog_enabled")
    fn = fn.replace("&session", "&s_nlog_session")
    fn = fn.replace("&stage", "&s_nlog_stage")
    fn = fn.replace("&range_active", "&s_nlog_range_active")
    fn = fn.replace("&encoder_pending", "&s_nlog_encoder_pending")
    fn = fn.replace("&failed", "&s_nlog_stop_reason")
    fn = fn.replace("&stop_reason", "&s_nlog_stop_reason")
    fn = fn.replace("bound()", "s_nlog_bound")
    fn = fn.replace("reap_encoder()", "1")
    fn = fn.replace("WORD(", "VMEM_WORD(")
    fn = fn.replace("BYTE(", "VMEM_BYTE(")
    fn = fn.replace("z72_f2_clear_key((u32 *)packet,REC);", "z72_f2_clear_key((u32 *)vmem_ptr(packet),REC);")
    fn = fn.replace("enum { REC=4 };", "enum { REC=4, USER=1, OFF=0, OPENING=1, RUNNING=2, WARM=1 };")
    return "static uint32_t nlog_claimed_key;\n" + fn + "\n"


def _transform_hist_rotation(src: str) -> str:
    src = src.replace("last_plot_orientation", "hist_last_plot_orientation")
    src = src.replace(
        '__attribute__((naked,noinline,aligned(4))) static u32 native_histogram(u32 object,u32 next,u32 c,u32 d)\n'
        '{\n'
        '    __asm__ volatile("push.w {r0-r12,lr}\\n ldr.w pc,[pc,#0]\\n .word 0x10521c3d");\n'
        '}',
        "static u32 native_histogram(u32 a,u32 b,u32 c,u32 d){(void)a;(void)b;(void)c;(void)d;return 1u;}",
    )
    src = src.replace("((const u32 *)0x1092f3f0u)[index]", "VMEM_WORD(0x1092f3f0u+4u*(index))")
    src = src.replace("const short *rect=(const short *)(HISTOGRAM_CONTROL+4u+8u*context);",
                      "const short *rect=(const short *)vmem_ptr(HISTOGRAM_CONTROL+4u+8u*context);")
    return src


def _transform_hist_histogram(src: str) -> str:
    for name in ("gui_depth", "tick_before", "output_before", "last_extra_update_end",
                 "stock_lcd_hidden", "paint_orientation", "paint_object", "paint_visible"):
        src = re.sub(rf"\b{name}\b", f"hist_{name}", src)
    src = src.replace("} sample;", "} hist_sample;")
    src = src.replace("sample.", "hist_sample.")
    src = re.sub(r"\bbefore_live\b", "hist_before_live", src)
    src = re.sub(r"(?<!\.)\bafter_live\b", "hist_after_live", src)
    src = src.replace("static int ready(void)", "static int hist_ready(void)")
    src = src.replace(".prepare_hooks=ready,", ".prepare_hooks=hist_ready,")
    return src


def _extract_c_fn(src: str, signature_prefix: str) -> str:
    m = re.search(rf"({re.escape(signature_prefix)}.*?\n\}})", src, flags=re.DOTALL)
    if not m:
        raise AssertionError(f"Could not extract function starting with {signature_prefix!r}")
    return m.group(1) + "\n"


def _transform_lcd_hold_eye(src: str) -> str:
    fn = _extract_c_fn(src, "static u32 gui_eye_sample(void)")
    return harness_common.redirect_raw_calls(fn)


def _transform_catalog_snapshot(src: str) -> str:
    return _extract_c_fn(src, "void z72_catalog_snapshot(void)")


def _transform_ftp_holds(src: str) -> str:
    return _extract_c_fn(src, "int ftp_holds_wifi(void)")


def _transform_gallery_holds(src: str) -> str:
    return _extract_c_fn(src, "int gallery_holds_wifi(void)").replace("invalidate(", "mock_invalidate(")


def _transform_battery(src: str) -> str:
    for name in ("gui_depth", "previous_output", "native_bound", "fixed_product",
                 "render_text", "text_descriptor", "text_orientation"):
        src = re.sub(rf"\b{name}\b", f"batt_{name}", src)
    src = re.sub(r"\bretire\(", "batt_retire(", src)
    return "#undef WORD\n#undef BYTE\n#undef CALL\n#undef DISPLAY_SNAPSHOT\n" + src


def _transform_focal(src: str) -> str:
    for name in ("gui_depth", "output_before", "mode_before"):
        src = re.sub(rf"\b{name}\b", f"focal_{name}", src)
    return "#undef WORD\n#undef BYTE\n#undef CALL\n" + src


def _transform_focus_distance(src: str) -> str:
    src = re.sub(r"\bhud\[", "fd_hud[", src)
    for name in ("last_output", "lcd_orientation", "lcd_scale_visible", "gui_depth", "output_before"):
        src = re.sub(rf"\b{name}\b", f"fd_{name}", src)
    src = re.sub(r"\bshooting_live\b", "fd_shooting_live", src)
    src = re.sub(r"(?<!\.)\bbefore_live\b", "fd_before_live", src)
    src = re.sub(r"(?<!\.)\bafter_live\b", "fd_after_live", src)
    src = src.replace(".update_live=before_live,.after_live=after_live,",
                      ".update_live=fd_before_live,.after_live=fd_after_live,")
    src = src.replace(".before_live_idle=before_live,.after_live_idle=after_live",
                      ".before_live_idle=fd_before_live,.after_live_idle=fd_after_live")
    src = re.sub(r"\bpresent\(", "fd_present(", src)
    src = re.sub(r"\bvalid_ram\(", "fd_valid_ram(", src)
    src = re.sub(r"\bdraw_rect\(", "fd_draw_rect(", src)
    return "#undef WORD\n#undef BYTE\n#undef CALL\n" + src


def _transform_custom_disp(src: str) -> str:
    src = src.replace("#define DISP_WORD(a) (*(volatile z72_u32 *)(a))", "#define DISP_WORD(a) VMEM_WORD(a)")
    src = src.replace("#define DISP_BYTE(a) (*(volatile unsigned char *)(a))", "#define DISP_BYTE(a) VMEM_BYTE(a)")
    src = src.replace(
        "#define DISP_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
        "#define DISP_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call((z72_u32)(a)))",
    )
    return src


def _transform_graphics(src: str) -> str:
    src = src.replace("static u32 overlay_active,overlay_seq;", "static u32 overlay_active,overlay_seq;")
    src = src.replace("((void (*)(volatile u32 *))GRAPHICS_NATIVE)(message);", "(void)message;")
    src = src.replace("((void (*)(u32,u32))TEXT_COMPLETE)(0x42010063u,local[6]);", "(void)local;")
    src = src.replace("table[7]=(u32)painter;", "table[7]=(u32)(uintptr_t)painter;")
    return src


def _transform_trap_capture(src: str) -> str:
    return src.replace("static void register_services(", "static void trap_register_services(").replace(
        ".register_services=register_services,", ".register_services=trap_register_services,"
    )


def _transform_hist_rotation_wrap(src: str) -> str:
    return "#undef WORD\n#undef BYTE\n#undef CALL\n" + _transform_hist_rotation(src)


def _transform_hist_histogram_wrap(src: str) -> str:
    return "#undef WORD\n#undef BYTE\n#undef CALL\n" + _transform_hist_histogram(src)


def _transform_wifi_idle(src: str) -> str:
    return src


def _compile_and_run(section: int, wrapped: dict[str, tuple[str, list]], extra_headers: dict[str, str] | None = None) -> tuple[bool, str]:
    toolchain = run_tests.detect_host_toolchain(default_arch="i686")
    with tempfile.TemporaryDirectory(prefix=f"z72-ui-combo-s{section}-") as tmp:
        work = Path(tmp)
        (work / "vmem_harness.h").write_text(harness_common.VMEM_HEADER, encoding="utf-8")
        (work / "feature_registry.h").write_text(
            f"#define Z72_FEATURE_COUNT {3 if section == 3 else 1}u\n#define Z72_MODULE_COUNT 1u\n",
            encoding="ascii",
        )
        for dest_name, rel_path in harness_common._DEFAULT_SDK_HEADERS:
            harness_common.prepare_header(rel_path, work / dest_name)
        for dest_name, (rel_path, extra_transforms) in wrapped.items():
            harness_common.prepare_header(rel_path, work / dest_name, extra_transform=extra_transforms)
        if extra_headers:
            for name, content in extra_headers.items():
                (work / name).write_text(content, encoding="utf-8")
        driver = work / "test_combo_driver.c"
        driver.write_text(
            "\n".join(
                [
                    f"/* z72-test: include={work} */",
                    f"/* z72-test: include={REPO_ROOT / 'extensions/plugins/f2_controls'} */",
                    f"/* z72-test: include={REPO_ROOT / 'extensions/plugins/custom_disp'} */",
                    f"/* z72-test: include={REPO_ROOT / 'extensions/plugins/digital_teleconverter'} */",
                    f"/* z72-test: include={REPO_ROOT / 'extensions/plugins/iso_double_click'} */",
                    f"/* z72-test: include={REPO_ROOT / 'extensions/plugins/af_area_shortcut'} */",
                    f"/* z72-test: include={REPO_ROOT / 'extensions/plugins/trap_focus'} */",
                    f"/* z72-test: include={REPO_ROOT / 'extensions/plugins/histogram_horizon'} */",
                    f"/* z72-test: include={REPO_ROOT / 'extensions/plugins/battery_percent'} */",
                    f"/* z72-test: include={REPO_ROOT / 'extensions/plugins/focal_length'} */",
                    f"/* z72-test: include={REPO_ROOT / 'extensions/plugins/lcd_hold'} */",
                    f"/* z72-test: define=COMBO_SECTION={section} */",
                    "/* z72-test: flags=-Wno-sign-compare -Wno-missing-field-initializers -Wno-shift-negative-value -Wno-unused-parameter -Wno-unused-variable */",
                    f'#include "{HARNESS_C}"',
                ]
            )
            + "\n",
            encoding="utf-8",
        )
        shim_cache = (
            run_tests.WindowsUcrtShimCache(toolchain, work)
            if toolchain.kind == "llvm-ucrt"
            else None
        )
        ok, _dt, out = run_tests.run_c_test(
            driver, toolchain, shim_cache, work, timeout=30, arch_override="i686"
        )
        return ok, out


class TestUiWirelessCombinations(unittest.TestCase):
    def test_section1_input_and_key_claim_combinations(self) -> None:
        nlog_controls = (REPO_ROOT / "extensions/plugins/movie_nlog/controls.h").read_text(encoding="utf-8")
        wrapped = {
            "real_f2_native_input.c": (
                "extensions/plugins/f2_controls/native_input.c",
                [_strip_includes(("native.h", "display_state.h", "inline_call.h", "raw_input.h")), _transform_f2_native_input],
            ),
            "real_tele_control.c": (
                "extensions/plugins/digital_teleconverter/control.c",
                [
                    _strip_includes(("services.h", "display_state.h", "teleconverter.h", "live_zoom.h", "host_version.h", "photo_menu.h", "photo_crop.h")),
                    _strip_visibility,
                    lambda src: src.replace("z72_host_detect()==Z72_HOST_R5", "1"),
                ],
            ),
            "real_af_input.c": (
                "extensions/plugins/af_area_shortcut/input.c",
                [_strip_includes(("shortcut.h", "display_state.h")), _strip_visibility, _transform_af_input],
            ),
            "real_iso.c": (
                "extensions/plugins/iso_double_click/iso.c",
                [_strip_includes(("iso.h", "extension_settings.h", "features.h")), _strip_visibility, _redirect_word_byte],
            ),
            "real_custom_disp_cycle.c": (
                "extensions/plugins/custom_disp/cycle.c",
                [_strip_includes(("disp.h", "live_draw.h", "live_frame.h", "diagnostics.h", "lcd_presets.h", "display_state.h", "photo_status.h", "inline_call.h")), _strip_visibility, _transform_custom_disp],
            ),
            "real_trap_capture.c": (
                "extensions/plugins/trap_focus/capture.c",
                [_strip_includes(("trap.h", "services.h", "photo_menu.h", "status_icons.h")), _strip_visibility, _transform_trap_capture],
            ),
        }
        extra = {
            "real_nlog_input.h": _transform_nlog_input(nlog_controls),
        }
        ok, out = _compile_and_run(1, wrapped, extra_headers=extra)
        self.assertTrue(ok, f"Section 1 failed:\n{out}")
        self.assertNotIn("FAIL ", out, f"Section 1 had assertion failure:\n{out}")
        self.assertIn("ALL SECTION 1 TESTS PASSED", out)

    def test_section2_display_osd_stacking_combinations(self) -> None:
        wrapped = {
            "real_graphics.c": (
                "extensions/sdk/display/graphics.c",
                [_strip_includes(("graphics.h", "features.h")), _transform_graphics],
            ),
            "real_lcd_orientation.c": (
                "extensions/sdk/display/lcd_orientation.c",
                [_strip_includes(("lcd_orientation.h",))],
            ),
            "real_lcd_presets.c": (
                "extensions/sdk/display/lcd_presets.c",
                [_strip_includes(("lcd_presets.h",))],
            ),
            "real_hist_rotation.c": (
                "extensions/plugins/histogram_horizon/rotation.c",
                [_strip_includes(("histogram.h", "display_state.h", "graphics.h", "inline_call.h", "lcd_orientation.h")), _transform_hist_rotation_wrap],
            ),
            "real_hist_histogram.c": (
                "extensions/plugins/histogram_horizon/histogram.c",
                [_strip_includes(("features.h", "display_state.h", "histogram.h", "lcd_presets.h", "live_frame.h", "live_draw.h")), _strip_visibility, _transform_hist_histogram_wrap],
            ),
            "real_battery_display.c": (
                "extensions/plugins/battery_percent/display.c",
                [_strip_includes(("battery.h", "display_state.h", "live_draw.h", "graphics.h", "lcd_orientation.h")), _transform_battery],
            ),
            "real_focal_display.c": (
                "extensions/plugins/focal_length/display.c",
                [_strip_includes(("focal.h", "display_state.h", "live_draw.h", "inline_call.h")), _transform_focal],
            ),
            "real_focus_distance.c": (
                "extensions/plugins/focus_distance/display.c",
                [_strip_includes(("display_state.h", "features.h", "graphics.h", "lcd_orientation.h", "photo_capture_state.h")), _strip_visibility, _transform_focus_distance],
            ),
            "real_lcd_hold.h": (
                "extensions/plugins/lcd_hold/lcd_hold.h",
                [_strip_includes(("display_state.h",))],
            ),
        }
        lcd_hold_src = (REPO_ROOT / "extensions/plugins/lcd_hold/display.c").read_text(encoding="utf-8")
        ok, out = _compile_and_run(
            2, wrapped, extra_headers={"real_lcd_hold_eye.h": _transform_lcd_hold_eye(lcd_hold_src)}
        )
        self.assertTrue(ok, f"Section 2 failed:\n{out}")
        self.assertNotIn("FAIL ", out, f"Section 2 had assertion failure:\n{out}")
        self.assertIn("ALL SECTION 2 TESTS PASSED", out)

    def test_section3_playback_and_wireless_concurrency(self) -> None:
        wrapped = {
            "real_wifi_idle.c": (
                "extensions/sdk/network/wifi_idle.c",
                [_strip_includes(("wireless.h", "features.h")), _redirect_word_byte, _transform_wifi_idle],
            ),
        }
        cat_src = (REPO_ROOT / "extensions/sdk/playback/playback_catalog.c").read_text(encoding="utf-8")
        ftp_src = (REPO_ROOT / "extensions/plugins/ftp_upload/service.c").read_text(encoding="utf-8")
        gal_src = (REPO_ROOT / "extensions/plugins/browser_gallery/service.c").read_text(encoding="utf-8")
        ok, out = _compile_and_run(
            3,
            wrapped,
            extra_headers={
                "real_catalog_snapshot.h": _transform_catalog_snapshot(cat_src),
                "real_ftp_holds.h": _transform_ftp_holds(ftp_src),
                "real_gallery_holds.h": _transform_gallery_holds(gal_src),
            },
        )
        self.assertTrue(ok, f"Section 3 failed:\n{out}")
        self.assertNotIn("FAIL ", out, f"Section 3 had assertion failure:\n{out}")
        self.assertIn("ALL SECTION 3 TESTS PASSED", out)

    @unittest.skipUnless(ROM_PATH.is_file(), "Stock C 1.70 ROM not present")
    def test_rom_c170_ui_wireless_sites_and_ram_invariants(self) -> None:
        rom = ROM_PATH.read_bytes()

        def rom_u32(va: int) -> int:
            return struct.unpack_from("<I", rom, va - ROM_BASE)[0]

        def ram_init_u32(va: int) -> int:
            assert DATA_RAM <= va < DATA_RAM + DATA_LEN
            return struct.unpack_from("<I", rom, (DATA_ROM - ROM_BASE) + (va - DATA_RAM))[0]

        # Key inline hook sites across UI/Display/Playback plugins
        sites = (
            (0x1038B698, 0xFEF1F7FF, 0x07A84C52),  # raw_input packet_site
            (0x1029EEE0, 0xFCA0F7FF, 0x0F00F1B8),  # f2_controls dial_site
            (0x1065434E, 0x41F0E92D, 0x4604B086),  # f2_controls my_menu_site
            (0x10524924, 0xBCB2F004, 0x2011BD70),  # custom_disp count_brackets
            (0x104E1864, 0xFF6BF040, 0xD0E52800),  # custom_disp page3_draw
            (0x1055AC2A, 0xFA06F7FA, 0x41F0E8BD),  # custom_disp wb_visibility
            (0x1055940A, 0xFE57F7FF, 0x482BB158),  # custom_disp movie_time
            (0x10528242, 0xFCA3F7FB, 0xF240BD7F),  # focal_length submit
            (0x1055D244, 0xFEF9F7F7, 0x41F0E8BD),  # focal_length vis
            (0x106316D8, 0xFF12F7FF, 0xF0644605),  # lcd_hold req_output
            (0x1074DC96, 0xFC33F6E3, 0x46022305),  # lcd_hold playback
            (0x1044ECCC, 0xFC18F1E2, 0x2803B118),  # lcd_hold menu
            (0x1061C972, 0xFDC5F014, 0x2801B128),  # lcd_hold touch
            (0x1069579E, 0xF8BAF52F, 0x48124604),  # lcd_hold eye_sample
            (0x10521C38, 0x5FFFE92D, 0x46054C16),  # histogram paint
            (0x10722676, 0xFBCFF733, 0xD0002800),  # burst seek
        )
        for va, orig, cont in sites:
            self.assertEqual(rom_u32(va), orig, f"orig mismatch at {va:#x}")
            self.assertEqual(rom_u32(va + 4), cont, f"cont mismatch at {va + 4:#x}")

        # Initial .data RAM assumptions
        self.assertEqual(ram_init_u32(0xB1823598 + 0x14), 0x104EA4CF)
        self.assertEqual(ram_init_u32(0xB1823598 + 0x1C), 0x104EA8E9)
        self.assertEqual(ram_init_u32(0xB1824F14), 0x1044F6E1)
        self.assertEqual(ram_init_u32(0xB1817C24), 0x4000)
        self.assertEqual(ram_init_u32(0xB1817C24 + 8), 0x1145)
        self.assertEqual(ram_init_u32(0xB1818000), 0x4000)
        self.assertEqual(ram_init_u32(0xB1818000 + 8), 0x114A)

        # Widget descriptor table entries
        self.assertEqual(rom_u32(0x1094AAA4), 0xB181F8AC)
        self.assertEqual(rom_u32(0x1094AA24 + 58 * 4), 0xB1821134)
        self.assertEqual(rom_u32(0x1094AA24 + 60 * 4), 0xB18213D4)


if __name__ == "__main__":
    unittest.main()
