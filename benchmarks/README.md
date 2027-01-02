# Z7II Extensions Benchmark Suite

Offline **Baseline vs Candidate** A/B benchmarking harness comparing a pinned git ref (default `7465934`, upstream `v0.49.0`) against `HEAD`.

## Quick Start

```sh
# Smoke check (Unicorn ARMv7 Thumb-2 + elf-size + host C)
python3 -B benchmarks/run_benchmarks.py --suite smoke --baseline 7465934 --llvm-bin /usr/lib/llvm-20/bin

# Static llvm-mca fallback (no Unicorn required)
python3 -B benchmarks/run_benchmarks.py --suite smoke --baseline 7465934 --no-unicorn --llvm-bin /usr/lib/llvm-20/bin

# Quick CI subset with regression & bit-exactness gate
python3 -B benchmarks/run_benchmarks.py --quick --baseline 7465934 --check-regression

# Multiple suites with custom output paths
python3 -B benchmarks/run_benchmarks.py --suite af --suite host --json build/bench/custom.json --md build/bench/custom.md
```

Outputs default to `build/bench/results.json` and `build/bench/report.md` (gitignored). Baseline sources are materialized cleanly once via `git archive <sha>` into `build/bench/baseline-<short_sha>/` (marker file `.bench_baseline_sha` tracks `<full_sha>`); the repo worktree is never modified.

## Directory Layout

- `benchmarks/run_benchmarks.py` — A/B orchestration, baseline materialization, discovery, JSON/Markdown reporting, `--check-regression` gate
- `benchmarks/arm_runner.py` — freestanding ARMv7 Thumb-2 compiler, pure-Python ELF32 loader, Unicorn runner, `llvm-mca` analyzer, `llvm-size` / `-fstack-usage` audit
- `benchmarks/arm/bench.ld` — ARMv7-A linker script (`0x00100000` base, `64 KiB` stack, `32 MiB` default RAM window)
- `benchmarks/arm/start.S` — minimal Thumb-2 `_start` entry forwarding `r0`–`r3` to `bench_main` and halting at `_bench_halt` (`bkpt #0`)
- `benchmarks/arm/bench_abi.h` — freestanding macros (`BENCH_NOINLINE`, `BENCH_KEEP`, `BENCH_BARRIER()`, `BENCH_CLOBBER()`, `BENCH_SINK(x)`, `MCA_BEGIN(name)`, `MCA_END(name)`), linker symbols, and IEEE CRC32
- `benchmarks/bench_common.h` — portable header-only host C timer, anti-DCE barriers, matching CRC32, quantile stats, and single-line JSON emitter
- `benchmarks/arm/kernels/bench_*.py` — ARMv7 kernel benchmarks (auto-discovered)
- `benchmarks/host/bench_*.py` — Host C microbenchmarks (auto-discovered)
- `benchmarks/system/bench_*.py` — Deterministic subsystem/counter benchmarks (auto-discovered)

## Writing a Benchmark Module

Place a file matching `bench_*.py` in `benchmarks/arm/kernels/`, `benchmarks/host/`, or `benchmarks/system/`:

```python
from run_benchmarks import BenchContext, BenchRecord

QUICK = True  # Set False to skip under --quick

def run(ctx: BenchContext) -> list[BenchRecord]:
    ...
```

### `BenchRecord`

| Field | Type | Description |
| --- | --- | --- |
| `id` | `str` | Unique stable benchmark ID |
| `category` | `str` | Report grouping (e.g. `arm-kernels`, `host`, `system`, `smoke`) |
| `metric` | `str` | Short metric name |
| `unit` | `str` | Unit (`insns`, `cycles`, `bytes`, `ns`, `calls`, `ops`, ...) |
| `baseline` / `candidate` | `float \| None` | Measured values |
| `delta_pct` | `float \| None` | Auto-computed `((cand - base) / abs(base)) * 100` if omitted |
| `speedup` | `float \| None` | Auto-computed `base / cand` (or `cand / base` if `higher_is_better=True`) |
| `verified_bit_exact` | `bool` | `False` fails `--check-regression` unconditionally |
| `crc32` | `str` | Hex CRC32 string (`"0x%08x"`); auto-fills from `candidate_crc32` |
| `engine` | `str` | One of `unicorn-armv7`, `llvm-mca`, `host-c`, `deterministic-counter`, `elf-size` |
| `notes` | `str` | Breakdown, caveats, or verification details |
| `higher_is_better` | `bool` | Default `False` (lower is better) |
| `regression_tolerance_pct` | `float` | Default `0.0` (allowed regression % for deterministic engines) |
| `quick` | `bool` | Default `True`; `False` drops record under `--quick` |
| `baseline_crc32` / `candidate_crc32` | `str` | Optional pair recorded in failure diagnostics |
| `deterministic` | `bool \| None` | Auto-set to `engine != "host-c"` |

