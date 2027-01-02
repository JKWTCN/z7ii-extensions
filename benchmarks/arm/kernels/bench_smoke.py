# SPDX-License-Identifier: MIT
"""Minimal smoke benchmark validating the Wave 1 benchmark infrastructure end-to-end.

Exercises:
  1. Baseline materialization (`ctx.baseline_root` vs `ctx.repo_root`).
  2. Unicorn ARMv7 Thumb-2 execution, memory tracking, readback, and CRC32 bit-exactness.
  3. Automatic `llvm-mca` static scheduling fallback when `--no-unicorn` is used.
  4. ELF section sizing (`elf-size`) and `-fstack-usage` collection.
  5. Portable host C timing harness (`benchmarks/bench_common.h`) and cross-ISA CRC32 match.
"""

from __future__ import annotations

from run_benchmarks import BenchContext, BenchRecord

QUICK = True

_SMOKE_ARM_C = r"""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"

#define SMOKE_LEN 64u

BENCH_ALIGNED(4) static uint8_t g_smoke_out[SMOKE_LEN];

BENCH_NOINLINE static uint32_t smoke_mix(uint32_t n)
{
    uint32_t acc = 0x13579BDFu;
    for (uint32_t i = 0; i < n; ++i) {
        MCA_BEGIN(smoke_loop);
        uint32_t x = (i * 2654435761u) ^ acc;
        if (x & 1u) {
            acc = ((acc << 5) | (acc >> 27)) + x;
        } else {
            acc ^= (x >> 3) + 0x9E3779B9u;
        }
        g_smoke_out[i & (SMOKE_LEN - 1u)] = (uint8_t)(acc & 0xFFu);
        MCA_END(smoke_loop);
    }
    return acc;
}

uint32_t bench_main(uint32_t arg0)
{
    uint32_t n = arg0 ? arg0 : 512u;
    uint32_t acc = smoke_mix(n);
    BENCH_BARRIER();
    uint32_t crc = bench_crc32(g_smoke_out, SMOKE_LEN);
    return crc ^ (acc & 0u);
}
"""

_SMOKE_HOST_C = r"""/* SPDX-License-Identifier: MIT */
#include "bench_common.h"

#define SMOKE_LEN 64u

static uint8_t g_smoke_out[SMOKE_LEN];
static uint32_t g_last_crc = 0u;

BENCH_NOINLINE static void smoke_run(void *ctx)
{
    uint32_t n = *(const uint32_t *)ctx;
    uint32_t acc = 0x13579BDFu;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t x = (i * 2654435761u) ^ acc;
        if (x & 1u) {
            acc = ((acc << 5) | (acc >> 27)) + x;
        } else {
            acc ^= (x >> 3) + 0x9E3779B9u;
        }
        g_smoke_out[i & (SMOKE_LEN - 1u)] = (uint8_t)(acc & 0xFFu);
    }
    g_last_crc = bench_crc32(g_smoke_out, SMOKE_LEN);
    BENCH_SINK(g_last_crc);
}

int main(void)
{
    uint32_t n = 512u;
    smoke_run(&n);
    uint32_t crc = g_last_crc;
    bench_run_fn("smoke_host_mix", smoke_run, &n, 5, 15, 200, SMOKE_LEN, crc, NULL);
    return 0;
}
"""


