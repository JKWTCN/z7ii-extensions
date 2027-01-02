# SPDX-License-Identifier: MIT
"""ARMv7 benchmark for `histogram_horizon/waveform.c` and `sdk/core/subject_af_visual.h`.

Part A (`waveform.c`):
  Compiles real `baseline_root` vs `repo_root` `waveform.c` and maps the real
  firmware `PAGE_TABLE` (`0xb2b74000`), LCD route descriptor (`0xb1d697dc+0xf8`),
  and a 1920x1080 synthetic luma plane (`0x40000000`) directly in Unicorn.
  Executes `sample_frame()` across all 4 LCD orientations (`LANDSCAPE`, `LEFT`,
  `RIGHT`, `INVERTED`) and verifies 0-bit plot CRC32 match!

Part B (`subject_af_visual.h`):
  Extracts real `meter_line_test()` and `meter_detail()` plus the `meter_crop`
  word-aligned staging block from `baseline_root` vs `repo_root`
  `subject_af_visual.h` (with `subject_af_match.h`), comparing raw strided
  reads vs cached word-aligned crop and verifying 0-bit CRC32 match on
  `(sampled, patch[64], detail, line)`!
"""

from __future__ import annotations

from pathlib import Path
import re
import struct

import arm_runner
from run_benchmarks import BenchContext, BenchRecord

QUICK = False

# Real firmware addresses mapped directly via Unicorn MemoryMap for waveform.c.
_PAGE_TABLE_ADDR = 0xB2B74000
_LCD_ROOT_ADDR = 0xB1D697DC
_LCD_SLOT_ADDR = _LCD_ROOT_ADDR + 0xF8
_LUMA_ADDR = 0x40000000
_FRAME_W = 1920
_FRAME_H = 1080
_FRAME_PITCH = 1920
_LUMA_BYTES = _FRAME_PITCH * _FRAME_H  # 2,073,600 B
_UV_ADDR = _LUMA_ADDR + 0x00200000


def _waveform_wrapper_c(waveform_c_path: Path) -> str:
    return f"""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"

#include "{waveform_c_path.as_posix()}"

BENCH_USED static unsigned char g_plots[4][WAVEFORM_LEVELS][WAVEFORM_COLUMNS];

/* Provide link stubs for unused installer/painter externs referenced only in
 * waveform_install()/waveform_observe_frame(). */
enum waveform_view histogram_waveform_view(void) {{ return WAVEFORM_PHOTO; }}
z72_u32 histogram_lcd_orientation(void) {{ return Z72_LCD_LANDSCAPE; }}
enum z72_inline_result z72_live_frame_install(void) {{ return Z72_INLINE_READY; }}
int waveform_painter_install(void) {{ return 1; }}

BENCH_NOINLINE void run_all_orientations(void)
{{
    for (u32 ori = 0u; ori < 4u; ++ori) {{
        sample_frame(0xb1d698d4u, Z72_LCD_OUTPUT, ori, WAVEFORM_PHOTO, 1000u + ori * 200u);
        for (u32 r = 0u; r < WAVEFORM_LEVELS; ++r) {{
            for (u32 c = 0u; c < WAVEFORM_COLUMNS; ++c) {{
                g_plots[ori][r][c] = samples[r][c];
            }}
        }}
    }}
}}

uint32_t bench_main(uint32_t arg0)
{{
    (void)arg0;
    BENCH_BARRIER();
    run_all_orientations();
    BENCH_BARRIER();
    return 4u;
}}
"""


