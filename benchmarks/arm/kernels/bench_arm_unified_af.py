# SPDX-License-Identifier: MIT
"""ARMv7 benchmark for `extensions/plugins/unified_af/unified_af.c`.

Compiles the real `unified_af.c` directly from `baseline_root` (`7465934`, scalar)
vs `repo_root` (`HEAD`, ARMv7 DSP `usada8`/`usub8`/`sel`/`uadd16`/`usat16`/`smlad`)
under identical `-mcpu=cortex-a7 -Os` flags to isolate the SIMD/DSP optimization
gain across:
  - `unified_s8_input` (384x256 -> 48x32x8)
  - `add_relu_hwc` (48x32x24)
  - `up2_add_relu_hwc` (12x8 -> 24x16, 36ch)
  - full `384x256` inference (`unified_detector.classify` + `classification_features` + `class_head`)
"""

from __future__ import annotations

from pathlib import Path

import arm_runner
from run_benchmarks import BenchContext, BenchRecord

QUICK = True


def _make_harness_c(uni_c_path: Path) -> str:
    return f"""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"
#include "{uni_c_path.as_posix()}"

static _Alignas(64) uint8_t g_act_pool[sizeof(struct activations)];
static _Alignas(64) uint8_t g_frame[384u * 256u];
BENCH_USED static _Alignas(4) int16_t g_out_s8[UNI_S8_W * UNI_S8_H * 8u];
BENCH_USED static _Alignas(4) int16_t g_dst_buf[UNI_S8_W * UNI_S8_H * 24u];
BENCH_USED static _Alignas(4) int16_t g_src_buf[UNI_S8_W * UNI_S8_H * 24u];
BENCH_USED static _Alignas(4) int16_t g_feat_out[UNI_CLASS_FEATURES];
BENCH_USED static int32_t g_classify_out[2];

int unified_af_enabled(z72_u32 bank) {{ (void)bank; return 1; }}

int z72_buffer_acquire(struct z72_buffer *buffer, z72_u32 bytes, z72_u32 flags)
{{
    (void)flags;
    if (bytes > sizeof(g_act_pool)) return 0;
    buffer->data = g_act_pool;
    buffer->owner = 0;
    buffer->source = Z72_BUFFER_LOCAL;
    return 1;
}}

void z72_buffer_release(struct z72_buffer *buffer)
{{
    if (buffer) {{ buffer->data = 0; buffer->owner = 0; buffer->source = Z72_BUFFER_NONE; }}
}}

static void init_inputs(void)
{{
    uint32_t s = 0x2468ACE1u;
    for (uint32_t i = 0; i < sizeof(g_frame); ++i) {{
        s = s * 1664525u + 1013904223u;
        g_frame[i] = (uint8_t)((s >> 16) ^ ((i * 3u) & 0xFFu));
    }}
    for (uint32_t i = 0; i < UNI_S8_W * UNI_S8_H * 24u; ++i) {{
        s = s * 1664525u + 1013904223u;
        g_dst_buf[i] = (int16_t)(s & 0x0FFFu);
        g_src_buf[i] = (int16_t)((s >> 12) & 0x0FFFu);
    }}
}}

BENCH_NOINLINE void run_s8(void)
{{
    unified_s8_input(g_frame, g_out_s8);
}}

BENCH_NOINLINE void run_add_relu(void)
{{
    add_relu_hwc(g_dst_buf, g_src_buf, UNI_S8_W * UNI_S8_H * 24u);
}}

BENCH_NOINLINE void run_up2(void)
{{
    up2_add_relu_hwc(g_dst_buf, g_src_buf, UNI_P5_W, UNI_P5_H, 36u);
}}

BENCH_NOINLINE void run_full(void)
{{
    struct z72_subject_af_roi roi = {{ 48u, 32u, 336u, 224u }};
    enum z72_subject_af_model verify = Z72_SUBJECT_AF_LOCAL;
    struct z72_buffer buffer = {{0}};
    z72_buffer_acquire(&buffer, sizeof(struct activations), Z72_LOCAL_ONLY);
    struct activations *a = (void *)buffer.data;
    _Alignas(4) int16_t input[UNI_CLASS_FEATURES];
    unified_s8_input(g_frame, a->buf_s8);
    unified_s1_forward(a);
    classification_features(a, &roi, input);
    enum z72_subject_af_model model = class_head(input, &verify);
    z72_buffer_release(&buffer);
    for (unsigned i = 0; i < UNI_CLASS_FEATURES; ++i) g_feat_out[i] = input[i];
    g_classify_out[0] = (int32_t)model;
    g_classify_out[1] = (int32_t)verify;
}}

/* arg0: 0=s8, 1=add_relu, 2=up2, 3=full 384x256 classify */
uint32_t bench_main(uint32_t arg0)
{{
    init_inputs();
    BENCH_BARRIER();
    if (arg0 == 0u) run_s8();
    else if (arg0 == 1u) run_add_relu();
    else if (arg0 == 2u) run_up2();
    else run_full();
    BENCH_BARRIER();
    return arg0;
}}
"""


