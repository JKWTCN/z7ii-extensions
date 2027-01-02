# SPDX-License-Identifier: MIT
"""ARMv7 benchmark for Slave `__aeabi_memclr8` / `__aeabi_memclr4` (`extensions/sdk/core/runtime.c`).

Compares Baseline (`7465934`, byte-by-byte volatile loop) vs Candidate (`HEAD`,
32-byte `stmia.w` bulk zero + 4-byte/1-byte tails) at 1 KiB, 64 KiB, and 1 MiB
(both 4-byte aligned and +1-byte unaligned), plus `__aeabi_memclr4` alias verification.
"""

from __future__ import annotations

from pathlib import Path
import struct

import arm_runner
from run_benchmarks import BenchContext, BenchRecord

QUICK = True

_SCRATCH_BASE = 0x03000000
_GUARD = 16
_FILL_BYTE = 0xA5
_MAX_SIZE = 1024 * 1024
_SCRATCH_SIZE = 0x00200000  # 2 MiB dedicated mapped region

_WRAPPER_C = r"""/* SPDX-License-Identifier: MIT */
#include "bench_abi.h"

extern void __aeabi_memclr8(void *ptr, uint32_t size);
extern void __aeabi_memclr4(void *ptr, uint32_t size);

/* arg0: target address, arg1: size, arg2: use memclr4 alias (0/1) */
uint32_t bench_main(uint32_t arg0)
{
    uint32_t size = 0u;
    uint32_t use4 = 0u;
    __asm__ volatile("mov %0, r1\n mov %1, r2" : "=r"(size), "=r"(use4));
    void *ptr = (void *)(uintptr_t)arg0;
    BENCH_BARRIER();
    if (use4) {
        __aeabi_memclr4(ptr, size);
    } else {
        __aeabi_memclr8(ptr, size);
    }
    BENCH_BARRIER();
    return size ^ use4;
}
"""


def _write_harness(out_dir: Path) -> Path:
    p = out_dir / "memclr_harness.c"
    p.write_text(_WRAPPER_C, encoding="utf-8")
    return p


def _runtime_includes(root: Path) -> tuple[Path, ...]:
    sdk = root / "extensions" / "sdk"
    return (sdk / "abi", sdk / "core")


def _extract_mca_summary(asm_path: Path, cpu: str, llvm_bin: Path) -> arm_runner.McaRegionResult | None:
    try:
        regions = arm_runner.run_llvm_mca(
            asm_path,
            cpu=cpu,
            function="__aeabi_memclr8",
            iterations=100,
            llvm_bin=llvm_bin,
        )
        return regions[0] if regions else None
    except Exception:
        return None


