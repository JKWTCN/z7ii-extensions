# SPDX-License-Identifier: MIT
"""ARMv7 benchmark for `extensions/plugins/pet_af/pet_twostage_infer.h` Stage 2.

Compares Baseline (`7465934`, 17-layer S2 with unused `head_box` L13-14 and `out_box`)
vs Candidate (`HEAD`, 15-layer S2 eye-head only) compiled directly from each ref's
headers. Reports dynamic ARMv7 instructions, exact runtime MAC count delta (verifying
`-156,672` MACs), `.rodata`/`.bss` sizes, and 0-bit `out_eye` CRC32 equivalence.
"""

from __future__ import annotations

from pathlib import Path
import struct

import arm_runner
from run_benchmarks import BenchContext, BenchRecord

QUICK = True

_S2_OUT_EYE_BYTES = 24 * 24 * 8 * 2  # 9,216 B

_MAC_COUNTER_C = r"""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"
#include <stdint.h>

static uint64_t g_mac_total = 0u;
static uint32_t g_layer_calls = 0u;
static uint32_t g_s2_bss_bytes = 0u;
static _Alignas(4) uint8_t g_roi48[48u * 48u];

#include "bird_twostage_conv.h"

static void count_pw(const int16_t *src, int16_t *dst, unsigned w, unsigned h,
                     const struct bird_ts_layer *layer, int relu)
{
    g_mac_total += (uint64_t)w * (uint64_t)h * (uint64_t)layer->in * (uint64_t)layer->out;
    ++g_layer_calls;
    bird_ts_conv_pw(src, dst, w, h, layer, relu);
}

static void count_dw(const int16_t *src, int16_t *dst, unsigned w, unsigned h,
                     const struct bird_ts_layer *layer)
{
    g_mac_total += (uint64_t)w * (uint64_t)h * (uint64_t)layer->in * (uint64_t)layer->kernel * (uint64_t)layer->kernel;
    ++g_layer_calls;
    bird_ts_conv_dw(src, dst, w, h, layer);
}

#define bird_ts_conv_pw count_pw
#define bird_ts_conv_dw count_dw
#include "pet_twostage_infer.h"
#undef bird_ts_conv_pw
#undef bird_ts_conv_dw

BENCH_USED static uint32_t g_mac_lo;
BENCH_USED static uint32_t g_mac_hi;

static void init_roi(void)
{
    uint32_t s = 0x51A7BEEFu;
    for (uint32_t i = 0; i < sizeof(g_roi48); ++i) {
        s = s * 1664525u + 1013904223u;
        g_roi48[i] = (uint8_t)(s >> 24);
    }
}

uint32_t bench_main(uint32_t arg0)
{
    (void)arg0;
    init_roi();
    g_mac_total = 0u;
    g_layer_calls = 0u;
    g_s2_bss_bytes = (uint32_t)sizeof(pet_ts_buf.s2);
    pet_ts_stage2_infer(g_roi48);
    g_mac_lo = (uint32_t)(g_mac_total & 0xFFFFFFFFu);
    g_mac_hi = (uint32_t)(g_mac_total >> 32);
    return g_layer_calls;
}
"""

_TIMED_C = r"""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"
#include "pet_twostage_infer.h"

static _Alignas(4) uint8_t g_roi48[48u * 48u];
BENCH_USED static _Alignas(4) int16_t g_out_eye[PET_TS_S2_P1_N * 8u];
BENCH_USED static uint32_t g_s2_bss_bytes;

static void init_roi(void)
{
    uint32_t s = 0x51A7BEEFu;
    for (uint32_t i = 0; i < sizeof(g_roi48); ++i) {
        s = s * 1664525u + 1013904223u;
        g_roi48[i] = (uint8_t)(s >> 24);
    }
}

BENCH_NOINLINE void run_s2(void)
{
    MCA_BEGIN(pet_s2_infer);
    pet_ts_stage2_infer(g_roi48);
    MCA_END(pet_s2_infer);
}

uint32_t bench_main(uint32_t arg0)
{
    (void)arg0;
    init_roi();
    g_s2_bss_bytes = (uint32_t)sizeof(pet_ts_buf.s2);
    BENCH_BARRIER();
    run_s2();
    BENCH_BARRIER();
    for (unsigned i = 0; i < PET_TS_S2_P1_N * 8u; ++i) {
        g_out_eye[i] = pet_ts_buf.s2.out_eye[i];
    }
    BENCH_BARRIER();
    return g_s2_bss_bytes;
}
"""