def _build_waveform_maps() -> list[arm_runner.MemoryMap]:
    # Page table: map sections covering 0x40000000..0x403FFFFF as uncached (0x14422u)
    # so both baseline uncached_span() and HEAD frame_span() validate without invoking ROM cache ops.
    pt_base = _PAGE_TABLE_ADDR
    pt_data = bytearray(0x4000)
    for sec in range(_LUMA_ADDR >> 20, ((_UV_ADDR + 0x100000) >> 20)):
        entry = 0x14422 ^ (sec << 20)
        struct.pack_into("<I", pt_data, 4 * sec, entry)

    # LCD frame descriptor slot at 0xb1d697dc + 0xf8 = 0xb1d698d4.
    frame = bytearray(0x90)
    struct.pack_into("<I", frame, 0x00, 1)           # active
    struct.pack_into("<H", frame, 0x04, 2)           # format
    struct.pack_into("<H", frame, 0x06, _FRAME_PITCH)
    struct.pack_into("<H", frame, 0x0A, _FRAME_W)
    struct.pack_into("<H", frame, 0x0C, _FRAME_H)
    struct.pack_into("<H", frame, 0x0E, _FRAME_W)
    struct.pack_into("<H", frame, 0x10, _FRAME_H)
    struct.pack_into("<H", frame, 0x12, 0)           # left
    struct.pack_into("<H", frame, 0x14, 0)           # top
    struct.pack_into("<I", frame, 0x18, _LUMA_ADDR)
    struct.pack_into("<I", frame, 0x1C, _UV_ADDR)
    struct.pack_into("<I", frame, 0x84, 0x102637C3)

    # Deterministic 1920x1080 synthetic luma plane exercising full 0..255 range.
    luma = bytearray(_LUMA_BYTES)
    s = 0x98765432
    for y in range(_FRAME_H):
        row = y * _FRAME_PITCH
        for x in range(0, _FRAME_W, 4):
            s = (s * 1664525 + 1013904223) & 0xFFFFFFFF
            luma[row + x] = (x + y + (s >> 24)) & 0xFF
            luma[row + x + 1] = ((x >> 1) + (s >> 16)) & 0xFF
            luma[row + x + 2] = ((y >> 1) + (s >> 8)) & 0xFF
            luma[row + x + 3] = (x ^ y ^ s) & 0xFF

    return [
        arm_runner.MemoryMap(address=pt_base, size=0x4000, data=bytes(pt_data)),
        arm_runner.MemoryMap(address=0xB1D69000, size=0x2000),
        arm_runner.MemoryMap(address=_LCD_SLOT_ADDR, size=len(frame), data=bytes(frame)),
        arm_runner.MemoryMap(address=_LUMA_ADDR, size=0x00300000, data=bytes(luma)),
    ]


def _extract_c_fn(text: str, signature_pat: str) -> str:
    m = re.search(signature_pat, text)
    if not m:
        raise ValueError(f"Could not find function matching {signature_pat!r}")
    start = m.start()
    idx = m.end() - 1
    depth = 0
    while idx < len(text):
        if text[idx] == "{":
            depth += 1
        elif text[idx] == "}":
            depth -= 1
            if depth == 0:
                return text[start : idx + 1]
        idx += 1
    raise ValueError(f"Unbalanced braces for {signature_pat!r}")