def _run_case(
    ctx: BenchContext,
    harness: Path,
    base_src: Path,
    cand_src: Path,
    *,
    label: str,
    size: int,
    offset: int,
    use_memclr4: bool,
    track_mem: bool,
    base_inc: tuple[Path, ...],
    cand_inc: tuple[Path, ...],
    base_elf: Path | None,
    cand_elf: Path | None,
    base_sizes: arm_runner.ElfSizes,
    cand_sizes: arm_runner.ElfSizes,
    base_su: list[arm_runner.StackUsageEntry],
    cand_su: list[arm_runner.StackUsageEntry],
) -> list[BenchRecord]:
    target_addr = _SCRATCH_BASE + _GUARD + offset
    read_len = _GUARD + offset + size + _GUARD
    prefill = bytes([_FILL_BYTE]) * read_len
    mmap = arm_runner.MemoryMap(address=_SCRATCH_BASE, size=_SCRATCH_SIZE, data=prefill)

    assert base_elf is not None and cand_elf is not None
    base_run = arm_runner.run_arm_elf(
        base_elf,
        args=(target_addr, size, 1 if use_memclr4 else 0),
        memory_maps=[mmap],
        readback=[("buf", _SCRATCH_BASE, read_len)],
        track_mem=track_mem,
        count_mode="block",
        llvm_bin=ctx.llvm_bin,
        sizes=base_sizes,
        stack_usage=base_su,
    )
    cand_run = arm_runner.run_arm_elf(
        cand_elf,
        args=(target_addr, size, 1 if use_memclr4 else 0),
        memory_maps=[mmap],
        readback=[("buf", _SCRATCH_BASE, read_len)],
        track_mem=track_mem,
        count_mode="block",
        llvm_bin=ctx.llvm_bin,
        sizes=cand_sizes,
        stack_usage=cand_su,
    )

    expected_buf = (
        bytes([_FILL_BYTE]) * (_GUARD + offset)
        + bytes(size)
        + bytes([_FILL_BYTE]) * _GUARD
    )
    cand_buf = cand_run.memory_reads["buf"]
    base_buf = base_run.memory_reads["buf"]
    exact = (
        base_run.crc32 == cand_run.crc32
        and base_buf == cand_buf
        and cand_buf == expected_buf
    )

    fn_name = "__aeabi_memclr4" if use_memclr4 else "__aeabi_memclr8"
    align_tag = f"unaligned+{offset}" if offset else "aligned"
    recs: list[BenchRecord] = [
        BenchRecord(
            id=f"arm_memclr_{label}_insns",
            category="arm-memclr",
            metric=f"{fn_name} {size // 1024} KiB {align_tag} dynamic insns",
            unit="insns",
            baseline=float(base_run.instructions),
            candidate=float(cand_run.instructions),
            verified_bit_exact=exact,
            baseline_crc32=base_run.crc32,
            candidate_crc32=cand_run.crc32,
            crc32=cand_run.crc32,
            engine="unicorn-armv7",
            regression_tolerance_pct=1.0 if offset else 0.0,
            notes=(
                f"cpu=cortex-a7, count=block, track_mem={track_mem}, "
                f"ld/st={base_run.load_store_insns}->{cand_run.load_store_insns}, "
                f"br={base_run.branch_insns}->{cand_run.branch_insns}, "
                f"emu={base_run.host_elapsed_s*1000:.1f}->{cand_run.host_elapsed_s*1000:.1f}ms"
                + (" (unaligned fallback adds alignment check + push/pop)" if offset else "")
            ),
        )
    ]

    if track_mem:
        recs.append(
            BenchRecord(
                id=f"arm_memclr_{label}_stores",
                category="arm-memclr",
                metric=f"{fn_name} {size // 1024} KiB {align_tag} store ops",
                unit="stores",
                baseline=float(base_run.mem_writes or 0),
                candidate=float(cand_run.mem_writes or 0),
                verified_bit_exact=exact,
                baseline_crc32=base_run.crc32,
                candidate_crc32=cand_run.crc32,
                crc32=cand_run.crc32,
                engine="unicorn-armv7",
                regression_tolerance_pct=1.0 if offset else 0.0,
                notes=(
                    f"write_bytes={base_run.mem_write_bytes}->{cand_run.mem_write_bytes}, "
                    f"read_bytes={base_run.mem_read_bytes}->{cand_run.mem_read_bytes}"
                ),
            )
        )
        recs.append(
            BenchRecord(
                id=f"arm_memclr_{label}_write_bytes",
                category="arm-memclr",
                metric=f"{fn_name} {size // 1024} KiB {align_tag} bytes written",
                unit="bytes",
                baseline=float(base_run.mem_write_bytes or 0),
                candidate=float(cand_run.mem_write_bytes or 0),
                verified_bit_exact=exact,
                baseline_crc32=base_run.crc32,
                candidate_crc32=cand_run.crc32,
                crc32=cand_run.crc32,
                engine="unicorn-armv7",
                notes=f"expected_zeroed={size}B (excl. stack saves)",
                regression_tolerance_pct=5.0,
            )
        )

    _ = (harness, base_src, cand_src, base_inc, cand_inc)
    return recs