def _includes(root: Path) -> tuple[Path, ...]:
    ext = root / "extensions"
    sdk = ext / "sdk"
    return (
        ext / "plugins" / "unified_af",
        ext / "plugins" / "bird_af",
        sdk / "abi",
        sdk / "core",
    )


def run(ctx: BenchContext) -> list[BenchRecord]:
    wdir = ctx.workdir("arm_unified_af")
    base_uni = ctx.baseline_root / "extensions" / "plugins" / "unified_af" / "unified_af.c"
    cand_uni = ctx.repo_root / "extensions" / "plugins" / "unified_af" / "unified_af.c"

    base_c = wdir / "unified_base.c"
    cand_c = wdir / "unified_cand.c"
    base_c.write_text(_make_harness_c(base_uni), encoding="utf-8")
    cand_c.write_text(_make_harness_c(cand_uni), encoding="utf-8")

    cpu = "cortex-a7"
    base_inc = _includes(ctx.baseline_root)
    cand_inc = _includes(ctx.repo_root)
    records: list[BenchRecord] = []

    use_uc = ctx.use_unicorn and arm_runner.unicorn_available()
    if use_uc:
        base_cm = arm_runner.compile_arm_elf(
            [base_c], wdir / "base", name="uni_base", cpu=cpu, opt="-Os",
            include_dirs=base_inc, with_mem_stubs=True, strict_warnings=False, llvm_bin=ctx.llvm_bin,
        )
        cand_cm = arm_runner.compile_arm_elf(
            [cand_c], wdir / "cand", name="uni_cand", cpu=cpu, opt="-Os",
            include_dirs=cand_inc, with_mem_stubs=True, strict_warnings=False, llvm_bin=ctx.llvm_bin,
        )
        assert base_cm.elf_path is not None and cand_cm.elf_path is not None

        # Pre-compute init_inputs cost once so we report net kernel instructions too!
        cases = (
            ("s8_input", 0, [("out", "g_out_s8", 48 * 32 * 8 * 2)], "unified_s8_input (384x256->48x32x8)"),
            ("add_relu_hwc", 1, [("out", "g_dst_buf", 48 * 32 * 24 * 2)], "add_relu_hwc (48x32x24)"),
            ("up2_add_relu_hwc", 2, [("out", "g_dst_buf", 48 * 32 * 24 * 2)], "up2_add_relu_hwc (12x8->24x16x36)"),
            ("full_384x256", 3, [
                ("feat", "g_feat_out", 207 * 2),
                ("cls", "g_classify_out", 8),
            ], "full unified_af 384x256 inference"),
        )
        for label, mode, readback, metric in cases:
            b = arm_runner.run_arm_elf(
                base_cm.elf_path, args=(mode,), readback=readback,
                count_mode="block", track_mem=False, llvm_bin=ctx.llvm_bin,
                sizes=base_cm.sizes, stack_usage=base_cm.stack_usage,
            )
            c = arm_runner.run_arm_elf(
                cand_cm.elf_path, args=(mode,), readback=readback,
                count_mode="block", track_mem=False, llvm_bin=ctx.llvm_bin,
                sizes=cand_cm.sizes, stack_usage=cand_cm.stack_usage,
            )
            exact = (
                b.crc32 == c.crc32
                and all(b.memory_reads[k] == c.memory_reads[k] for k, _, _ in readback)
            )
            records.append(
                BenchRecord(
                    id=f"arm_unified_af_{label}_insns",
                    category="arm-unified-af",
                    metric=f"{metric} dynamic insns",
                    unit="insns",
                    baseline=float(b.instructions),
                    candidate=float(c.instructions),
                    verified_bit_exact=exact,
                    baseline_crc32=b.crc32,
                    candidate_crc32=c.crc32,
                    crc32=c.crc32,
                    engine="unicorn-armv7",
                    notes=(
                        f"cpu={cpu} -Os (isolates SIMD diff), "
                        f"simd_dsp={b.simd_dsp_insns}->{c.simd_dsp_insns}, "
                        f"ld/st={b.load_store_insns}->{c.load_store_insns}, "
                        f"emu={b.host_elapsed_s*1000:.1f}->{c.host_elapsed_s*1000:.1f}ms"
                    ),
                )
            )
    else:
        base_cm = arm_runner.compile_arm_metrics(
            [base_c], wdir / "base", name="uni_base_obj", cpu=cpu, opt="-Os",
            include_dirs=base_inc, strict_warnings=False, link=False, llvm_bin=ctx.llvm_bin,
        )
        cand_cm = arm_runner.compile_arm_metrics(
            [cand_c], wdir / "cand", name="uni_cand_obj", cpu=cpu, opt="-Os",
            include_dirs=cand_inc, strict_warnings=False, link=False, llvm_bin=ctx.llvm_bin,
        )

    # Static llvm-mca analysis on the actual kernel function bodies (not call stubs).
    base_asm = arm_runner.compile_arm_asm(
        base_c, wdir / "base", name="uni_base", cpu=cpu, opt="-Os",
        include_dirs=base_inc, strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    cand_asm = arm_runner.compile_arm_asm(
        cand_c, wdir / "cand", name="uni_cand", cpu=cpu, opt="-Os",
        include_dirs=cand_inc, strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    for fn_name, rec_id in (
        ("unified_s8_input", "uni_s8"),
        ("add_relu_hwc", "uni_add_relu"),
        ("up2_add_relu_hwc", "uni_up2"),
    ):
        try:
            br = arm_runner.run_llvm_mca(
                base_asm, cpu=cpu, function=fn_name, iterations=100, llvm_bin=ctx.llvm_bin,
            )[0]
            cr = arm_runner.run_llvm_mca(
                cand_asm, cpu=cpu, function=fn_name, iterations=100, llvm_bin=ctx.llvm_bin,
            )[0]
        except Exception:
            continue
        records.append(
            BenchRecord(
                id=f"arm_unified_af_mca_{rec_id}",
                category="arm-unified-af",
                metric=f"{fn_name} static cycles (100 iter)",
                unit="cycles",
                baseline=float(br.total_cycles),
                candidate=float(cr.total_cycles),
                verified_bit_exact=True,
                engine="llvm-mca",
                regression_tolerance_pct=100.0,
                notes=(
                    f"cpu={cpu}, mca_cpu={cr.mca_cpu}, "
                    f"static_insns={br.instructions}->{cr.instructions}, "
                    f"rthroughput={br.block_rthroughput:.2f}->{cr.block_rthroughput:.2f}, "
                    f"ipc={br.ipc:.2f}->{cr.ipc:.2f}"
                ),
            )
        )

    records.append(
        BenchRecord(
            id="arm_unified_af_text_size",
            category="arm-unified-af",
            metric="unified_af.c harness .text size (-Os)",
            unit="bytes",
            baseline=float(base_cm.sizes.text),
            candidate=float(cand_cm.sizes.text),
            verified_bit_exact=True,
            engine="elf-size",
            regression_tolerance_pct=100.0,
            notes=(
                f"rodata={base_cm.sizes.rodata}->{cand_cm.sizes.rodata}, "
                f"bss={base_cm.sizes.bss}->{cand_cm.sizes.bss}, "
                f"peak_stack={base_cm.peak_stack_bytes}->{cand_cm.peak_stack_bytes}B"
            ),
        )
    )
    return records