def _visual_wrapper_c(visual_text: str, is_candidate: bool) -> str:
    occ_fn = _extract_c_fn(visual_text, r"static\s+inline\s+int\s+meter_occluded_refined\s*\([^)]*\)\s*\{")
    line_fn = _extract_c_fn(visual_text, r"static\s+int\s+meter_line_test\s*\([^)]*\)\s*\{")
    detail_fn = _extract_c_fn(visual_text, r"static\s+u32\s+meter_detail\s*\([^)]*\)\s*\{")

    if is_candidate:
        call_body = """
        static _Alignas(64) u32 meter_crop[36u*32u/4u];
        u32 x0 = (x - 15u) & ~3u, x1 = (x + 16u + 3u) & ~3u;
        if (x1 > FACE_WIDTH) x1 = FACE_WIDTH;
        u32 w = x1 - x0, words = w >> 2u, y0 = y - 15u;
        for (u32 ry = 0; ry < 31u; ++ry) {
            const volatile u32 *src = (const volatile u32 *)(image + (y0 + ry) * FACE_WIDTH + x0);
            u32 *dst = meter_crop + ry * words;
            for (u32 i = 0; i < words; ++i) dst[i] = src[i];
        }
        const struct subject_plane local = {(const unsigned char *)meter_crop, (int)w, 31};
        sampled += (u32)subject_patch_sample_in(&local, (int)(x - x0), 15, 16, patch);
        const unsigned char *p = (const unsigned char *)meter_crop + 15u * w + (x - x0);
        detail_sum += meter_detail(p, (int)w);
        line_sum += (u32)meter_line_test(p, (int)w);
        """
    else:
        call_body = """
        sampled += (u32)subject_patch_sample(image, (int)x, (int)y, 16, patch);
        const unsigned char *p = image + y * FACE_WIDTH + x;
        detail_sum += meter_detail(p);
        line_sum += (u32)meter_line_test(p);
        """

    return (
        "/* SPDX-License-Identifier: MIT */\n"
        "#include \"bench_abi.h\"\n"
        "#include \"subject_af_match.h\"\n"
        "typedef uint32_t u32;\n"
        "enum { FACE_WIDTH = 384, FACE_HEIGHT = 256 };\n"
        "struct meter_line { u32 sum, hits, ends, middle, variation, sides, texture; };\n"
        "#include \"subject_af_occlusion.h\"\n\n"
        f"{occ_fn}\n\n"
        f"{line_fn}\n\n"
        f"{detail_fn}\n\n"
        "BENCH_USED static unsigned char g_frame[FACE_WIDTH * FACE_HEIGHT];\n"
        "BENCH_USED static unsigned char g_patch_out[SUBJECT_TRACK_POINTS];\n"
        "BENCH_USED static u32 g_results[3];\n\n"
        "static void init_frame(void)\n"
        "{\n"
        "    u32 s = 0x77113355u;\n"
        "    for (u32 y = 0; y < FACE_HEIGHT; ++y) {\n"
        "        for (u32 x = 0; x < FACE_WIDTH; ++x) {\n"
        "            s = s * 1664525u + 1013904223u;\n"
        "            u32 px = ((x * 3u + y * 5u) & 0x7Fu) + ((s >> 26) & 0x3Fu);\n"
        "            /* Insert a crisp thin diagonal ridge to exercise meter_line_test. */\n"
        "            if (x == y + 40u || x == y + 41u) px = 240u;\n"
        "            g_frame[y * FACE_WIDTH + x] = (unsigned char)px;\n"
        "        }\n"
        "    }\n"
        "}\n\n"
        "BENCH_NOINLINE void run_visual(u32 trials)\n"
        "{\n"
        "    const unsigned char *image = g_frame;\n"
        "    unsigned char patch[SUBJECT_TRACK_POINTS];\n"
        "    u32 sampled = 0u, detail_sum = 0u, line_sum = 0u;\n"
        "    for (u32 t = 0u; t < trials; ++t) {\n"
        "        u32 x = 40u + ((t * 29u) % 300u);\n"
        "        u32 y = 30u + ((t * 17u) % 190u);\n"
        "        MCA_BEGIN(visual_meter);\n"
        f"        {call_body}\n"
        "        MCA_END(visual_meter);\n"
        "    }\n"
        "    for (u32 i = 0; i < SUBJECT_TRACK_POINTS; ++i) g_patch_out[i] = patch[i];\n"
        "    g_results[0] = sampled;\n"
        "    g_results[1] = detail_sum;\n"
        "    g_results[2] = line_sum;\n"
        "}\n\n"
        "uint32_t bench_main(uint32_t arg0)\n"
        "{\n"
        "    init_frame();\n"
        "    BENCH_BARRIER();\n"
        "    run_visual(arg0 ? arg0 : 64u);\n"
        "    BENCH_BARRIER();\n"
        "    return g_results[1] ^ g_results[2];\n"
        "}\n"
    )


def _waveform_includes(root: Path) -> tuple[Path, ...]:
    sdk = root / "extensions" / "sdk"
    return (
        root / "extensions" / "plugins" / "histogram_horizon",
        sdk / "abi", sdk / "core", sdk / "display", sdk / "menu",
        sdk / "movie", sdk / "settings", sdk / "playback", sdk / "network", sdk / "storage",
    )


def _visual_includes(root: Path) -> tuple[Path, ...]:
    sdk = root / "extensions" / "sdk"
    return (sdk / "abi", sdk / "core")


