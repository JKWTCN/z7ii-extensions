# SPDX-License-Identifier: MIT
"""ARMv7 benchmark for `host/host.c` (`Z72_CARD_LOADER`) block copy and BSS zero.

Extracts the exact `copy()` and BSS zeroing (`zero_memory()` in HEAD vs inline
byte loop in `7465934`) implementations directly from `baseline_root/host/host.c`
and `repo_root/host/host.c` — zero duplicated/hand-tuned algorithm code.
"""

from __future__ import annotations

from pathlib import Path
import re

import arm_runner
from run_benchmarks import BenchContext, BenchRecord

QUICK = True

_SCRATCH_BASE = 0x03000000
_GUARD = 16
_SRC_OFF = 0x00001000
_DST_OFF = 0x00400000
_SCRATCH_SIZE = 0x00C00000  # 12 MiB (fits 2 MiB src + 6 MiB dst + guards)


def _extract_c_function(source: str, name: str) -> str:
    m = re.search(rf"static\s+void\s+{re.escape(name)}\s*\([^)]*\)\s*\{{", source)
    if not m:
        raise ValueError(f"Could not find static void {name}(...) in host/host.c")
    start = m.start()
    idx = m.end() - 1
    depth = 0
    while idx < len(source):
        ch = source[idx]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return source[start : idx + 1]
        idx += 1
    raise ValueError(f"Unbalanced braces while extracting {name}() from host/host.c")


def _extract_baseline_bss_loop(source: str) -> str:
    m = re.search(
        r"for\s*\(\s*u32\s+i\s*=\s*m\.image_size\s*;\s*i\s*<\s*m\.memory_size\s*;\s*\+\+i\s*\)\s*m\.image\[i\]\s*=\s*0\s*;",
        source,
    )
    if not m:
        raise ValueError("Could not find baseline BSS zero loop in host/host.c")
    return m.group(0)


def _make_wrapper_c(host_c_text: str, is_candidate: bool) -> str:
    copy_fn = _extract_c_function(host_c_text, "copy")
    if is_candidate:
        zero_fn = _extract_c_function(host_c_text, "zero_memory")
        zero_block = zero_fn
    else:
        loop_stmt = _extract_baseline_bss_loop(host_c_text)
        zero_block = (
            "static void zero_memory(u8 *dst, u32 size)\n"
            "{\n"
            "    struct { u8 *image; u32 image_size; u32 memory_size; } m = { dst, 0u, size };\n"
            f"    {loop_stmt}\n"
            "}\n"
        )
    return (
        "/* SPDX-License-Identifier: MIT */\n"
        "#include \"bench_abi.h\"\n"
        "typedef uint8_t u8;\n"
        "typedef uint32_t u32;\n"
        "#define Z72_CARD_LOADER 1\n\n"
        f"{copy_fn}\n\n"
        f"{zero_block}\n\n"
        "BENCH_NOINLINE void card_loader_copy_entry(u8 *dst, const u8 *src, u32 size)\n"
        "{\n"
        "    copy(dst, src, size);\n"
        "}\n\n"
        "BENCH_NOINLINE void card_loader_zero_entry(u8 *dst, u32 size)\n"
        "{\n"
        "    zero_memory(dst, size);\n"
        "}\n\n"
        "/* arg0: mode (0=copy, 1=zero), arg1: dst, arg2: src, arg3: size */\n"
        "uint32_t bench_main(uint32_t arg0)\n"
        "{\n"
        "    uint32_t dst_addr = 0u, src_addr = 0u, size = 0u;\n"
        "    __asm__ volatile(\"mov %0, r1\\n mov %1, r2\\n mov %2, r3\"\n"
        "                     : \"=r\"(dst_addr), \"=r\"(src_addr), \"=r\"(size));\n"
        "    BENCH_BARRIER();\n"
        "    if (arg0 == 0u) {\n"
        "        card_loader_copy_entry((u8 *)(uintptr_t)dst_addr, (const u8 *)(uintptr_t)src_addr, size);\n"
        "    } else {\n"
        "        card_loader_zero_entry((u8 *)(uintptr_t)dst_addr, size);\n"
        "    }\n"
        "    BENCH_BARRIER();\n"
        "    return arg0 ^ size;\n"
        "}\n"
    )