### `BenchContext`

Attributes: `repo_root`, `baseline_root`, `build_dir`, `llvm_bin`, `use_unicorn`, `quick`, `baseline_ref`, `candidate_ref`, `host_cc`, `baseline_sha`, `candidate_sha`.

Methods:
- `workdir(name: str) -> Path` — creates and returns `build/bench/work/<name>/`.
- `run_arm_kernel(sources, *, name, cpu="cortex-a9", opt="-Os", include_dirs=(), defines=(), extra_cflags=(), args=(), memory_maps=(), symbol_writes=None, readback=(), track_mem=False, count_mode="block", enable_vfp=False, timeout_s=60.0, max_instructions=0, mca_cpu=None, mca_iterations=100, mca_function="bench_main", force_mca=False, strict_warnings=True, with_mem_stubs=False, gc_sections=False) -> ArmKernelResult`
  - Runs Unicorn ARMv7 Thumb-2 when `use_unicorn` is True and `unicorn` is installed; otherwise transparently falls back to `llvm-mca` (and still collects `.text`/`.rodata`/`.data`/`.bss` sizes and `-fstack-usage`).
- `compile_arm_metrics(sources, *, name, cpu="cortex-a9", opt="-Os", include_dirs=(), defines=(), extra_cflags=(), link=False, include_start=True, with_mem_stubs=False, strict_warnings=True) -> ArmCompileMetrics`
  - With `link=False` (default), compiles `.o` files only so firmware TUs referencing external SDK symbols can be compared for `-O3` vs `-Os` code size and `-fstack-usage`.
- `compile_host_c(sources, *, name, include_dirs=(), defines=(), cflags=("-O2",), extra_cflags=(), ldflags=(), std="gnu11") -> Path`
- `run_host_c(sources, *, name, ...) -> dict[str, Any]` — compiles, runs, returns last JSON line emitted to stdout.
- `run_host_c_json_lines(sources, *, name, ...) -> list[dict[str, Any]]` — returns all JSON lines emitted to stdout.

## ARMv7 Freestanding Runner (`arm_runner.py`)

Compiler flags match firmware builds:
```text
clang --target=arm-none-eabi -mcpu=<cortex-a7|cortex-a9> -mthumb -mfloat-abi=soft
      <opt> -ffreestanding -fno-builtin -fno-unwind-tables
      -fno-asynchronous-unwind-tables -fno-stack-protector -fstack-usage -Wall -Wextra [-Werror]
```

### Memory Map (`benchmarks/arm/bench.ld`)

| Range | Purpose |
| --- | --- |
| `0x00100000 .. __bss_end` | `.text.start`, `.text`, `.rodata`, `.data`, `.bss` (zero-initialized by Unicorn `mem_map`) |
| `__stack_bottom .. __stack_top` | `64 KiB` downward-growing stack (`8`-byte aligned) |
| `__arena_start .. __ram_end` | Page-aligned scratch arena (`__ram_end = 0x02100000`, `32 MiB` total default RAM) |

Additional regions (e.g. MMIO buffers or large ML arenas) can be supplied via `arm_runner.MemoryMap(address, size, data=b"", perms=7)`. Pre-populate static symbols via `symbol_writes={"g_in": raw_bytes}` and read outputs via `readback=[("out", "g_out", nbytes)]` (CRC32 is computed over `readback` buffers in order, or over LE `r0` if `readback` is empty).

### Counting Modes & Throughput

- `count_mode="block"` (default): uses `UC_HOOK_BLOCK` with cached `llvm-objdump` prefix-sum lookups (~2.9M insns/s without memory hook, ~2.3M insns/s with `track_mem=True`). Counts fetched/issued instructions in `[tb_start, tb_end)` — exact outside Thumb-2 `IT` blocks; inside `IT` blocks it counts predicated slots even when the predicate is false.
- `count_mode="code"`: uses `UC_HOOK_CODE` (~0.8M insns/s) and counts only predicate-true retired instructions.
- `track_mem=False` (default): enable `track_mem=True` for exact dynamic `mem_reads`, `mem_writes`, `mem_read_bytes`, and `mem_write_bytes`.
- `enable_vfp=False` (default): soft-float matches firmware; set `True` to enable CP10/CP11 + `FPEXC.EN`.
- `with_mem_stubs=False` (default): set `True` to link weak `memset`/`memcpy`/`memmove`/`__aeabi_mem*` stubs.