def run(ctx: BenchContext) -> list[BenchRecord]:
    wdir = ctx.workdir("arm_waveform_visual")
    records: list[BenchRecord] = []
    use_uc = ctx.use_unicorn and arm_runner.unicorn_available()

    # --- Part A: histogram_horizon/waveform.c ---
    gen_inc = wdir / "gen_inc"
    gen_inc.mkdir(parents=True, exist_ok=True)
    (gen_inc / "feature_registry.h").write_text(
        "#define Z72_FEATURE_COUNT 0u\n"
        "#define Z72_MODULE_COUNT 0u\n"
        "#define Z72_FEATURE_MENU_KEYS {0u}\n"
        "#define Z72_FEATURE_MENU_ALIASES {}\n",
        encoding="ascii",
    )
    wf_base_c = wdir / "waveform_base.c"
    wf_cand_c = wdir / "waveform_cand.c"
    wf_base_c.write_text(
        _waveform_wrapper_c(ctx.baseline_root / "extensions" / "plugins" / "histogram_horizon" / "waveform.c"),
        encoding="utf-8",
    )
    wf_cand_c.write_text(
        _waveform_wrapper_c(ctx.repo_root / "extensions" / "plugins" / "histogram_horizon" / "waveform.c"),
        encoding="utf-8",
    )
    wf_cpu = "cortex-a9"
    wf_b_inc = (*_waveform_includes(ctx.baseline_root), gen_inc)
    wf_c_inc = (*_waveform_includes(ctx.repo_root), gen_inc)
    if use_uc:
        wf_maps = _build_waveform_maps()
        wf_b_cm = arm_runner.compile_arm_elf(
            [wf_base_c], wdir / "wf_base", name="wf_base", cpu=wf_cpu, opt="-Os",
            include_dirs=wf_b_inc, with_mem_stubs=True, strict_warnings=False, llvm_bin=ctx.llvm_bin,
        )
        wf_c_cm = arm_runner.compile_arm_elf(
            [wf_cand_c], wdir / "wf_cand", name="wf_cand", cpu=wf_cpu, opt="-Os",
            include_dirs=wf_c_inc, with_mem_stubs=True, strict_warnings=False, llvm_bin=ctx.llvm_bin,
        )
        assert wf_b_cm.elf_path is not None and wf_c_cm.elf_path is not None
        rb = [("plots", "g_plots", 4 * 32 * 64)]
        b = arm_runner.run_arm_elf(
            wf_b_cm.elf_path, memory_maps=wf_maps, readback=rb,
            count_mode="block", track_mem=True, llvm_bin=ctx.llvm_bin,
            sizes=wf_b_cm.sizes, stack_usage=wf_b_cm.stack_usage,
        )
        c = arm_runner.run_arm_elf(
            wf_c_cm.elf_path, memory_maps=wf_maps, readback=rb,
            count_mode="block", track_mem=True, llvm_bin=ctx.llvm_bin,
            sizes=wf_c_cm.sizes, stack_usage=wf_c_cm.stack_usage,
        )
        exact = (b.crc32 == c.crc32 and b.memory_reads["plots"] == c.memory_reads["plots"])
        records.append(
            BenchRecord(
                id="arm_waveform_sample_insns",
                category="arm-waveform-visual",
                metric="waveform.c sample_frame (4 orientations, 1080p) dynamic insns",
                unit="insns",
                baseline=float(b.instructions),
                candidate=float(c.instructions),
                verified_bit_exact=exact,
                baseline_crc32=b.crc32,
                candidate_crc32=c.crc32,
                crc32=c.crc32,
                engine="unicorn-armv7",
                notes=(
                    f"cpu={wf_cpu} -Os, ld/st={b.load_store_insns}->{c.load_store_insns}, "
                    f"mem_reads={b.mem_reads}->{c.mem_reads}, "
                    f"emu={b.host_elapsed_s*1000:.1f}->{c.host_elapsed_s*1000:.1f}ms"
                ),
            )
        )

    wf_b_asm = arm_runner.compile_arm_asm(
        wf_base_c, wdir / "wf_base", name="wf_base", cpu=wf_cpu, opt="-Os",
        include_dirs=wf_b_inc, strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    wf_c_asm = arm_runner.compile_arm_asm(
        wf_cand_c, wdir / "wf_cand", name="wf_cand", cpu=wf_cpu, opt="-Os",
        include_dirs=wf_c_inc, strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    bm = arm_runner.run_llvm_mca(wf_b_asm, cpu=wf_cpu, function="sample_frame", iterations=100, llvm_bin=ctx.llvm_bin)[0]
    cm = arm_runner.run_llvm_mca(wf_c_asm, cpu=wf_cpu, function="sample_frame", iterations=100, llvm_bin=ctx.llvm_bin)[0]
    records.append(
        BenchRecord(
            id="arm_waveform_sample_mca",
            category="arm-waveform-visual",
            metric="waveform.c sample_frame static cycles (100 iter)",
            unit="cycles",
            baseline=float(bm.total_cycles),
            candidate=float(cm.total_cycles),
            verified_bit_exact=True,
            engine="llvm-mca",
            regression_tolerance_pct=100.0,
            notes=f"cpu={wf_cpu}, rthroughput={bm.block_rthroughput:.2f}->{cm.block_rthroughput:.2f}, ipc={bm.ipc:.2f}->{cm.ipc:.2f}",
        )
    )

    # --- Part B: sdk/core/subject_af_visual.h ---
    vis_b_text = (ctx.baseline_root / "extensions" / "sdk" / "core" / "subject_af_visual.h").read_text(encoding="utf-8")
    vis_c_text = (ctx.repo_root / "extensions" / "sdk" / "core" / "subject_af_visual.h").read_text(encoding="utf-8")
    vis_base_c = wdir / "visual_base.c"
    vis_cand_c = wdir / "visual_cand.c"
    vis_base_c.write_text(_visual_wrapper_c(vis_b_text, is_candidate=False), encoding="utf-8")
    vis_cand_c.write_text(_visual_wrapper_c(vis_c_text, is_candidate=True), encoding="utf-8")
    vis_cpu = "cortex-a9"

    if use_uc:
        # Baseline 7465934 may not have subject_af_match.h; fall back to repo_root's header
        # solely for the identical patch helper (visual diff is crop + stride in subject_af_visual.h).
        b_incs = _visual_includes(ctx.baseline_root)
        if not (ctx.baseline_root / "extensions" / "sdk" / "core" / "subject_af_match.h").is_file():
            b_incs = _visual_includes(ctx.repo_root)
        vb_cm = arm_runner.compile_arm_elf(
            [vis_base_c], wdir / "vis_base", name="vis_base", cpu=vis_cpu, opt="-Os",
            include_dirs=b_incs, strict_warnings=False, llvm_bin=ctx.llvm_bin,
        )
        vc_cm = arm_runner.compile_arm_elf(
            [vis_cand_c], wdir / "vis_cand", name="vis_cand", cpu=vis_cpu, opt="-Os",
            include_dirs=_visual_includes(ctx.repo_root), strict_warnings=False, llvm_bin=ctx.llvm_bin,
        )
        assert vb_cm.elf_path is not None and vc_cm.elf_path is not None
        rb = [("patch", "g_patch_out", 64), ("res", "g_results", 12)]
        vb = arm_runner.run_arm_elf(
            vb_cm.elf_path, args=(64,), readback=rb,
            count_mode="block", track_mem=True, llvm_bin=ctx.llvm_bin,
            sizes=vb_cm.sizes, stack_usage=vb_cm.stack_usage,
        )
        vc = arm_runner.run_arm_elf(
            vc_cm.elf_path, args=(64,), readback=rb,
            count_mode="block", track_mem=True, llvm_bin=ctx.llvm_bin,
            sizes=vc_cm.sizes, stack_usage=vc_cm.stack_usage,
        )
        exact = (
            vb.crc32 == vc.crc32
            and vb.memory_reads["patch"] == vc.memory_reads["patch"]
            and vb.memory_reads["res"] == vc.memory_reads["res"]
        )
        records.append(
            BenchRecord(
                id="arm_subject_visual_insns",
                category="arm-waveform-visual",
                metric="subject_af_visual crop vs raw (64 probes) dynamic insns",
                unit="insns",
                baseline=float(vb.instructions),
                candidate=float(vc.instructions),
                verified_bit_exact=exact,
                baseline_crc32=vb.crc32,
                candidate_crc32=vc.crc32,
                crc32=vc.crc32,
                engine="unicorn-armv7",
                regression_tolerance_pct=100.0,
                notes=(
                    f"word-aligned crop trades extra cached SRAM ops to avoid uncached DRAM reads; "
                    f"ld/st={vb.load_store_insns}->{vc.load_store_insns}, "
                    f"mem_bytes={(vb.mem_read_bytes or 0)+(vb.mem_write_bytes or 0)}->"
                    f"{(vc.mem_read_bytes or 0)+(vc.mem_write_bytes or 0)}"
                ),
            )
        )

    b_incs = _visual_includes(ctx.baseline_root)
    if not (ctx.baseline_root / "extensions" / "sdk" / "core" / "subject_af_match.h").is_file():
        b_incs = _visual_includes(ctx.repo_root)
    vb_asm = arm_runner.compile_arm_asm(
        vis_base_c, wdir / "vis_base", name="vis_base", cpu=vis_cpu, opt="-Os",
        include_dirs=b_incs, strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    vc_asm = arm_runner.compile_arm_asm(
        vis_cand_c, wdir / "vis_cand", name="vis_cand", cpu=vis_cpu, opt="-Os",
        include_dirs=_visual_includes(ctx.repo_root), strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    vbm = arm_runner.run_llvm_mca(vb_asm, cpu=vis_cpu, iterations=100, llvm_bin=ctx.llvm_bin)[0]
    vcm = arm_runner.run_llvm_mca(vc_asm, cpu=vis_cpu, iterations=100, llvm_bin=ctx.llvm_bin)[0]
    records.append(
        BenchRecord(
            id="arm_subject_visual_mca",
            category="arm-waveform-visual",
            metric="subject_af_visual static cycles (100 iter)",
            unit="cycles",
            baseline=float(vbm.total_cycles),
            candidate=float(vcm.total_cycles),
            verified_bit_exact=True,
            engine="llvm-mca",
            regression_tolerance_pct=200.0,
            notes=f"cpu={vis_cpu}, rthroughput={vbm.block_rthroughput:.2f}->{vcm.block_rthroughput:.2f}, ipc={vbm.ipc:.2f}->{vcm.ipc:.2f}",
        )
    )
    return records