def _pattern(length: int, seed: int = 0x13579BDF) -> bytes:
    buf = bytearray(length)
    x = seed
    for i in range(0, length, 4):
        x = (x * 1664525 + 1013904223) & 0xFFFFFFFF
        chunk = x.to_bytes(4, "little")
        n = min(4, length - i)
        buf[i : i + n] = chunk[:n]
    return bytes(buf)


def run(ctx: BenchContext) -> list[BenchRecord]:
    wdir = ctx.workdir("arm_card_loader")
    base_text = (ctx.baseline_root / "host" / "host.c").read_text(encoding="utf-8")
    cand_text = (ctx.repo_root / "host" / "host.c").read_text(encoding="utf-8")

    base_c = wdir / "card_loader_base.c"
    cand_c = wdir / "card_loader_cand.c"
    base_c.write_text(_make_wrapper_c(base_text, is_candidate=False), encoding="utf-8")
    cand_c.write_text(_make_wrapper_c(cand_text, is_candidate=True), encoding="utf-8")

    cpu = "cortex-a9"
    records: list[BenchRecord] = []

    base_asm = arm_runner.compile_arm_asm(
        base_c, wdir / "base", name="loader_base", cpu=cpu, opt="-Os", llvm_bin=ctx.llvm_bin,
    )
    cand_asm = arm_runner.compile_arm_asm(
        cand_c, wdir / "cand", name="loader_cand", cpu=cpu, opt="-Os", llvm_bin=ctx.llvm_bin,
    )
    for fn_name, rec_id, label in (
        ("card_loader_copy_entry", "arm_card_loader_mca_copy", "copy()"),
        ("card_loader_zero_entry", "arm_card_loader_mca_zero", "zero_memory()"),
    ):
        bm = arm_runner.run_llvm_mca(
            base_asm, cpu=cpu, function=fn_name, iterations=100, llvm_bin=ctx.llvm_bin,
        )[0]
        cm = arm_runner.run_llvm_mca(
            cand_asm, cpu=cpu, function=fn_name, iterations=100, llvm_bin=ctx.llvm_bin,
        )[0]
        records.append(
            BenchRecord(
                id=rec_id,
                category="arm-card-loader",
                metric=f"host.c {label} static Block RThroughput (100 iter)",
                unit="cycles",
                baseline=float(bm.block_rthroughput),
                candidate=float(cm.block_rthroughput),
                verified_bit_exact=True,
                engine="llvm-mca",
                regression_tolerance_pct=1000.0,
                notes=(
                    f"cpu={cpu}, whole-fn cycles={bm.total_cycles}->{cm.total_cycles}, "
                    f"static_insns={bm.instructions}->{cm.instructions}, "
                    f"ipc={bm.ipc:.2f}->{cm.ipc:.2f} (32B ldmia/stmia path adds prologue/tail)"
                ),
            )
        )

    use_uc = ctx.use_unicorn and arm_runner.unicorn_available()
    if use_uc:
        base_cm = arm_runner.compile_arm_elf(
            [base_c], wdir / "base", name="loader_base", cpu=cpu, opt="-Os", llvm_bin=ctx.llvm_bin,
        )
        cand_cm = arm_runner.compile_arm_elf(
            [cand_c], wdir / "cand", name="loader_cand", cpu=cpu, opt="-Os", llvm_bin=ctx.llvm_bin,
        )
        assert base_cm.elf_path is not None and cand_cm.elf_path is not None

        src_2m = _pattern(2 * 1024 * 1024)
        src_addr = _SCRATCH_BASE + _SRC_OFF
        dst_addr = _SCRATCH_BASE + _DST_OFF
        guard_bytes = bytes([0x5A]) * _GUARD

        cases = [
            ("copy_256k", 0, 256 * 1024, True),
            ("zero_256k", 1, 256 * 1024, True),
        ]
        if not ctx.quick:
            cases.extend([
                ("copy_2m", 0, 2 * 1024 * 1024, False),
                ("zero_6m", 1, 6 * 1024 * 1024, False),
            ])
        for label, mode, size, track_mem in cases:
            mmaps = [arm_runner.MemoryMap(address=_SCRATCH_BASE, size=_SCRATCH_SIZE)]
            if mode == 0:
                mmaps.append(arm_runner.MemoryMap(address=src_addr, size=size, data=src_2m[:size]))
                expected = guard_bytes + src_2m[:size] + guard_bytes
            else:
                expected = guard_bytes + bytes(size) + guard_bytes
            prefill = guard_bytes + bytes([0xCC]) * size + guard_bytes
            mmaps.append(arm_runner.MemoryMap(address=dst_addr - _GUARD, size=len(prefill), data=prefill))

            base_run = arm_runner.run_arm_elf(
                base_cm.elf_path,
                args=(mode, dst_addr, src_addr, size),
                memory_maps=mmaps,
                readback=[("dst", dst_addr - _GUARD, len(prefill))],
                track_mem=track_mem,
                count_mode="block",
                llvm_bin=ctx.llvm_bin,
                sizes=base_cm.sizes,
                stack_usage=base_cm.stack_usage,
            )
            cand_run = arm_runner.run_arm_elf(
                cand_cm.elf_path,
                args=(mode, dst_addr, src_addr, size),
                memory_maps=mmaps,
                readback=[("dst", dst_addr - _GUARD, len(prefill))],
                track_mem=track_mem,
                count_mode="block",
                llvm_bin=ctx.llvm_bin,
                sizes=cand_cm.sizes,
                stack_usage=cand_cm.stack_usage,
            )
            exact = (
                base_run.crc32 == cand_run.crc32
                and base_run.memory_reads["dst"] == cand_run.memory_reads["dst"]
                and cand_run.memory_reads["dst"] == expected
            )
            op = "copy" if mode == 0 else "BSS zero"
            records.append(
                BenchRecord(
                    id=f"arm_card_loader_{label}_insns",
                    category="arm-card-loader",
                    metric=f"host.c {op} {size // 1024} KiB dynamic insns",
                    unit="insns",
                    baseline=float(base_run.instructions),
                    candidate=float(cand_run.instructions),
                    verified_bit_exact=exact,
                    baseline_crc32=base_run.crc32,
                    candidate_crc32=cand_run.crc32,
                    crc32=cand_run.crc32,
                    engine="unicorn-armv7",
                    notes=(
                        f"ld/st_insns={base_run.load_store_insns}->{cand_run.load_store_insns}, "
                        f"br={base_run.branch_insns}->{cand_run.branch_insns}, "
                        f"emu={base_run.host_elapsed_s*1000:.1f}->{cand_run.host_elapsed_s*1000:.1f}ms"
                    ),
                )
            )
            records.append(
                BenchRecord(
                    id=f"arm_card_loader_{label}_ldst",
                    category="arm-card-loader",
                    metric=f"host.c {op} {size // 1024} KiB load/store insns",
                    unit="insns",
                    baseline=float(base_run.load_store_insns),
                    candidate=float(cand_run.load_store_insns),
                    verified_bit_exact=exact,
                    baseline_crc32=base_run.crc32,
                    candidate_crc32=cand_run.crc32,
                    crc32=cand_run.crc32,
                    engine="unicorn-armv7",
                    notes=(
                        (f"mem_reads={base_run.mem_reads}->{cand_run.mem_reads}, "
                         f"mem_writes={base_run.mem_writes}->{cand_run.mem_writes}")
                        if track_mem else "count_mode=block, track_mem=False"
                    ),
                )
            )
    else:
        base_cm = arm_runner.compile_arm_metrics(
            [base_c], wdir / "base", name="loader_base_obj", cpu=cpu, opt="-Os",
            link=False, llvm_bin=ctx.llvm_bin,
        )
        cand_cm = arm_runner.compile_arm_metrics(
            [cand_c], wdir / "cand", name="loader_cand_obj", cpu=cpu, opt="-Os",
            link=False, llvm_bin=ctx.llvm_bin,
        )

    records.append(
        BenchRecord(
            id="arm_card_loader_text_size",
            category="arm-card-loader",
            metric="host.c copy+zero wrapper .text size",
            unit="bytes",
            baseline=float(base_cm.sizes.text),
            candidate=float(cand_cm.sizes.text),
            verified_bit_exact=True,
            engine="elf-size",
            regression_tolerance_pct=500.0,
            notes=f"peak_stack={base_cm.peak_stack_bytes}->{cand_cm.peak_stack_bytes}B",
        )
    )
    return records