def run(ctx: BenchContext) -> list[BenchRecord]:
    wdir = ctx.workdir("smoke")
    arm_src = wdir / "smoke_arm.c"
    host_src = wdir / "smoke_host.c"
    arm_src.write_text(_SMOKE_ARM_C, encoding="utf-8")
    host_src.write_text(_SMOKE_HOST_C, encoding="utf-8")

    records: list[BenchRecord] = []

    # 1. Baseline materialization check reading a real firmware file that exists in both refs.
    rel_probe = "extensions/sdk/core/inline_call.c"
    base_bytes = (ctx.baseline_root / rel_probe).read_bytes()
    cand_bytes = (ctx.repo_root / rel_probe).read_bytes()
    records.append(
        BenchRecord(
            id="smoke_baseline_probe",
            category="smoke",
            metric=f"{rel_probe} size",
            unit="bytes",
            baseline=float(len(base_bytes)),
            candidate=float(len(cand_bytes)),
            verified_bit_exact=True,
            engine="deterministic-counter",
            regression_tolerance_pct=100.0,
            notes="Confirms baseline git archive materialization vs HEAD worktree",
        )
    )

    # 2. ARMv7 kernel: Unicorn dynamic execution or llvm-mca fallback (A/B identical source smoke).
    base_arm = ctx.run_arm_kernel(
        [arm_src],
        name="smoke_arm_base",
        cpu="cortex-a9",
        opt="-Os",
        args=(512,),
        readback=[("out", "g_smoke_out", 64)],
        track_mem=True,
        mca_iterations=100,
    )
    cand_arm = ctx.run_arm_kernel(
        [arm_src],
        name="smoke_arm_cand",
        cpu="cortex-a9",
        opt="-Os",
        args=(512,),
        readback=[("out", "g_smoke_out", 64)],
        track_mem=True,
        mca_iterations=100,
    )

    arm_crc = ""
    if cand_arm.engine == "unicorn-armv7":
        exact = (
            base_arm.crc32 == cand_arm.crc32
            and base_arm.return_value == cand_arm.return_value
            and base_arm.memory_reads.get("out") == cand_arm.memory_reads.get("out")
        )
        arm_crc = cand_arm.crc32
        records.append(
            BenchRecord(
                id="smoke_arm_insns",
                category="smoke",
                metric="smoke_mix dynamic instructions (cortex-a9)",
                unit="insns",
                baseline=float(base_arm.instructions),
                candidate=float(cand_arm.instructions),
                verified_bit_exact=exact,
                baseline_crc32=base_arm.crc32,
                candidate_crc32=cand_arm.crc32,
                crc32=cand_arm.crc32,
                engine="unicorn-armv7",
                notes=(
                    f"ld/st={cand_arm.load_store_insns}, br={cand_arm.branch_insns}, "
                    f"simd={cand_arm.simd_dsp_insns}, reads={cand_arm.mem_reads}, "
                    f"writes={cand_arm.mem_writes}, emu={cand_arm.host_elapsed_s*1000:.1f}ms, "
                    f"ret=0x{cand_arm.return_value:08x}"
                ),
            )
        )
        records.append(
            BenchRecord(
                id="smoke_arm_mem_bytes",
                category="smoke",
                metric="smoke_mix memory bytes (read+write)",
                unit="bytes",
                baseline=float((base_arm.mem_read_bytes or 0) + (base_arm.mem_write_bytes or 0)),
                candidate=float((cand_arm.mem_read_bytes or 0) + (cand_arm.mem_write_bytes or 0)),
                verified_bit_exact=exact,
                baseline_crc32=base_arm.crc32,
                candidate_crc32=cand_arm.crc32,
                crc32=cand_arm.crc32,
                engine="unicorn-armv7",
                notes=(
                    f"read_bytes={cand_arm.mem_read_bytes}, write_bytes={cand_arm.mem_write_bytes}"
                ),
            )
        )
    else:
        exact = base_arm.cycles == cand_arm.cycles and base_arm.instructions == cand_arm.instructions
        records.append(
            BenchRecord(
                id="smoke_arm_mca_cycles",
                category="smoke",
                metric="smoke_loop static cycles (100 iter, cortex-a9)",
                unit="cycles",
                baseline=float(base_arm.cycles),
                candidate=float(cand_arm.cycles),
                verified_bit_exact=exact,
                engine="llvm-mca",
                notes=(
                    f"insns={cand_arm.instructions}, ipc={cand_arm.ipc:.2f}, "
                    f"block_rthroughput={cand_arm.block_rthroughput:.2f}, "
                    f"mca_cpu={cand_arm.mca_cpu}"
                ),
            )
        )

    # 3. ELF / object size and stack usage check.
    records.append(
        BenchRecord(
            id="smoke_arm_code_size",
            category="smoke",
            metric="smoke_arm .text size",
            unit="bytes",
            baseline=float(base_arm.sizes.text),
            candidate=float(cand_arm.sizes.text),
            verified_bit_exact=(base_arm.sizes.text == cand_arm.sizes.text),
            engine="elf-size",
            notes=(
                f"rodata={cand_arm.sizes.rodata}, data={cand_arm.sizes.data}, "
                f"bss={cand_arm.sizes.bss}, peak_stack={cand_arm.peak_stack_bytes}B"
            ),
        )
    )

    # 4. Host C timing check via bench_common.h + cross-ISA CRC32 equivalence check.
    host_res = ctx.run_host_c([host_src], name="smoke_host")
    host_crc = str(host_res["crc32"])
    crc_ok = (not arm_crc) or (host_crc == arm_crc)
    records.append(
        BenchRecord(
            id="smoke_host_timing",
            category="smoke",
            metric="smoke_mix host C median latency",
            unit="ns",
            baseline=float(host_res["median_ns"]),
            candidate=float(host_res["median_ns"]),
            verified_bit_exact=crc_ok,
            baseline_crc32=arm_crc,
            candidate_crc32=host_crc,
            crc32=host_crc,
            engine="host-c",
            notes=(
                f"p95={host_res['p95_ns']:.1f}ns, iqr={host_res['iqr_ns']:.1f}ns, "
                f"min={host_res['min_ns']:.1f}ns, {host_res['throughput_mbs']:.1f} MB/s"
                + (" (cross-ISA CRC32 matched ARM)" if arm_crc and crc_ok else "")
            ),
        )
    )

    return records