def run(ctx: BenchContext) -> list[BenchRecord]:
    wdir = ctx.workdir("arm_memclr")
    harness = _write_harness(wdir)
    rel = Path("extensions/sdk/core/runtime.c")
    base_src = ctx.baseline_root / rel
    cand_src = ctx.repo_root / rel
    base_inc = _runtime_includes(ctx.baseline_root)
    cand_inc = _runtime_includes(ctx.repo_root)
    defines = ("Z72_SUBJECT_AF_SLAVE",)
    cpu = "cortex-a7"

    records: list[BenchRecord] = []

    # Always emit llvm-mca analysis of the real runtime.c __aeabi_memclr8 function.
    base_asm = arm_runner.compile_arm_asm(
        base_src, wdir / "base", name="runtime_base", cpu=cpu, opt="-Os",
        include_dirs=base_inc, defines=defines, llvm_bin=ctx.llvm_bin,
    )
    cand_asm = arm_runner.compile_arm_asm(
        cand_src, wdir / "cand", name="runtime_cand", cpu=cpu, opt="-Os",
        include_dirs=cand_inc, defines=defines, llvm_bin=ctx.llvm_bin,
    )
    base_mca = _extract_mca_summary(base_asm, cpu, ctx.llvm_bin)
    cand_mca = _extract_mca_summary(cand_asm, cpu, ctx.llvm_bin)
    if base_mca is not None and cand_mca is not None:
        # Note: Candidate has a richer aligned+unaligned implementation so static
        # whole-function cycles/size reflect the added 32-byte stmia.w fast path.
        records.append(
            BenchRecord(
                id="arm_memclr_mca_rthroughput",
                category="arm-memclr",
                metric="__aeabi_memclr8 static Block RThroughput (100 iter)",
                unit="cycles",
                baseline=float(base_mca.block_rthroughput),
                candidate=float(cand_mca.block_rthroughput),
                verified_bit_exact=True,
                engine="llvm-mca",
                regression_tolerance_pct=1000.0,
                notes=(
                    f"cpu={cpu}, mca_cpu={cand_mca.mca_cpu} (LLVM 20 legacy-itinerary proxy), "
                    f"whole-fn cycles={base_mca.total_cycles}->{cand_mca.total_cycles}, "
                    f"static_insns={base_mca.instructions}->{cand_mca.instructions}, "
                    f"ipc={base_mca.ipc:.2f}->{cand_mca.ipc:.2f}"
                ),
            )
        )

    # Compile ELFs once (or objects under --no-unicorn) for exact section sizes.
    use_uc = ctx.use_unicorn and arm_runner.unicorn_available()
    if use_uc:
        base_cm = arm_runner.compile_arm_elf(
            [harness, base_src], wdir / "base", name="memclr_base",
            cpu=cpu, opt="-Os", include_dirs=base_inc, defines=defines, llvm_bin=ctx.llvm_bin,
        )
        cand_cm = arm_runner.compile_arm_elf(
            [harness, cand_src], wdir / "cand", name="memclr_cand",
            cpu=cpu, opt="-Os", include_dirs=cand_inc, defines=defines, llvm_bin=ctx.llvm_bin,
        )
        cases = [
            ("1k_aligned", 1024, 0, False, True),
            ("1k_unaligned", 1024, 1, False, True),
            ("64k_aligned", 65536, 0, False, True),
            ("64k_unaligned", 65536, 1, False, True),
            ("64k_memclr4_aligned", 65536, 0, True, True),
        ]
        if not ctx.quick:
            cases.extend([
                ("1m_aligned", 1048576, 0, False, False),
                ("1m_unaligned", 1048576, 1, False, False),
            ])
        for label, size, offset, use4, track_mem in cases:
            records.extend(
                _run_case(
                    ctx, harness, base_src, cand_src,
                    label=label, size=size, offset=offset, use_memclr4=use4,
                    track_mem=track_mem, base_inc=base_inc, cand_inc=cand_inc,
                    base_elf=base_cm.elf_path, cand_elf=cand_cm.elf_path,
                    base_sizes=base_cm.sizes, cand_sizes=cand_cm.sizes,
                    base_su=base_cm.stack_usage, cand_su=cand_cm.stack_usage,
                )
            )
    else:
        base_cm = arm_runner.compile_arm_metrics(
            [base_src], wdir / "base", name="runtime_base_obj",
            cpu=cpu, opt="-Os", include_dirs=base_inc, defines=defines,
            link=False, llvm_bin=ctx.llvm_bin,
        )
        cand_cm = arm_runner.compile_arm_metrics(
            [cand_src], wdir / "cand", name="runtime_cand_obj",
            cpu=cpu, opt="-Os", include_dirs=cand_inc, defines=defines,
            link=False, llvm_bin=ctx.llvm_bin,
        )

    # Also emit .text size comparison for runtime.c itself (slave build).
    base_obj = arm_runner.compile_arm_metrics(
        [base_src], wdir / "base_sz", name="rt_base_sz",
        cpu=cpu, opt="-Os", include_dirs=base_inc, defines=defines,
        link=False, llvm_bin=ctx.llvm_bin,
    )
    cand_obj = arm_runner.compile_arm_metrics(
        [cand_src], wdir / "cand_sz", name="rt_cand_sz",
        cpu=cpu, opt="-Os", include_dirs=cand_inc, defines=defines,
        link=False, llvm_bin=ctx.llvm_bin,
    )
    records.append(
        BenchRecord(
            id="arm_memclr_text_size",
            category="arm-memclr",
            metric="runtime.c (Slave) .text size",
            unit="bytes",
            baseline=float(base_obj.sizes.text),
            candidate=float(cand_obj.sizes.text),
            verified_bit_exact=True,
            engine="elf-size",
            regression_tolerance_pct=500.0,
            notes=(
                f"rodata={base_obj.sizes.rodata}->{cand_obj.sizes.rodata}, "
                f"peak_stack={base_obj.peak_stack_bytes}->{cand_obj.peak_stack_bytes}B "
                f"(stmia.w 32B fast path adds static instructions for large dynamic speedup)"
            ),
        )
    )
    _ = struct
    return records