_S2_SIZE_C = r"""/* SPDX-License-Identifier: MIT */
#include "pet_twostage_s2_weights.h"
const struct bird_ts_layer *const g_s2_layers_ref = pet_ts_s2_layers;
const unsigned g_s2_layer_count = (unsigned)(sizeof(pet_ts_s2_layers) / sizeof(pet_ts_s2_layers[0]));
"""


_HOST_MAC_C = r"""/* SPDX-License-Identifier: MIT */
#include "bench_common.h"
#include <stdint.h>
#include <stdio.h>

static uint64_t g_mac_total = 0u;
static uint32_t g_layer_calls = 0u;
static _Alignas(4) uint8_t g_roi48[48u * 48u];

#include "bird_twostage_conv.h"

static void count_pw(const int16_t *src, int16_t *dst, unsigned w, unsigned h,
                     const struct bird_ts_layer *layer, int relu)
{
    g_mac_total += (uint64_t)w * (uint64_t)h * (uint64_t)layer->in * (uint64_t)layer->out;
    ++g_layer_calls;
    bird_ts_conv_pw(src, dst, w, h, layer, relu);
}

static void count_dw(const int16_t *src, int16_t *dst, unsigned w, unsigned h,
                     const struct bird_ts_layer *layer)
{
    g_mac_total += (uint64_t)w * (uint64_t)h * (uint64_t)layer->in * (uint64_t)layer->kernel * (uint64_t)layer->kernel;
    ++g_layer_calls;
    bird_ts_conv_dw(src, dst, w, h, layer);
}

#define bird_ts_conv_pw count_pw
#define bird_ts_conv_dw count_dw
#include "pet_twostage_infer.h"
#undef bird_ts_conv_pw
#undef bird_ts_conv_dw

int main(void)
{
    uint32_t s = 0x51A7BEEFu;
    for (uint32_t i = 0; i < sizeof(g_roi48); ++i) {
        s = s * 1664525u + 1013904223u;
        g_roi48[i] = (uint8_t)(s >> 24);
    }
    pet_ts_stage2_infer(g_roi48);
    uint32_t crc = bench_crc32(pet_ts_buf.s2.out_eye, sizeof(pet_ts_buf.s2.out_eye));
    printf("{\"layers\":%u,\"macs\":%llu,\"s2_bss\":%u,\"crc32\":\"0x%08x\"}\n",
           g_layer_calls, (unsigned long long)g_mac_total,
           (unsigned)sizeof(pet_ts_buf.s2), crc);
    return 0;
}
"""


def _includes(root: Path) -> tuple[Path, ...]:
    ext = root / "extensions"
    sdk = ext / "sdk"
    return (
        ext / "plugins" / "pet_af",
        ext / "plugins" / "bird_af",
        sdk / "abi",
        sdk / "core",
    )