### `llvm-mca` Notes

- Markers: wrap hot loops with `MCA_BEGIN(region)` / `MCA_END(region)` from `bench_abi.h` (clang emits `@ LLVM-MCA-BEGIN <region>`). Without markers, `run_llvm_mca` extracts `mca_function` (default `bench_main`) and strips non-instruction directives/literal pools.
- Always passes `-skip-unsupported-instructions=lack-sched` so ARM Thumb-2 `push.w`/`pop.w`/`ldm`/`stm` variants do not abort analysis.
- **LLVM 20 `cortex-a7` caveat**: LLVM 20 provides only legacy itineraries for `cortex-a7` (unsupported by `llvm-mca`). Code still compiles with `-mcpu=cortex-a7`, while `llvm-mca` falls back to `mca_cpu="cortex-a9"` (override via `mca_cpu="cortex-r52"` if desired) and records both `cpu` and `mca_cpu` honestly.

### Unified `ArmKernelResult` Fields

`engine`, `cpu`, `mca_cpu`, `return_value`, `instructions`, `load_store_insns`, `branch_insns`, `simd_dsp_insns`, `other_insns`, `mem_reads`, `mem_writes`, `mem_read_bytes`, `mem_write_bytes`, `host_elapsed_s`, `crc32`, `memory_reads`, `symbols`, `sizes` (`ElfSizes`: `text`, `rodata`, `data`, `bss`, `.dec`), `stack_usage` (`list[StackUsageEntry]`), `peak_stack_bytes`, `mca_regions` (`list[McaRegionResult]`), `cycles`, `ipc`, `block_rthroughput`, `elf_path`, `asm_path`.

## Host C Microbenchmark Header (`benchmarks/bench_common.h`)

- `bench_now_ns()` — monotonic nanoseconds (`CLOCK_MONOTONIC_RAW` on Linux, `mach_absolute_time` on macOS, `QueryPerformanceCounter` on Windows)
- `BENCH_NOINLINE`, `BENCH_CLOBBER()`, `BENCH_SINK(x)` — anti-DCE barriers
- `bench_crc32_update(prev, data, len)`, `bench_crc32(data, len)`, `bench_crc32_u32(prev, value)` — IEEE 802.3 CRC32 bit-exact with `bench_abi.h` and Python `zlib.crc32`
- `bench_stats_t` — `samples`, `warmup`, `iters_per_sample`, `bytes_per_iter`, `min_ns`, `median_ns`, `p95_ns`, `iqr_ns`, `max_ns`, `mean_ns`, `throughput_mbs` (decimal MB/s), `crc32`
- `bench_compute_stats(samples_ns, n, warmup, iters_per_sample, bytes_per_iter, crc32, &stats)`
- `bench_emit_json(name, &stats)` — emits one compact JSON line to `stdout`
- `bench_run_fn(name, fn, ctx, warmup, samples, iters_per_sample, bytes_per_iter, crc32, out_or_null)` — defaults: `BENCH_DEFAULT_WARMUP = 3`, `BENCH_DEFAULT_SAMPLES = 15`

## CLI Reference

- `--baseline <ref>` — git commit/tag/branch for baseline (default `7465934`)
- `--suite <substring>` — repeatable filter matching module path or stem
- `--quick` — skip modules with `QUICK = False` and records with `quick=False`
- `--no-unicorn` — force `llvm-mca` fallback for ARM kernels
- `--llvm-bin <dir>` — override LLVM bin directory (also reads `Z72_LLVM_BIN` / `LLVM_BIN`)
- `--json <path>` — JSON output (default `build/bench/results.json`)
- `--md <path>` — Markdown output (default `build/bench/report.md`)
- `--check-regression` — exit non-zero if any record fails `verified_bit_exact` or any deterministic record regresses past `regression_tolerance_pct`

## Honest Offline vs On-Camera Scope

- **Deterministic offline**: Unicorn ARMv7 dynamic instruction/memory counts, `llvm-mca` static scheduling throughput/cycles, `elf-size` section/stack bytes, and `deterministic-counter` exact call/work counts.
- **Noisy indicator only**: Host C wall-clock latency (`host-c`, excluded from `--check-regression`).
- **On-camera verification required**: real Cortex-A9/A7 cycle counts with caches/SDRAM/bus contention, shutter/AF wall-clock latency, SD/CFexpress card throughput, DMA latency, Wi-Fi/BLE duty cycle, power draw (mW), and thermal behavior.
