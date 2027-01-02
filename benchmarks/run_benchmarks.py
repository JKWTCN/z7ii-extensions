#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Baseline vs Candidate A/B benchmark runner for z7ii-extensions.

Discovers `bench_*.py` modules under:
  - benchmarks/arm/kernels/
  - benchmarks/host/
  - benchmarks/system/

Each module exposes `run(ctx: BenchContext) -> list[BenchRecord]` and an
optional boolean `QUICK` (default True) for the `--quick` CI subset.
"""

from __future__ import annotations

import argparse
from dataclasses import asdict, dataclass, field
from datetime import datetime, timezone
import importlib.util
import io
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tarfile
import time
from typing import Any, Mapping, Sequence

BENCH_ROOT = Path(__file__).resolve().parent
REPO_ROOT = BENCH_ROOT.parent

if str(BENCH_ROOT) not in sys.path:
    sys.path.insert(0, str(BENCH_ROOT))

import arm_runner  # noqa: E402

DISCOVERY_DIRS = (
    BENCH_ROOT / "arm" / "kernels",
    BENCH_ROOT / "host",
    BENCH_ROOT / "system",
)

VALID_ENGINES = frozenset({
    "unicorn-armv7",
    "llvm-mca",
    "host-c",
    "deterministic-counter",
    "elf-size",
})

BASELINE_MARKER_NAME = ".bench_baseline_sha"
DEFAULT_BASELINE_REF = "7465934"
DEFAULT_JSON_PATH = "build/bench/results.json"
DEFAULT_MD_PATH = "build/bench/report.md"


@dataclass
class BenchRecord:
    id: str
    category: str
    metric: str
    unit: str
    baseline: float | None
    candidate: float | None
    delta_pct: float | None = None
    speedup: float | None = None
    verified_bit_exact: bool = True
    crc32: str = ""
    engine: str = "deterministic-counter"
    notes: str = ""
    higher_is_better: bool = False
    regression_tolerance_pct: float = 0.0
    quick: bool = True
    baseline_crc32: str = ""
    candidate_crc32: str = ""
    deterministic: bool | None = None

    def __post_init__(self) -> None:
        if self.engine not in VALID_ENGINES:
            raise ValueError(f"Unsupported engine {self.engine!r}; expected one of {sorted(VALID_ENGINES)}")
        if self.deterministic is None:
            self.deterministic = self.engine != "host-c"
        if self.delta_pct is None and self.baseline is not None and self.candidate is not None:
            if self.baseline != 0:
                self.delta_pct = ((self.candidate - self.baseline) / abs(self.baseline)) * 100.0
            elif self.candidate == 0:
                self.delta_pct = 0.0
        if self.speedup is None and self.baseline is not None and self.candidate is not None:
            if self.baseline > 0 and self.candidate > 0:
                self.speedup = (self.candidate / self.baseline) if self.higher_is_better else (self.baseline / self.candidate)
        if not self.crc32 and self.candidate_crc32:
            self.crc32 = self.candidate_crc32

    def check_failure_reason(self) -> str | None:
        if not self.verified_bit_exact:
            return (
                f"bit-exact mismatch (baseline_crc32={self.baseline_crc32 or 'n/a'}, "
                f"candidate_crc32={self.candidate_crc32 or self.crc32 or 'n/a'})"
            )
        if not self.deterministic or self.delta_pct is None:
            return None
        tol = self.regression_tolerance_pct
        if self.higher_is_better:
            if self.delta_pct < -tol:
                return f"regressed {self.delta_pct:+.2f}% (higher is better, tol={tol:.2f}%)"
        else:
            if self.delta_pct > tol:
                return f"regressed {self.delta_pct:+.2f}% (lower is better, tol={tol:.2f}%)"
        return None

    def to_dict(self) -> dict[str, Any]:
        return asdict(self)


def _exe(name: str) -> str:
    return f"{name}.exe" if os.name == "nt" and not name.endswith(".exe") else name


def _find_host_cc(llvm_bin: Path) -> Path:
    clang = llvm_bin / _exe("clang")
    if clang.is_file():
        return clang
    for cand in ("clang", "gcc", "cc"):
        found = shutil.which(cand)
        if found:
            return Path(found).resolve()
    raise FileNotFoundError("Unable to locate a host C compiler (clang/gcc/cc)")


def _git(repo_root: Path, *args: str) -> str:
    proc = subprocess.run(
        ["git", *args],
        cwd=str(repo_root),
        text=True,
        capture_output=True,
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"git {' '.join(args)} failed (exit {proc.returncode}): {proc.stderr.strip()}")
    return proc.stdout.strip()


def materialize_baseline(repo_root: Path, baseline_ref: str, bench_build_dir: Path) -> tuple[Path, str]:
    """Extract `baseline_ref` cleanly into `build/bench/baseline-<short_sha>/` via `git archive`."""
    full_sha = _git(repo_root, "rev-parse", "--verify", f"{baseline_ref}^{{commit}}")
    short_sha = full_sha[:7]
    target_dir = bench_build_dir / f"baseline-{short_sha}"
    marker = target_dir / BASELINE_MARKER_NAME

    if target_dir.is_dir() and marker.is_file():
        existing = marker.read_text(encoding="utf-8").strip()
        if existing == full_sha:
            return target_dir, full_sha

    bench_build_dir.mkdir(parents=True, exist_ok=True)
    tmp_dir = bench_build_dir / f".tmp-baseline-{short_sha}-{os.getpid()}"
    if tmp_dir.exists():
        shutil.rmtree(tmp_dir)
    tmp_dir.mkdir(parents=True, exist_ok=True)

    try:
        proc = subprocess.Popen(
            ["git", "archive", "--format=tar", full_sha],
            cwd=str(repo_root),
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        assert proc.stdout is not None
        tar_bytes, stderr_bytes = proc.communicate()
        if proc.returncode != 0:
            raise RuntimeError(
                f"git archive {full_sha} failed (exit {proc.returncode}): "
                f"{stderr_bytes.decode('utf-8', errors='replace').strip()}"
            )
        with tarfile.open(fileobj=io.BytesIO(tar_bytes), mode="r:") as tf:
            tf.extractall(path=tmp_dir, filter="data")
        (tmp_dir / BASELINE_MARKER_NAME).write_text(f"{full_sha}\n", encoding="utf-8")

        if target_dir.exists():
            shutil.rmtree(target_dir)
        tmp_dir.replace(target_dir)
    except Exception:
        if tmp_dir.exists():
            shutil.rmtree(tmp_dir, ignore_errors=True)
        raise

    return target_dir, full_sha


@dataclass
class BenchContext:
    repo_root: Path
    baseline_root: Path
    build_dir: Path
    llvm_bin: Path
    use_unicorn: bool
    quick: bool
    baseline_ref: str
    candidate_ref: str
    host_cc: Path
    baseline_sha: str = ""
    candidate_sha: str = ""

    def workdir(self, name: str) -> Path:
        safe = name.replace("/", "_").replace("\\", "_")
        p = self.build_dir / "work" / safe
        p.mkdir(parents=True, exist_ok=True)
        return p

    def compile_host_c(
        self,
        sources: Sequence[Path | str],
        *,
        name: str,
        include_dirs: Sequence[Path | str] = (),
        defines: Sequence[str] = (),
        cflags: Sequence[str] = ("-O2",),
        extra_cflags: Sequence[str] = (),
        ldflags: Sequence[str] = (),
        std: str = "gnu11",
    ) -> Path:
        out_dir = self.workdir(name)
        exe_path = out_dir / _exe(name)
        cmd: list[str] = [str(self.host_cc), f"-std={std}", *cflags, *extra_cflags]
        for inc in (BENCH_ROOT, *(Path(p) for p in include_dirs)):
            cmd.append(f"-I{inc.as_posix()}")
        for d in defines:
            cmd.append(f"-D{d}")
        cmd.extend(str(Path(s)) for s in sources)
        cmd.extend(["-o", str(exe_path), *ldflags])
        proc = subprocess.run(cmd, text=True, capture_output=True, check=False)
        if proc.returncode != 0:
            raise RuntimeError(
                f"Host C compile failed (exit {proc.returncode}): {' '.join(cmd)}\n"
                f"--- stdout ---\n{proc.stdout}\n--- stderr ---\n{proc.stderr}"
            )
        return exe_path

    def run_host_c_json_lines(
        self,
        sources: Sequence[Path | str],
        *,
        name: str,
        include_dirs: Sequence[Path | str] = (),
        defines: Sequence[str] = (),
        cflags: Sequence[str] = ("-O2",),
        extra_cflags: Sequence[str] = (),
        ldflags: Sequence[str] = (),
        args: Sequence[str] = (),
        env: Mapping[str, str] | None = None,
        timeout_s: float = 60.0,
        std: str = "gnu11",
    ) -> list[dict[str, Any]]:
        exe_path = self.compile_host_c(
            sources,
            name=name,
            include_dirs=include_dirs,
            defines=defines,
            cflags=cflags,
            extra_cflags=extra_cflags,
            ldflags=ldflags,
            std=std,
        )
        run_env = os.environ.copy()
        if env:
            run_env.update(env)
        proc = subprocess.run(
            [str(exe_path), *args],
            text=True,
            capture_output=True,
            timeout=timeout_s,
            env=run_env,
            check=False,
        )
        if proc.returncode != 0:
            raise RuntimeError(
                f"Host C benchmark '{name}' failed (exit {proc.returncode})\n"
                f"--- stdout ---\n{proc.stdout}\n--- stderr ---\n{proc.stderr}"
            )
        rows: list[dict[str, Any]] = []
        for line in proc.stdout.splitlines():
            s = line.strip()
            if s.startswith("{") and s.endswith("}"):
                rows.append(json.loads(s))
        if not rows:
            raise RuntimeError(
                f"Host C benchmark '{name}' emitted no JSON line.\nstdout:\n{proc.stdout}"
            )
        return rows

    def run_host_c(
        self,
        sources: Sequence[Path | str],
        *,
        name: str,
        include_dirs: Sequence[Path | str] = (),
        defines: Sequence[str] = (),
        cflags: Sequence[str] = ("-O2",),
        extra_cflags: Sequence[str] = (),
        ldflags: Sequence[str] = (),
        args: Sequence[str] = (),
        env: Mapping[str, str] | None = None,
        timeout_s: float = 60.0,
        std: str = "gnu11",
    ) -> dict[str, Any]:
        """Compile and run a host C microbenchmark; return the parsed JSON dict."""
        rows = self.run_host_c_json_lines(
            sources,
            name=name,
            include_dirs=include_dirs,
            defines=defines,
            cflags=cflags,
            extra_cflags=extra_cflags,
            ldflags=ldflags,
            args=args,
            env=env,
            timeout_s=timeout_s,
            std=std,
        )
        return rows[-1]

    def compile_arm_metrics(
        self,
        sources: Sequence[Path | str],
        *,
        name: str,
        cpu: str = "cortex-a9",
        opt: str = "-Os",
        include_dirs: Sequence[Path | str] = (),
        defines: Sequence[str] = (),
        extra_cflags: Sequence[str] = (),
        link: bool = False,
        include_start: bool = True,
        with_mem_stubs: bool = False,
        strict_warnings: bool = True,
    ) -> arm_runner.ArmCompileMetrics:
        return arm_runner.compile_arm_metrics(
            sources,
            self.workdir(name),
            name=name,
            cpu=cpu,
            opt=opt,
            include_dirs=include_dirs,
            defines=defines,
            extra_cflags=extra_cflags,
            link=link,
            include_start=include_start,
            with_mem_stubs=with_mem_stubs,
            strict_warnings=strict_warnings,
            llvm_bin=self.llvm_bin,
        )

    def run_arm_kernel(
        self,
        sources: Sequence[Path | str],
        *,
        name: str,
        cpu: str = "cortex-a9",
        opt: str = "-Os",
        include_dirs: Sequence[Path | str] = (),
        defines: Sequence[str] = (),
        extra_cflags: Sequence[str] = (),
        args: Sequence[int] = (),
        memory_maps: Sequence[arm_runner.MemoryMap] = (),
        symbol_writes: Mapping[str, bytes] | None = None,
        readback: Sequence[tuple[str, int | str, int]] = (),
        track_mem: bool = False,
        count_mode: str = "block",
        enable_vfp: bool = False,
        timeout_s: float = 60.0,
        max_instructions: int = 0,
        mca_cpu: str | None = None,
        mca_iterations: int = 100,
        mca_function: str | None = "bench_main",
        force_mca: bool = False,
        strict_warnings: bool = True,
        with_mem_stubs: bool = False,
        gc_sections: bool = False,
    ) -> arm_runner.ArmKernelResult:
        """Build and run an ARMv7 Thumb-2 kernel in Unicorn or fall back to llvm-mca."""
        out_dir = self.workdir(name)
        use_uc = self.use_unicorn and not force_mca and arm_runner.unicorn_available()

        if use_uc:
            cm = arm_runner.compile_arm_elf(
                sources,
                out_dir,
                name=name,
                cpu=cpu,
                opt=opt,
                include_dirs=include_dirs,
                defines=defines,
                extra_cflags=extra_cflags,
                include_start=True,
                with_mem_stubs=with_mem_stubs,
                gc_sections=gc_sections,
                strict_warnings=strict_warnings,
                emit_asm_for_first=True,
                llvm_bin=self.llvm_bin,
            )
            assert cm.elf_path is not None
            run = arm_runner.run_arm_elf(
                cm.elf_path,
                args=args,
                memory_maps=memory_maps,
                symbol_writes=symbol_writes,
                readback=readback,
                track_mem=track_mem,
                count_mode=count_mode,
                enable_vfp=enable_vfp,
                timeout_s=timeout_s,
                max_instructions=max_instructions,
                llvm_bin=self.llvm_bin,
                sizes=cm.sizes,
                stack_usage=cm.stack_usage,
                asm_path=cm.asm_path,
            )
            return arm_runner.ArmKernelResult(
                engine="unicorn-armv7",
                cpu=cpu,
                mca_cpu="",
                return_value=run.return_value,
                instructions=run.instructions,
                load_store_insns=run.load_store_insns,
                branch_insns=run.branch_insns,
                simd_dsp_insns=run.simd_dsp_insns,
                other_insns=run.other_insns,
                mem_reads=run.mem_reads,
                mem_writes=run.mem_writes,
                mem_read_bytes=run.mem_read_bytes,
                mem_write_bytes=run.mem_write_bytes,
                host_elapsed_s=run.host_elapsed_s,
                crc32=run.crc32,
                memory_reads=run.memory_reads,
                symbols=run.symbols,
                sizes=run.elf_sizes,
                stack_usage=run.stack_usage,
                peak_stack_bytes=run.peak_stack_bytes,
                elf_path=cm.elf_path,
                asm_path=cm.asm_path,
            )

        # llvm-mca fallback: still compile ELF (when possible) or .o + .s for accurate sizes/stack.
        asm_path = arm_runner.compile_arm_asm(
            sources[0],
            out_dir,
            name=name,
            cpu=cpu,
            opt=opt,
            include_dirs=include_dirs,
            defines=defines,
            extra_cflags=extra_cflags,
            strict_warnings=strict_warnings,
            llvm_bin=self.llvm_bin,
        )
        cm = arm_runner.compile_arm_metrics(
            sources,
            out_dir,
            name=f"{name}_obj",
            cpu=cpu,
            opt=opt,
            include_dirs=include_dirs,
            defines=defines,
            extra_cflags=extra_cflags,
            link=False,
            strict_warnings=strict_warnings,
            llvm_bin=self.llvm_bin,
        )
        t0 = time.perf_counter()
        regions = arm_runner.run_llvm_mca(
            asm_path,
            cpu=cpu,
            mca_cpu=mca_cpu,
            function=mca_function,
            iterations=mca_iterations,
            llvm_bin=self.llvm_bin,
        )
        elapsed_s = time.perf_counter() - t0
        primary = regions[0]
        total_cycles = sum(r.total_cycles for r in regions)
        total_insns = sum(r.instructions for r in regions)
        avg_ipc = (sum(r.ipc for r in regions) / len(regions)) if regions else 0.0
        total_rt = sum(r.block_rthroughput for r in regions)
        return arm_runner.ArmKernelResult(
            engine="llvm-mca",
            cpu=cpu,
            mca_cpu=primary.mca_cpu,
            instructions=total_insns,
            host_elapsed_s=elapsed_s,
            crc32="",
            sizes=cm.sizes,
            stack_usage=cm.stack_usage,
            peak_stack_bytes=cm.peak_stack_bytes,
            mca_regions=regions,
            cycles=total_cycles,
            ipc=avg_ipc,
            block_rthroughput=total_rt,
            asm_path=asm_path,
        )


def _discover_modules(suites: Sequence[str]) -> list[Path]:
    discovered: list[Path] = []
    for folder in DISCOVERY_DIRS:
        if not folder.is_dir():
            continue
        for path in sorted(folder.glob("bench_*.py")):
            discovered.append(path)
    if not suites:
        return discovered
    needles = [s.lower() for s in suites]
    filtered: list[Path] = []
    for path in discovered:
        rel = path.relative_to(BENCH_ROOT).as_posix().lower()
        stem = path.stem.lower()
        if any(n in rel or n in stem for n in needles):
            filtered.append(path)
    return filtered


def _load_module(path: Path) -> Any:
    mod_name = "z72_bench_" + path.relative_to(BENCH_ROOT).with_suffix("").as_posix().replace("/", "_")
    spec = importlib.util.spec_from_file_location(mod_name, path)
    if spec is None or spec.loader is None:
        raise ImportError(f"Cannot load benchmark module: {path}")
    mod = importlib.util.module_from_spec(spec)
    sys.modules[mod_name] = mod
    spec.loader.exec_module(mod)
    return mod


def _fmt_num(val: float | None, unit: str) -> str:
    if val is None:
        return "-"
    if abs(val - round(val)) < 1e-9 and unit in ("insns", "bytes", "cycles", "calls", "ops", "reads", "writes", "lines"):
        return f"{int(round(val)):,}"
    if abs(val) >= 1000:
        return f"{val:,.1f}"
    if abs(val) >= 10:
        return f"{val:.2f}"
    return f"{val:.3f}"


def _fmt_delta(delta_pct: float | None) -> str:
    if delta_pct is None:
        return "-"
    return f"{delta_pct:+.2f}%"


def _fmt_speedup(speedup: float | None) -> str:
    if speedup is None:
        return "-"
    return f"{speedup:.2f}x"


def _render_markdown(payload: dict[str, Any], records: Sequence[BenchRecord], repro_cmd: str) -> str:
    lines: list[str] = [
        "# Z7II Extensions Benchmark Report",
        "",
        f"- **Generated (UTC)**: `{payload['timestamp_utc']}`",
        f"- **Baseline**: `{payload['baseline_ref']}` (`{payload['baseline_sha'][:12]}`)",
        f"- **Candidate**: `{payload['candidate_ref']}` (`{payload['candidate_sha'][:12]}`)",
        f"- **LLVM**: `{payload['llvm_bin']}` (`{payload['clang_version']}`)",
        f"- **ARM Engine**: `{'unicorn-armv7 (with llvm-mca fallback)' if payload['use_unicorn'] and payload['unicorn_available'] else 'llvm-mca (static scheduling)'}`",
        f"- **Mode**: `{'quick' if payload['quick'] else 'full'}` | **Wall Time**: `{payload['wall_s']:.2f}s`",
        f"- **Regression Gate**: `{'PASS' if payload['check_regression_passed'] else 'FAIL'}`"
        + (f" ({len(payload['failures'])} failure(s))" if payload["failures"] else ""),
        "",
        "## Headline Results",
        "",
        "| ID | Category | Metric | Unit | Baseline | Candidate | Delta | Speedup | Bit-Exact | CRC32 | Engine |",
        "| --- | --- | --- | --- | ---: | ---: | ---: | ---: | :---: | --- | --- |",
    ]
    for r in records:
        exact = "PASS" if r.verified_bit_exact else "FAIL"
        crc = f"`{r.crc32}`" if r.crc32 else "-"
        lines.append(
            f"| `{r.id}` | {r.category} | {r.metric} | {r.unit} | "
            f"{_fmt_num(r.baseline, r.unit)} | {_fmt_num(r.candidate, r.unit)} | "
            f"{_fmt_delta(r.delta_pct)} | {_fmt_speedup(r.speedup)} | {exact} | {crc} | `{r.engine}` |"
        )

    categories: list[str] = []
    for r in records:
        if r.category not in categories:
            categories.append(r.category)

    for cat in categories:
        cat_recs = [r for r in records if r.category == cat]
        lines.extend(["", f"## Category: {cat}", ""])
        for r in cat_recs:
            note_txt = f" — {r.notes}" if r.notes else ""
            lines.append(
                f"- **`{r.id}`** ({r.metric}): "
                f"{_fmt_num(r.baseline, r.unit)} -> {_fmt_num(r.candidate, r.unit)} {r.unit} "
                f"({_fmt_delta(r.delta_pct)}, {_fmt_speedup(r.speedup)}, `{r.engine}`){note_txt}"
            )

    if payload["failures"]:
        lines.extend(["", "## Regression / Bit-Exact Failures", ""])
        for f in payload["failures"]:
            lines.append(f"- `{f['id']}`: {f['reason']}")

    lines.extend([
        "",
        "## Methodology & Honest Disclaimer",
        "",
        "- **Deterministic offline metrics** (`unicorn-armv7` dynamic instruction/memory counts, "
        "`llvm-mca` static scheduling throughput/cycles, `elf-size` section/stack bytes, "
        "`deterministic-counter` exact call/work counts) are reproducible bit-for-bit across machines "
        "using the same LLVM toolchain.",
        "- **Static `llvm-mca` caveats**: models steady-state block throughput/latency without dynamic "
        "branch misprediction, DRAM/cache misses, or bus contention. For `cortex-a7`, LLVM 20 lacks an "
        "itinerary-free scheduling model, so `cortex-a9` is used as a documented proxy while compiling "
        "with `-mcpu=cortex-a7`.",
        "- **Host C timings** (`host-c`) are noisy x86/native wall-clock indicators (median/p95/IQR over "
        "repeated runs) and are not gated by `--check-regression`.",
        "- **On-camera verification required** (not measured offline): real Cortex-A9/A7 cycle timing "
        "with caches/SDRAM/bus arbitration, shutter/AF wall-clock latency, SD/CFexpress card throughput, "
        "DMA latency, Wi-Fi/BLE radio duty cycle, power draw (mW), and thermal behavior.",
        "",
        "## Reproduce",
        "",
        "```sh",
        repro_cmd,
        "```",
        "",
    ])
    return "\n".join(lines)


def _get_clang_version(llvm_bin: Path) -> str:
    clang = llvm_bin / _exe("clang")
    proc = subprocess.run([str(clang), "--version"], text=True, capture_output=True, check=False)
    if proc.returncode == 0 and proc.stdout:
        return proc.stdout.splitlines()[0].strip()
    return "unknown"


def main(argv: Sequence[str] | None = None) -> int:
    if __name__ == "__main__":
        sys.modules.setdefault("run_benchmarks", sys.modules[__name__])

    parser = argparse.ArgumentParser(description="Z7II Extensions Baseline vs Candidate benchmark suite")
    parser.add_argument("--baseline", default=DEFAULT_BASELINE_REF, help=f"Baseline git ref (default: {DEFAULT_BASELINE_REF})")
    parser.add_argument("--suite", action="append", default=[], help="Filter benchmark modules by substring (repeatable)")
    parser.add_argument("--quick", action="store_true", help="Run deterministic quick subset (< 90s)")
    parser.add_argument("--no-unicorn", action="store_true", help="Disable Unicorn and force llvm-mca fallback")
    parser.add_argument("--llvm-bin", default=None, help="Path to LLVM bin directory (clang, ld.lld, llvm-*)")
    parser.add_argument("--json", dest="json_path", default=DEFAULT_JSON_PATH, help=f"Output JSON path (default: {DEFAULT_JSON_PATH})")
    parser.add_argument("--md", dest="md_path", default=DEFAULT_MD_PATH, help=f"Output Markdown path (default: {DEFAULT_MD_PATH})")
    parser.add_argument("--check-regression", action="store_true", help="Exit non-zero on bit-exact failure or deterministic regression")
    args = parser.parse_args(argv)

    t_start = time.perf_counter()
    llvm_bin = arm_runner.find_llvm_bin(args.llvm_bin)
    host_cc = _find_host_cc(llvm_bin)
    uc_avail = arm_runner.unicorn_available()
    use_unicorn = uc_avail and not args.no_unicorn

    bench_build_dir = REPO_ROOT / "build" / "bench"
    baseline_root, baseline_sha = materialize_baseline(REPO_ROOT, args.baseline, bench_build_dir)
    candidate_sha = _git(REPO_ROOT, "rev-parse", "HEAD")

    ctx = BenchContext(
        repo_root=REPO_ROOT,
        baseline_root=baseline_root,
        build_dir=bench_build_dir,
        llvm_bin=llvm_bin,
        use_unicorn=use_unicorn,
        quick=args.quick,
        baseline_ref=args.baseline,
        candidate_ref="HEAD",
        host_cc=host_cc,
        baseline_sha=baseline_sha,
        candidate_sha=candidate_sha,
    )

    modules = _discover_modules(args.suite)
    if not modules:
        print(f"No benchmark modules matched (suites={args.suite!r})", file=sys.stderr)
        return 2

    records: list[BenchRecord] = []
    executed_modules: list[str] = []
    for mod_path in modules:
        mod = _load_module(mod_path)
        if args.quick and not getattr(mod, "QUICK", True):
            continue
        rel = mod_path.relative_to(BENCH_ROOT).as_posix()
        executed_modules.append(rel)
        res = mod.run(ctx)
        if not isinstance(res, list):
            raise TypeError(f"{rel}: run(ctx) must return list[BenchRecord], got {type(res).__name__}")
        for r in res:
            if not isinstance(r, BenchRecord):
                raise TypeError(f"{rel}: expected BenchRecord item, got {type(r).__name__}")
            if args.quick and not r.quick:
                continue
            records.append(r)

    failures: list[dict[str, str]] = []
    for r in records:
        reason = r.check_failure_reason()
        if reason:
            failures.append({"id": r.id, "engine": r.engine, "reason": reason})

    wall_s = time.perf_counter() - t_start
    payload: dict[str, Any] = {
        "schema_version": 1,
        "timestamp_utc": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "baseline_ref": args.baseline,
        "baseline_sha": baseline_sha,
        "candidate_ref": "HEAD",
        "candidate_sha": candidate_sha,
        "llvm_bin": str(llvm_bin),
        "clang_version": _get_clang_version(llvm_bin),
        "host_cc": str(host_cc),
        "unicorn_available": uc_avail,
        "use_unicorn": use_unicorn,
        "quick": args.quick,
        "suites": args.suite,
        "executed_modules": executed_modules,
        "wall_s": round(wall_s, 4),
        "check_regression_passed": len(failures) == 0,
        "failures": failures,
        "records": [r.to_dict() for r in records],
    }

    repro_parts = ["python3", "-B", "benchmarks/run_benchmarks.py", "--baseline", args.baseline]
    for s in args.suite:
        repro_parts.extend(["--suite", s])
    if args.quick:
        repro_parts.append("--quick")
    if args.no_unicorn:
        repro_parts.append("--no-unicorn")
    if args.llvm_bin:
        repro_parts.extend(["--llvm-bin", args.llvm_bin])
    if args.check_regression:
        repro_parts.append("--check-regression")
    repro_cmd = " ".join(shlex.quote(p) for p in repro_parts)

    json_out = Path(args.json_path)
    if not json_out.is_absolute():
        json_out = REPO_ROOT / json_out
    json_out.parent.mkdir(parents=True, exist_ok=True)
    json_out.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")

    md_out = Path(args.md_path)
    if not md_out.is_absolute():
        md_out = REPO_ROOT / md_out
    md_out.parent.mkdir(parents=True, exist_ok=True)
    md_out.write_text(_render_markdown(payload, records, repro_cmd), encoding="utf-8")

    engine_label = "unicorn-armv7" if use_unicorn else "llvm-mca"
    print(
        f"Benchmarks complete: {len(records)} record(s) from {len(executed_modules)} module(s) "
        f"in {wall_s:.2f}s (engine={engine_label}, baseline={baseline_sha[:7]}, head={candidate_sha[:7]})"
    )
    print(f"  JSON: {json_out}")
    print(f"  MD:   {md_out}")
    if failures:
        print(f"  FAILURES ({len(failures)}):")
        for f in failures:
            print(f"    - {f['id']} [{f['engine']}]: {f['reason']}")

    if args.check_regression and failures:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