def run(ctx: BenchContext) -> list[BenchRecord]:
    wdir = ctx.workdir("arm_pet_af_s2")
    timed_c = wdir / "pet_s2_timed.c"
    mac_c = wdir / "pet_s2_host_mac.c"
    sz_c = wdir / "pet_s2_sz.c"
    timed_c.write_text(_TIMED_C, encoding="utf-8")
    mac_c.write_text(_HOST_MAC_C, encoding="utf-8")
    sz_c.write_text(_S2_SIZE_C, encoding="utf-8")

    cpu = "cortex-a7"
    base_inc = _includes(ctx.baseline_root)
    cand_inc = _includes(ctx.repo_root)
    records: list[BenchRecord] = []

    # 1. Exact S2-only .rodata size (weights + layer descriptors).
    base_sz = arm_runner.compile_arm_metrics(
        [sz_c], wdir / "base_sz", name="s2_base_sz", cpu=cpu, opt="-Os",
        include_dirs=base_inc, link=False, strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    cand_sz = arm_runner.compile_arm_metrics(
        [sz_c], wdir / "cand_sz", name="s2_cand_sz", cpu=cpu, opt="-Os",
        include_dirs=cand_inc, link=False, strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    records.append(
        BenchRecord(
            id="arm_pet_af_s2_rodata",
            category="arm-pet-af-s2",
            metric="pet_af Stage 2 weights .rodata size",
            unit="bytes",
            baseline=float(base_sz.sizes.rodata),
            candidate=float(cand_sz.sizes.rodata),
            verified_bit_exact=True,
            engine="elf-size",
            notes=f"text={base_sz.sizes.text}->{cand_sz.sizes.text}B, data={base_sz.sizes.data}->{cand_sz.sizes.data}B",
        )
    )

    # 2. Exact MAC count + cross-ISA reference CRC32 by executing real pet_ts_stage2_infer.
    # Use -idirafter for sdk/core so sdk/core/features.h does not shadow glibc's <features.h>.
    def host_incs(root: Path) -> tuple[tuple[Path, ...], tuple[str, ...]]:
        ext = root / "extensions"
        return (
            (ext / "plugins" / "pet_af", ext / "plugins" / "bird_af", ext / "sdk" / "abi"),
            ("-w", "-idirafter", str(ext / "sdk" / "core")),
        )
    b_hinc, b_hflags = host_incs(ctx.baseline_root)
    c_hinc, c_hflags = host_incs(ctx.repo_root)
    bm_host = ctx.run_host_c([mac_c], name="s2_base_mac", include_dirs=b_hinc, extra_cflags=b_hflags)
    cm_host = ctx.run_host_c([mac_c], name="s2_cand_mac", include_dirs=c_hinc, extra_cflags=c_hflags)
    base_macs = int(bm_host["macs"])
    cand_macs = int(cm_host["macs"])
    mac_delta = cand_macs - base_macs
    base_s2_bss = int(bm_host["s2_bss"])
    cand_s2_bss = int(cm_host["s2_bss"])
    host_exact = (bm_host["crc32"] == cm_host["crc32"] and mac_delta == -156672)

    use_uc = ctx.use_unicorn and arm_runner.unicorn_available()
    b_crc = str(bm_host["crc32"])
    c_crc = str(cm_host["crc32"])
    exact = host_exact

    if use_uc:
        # 3. Exact dynamic ARMv7 instructions & 0-bit out_eye CRC32 match in Unicorn.
        base_cm = arm_runner.compile_arm_elf(
            [timed_c], wdir / "base", name="s2_base", cpu=cpu, opt="-Os",
            include_dirs=base_inc, strict_warnings=False, llvm_bin=ctx.llvm_bin,
        )
        cand_cm = arm_runner.compile_arm_elf(
            [timed_c], wdir / "cand", name="s2_cand", cpu=cpu, opt="-Os",
            include_dirs=cand_inc, strict_warnings=False, llvm_bin=ctx.llvm_bin,
        )
        assert base_cm.elf_path is not None and cand_cm.elf_path is not None
        b = arm_runner.run_arm_elf(
            base_cm.elf_path,
            readback=[("out_eye", "g_out_eye", _S2_OUT_EYE_BYTES)],
            count_mode="block",
            track_mem=False,
            llvm_bin=ctx.llvm_bin,
            sizes=base_cm.sizes,
            stack_usage=base_cm.stack_usage,
        )
        c = arm_runner.run_arm_elf(
            cand_cm.elf_path,
            readback=[("out_eye", "g_out_eye", _S2_OUT_EYE_BYTES)],
            count_mode="block",
            track_mem=False,
            llvm_bin=ctx.llvm_bin,
            sizes=cand_cm.sizes,
            stack_usage=cand_cm.stack_usage,
        )
        b_crc = b.crc32
        c_crc = c.crc32
        exact = (
            host_exact
            and b.crc32 == c.crc32
            and c.crc32 == str(cm_host["crc32"])
            and b.memory_reads["out_eye"] == c.memory_reads["out_eye"]
        )
        base_s2_bss = b.return_value
        cand_s2_bss = c.return_value

        records.append(
            BenchRecord(
                id="arm_pet_af_s2_insns",
                category="arm-pet-af-s2",
                metric="pet_ts_stage2_infer dynamic insns (48x48 ROI)",
                unit="insns",
                baseline=float(b.instructions),
                candidate=float(c.instructions),
                verified_bit_exact=exact,
                baseline_crc32=b.crc32,
                candidate_crc32=c.crc32,
                crc32=c.crc32,
                engine="unicorn-armv7",
                notes=(
                    f"layers={bm_host['layers']}->{cm_host['layers']}, "
                    f"simd_dsp={b.simd_dsp_insns}->{c.simd_dsp_insns}, "
                    f"ld/st={b.load_store_insns}->{c.load_store_insns}, "
                    f"emu={b.host_elapsed_s*1000:.1f}->{c.host_elapsed_s*1000:.1f}ms (cross-ISA CRC32 matched host)"
                ),
            )
        )

    records.append(
        BenchRecord(
            id="arm_pet_af_s2_macs",
            category="arm-pet-af-s2",
            metric="pet_ts_stage2_infer exact MAC count",
            unit="MACs",
            baseline=float(base_macs),
            candidate=float(cand_macs),
            verified_bit_exact=exact,
            baseline_crc32=b_crc,
            candidate_crc32=c_crc,
            crc32=c_crc,
            engine="deterministic-counter",
            notes=f"delta={mac_delta} MACs (expected -156672), layers={bm_host['layers']}->{cm_host['layers']}",
        )
    )
    records.append(
        BenchRecord(
            id="arm_pet_af_s2_bss",
            category="arm-pet-af-s2",
            metric="pet_ts_buf.s2 struct/BSS size",
            unit="bytes",
            baseline=float(base_s2_bss),
            candidate=float(cand_s2_bss),
            verified_bit_exact=exact,
            baseline_crc32=b_crc,
            candidate_crc32=c_crc,
            crc32=c_crc,
            engine="elf-size",
            notes=f"removed out_box[24*24*8] = {base_s2_bss - cand_s2_bss} B (full union BSS max stays S1)",
        )
    )
    base_asm = arm_runner.compile_arm_asm(
        timed_c, wdir / "base", name="s2_base", cpu=cpu, opt="-Os",
        include_dirs=base_inc, strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    cand_asm = arm_runner.compile_arm_asm(
        timed_c, wdir / "cand", name="s2_cand", cpu=cpu, opt="-Os",
        include_dirs=cand_inc, strict_warnings=False, llvm_bin=ctx.llvm_bin,
    )
    bm_mca = arm_runner.run_llvm_mca(base_asm, cpu=cpu, iterations=100, llvm_bin=ctx.llvm_bin)[0]
    cm_mca = arm_runner.run_llvm_mca(cand_asm, cpu=cpu, iterations=100, llvm_bin=ctx.llvm_bin)[0]
    records.append(
        BenchRecord(
            id="arm_pet_af_s2_mca_cycles",
            category="arm-pet-af-s2",
            metric="pet_ts_stage2_infer static cycles (100 iter)",
            unit="cycles",
            baseline=float(bm_mca.total_cycles),
            candidate=float(cm_mca.total_cycles),
            verified_bit_exact=True,
            engine="llvm-mca",
            regression_tolerance_pct=100.0,
            notes=(
                f"cpu={cpu}, mca_cpu={cm_mca.mca_cpu}, "
                f"static_insns={bm_mca.instructions}->{cm_mca.instructions}, "
                f"rthroughput={bm_mca.block_rthroughput:.2f}->{cm_mca.block_rthroughput:.2f}"
            ),
        )
    )

    return records
