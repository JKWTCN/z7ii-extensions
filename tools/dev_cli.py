# SPDX-License-Identifier: MIT
"""Zero-dependency developer and CI CLI for Z7II card modules.

Single source of truth behind the repository Makefile so Linux, WSL, macOS,
and bare Windows PowerShell (without GNU make) share identical behavior.
"""

from __future__ import annotations

import argparse
from contextlib import contextmanager, redirect_stdout
from dataclasses import dataclass
from hashlib import sha256
import io
import json
import os
from pathlib import Path
import platform
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from typing import Iterator, Sequence

REPO_ROOT = Path(__file__).resolve().parents[1]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

CARD_BINS = ("Z72APP.BIN", "Z72MAIN.BIN", "Z72SLV.BIN", "Z72SMAIN.BIN")
PROTECTED_HOST_FILES = (
    "host/slave_startup.c",
    "host/entry.S",
    "host/host.ld",
    "host/slave_entry.S",
    "host/slave_loader.c",
    "tools/build_slave.py",
    "tools/build.py",
)

SLAVE_12K_EXEMPT_FUNCTIONS = frozenset({
    ("extensions/plugins/pixel_merge/core/ps_merge.c", "mg_peer_worker"),
})
TASK_STACK_8K = 8192
TASK_STACK_12K = 12288

DEFAULT_OUT_DIR = "build"
DEFAULT_BASELINE = "releases/latest"
DEFAULT_COV_BASE_REF = "7465934"
DEFAULT_MIN_DIFF_LINE = 85.0
DEFAULT_BENCH_BASELINE = "7465934"
DEFAULT_READ_CHUNK_KIB = 256
DEFAULT_STACK_LIMIT_MAIN = 2560
DEFAULT_STACK_LIMIT_SLAVE = 6144
DEFAULT_STACK_LIMIT_SLAVE_DEFAULT = 2048

SLAVE_TOTAL_MEMORY_LIMIT = 15 << 20  # Image + BSS + 64B-aligned file staging (host/card_slave.c)


def _exe_name(name: str) -> str:
    if os.name == "nt" and not name.lower().endswith(".exe"):
        return name + ".exe"
    return name


def _candidate_llvm_dirs(explicit: str | Path | None = None) -> list[Path]:
    dirs: list[Path] = []
    for raw in (explicit, os.environ.get("LLVM_BIN"), os.environ.get("Z72_LLVM_BIN")):
        if raw:
            dirs.append(Path(raw))

    for tool in ("clang", "ld.lld", "llvm-objdump"):
        found = shutil.which(tool)
        if found:
            dirs.append(Path(found).resolve().parent)

    if os.name == "nt":
        user_profile = os.environ.get("USERPROFILE")
        if user_profile:
            dirs.append(Path(user_profile) / "scoop" / "apps" / "llvm" / "current" / "bin")
        for var in ("ProgramFiles", "ProgramFiles(x86)"):
            root = os.environ.get(var)
            if root:
                dirs.append(Path(root) / "LLVM" / "bin")
        dirs.append(Path("C:/LLVM/bin"))
    else:
        dirs.extend((
            Path("/usr/lib/llvm-20/bin"),
            Path("/usr/lib/llvm-19/bin"),
            Path("/usr/bin"),
            Path("/usr/local/bin"),
            Path("/opt/homebrew/opt/llvm/bin"),
        ))

    unique: list[Path] = []
    seen: set[str] = set()
    for d in dirs:
        key = os.path.normcase(str(d))
        if key not in seen:
            seen.add(key)
            unique.append(d)
    return unique


def find_llvm_bin(explicit: str | Path | None = None) -> Path:
    """Locate the LLVM bin directory containing clang, ld.lld, llvm-objdump, and llvm-nm."""
    required = (_exe_name("clang"), _exe_name("ld.lld"), _exe_name("llvm-objdump"), _exe_name("llvm-nm"))
    candidates = _candidate_llvm_dirs(explicit)
    for directory in candidates:
        if directory.is_dir() and all((directory / tool).is_file() for tool in required):
            return directory
    # Secondary pass: allow tools split across directory + PATH if explicit dir has clang.
    for directory in candidates:
        if directory.is_dir() and (directory / _exe_name("clang")).is_file():
            if all((directory / tool).is_file() or shutil.which(tool) for tool in required):
                return directory
    searched = ", ".join(str(d) for d in candidates)
    raise FileNotFoundError(
        "Could not locate LLVM bin directory (need clang >= 19, ld.lld, llvm-objdump, llvm-nm). "
        f"Set LLVM_BIN or Z72_LLVM_BIN. Searched: {searched}"
    )


def find_tool(name: str, llvm_bin: Path | None = None) -> Path:
    if llvm_bin is not None:
        candidate = llvm_bin / _exe_name(name)
        if candidate.is_file():
            return candidate
    found = shutil.which(name)
    if found:
        return Path(found)
    raise FileNotFoundError(f"Required tool '{name}' not found")


def build_llvm_env(llvm_bin: Path) -> dict[str, str]:
    env = dict(os.environ)
    llvm_str = str(llvm_bin)
    current = env.get("PATH", "")
    parts = [p for p in current.split(os.pathsep) if p]
    if not any(os.path.normcase(p) == os.path.normcase(llvm_str) for p in parts):
        env["PATH"] = llvm_str + (os.pathsep + current if current else "")
    env["Z72_LLVM_BIN"] = llvm_str
    env["LLVM_BIN"] = llvm_str
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    return env


@contextmanager
def with_llvm_in_path(explicit: str | Path | None = None) -> Iterator[Path]:
    llvm_bin = find_llvm_bin(explicit)
    old_path = os.environ.get("PATH")
    old_z72 = os.environ.get("Z72_LLVM_BIN")
    old_llvm = os.environ.get("LLVM_BIN")
    new_env = build_llvm_env(llvm_bin)
    os.environ["PATH"] = new_env["PATH"]
    os.environ["Z72_LLVM_BIN"] = new_env["Z72_LLVM_BIN"]
    os.environ["LLVM_BIN"] = new_env["LLVM_BIN"]
    try:
        yield llvm_bin
    finally:
        if old_path is None:
            os.environ.pop("PATH", None)
        else:
            os.environ["PATH"] = old_path
        if old_z72 is None:
            os.environ.pop("Z72_LLVM_BIN", None)
        else:
            os.environ["Z72_LLVM_BIN"] = old_z72
        if old_llvm is None:
            os.environ.pop("LLVM_BIN", None)
        else:
            os.environ["LLVM_BIN"] = old_llvm


def parse_clang_major(version_text: str) -> int | None:
    match = re.search(r"\bclang\s+version\s+(\d+)\.", version_text, re.IGNORECASE)
    return int(match.group(1)) if match else None


def resolve_repo_path(path_str: str | Path) -> Path:
    p = Path(path_str)
    return p if p.is_absolute() else (REPO_ROOT / p)


def _fmt_delta(delta: int) -> str:
    return f"{delta:+,d}"


def _rel_posix(path: str | Path) -> str:
    p = Path(path)
    try:
        return p.resolve().relative_to(REPO_ROOT.resolve()).as_posix()
    except ValueError:
        return p.name


# ---------------------------------------------------------------------------
# Subcommand: doctor
# ---------------------------------------------------------------------------

def cmd_doctor(args: argparse.Namespace) -> int:
    ok = True
    py_ver = sys.version_info
    if py_ver >= (3, 12):
        print(f"[OK]   Python {py_ver.major}.{py_ver.minor}.{py_ver.micro} ({sys.executable})")
    else:
        print(f"[FAIL] Python >= 3.12 required, found {py_ver.major}.{py_ver.minor}.{py_ver.micro}")
        ok = False

    try:
        llvm_bin = find_llvm_bin(args.llvm_bin)
        print(f"[OK]   LLVM bin: {llvm_bin}")
    except FileNotFoundError as exc:
        print(f"[FAIL] {exc}")
        return 1

    tools_ok = True
    clang_path: Path | None = None
    for name in ("clang", "ld.lld", "llvm-objdump", "llvm-nm", "llvm-objcopy"):
        try:
            tool = find_tool(name, llvm_bin)
            if name == "clang":
                clang_path = tool
            print(f"[OK]   {name}: {tool}")
        except FileNotFoundError:
            print(f"[FAIL] Missing required LLVM tool: {name}")
            tools_ok = False
            ok = False

    if clang_path is not None:
        proc = subprocess.run([str(clang_path), "--version"], capture_output=True, text=True)
        first_line = (proc.stdout or proc.stderr).splitlines()[0].strip() if (proc.stdout or proc.stderr) else ""
        major = parse_clang_major(first_line)
        if proc.returncode == 0 and major is not None and major >= 19:
            print(f"[OK]   Clang version: {first_line}")
        else:
            print(f"[FAIL] Clang >= 19 required (needed for C23 #embed), got: {first_line!r}")
            ok = False

        # Real ARM + C23 #embed probe
        with tempfile.TemporaryDirectory(prefix="z72-doctor-embed-") as tmp:
            td = Path(tmp)
            (td / "probe.bin").write_bytes(b"Z72\x00")
            probe_c = td / "probe.c"
            probe_o = td / "probe.o"
            probe_c.write_text(
                "#pragma clang diagnostic push\n"
                '#pragma clang diagnostic ignored "-Wc23-extensions"\n'
                "static const unsigned char z72_embed_probe[] = {\n"
                '#embed "probe.bin"\n'
                "};\n"
                "#pragma clang diagnostic pop\n"
                "unsigned z72_probe_len(void) { return (unsigned)z72_embed_probe[0] + (unsigned)sizeof(z72_embed_probe); }\n",
                encoding="ascii",
            )
            eproc = subprocess.run(
                [
                    str(clang_path),
                    "--target=arm-none-eabi",
                    "-mcpu=cortex-a9",
                    "-mthumb",
                    "-mfloat-abi=soft",
                    "-Os",
                    "-ffreestanding",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-c",
                    str(probe_c),
                    "-o",
                    str(probe_o),
                ],
                capture_output=True,
                text=True,
            )
            if eproc.returncode == 0 and probe_o.is_file() and probe_o.stat().st_size > 0:
                print("[OK]   ARM Thumb-2 + C23 #embed compile probe passed")
            else:
                print("[FAIL] ARM Thumb-2 + C23 #embed compile probe failed:")
                if eproc.stdout or eproc.stderr:
                    print((eproc.stdout + eproc.stderr).rstrip())
                ok = False

    if not args.skip_host_c:
        if os.name == "nt":
            for name in ("lld-link", "llvm-dlltool"):
                try:
                    tool = find_tool(name, llvm_bin)
                    print(f"[OK]   Windows host C test tool {name}: {tool}")
                except FileNotFoundError:
                    print(f"[FAIL] Missing Windows host C test tool: {name}")
                    ok = False
        elif sys.platform.startswith("linux") and platform.machine().lower() in ("x86_64", "amd64", "i386", "i686"):
            if clang_path is not None:
                with tempfile.TemporaryDirectory(prefix="z72-doctor-m32-") as tmp:
                    td = Path(tmp)
                    c_file = td / "m32.c"
                    exe = td / "m32"
                    c_file.write_text(
                        "#include <stdio.h>\n"
                        "#include <math.h>\n"
                        "int main(void) { return sizeof(void *) == 4 && fabs(-1.0) == 1.0 ? 0 : 1; }\n",
                        encoding="ascii",
                    )
                    mproc = subprocess.run(
                        [str(clang_path), "-m32", "-O2", str(c_file), "-lm", "-o", str(exe)],
                        capture_output=True,
                        text=True,
                    )
                    if mproc.returncode == 0 and exe.is_file():
                        print("[OK]   Linux 32-bit C multilib (-m32 + libc6-dev-i386) probe passed")
                    else:
                        print("[FAIL] Linux 32-bit C multilib (-m32) probe failed "
                              "(install gcc-multilib libc6-dev-i386):")
                        if mproc.stdout or mproc.stderr:
                            print((mproc.stdout + mproc.stderr).rstrip())
                        ok = False
        else:
            cc = shutil.which("clang") or shutil.which("gcc") or shutil.which("cc")
            if cc:
                print(f"[OK]   Host C compiler: {cc}")
            else:
                print("[FAIL] No native host C compiler found")
                ok = False

    if not tools_ok:
        ok = False
    print("[OK]   Doctor checks passed." if ok else "[FAIL] Doctor found missing requirements.")
    return 0 if ok else 1


# ---------------------------------------------------------------------------
# Subcommand: modules & package
# ---------------------------------------------------------------------------

def build_feature_modules(out_dir: Path, *, menu_scroll_trace: bool = False, llvm_bin: str | Path | None = None) -> Path:
    from extensions import build_modules
    from extensions.tools import inline_hooks

    modules_dir = out_dir / "modules"
    modules_dir.mkdir(parents=True, exist_ok=True)
    main_path = modules_dir / "Z72APP.BIN"
    slave_path = modules_dir / "Z72SLV.BIN"

    with with_llvm_in_path(llvm_bin):
        try:
            main_img, main_rep = build_modules.build(menu_scroll_trace=menu_scroll_trace)
        except inline_hooks.HookConflict as err:
            raise RuntimeError(f"Inline hook conflict: {err}") from err
        slave_img, slave_rep = build_modules.build_slave()

    # Clear prior outputs before writing so rebuilds are always idempotent.
    for p in (main_path, slave_path):
        if p.exists():
            p.unlink()

    main_path.write_bytes(main_img)
    slave_path.write_bytes(slave_img)
    print(
        f"[OK]   {main_path} ({len(main_img):,} B file, "
        f"{main_rep['image_bytes']:,} B image, {main_rep['bss_bytes']:,} B BSS)"
    )
    print(
        f"[OK]   {slave_path} ({len(slave_img):,} B file, "
        f"{slave_rep['image_bytes']:,} B image, {slave_rep['bss_bytes']:,} B BSS)"
    )
    return modules_dir


def verify_sha256sums(directory: Path, *, required_files: Sequence[str] = CARD_BINS) -> tuple[bool, list[str]]:
    errors: list[str] = []
    sums_path = directory / "SHA256SUMS"
    if not sums_path.is_file():
        return False, [f"Missing {sums_path}"]

    entries: dict[str, str] = {}
    for lineno, raw in enumerate(sums_path.read_text(encoding="ascii").splitlines(), start=1):
        line = raw.strip()
        if not line:
            continue
        parts = line.split(maxsplit=1)
        if len(parts) != 2 or not re.fullmatch(r"[0-9a-fA-F]{64}", parts[0]):
            errors.append(f"SHA256SUMS:{lineno}: malformed line: {raw!r}")
            continue
        digest, name = parts[0].lower(), parts[1].strip()
        if name in entries:
            errors.append(f"SHA256SUMS:{lineno}: duplicate entry for {name}")
            continue
        entries[name] = digest

    for req in required_files:
        if req not in entries:
            errors.append(f"Required file missing from SHA256SUMS: {req}")

    for name, expected in sorted(entries.items()):
        target = directory / name
        if not target.is_file():
            errors.append(f"Missing file listed in SHA256SUMS: {name}")
            continue
        data = target.read_bytes()
        if name in required_files and len(data) == 0:
            errors.append(f"Required file is empty: {name}")
            continue
        actual = sha256(data).hexdigest()
        if actual != expected:
            errors.append(f"SHA-256 mismatch for {name}: expected {expected}, got {actual}")

    return len(errors) == 0, errors


def build_card_package(
    out_dir: Path,
    *,
    baseline: Path,
    read_chunk_kib: int = DEFAULT_READ_CHUNK_KIB,
    menu_scroll_trace: bool = False,
    llvm_bin: str | Path | None = None,
) -> Path:
    modules_dir = build_feature_modules(out_dir, menu_scroll_trace=menu_scroll_trace, llvm_bin=llvm_bin)
    release_dir = out_dir / "card-release"
    if release_dir.exists():
        shutil.rmtree(release_dir)
    release_dir.parent.mkdir(parents=True, exist_ok=True)

    resolved_llvm = find_llvm_bin(llvm_bin)
    env = build_llvm_env(resolved_llvm)
    cmd = [
        sys.executable,
        "-B",
        str(REPO_ROOT / "tools" / "build_ad_card_host.py"),
        "--baseline",
        str(baseline),
        "--modules-dir",
        str(modules_dir),
        "--output-dir",
        str(release_dir),
        "--read-chunk-kib",
        str(read_chunk_kib),
    ]
    sys.stdout.flush()
    proc = subprocess.run(cmd, cwd=str(REPO_ROOT), env=env)
    if proc.returncode != 0:
        raise RuntimeError(f"build_ad_card_host.py failed with exit code {proc.returncode}")

    ok, errors = verify_sha256sums(release_dir)
    if not ok:
        raise RuntimeError("SHA256SUMS verification failed:\n  " + "\n  ".join(errors))
    print(f"[OK]   Verified SHA256SUMS and 4 card BINs in {release_dir}")
    return release_dir


def cmd_modules(args: argparse.Namespace) -> int:
    out_dir = resolve_repo_path(args.out_dir)
    try:
        build_feature_modules(out_dir, menu_scroll_trace=args.menu_scroll_trace, llvm_bin=args.llvm_bin)
    except Exception as exc:
        print(f"[FAIL] {exc}", file=sys.stderr)
        return 1
    return 0


def cmd_package(args: argparse.Namespace) -> int:
    out_dir = resolve_repo_path(args.out_dir)
    baseline = resolve_repo_path(args.baseline)
    try:
        build_card_package(
            out_dir,
            baseline=baseline,
            read_chunk_kib=args.read_chunk_kib,
            menu_scroll_trace=args.menu_scroll_trace,
            llvm_bin=args.llvm_bin,
        )
    except Exception as exc:
        print(f"[FAIL] {exc}", file=sys.stderr)
        return 1
    return 0


# ---------------------------------------------------------------------------
# Subcommand: test
# ---------------------------------------------------------------------------

def cmd_test(args: argparse.Namespace) -> int:
    try:
        llvm_bin = find_llvm_bin(args.llvm_bin)
    except FileNotFoundError as exc:
        print(f"[FAIL] {exc}", file=sys.stderr)
        return 1

    env = build_llvm_env(llvm_bin)
    cmd = [sys.executable, "-B", str(REPO_ROOT / "tests" / "run_tests.py")]
    for flt in args.filter or ():
        if flt.strip():
            cmd.extend(["--filter", flt.strip()])
    extra = list(args.extra or ())
    if extra and extra[0] == "--":
        extra = extra[1:]
    cmd.extend(extra)
    sys.stdout.flush()
    proc = subprocess.run(cmd, cwd=str(REPO_ROOT), env=env)
    return proc.returncode


# ---------------------------------------------------------------------------
# Subcommand: coverage, bench, bench-quick
# ---------------------------------------------------------------------------

def cmd_coverage(args: argparse.Namespace) -> int:
    try:
        llvm_bin = find_llvm_bin(args.llvm_bin)
    except FileNotFoundError as exc:
        print(f"[FAIL] {exc}", file=sys.stderr)
        return 1

    env = build_llvm_env(llvm_bin)
    out_dir = resolve_repo_path(args.out_dir)
    cov_dir = resolve_repo_path(args.coverage_dir) if args.coverage_dir else (out_dir / "coverage")

    test_cmd = [
        sys.executable,
        "-B",
        str(REPO_ROOT / "tests" / "run_tests.py"),
        "--coverage",
        "--coverage-dir",
        str(cov_dir),
    ]
    for flt in args.filter or ():
        if flt.strip():
            test_cmd.extend(["--filter", flt.strip()])
    extra = list(args.extra or ())
    if extra and extra[0] == "--":
        extra = extra[1:]
    test_cmd.extend(extra)

    sys.stdout.flush()
    test_proc = subprocess.run(test_cmd, cwd=str(REPO_ROOT), env=env)
    if test_proc.returncode != 0:
        return test_proc.returncode

    report_cmd = [
        sys.executable,
        "-B",
        str(REPO_ROOT / "tools" / "coverage_report.py"),
        "--coverage-dir",
        str(cov_dir),
        "--base-ref",
        str(args.base_ref),
        "--llvm-bin",
        str(llvm_bin),
        "--min-diff-line",
        str(args.min_diff_line),
    ]
    sys.stdout.flush()
    report_proc = subprocess.run(report_cmd, cwd=str(REPO_ROOT), env=env)
    return report_proc.returncode


def _run_benchmarks(args: argparse.Namespace, *, quick: bool) -> int:
    try:
        llvm_bin = find_llvm_bin(args.llvm_bin)
    except FileNotFoundError as exc:
        print(f"[FAIL] {exc}", file=sys.stderr)
        return 1

    env = build_llvm_env(llvm_bin)
    out_dir = resolve_repo_path(args.out_dir)
    bench_dir = out_dir / "bench"
    default_json = bench_dir / ("quick.json" if quick else "results.json")
    default_md = bench_dir / ("quick.md" if quick else "report.md")
    json_path = resolve_repo_path(args.json) if args.json else default_json
    md_path = resolve_repo_path(args.md) if args.md else default_md

    cmd = [
        sys.executable,
        "-B",
        str(REPO_ROOT / "benchmarks" / "run_benchmarks.py"),
        "--baseline",
        str(args.baseline),
    ]
    if quick:
        cmd.extend(["--quick", "--check-regression"])
    elif args.check_regression:
        cmd.append("--check-regression")
    for suite in args.suite or ():
        if suite.strip():
            cmd.extend(["--suite", suite.strip()])
    if args.no_unicorn:
        cmd.append("--no-unicorn")
    cmd.extend([
        "--llvm-bin",
        str(llvm_bin),
        "--json",
        str(json_path),
        "--md",
        str(md_path),
    ])
    extra = list(args.extra or ())
    if extra and extra[0] == "--":
        extra = extra[1:]
    cmd.extend(extra)

    sys.stdout.flush()
    proc = subprocess.run(cmd, cwd=str(REPO_ROOT), env=env)
    return proc.returncode


def cmd_bench(args: argparse.Namespace) -> int:
    return _run_benchmarks(args, quick=False)


def cmd_bench_quick(args: argparse.Namespace) -> int:
    return _run_benchmarks(args, quick=True)


# ---------------------------------------------------------------------------
# Subcommand: budget
# ---------------------------------------------------------------------------

@dataclass(frozen=True)
class ModuleHeader:
    name: str
    magic: bytes
    version: int
    target: int
    file_bytes: int
    image_bytes: int
    bss_bytes: int
    entry_offset: int
    reloc_count: int

    @property
    def ram_bytes(self) -> int:
        return self.image_bytes + self.bss_bytes


def parse_module_header(path: Path, *, expected_magic: bytes | None = None) -> ModuleHeader:
    from extensions.tools import module as mod_packer

    data = path.read_bytes()
    if len(data) < mod_packer.HEADER:
        raise ValueError(f"{path.name}: truncated image ({len(data)} B < {mod_packer.HEADER} B)")
    magic, version, target, fsize, image_size, bss_size, entry, nreloc, crc = struct.unpack_from(
        "<4s8I", data, 0
    )
    if expected_magic is not None and magic != expected_magic:
        raise ValueError(f"{path.name}: expected magic {expected_magic!r}, got {magic!r}")
    if magic not in (b"Z72M", b"Z72S"):
        raise ValueError(f"{path.name}: unknown magic {magic!r}")
    if version != 1 or target != mod_packer.TARGET:
        raise ValueError(f"{path.name}: unexpected version={version} target={target:#x}")
    if fsize != len(data):
        raise ValueError(f"{path.name}: header file_size={fsize} != actual={len(data)}")
    expected_sealed = mod_packer.seal(data)
    actual_crc = struct.unpack_from("<I", expected_sealed, 32)[0]
    if actual_crc != crc:
        raise ValueError(f"{path.name}: CRC-32 mismatch (header {crc:#010x} != computed {actual_crc:#010x})")
    return ModuleHeader(
        name=path.name,
        magic=magic,
        version=version,
        target=target,
        file_bytes=fsize,
        image_bytes=image_size,
        bss_bytes=bss_size,
        entry_offset=entry,
        reloc_count=nreloc,
    )


def evaluate_budget(
    current: dict[str, ModuleHeader],
    baseline: dict[str, ModuleHeader] | None = None,
) -> tuple[bool, list[str], list[dict[str, object]]]:
    from extensions import build_modules
    from extensions.tools import module as mod_packer

    max_file = mod_packer.MAX_FILE
    max_loader_mem = mod_packer.MAX_MEMORY
    max_main_mem = build_modules.MAIN_CARD_MEMORY
    max_slave_total = SLAVE_TOTAL_MEMORY_LIMIT

    violations: list[str] = []
    rows: list[dict[str, object]] = []

    for name in CARD_BINS:
        if name not in current:
            violations.append(f"Missing required image: {name}")
            continue
        cur = current[name]
        base = baseline.get(name) if baseline else None
        if cur.file_bytes > max_file:
            violations.append(
                f"{name}: file size {cur.file_bytes:,} B exceeds {max_file >> 20} MiB ({max_file:,} B) limit"
            )

        limit_label = ""
        if name in ("Z72APP.BIN", "Z72SLV.BIN"):
            if cur.ram_bytes > max_loader_mem:
                violations.append(
                    f"{name}: RAM {cur.ram_bytes:,} B exceeds {max_loader_mem >> 20} MiB loader limit"
                )
            limit_label = f"file <= {max_file >> 20} MiB, RAM <= {max_loader_mem >> 20} MiB"
        elif name == "Z72MAIN.BIN":
            if cur.ram_bytes > max_main_mem:
                violations.append(
                    f"{name}: RAM {cur.ram_bytes:,} B exceeds {max_main_mem >> 20} MiB ({max_main_mem:,} B) limit"
                )
            free_pct = 100.0 * (max_main_mem - cur.ram_bytes) / max_main_mem
            limit_label = f"RAM {cur.ram_bytes / (1 << 20):.2f} / {max_main_mem >> 20}.00 MiB ({free_pct:.1f}% free)"
        elif name == "Z72SMAIN.BIN":
            staging = (cur.file_bytes + 63) & ~63
            total = cur.ram_bytes + staging
            if total > max_slave_total:
                violations.append(
                    f"{name}: RAM+staging {total:,} B (RAM {cur.ram_bytes:,} + staging {staging:,}) "
                    f"exceeds {max_slave_total >> 20} MiB ({max_slave_total:,} B) limit"
                )
            free_pct = 100.0 * (max_slave_total - total) / max_slave_total
            limit_label = (
                f"RAM+stg {total / (1 << 20):.2f} / {max_slave_total >> 20}.00 MiB ({free_pct:.1f}% free)"
            )

        rows.append({
            "name": name,
            "file_bytes": cur.file_bytes,
            "file_delta": (cur.file_bytes - base.file_bytes) if base else None,
            "image_bytes": cur.image_bytes,
            "bss_bytes": cur.bss_bytes,
            "ram_bytes": cur.ram_bytes,
            "ram_delta": (cur.ram_bytes - base.ram_bytes) if base else None,
            "relocs": cur.reloc_count,
            "limit": limit_label,
        })

    return len(violations) == 0, violations, rows


def _latest_source_mtime() -> float:
    latest = 0.0
    roots = (
        REPO_ROOT / "extensions",
        REPO_ROOT / "host",
        REPO_ROOT / "tools" / "build_ad_card_host.py",
        REPO_ROOT / "tools" / "usb_gdb" / "stage.c",
    )
    exts = {".c", ".h", ".s", ".py", ".ld", ".html", ".udta", ".gz"}
    for root in roots:
        if root.is_file():
            latest = max(latest, root.stat().st_mtime)
        elif root.is_dir():
            for p in root.rglob("*"):
                if p.is_file() and p.suffix.lower() in exts:
                    latest = max(latest, p.stat().st_mtime)
    return latest


def _release_is_fresh(release_dir: Path) -> bool:
    bins = [release_dir / name for name in CARD_BINS]
    if not all(p.is_file() and p.stat().st_size > 0 for p in bins):
        return False
    oldest_bin = min(p.stat().st_mtime for p in bins)
    return oldest_bin >= _latest_source_mtime()


def cmd_budget(args: argparse.Namespace) -> int:
    out_dir = resolve_repo_path(args.out_dir)
    baseline_dir = resolve_repo_path(args.baseline)
    release_dir = resolve_repo_path(args.release_dir) if args.release_dir else (out_dir / "card-release")

    if not args.no_build and (args.rebuild or not _release_is_fresh(release_dir)):
        try:
            release_dir = build_card_package(
                out_dir,
                baseline=baseline_dir,
                read_chunk_kib=args.read_chunk_kib,
                llvm_bin=args.llvm_bin,
            )
        except Exception as exc:
            print(f"[FAIL] {exc}", file=sys.stderr)
            return 1

    expected_magics = {
        "Z72APP.BIN": b"Z72M",
        "Z72MAIN.BIN": b"Z72M",
        "Z72SLV.BIN": b"Z72S",
        "Z72SMAIN.BIN": b"Z72S",
    }
    current: dict[str, ModuleHeader] = {}
    for name, magic in expected_magics.items():
        path = release_dir / name
        if not path.is_file():
            print(f"[FAIL] Missing packaged image: {path}", file=sys.stderr)
            return 1
        try:
            current[name] = parse_module_header(path, expected_magic=magic)
        except ValueError as exc:
            print(f"[FAIL] {exc}", file=sys.stderr)
            return 1

    baseline: dict[str, ModuleHeader] | None = None
    if baseline_dir.is_dir():
        baseline = {}
        for name, magic in expected_magics.items():
            bp = baseline_dir / name
            if bp.is_file():
                try:
                    baseline[name] = parse_module_header(bp, expected_magic=magic)
                except ValueError:
                    pass

    ok, violations, rows = evaluate_budget(current, baseline)
    if args.json:
        print(json.dumps({"ok": ok, "violations": violations, "images": rows}, indent=2))
        return 0 if ok else 1

    print(f"Size & RAM budget ({_rel_posix(release_dir)} vs {_rel_posix(baseline_dir)}):")
    header = (
        f"{'Image':<13s} {'File (B)':>10s} {'Delta':>10s} "
        f"{'Image (B)':>10s} {'BSS (B)':>10s} {'RAM (B)':>11s} {'RAM Delta':>11s}  Limit / Headroom"
    )
    print(header)
    print("-" * len(header))
    for row in rows:
        fdelta = _fmt_delta(int(row["file_delta"])) if row["file_delta"] is not None else "n/a"
        rdelta = _fmt_delta(int(row["ram_delta"])) if row["ram_delta"] is not None else "n/a"
        print(
            f"{str(row['name']):<13s} {int(row['file_bytes']):>10,d} {fdelta:>10s} "
            f"{int(row['image_bytes']):>10,d} {int(row['bss_bytes']):>10,d} "
            f"{int(row['ram_bytes']):>11,d} {rdelta:>11s}  {row['limit']}"
        )
    if ok:
        print("[OK]   All 4 images within hard file and RAM limits.")
        return 0
    for msg in violations:
        print(f"[FAIL] {msg}", file=sys.stderr)
    return 1


# ---------------------------------------------------------------------------
# Subcommand: stack
# ---------------------------------------------------------------------------

@dataclass(frozen=True)
class StackRow:
    target: str
    function: str
    bytes: int
    qualifier: str
    source: str


def flatten_stack_usage(target: str, su_by_unit: dict[str, dict[str, tuple[int, str]]]) -> list[StackRow]:
    rows: list[StackRow] = []
    for unit, funcs in su_by_unit.items():
        rel = _rel_posix(unit)
        for fn, (nbytes, qual) in funcs.items():
            rows.append(StackRow(target=target, function=fn, bytes=int(nbytes), qualifier=qual, source=rel))
    rows.sort(key=lambda r: (-r.bytes, r.source, r.function))
    return rows


def audit_stack_usage(
    main_usage: dict[str, dict[str, tuple[int, str]]],
    slave_usage: dict[str, dict[str, tuple[int, str]]],
    *,
    limit_main: int = DEFAULT_STACK_LIMIT_MAIN,
    limit_slave: int = DEFAULT_STACK_LIMIT_SLAVE,
    limit_slave_default: int = DEFAULT_STACK_LIMIT_SLAVE_DEFAULT,
) -> tuple[bool, list[str], list[StackRow], list[StackRow]]:
    main_rows = flatten_stack_usage("MAIN", main_usage)
    slave_rows = flatten_stack_usage("SLAVE", slave_usage)
    violations: list[str] = []

    main_cap = min(limit_main, TASK_STACK_8K)
    for row in main_rows:
        if "dynamic" in row.qualifier.lower():
            violations.append(
                f"[MAIN] dynamic stack frame forbidden: {row.source}:{row.function} ({row.bytes} B {row.qualifier})"
            )
        if row.bytes > main_cap:
            violations.append(
                f"[MAIN] {row.source}:{row.function} uses {row.bytes} B > {main_cap} B "
                f"(limit_main={limit_main}, 8 KiB task ceiling={TASK_STACK_8K})"
            )

    slave_exempt_cap = min(limit_slave, TASK_STACK_12K)
    slave_ordinary_cap = min(limit_slave, limit_slave_default, TASK_STACK_8K)
    for row in slave_rows:
        if "dynamic" in row.qualifier.lower():
            violations.append(
                f"[SLAVE] dynamic stack frame forbidden: {row.source}:{row.function} ({row.bytes} B {row.qualifier})"
            )
        is_12k_exempt = any(
            (row.source == src or row.source.endswith("/" + src)) and row.function == fn
            for src, fn in SLAVE_12K_EXEMPT_FUNCTIONS
        )
        if is_12k_exempt:
            if row.bytes > slave_exempt_cap:
                violations.append(
                    f"[SLAVE] {row.source}:{row.function} uses {row.bytes} B > {slave_exempt_cap} B "
                    f"(limit_slave={limit_slave}, 12 KiB merge task ceiling={TASK_STACK_12K})"
                )
        else:
            if row.bytes > slave_ordinary_cap:
                violations.append(
                    f"[SLAVE] {row.source}:{row.function} uses {row.bytes} B > {slave_ordinary_cap} B "
                    f"(ordinary 8 KiB slave task budget; limit_slave={limit_slave}, default={limit_slave_default})"
                )

    return len(violations) == 0, violations, main_rows, slave_rows


def cmd_stack(args: argparse.Namespace) -> int:
    from extensions import build_modules

    try:
        with with_llvm_in_path(args.llvm_bin):
            _, main_rep = build_modules.build(stack_usage=True)
            _, slave_rep = build_modules.build_slave(stack_usage=True)
    except Exception as exc:
        print(f"[FAIL] Stack audit build failed: {exc}", file=sys.stderr)
        return 1

    ok, violations, main_rows, slave_rows = audit_stack_usage(
        main_rep["stack_usage"],
        slave_rep["stack_usage"],
        limit_main=args.limit_main,
        limit_slave=args.limit_slave,
        limit_slave_default=args.limit_slave_default,
    )

    if args.json:
        payload = {
            "ok": ok,
            "violations": violations,
            "limits": {
                "main": args.limit_main,
                "slave": args.limit_slave,
                "slave_default": args.limit_slave_default,
                "task_8k": TASK_STACK_8K,
                "task_12k": TASK_STACK_12K,
            },
            "main_count": len(main_rows),
            "slave_count": len(slave_rows),
            "main_top": [r.__dict__ for r in main_rows[: args.top]],
            "slave_top": [r.__dict__ for r in slave_rows[: args.top]],
        }
        print(json.dumps(payload, indent=2))
        return 0 if ok else 1

    for label, rows, limit_desc in (
        ("MAIN", main_rows, f"max <= {min(args.limit_main, TASK_STACK_8K)} B (8 KiB task ceiling)"),
        (
            "SLAVE",
            slave_rows,
            f"max <= {min(args.limit_slave, TASK_STACK_12K)} B (12 KiB merge) / "
            f"ordinary <= {min(args.limit_slave, args.limit_slave_default, TASK_STACK_8K)} B (8 KiB task)",
        ),
    ):
        dyn_count = sum(1 for r in rows if "dynamic" in r.qualifier.lower())
        peak = rows[0].bytes if rows else 0
        print(f"=== {label} stack usage: {len(rows)} functions | peak {peak} B | dynamic {dyn_count} | {limit_desc} ===")
        for idx, row in enumerate(rows[: args.top], start=1):
            print(f"  {idx:2d}. {row.bytes:5d} B  {row.qualifier:<10s}  {row.function:<32s}  {row.source}")

    if ok:
        print("[OK]   Full ARM -fstack-usage audit passed (0 dynamic frames, all limits met).")
        return 0
    for msg in violations:
        print(f"[FAIL] {msg}", file=sys.stderr)
    return 1


# ---------------------------------------------------------------------------
# Subcommand: guard-host
# ---------------------------------------------------------------------------

def _git_bin() -> str | None:
    return shutil.which("git")


def _git_ref_exists(ref: str) -> bool:
    git = _git_bin()
    if not git:
        return False
    proc = subprocess.run(
        [git, "rev-parse", "--verify", "--quiet", f"{ref}^{{commit}}"],
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
    )
    return proc.returncode == 0


def _resolve_guard_base_ref(explicit: str | None) -> str | None:
    if explicit:
        return explicit if _git_ref_exists(explicit) else None
    for candidate in ("7465934", "origin/main", "main"):
        if _git_ref_exists(candidate):
            return candidate
    return None


def _compile_flashed_host(
    clang: Path,
    lld: Path,
    objcopy: Path,
    nm: Path,
    host_c: Path,
    work_dir: Path,
    *,
    dual_host: bool,
    tag: str,
) -> tuple[bytes, dict[str, int]]:
    entry_o = work_dir / f"entry_{tag}.o"
    host_o = work_dir / f"host_{tag}.o"
    elf = work_dir / f"host_{tag}.elf"
    binary = work_dir / f"host_{tag}.bin"

    subprocess.run(
        [
            str(clang),
            "--target=arm-none-eabi",
            "-mcpu=cortex-a9",
            "-mthumb",
            "-c",
            str(REPO_ROOT / "host" / "entry.S"),
            "-o",
            str(entry_o),
        ],
        check=True,
    )
    cmd = [
        str(clang),
        "--target=arm-none-eabi",
        "-mcpu=cortex-a9",
        "-mthumb",
        "-mfloat-abi=soft",
        "-Os",
        "-ffreestanding",
        "-fno-builtin",
        "-fno-unwind-tables",
        "-fno-asynchronous-unwind-tables",
        "-fno-stack-protector",
        "-Wall",
        "-Wextra",
        "-Werror",
        *(["-DZ72_DUAL_HOST"] if dual_host else []),
        "-I",
        str(REPO_ROOT / "host"),
        "-I",
        str(REPO_ROOT / "extensions" / "sdk" / "abi"),
        "-c",
        str(host_c),
        "-o",
        str(host_o),
    ]
    subprocess.run(cmd, check=True)
    subprocess.run(
        [
            str(lld),
            "-T",
            str(REPO_ROOT / "host" / "host.ld"),
            "--no-undefined",
            str(entry_o),
            str(host_o),
            "-o",
            str(elf),
        ],
        check=True,
    )
    subprocess.run(
        [str(objcopy), "-O", "binary", "--only-section=.extension", str(elf), str(binary)],
        check=True,
    )
    nm_out = subprocess.check_output([str(nm), str(elf)], text=True)
    symbols = {
        name: int(value, 16)
        for value, name in re.findall(r"^([0-9a-fA-F]+) [tT] (\w+)$", nm_out, re.M)
    }
    return binary.read_bytes(), symbols


def cmd_guard_host(args: argparse.Namespace) -> int:
    ok = True
    git = _git_bin()
    base_ref = _resolve_guard_base_ref(args.base_ref)
    if args.base_ref and base_ref is None:
        reason = "git executable not found" if not git else f"base ref '{args.base_ref}' not found"
        print(f"[FAIL] Requested base ref check failed ({reason}).", file=sys.stderr)
        return 1

    if git and base_ref is not None:
        diff_proc = subprocess.run(
            [git, "diff", "--name-only", base_ref, "--", *PROTECTED_HOST_FILES],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
            check=True,
        )
        changed = [line.strip() for line in diff_proc.stdout.splitlines() if line.strip()]
        if changed:
            print(f"[FAIL] Protected flashed 1.70-r5.1 host files modified vs {base_ref}:", file=sys.stderr)
            for item in changed:
                print(f"  - {item}", file=sys.stderr)
            ok = False
        else:
            print(f"[OK]   Protected flashed 1.70-r5.1 host files have zero diff vs {base_ref} "
                  f"({len(PROTECTED_HOST_FILES)} files)")
    elif not git:
        print("[WARN] git executable not found; skipping baseline diff check")
    else:
        print("[WARN] Base ref (7465934 / origin/main) not present in shallow clone; skipping git diff check")

    try:
        llvm_bin = find_llvm_bin(args.llvm_bin)
        clang = find_tool("clang", llvm_bin)
        lld = find_tool("ld.lld", llvm_bin)
        objcopy = find_tool("llvm-objcopy", llvm_bin)
        nm = find_tool("llvm-nm", llvm_bin)
    except FileNotFoundError as exc:
        print(f"[FAIL] {exc}", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory(prefix="z72-guard-host-") as tmp:
        work = Path(tmp)
        base_host_c: Path | None = None
        if git and base_ref is not None:
            show = subprocess.run(
                [git, "show", f"{base_ref}:host/host.c"],
                cwd=str(REPO_ROOT),
                capture_output=True,
            )
            if show.returncode == 0 and show.stdout:
                base_host_c = work / "base_host.c"
                base_host_c.write_bytes(show.stdout)

        for dual in (False, True):
            mode = "dual" if dual else "single"
            try:
                cur_bin, syms = _compile_flashed_host(
                    clang, lld, objcopy, nm, REPO_ROOT / "host" / "host.c", work,
                    dual_host=dual, tag=f"cur_{mode}",
                )
            except subprocess.CalledProcessError as exc:
                print(f"[FAIL] Flashed host/host.c ({mode}, no Z72_CARD_LOADER) failed to build: {exc}",
                      file=sys.stderr)
                ok = False
                continue

            if not 0 < len(cur_bin) < 8192:
                print(f"[FAIL] Flashed host ({mode}) unexpected size {len(cur_bin)} B", file=sys.stderr)
                ok = False
            if "extension_init_hook" not in syms or "extension_boot" not in syms:
                print(f"[FAIL] Flashed host ({mode}) missing expected symbols (got {sorted(syms)})", file=sys.stderr)
                ok = False
            if "zero_memory" in syms:
                print(f"[FAIL] Card-loader-only zero_memory leaked into flashed host ({mode})", file=sys.stderr)
                ok = False

            cur_sha = sha256(cur_bin).hexdigest()
            if base_host_c is not None:
                base_bin, _ = _compile_flashed_host(
                    clang, lld, objcopy, nm, base_host_c, work, dual_host=dual, tag=f"base_{mode}"
                )
                base_sha = sha256(base_bin).hexdigest()
                if cur_bin != base_bin:
                    print(
                        f"[FAIL] Flashed host/host.c ({mode}) binary differs from {base_ref}:host/host.c "
                        f"({cur_sha[:12]} vs {base_sha[:12]})",
                        file=sys.stderr,
                    )
                    ok = False
                else:
                    print(
                        f"[OK]   Flashed host/host.c ({mode}, no Z72_CARD_LOADER): "
                        f"{len(cur_bin)} B, bit-identical to {base_ref} ({cur_sha[:12]})"
                    )
            else:
                print(
                    f"[OK]   Flashed host/host.c ({mode}, no Z72_CARD_LOADER): "
                    f"{len(cur_bin)} B, sha256={cur_sha[:12]}"
                )

    return 0 if ok else 1


# ---------------------------------------------------------------------------
# Subcommand: compdb
# ---------------------------------------------------------------------------

def generate_compdb(
    *,
    output_path: Path,
    out_dir: Path,
    read_chunk_kib: int = DEFAULT_READ_CHUNK_KIB,
    llvm_bin: str | Path | None = None,
) -> list[dict[str, object]]:
    from extensions import build_modules
    from extensions.tools import module as mod_packer, wifi_aux
    from tools import build_ad_card_host

    clang_bin = "clang"
    try:
        resolved_llvm = find_llvm_bin(llvm_bin)
        clang_bin = find_tool("clang", resolved_llvm).as_posix()
    except FileNotFoundError:
        found = shutil.which("clang")
        if found:
            clang_bin = Path(found).resolve().as_posix()

    inc_dir = (out_dir / "compdb-inc").resolve()
    if inc_dir.exists():
        shutil.rmtree(inc_dir)
    inc_dir.mkdir(parents=True, exist_ok=True)
    bearssl_dir = build_modules.extract_mta_bearssl(inc_dir)

    repo_resolved = REPO_ROOT.resolve()
    entries: list[dict[str, object]] = []
    seen_keys: set[tuple[str, str]] = set()

    def _remap_inc(path_obj: Path, temp_root: Path | None) -> Path:
        p = Path(path_obj).resolve()
        if temp_root is not None:
            try:
                rel = p.relative_to(temp_root.resolve())
                if rel.parts and rel.parts[0] == "bearssl-0.6":
                    return bearssl_dir.joinpath(*rel.parts[1:])
                return inc_dir.joinpath(*rel.parts)
            except ValueError:
                pass
        return p

    def _record_invocation(
        target_tag: str,
        sources: Sequence[Path],
        *,
        slave: bool = False,
        sdk_dir: Path = mod_packer.ROOT / "sdk",
        include_dirs: Sequence[Path] = (),
        defines: Sequence[str] = (),
        target_cpu: str | None = None,
        keep: Sequence[str] = (),
        source_flags: Sequence[tuple[Path, Sequence[str]]] = (),
        temp_root: Path | None = None,
    ) -> None:
        if slave:
            include_dirs = (*include_dirs, mod_packer.ROOT / "sdk" / "abi")
        cpu = target_cpu or ("cortex-a7" if slave else "cortex-a9")
        relocation = ("-fno-pic", "-ffunction-sections", "-fdata-sections") if keep else ("-fPIC",)
        remapped_inc = [_remap_inc(p, temp_root) for p in include_dirs]
        base_args = [
            clang_bin,
            "--target=arm-none-eabi",
            f"-mcpu={cpu}",
            "-mthumb",
            "-mfloat-abi=soft",
            "-Os",
            *relocation,
            "-fvisibility=hidden",
            "-ffreestanding",
            "-fno-builtin",
            "-fno-unwind-tables",
            "-fno-asynchronous-unwind-tables",
            "-fno-stack-protector",
            "-Wall",
            "-Wextra",
            "-Werror",
            *[f"-I{p.as_posix()}" for p in remapped_inc],
            *[f"-D{d}" for d in defines],
            "-I",
            Path(sdk_dir).resolve().as_posix(),
        ]
        flags_by_source: dict[Path, tuple[str, ...]] = {}
        for unit_path, unit_flags in source_flags:
            key = Path(unit_path).resolve()
            flags_by_source[key] = (*flags_by_source.get(key, ()), *unit_flags)

        for raw_src in sources:
            src = Path(raw_src).resolve()
            if src.suffix.lower() != ".c":
                continue
            try:
                rel = src.relative_to(repo_resolved)
            except ValueError:
                # Skip temporary generated files (registry.c, slave_models.c) and extracted BearSSL C files.
                continue
            if not src.is_file():
                continue
            dedup = (target_tag, rel.as_posix())
            if dedup in seen_keys:
                continue
            seen_keys.add(dedup)
            obj_out = (out_dir / "compdb-obj" / target_tag / rel.with_suffix(".o")).resolve()
            args_list = [
                *base_args,
                *flags_by_source.get(src, ()),
                "-c",
                src.as_posix(),
                "-o",
                obj_out.as_posix(),
            ]
            entries.append({
                "directory": repo_resolved.as_posix(),
                "file": src.as_posix(),
                "output": obj_out.as_posix(),
                "arguments": args_list,
            })

    orig_module_build = mod_packer.build
    orig_wifi_aux_build = wifi_aux.build
    orig_card_host_build = build_ad_card_host.build
    current_tag = {"tag": "main"}

    def _find_temp_root(include_dirs: Sequence[Path]) -> Path | None:
        for p in include_dirs:
            rp = Path(p).resolve()
            try:
                rp.relative_to(repo_resolved)
            except ValueError:
                # First non-repo include directory is the temporary registry/bearssl directory.
                if rp.name in ("inc", "src") and rp.parent.name == "bearssl-0.6":
                    return rp.parent.parent
                return rp
        return None

    def _fake_wifi_aux_build(source, *extra_sources, sdk_dir=mod_packer.ROOT / "sdk",
                             include_dirs=(), defines=(), keep=()):
        temp_root = _find_temp_root(include_dirs)
        _record_invocation(
            "aux",
            (source, *extra_sources),
            slave=False,
            sdk_dir=sdk_dir,
            include_dirs=include_dirs,
            defines=defines,
            target_cpu="arm926ej-s",
            keep=keep,
            temp_root=temp_root,
        )
        symbols = {
            name: (1 if name.startswith("wifi_aux_") and name not in ("wifi_aux_control", "wifi_aux_services_enabled")
                   else 0)
            for name in keep
        }
        return bytes(16), {"bss_bytes": 0, "relocations": [], "symbols": symbols}

    def _fake_module_build(source, *additional_sources, slave=False, sdk_dir=mod_packer.ROOT / "sdk",
                           include_dirs=(), defines=(), target_cpu=None, check_sources=None, keep=(),
                           source_flags=(), max_memory=mod_packer.MAX_MEMORY, elf_output=None,
                           stack_usage=False):
        del check_sources, max_memory, elf_output, stack_usage
        temp_root = _find_temp_root(include_dirs)
        if temp_root is not None and temp_root.is_dir():
            for hdr in temp_root.glob("*.h"):
                shutil.copy2(hdr, inc_dir / hdr.name)
        _record_invocation(
            current_tag["tag"],
            (source, *additional_sources),
            slave=slave,
            sdk_dir=sdk_dir,
            include_dirs=include_dirs,
            defines=defines,
            target_cpu=target_cpu,
            keep=keep,
            source_flags=source_flags,
            temp_root=temp_root,
        )
        fake_header = struct.pack("<4s15I", b"Z72S" if slave else b"Z72M", 1, mod_packer.TARGET, 128, 64, 0, 0, 0, 0,
                                  *([0] * 7))
        return fake_header + bytes(64), {"file_bytes": 128, "image_bytes": 64, "bss_bytes": 0}

    try:
        wifi_aux.build = _fake_wifi_aux_build
        mod_packer.build = _fake_module_build
        build_ad_card_host.build = _fake_module_build

        current_tag["tag"] = "main"
        build_modules.build()

        current_tag["tag"] = "slave"
        build_modules.build_slave()

        current_tag["tag"] = "card-host"
        build_ad_card_host.build_card_host(read_chunk_kib=read_chunk_kib)

        current_tag["tag"] = "card-slave"
        dummy_slave = struct.pack("<4s15I", b"Z72S", 1, mod_packer.TARGET, 128, 64, 0, 0, 0, 0, *([0] * 7)) + bytes(64)
        with redirect_stdout(io.StringIO()):
            build_ad_card_host.stage_companion({"Z72SLV.BIN": dummy_slave})
    finally:
        wifi_aux.build = orig_wifi_aux_build
        mod_packer.build = orig_module_build
        build_ad_card_host.build = orig_card_host_build

    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(json.dumps(entries, indent=2) + "\n", encoding="utf-8", newline="\n")
    return entries


def cmd_compdb(args: argparse.Namespace) -> int:
    out_dir = resolve_repo_path(args.out_dir)
    output_path = resolve_repo_path(args.output)
    try:
        entries = generate_compdb(
            output_path=output_path,
            out_dir=out_dir,
            read_chunk_kib=args.read_chunk_kib,
            llvm_bin=args.llvm_bin,
        )
    except Exception as exc:
        print(f"[FAIL] compdb generation failed: {exc}", file=sys.stderr)
        return 1

    counts: dict[str, int] = {}
    for item in entries:
        out_str = str(item["output"])
        tag = Path(out_str).relative_to((out_dir / "compdb-obj").resolve()).parts[0]
        counts[tag] = counts.get(tag, 0) + 1
    summary = ", ".join(f"{k}={v}" for k, v in sorted(counts.items()))
    print(f"[OK]   Wrote {output_path} ({len(entries)} entries: {summary})")
    return 0


# ---------------------------------------------------------------------------
# Subcommand: deploy-sd
# ---------------------------------------------------------------------------

def _is_camera_card_root(target_dir: Path) -> bool:
    markers = {"dcim", "nikon", "nikon001.dsc"}
    try:
        names = {child.name.lower() for child in target_dir.iterdir()}
    except OSError:
        return False
    return bool(names & markers)


def deploy_to_sd(release_dir: Path, sd_drive: Path, *, force: bool = False) -> list[tuple[str, int, str]]:
    if not sd_drive.exists() or not sd_drive.is_dir():
        raise ValueError(f"SD target directory does not exist or is not a directory: {sd_drive}")
    if not release_dir.is_dir():
        raise ValueError(f"Card release directory not found: {release_dir} (run 'make package' first)")

    if not force and not _is_camera_card_root(sd_drive):
        raise ValueError(
            f"Refusing to deploy to '{sd_drive}': no DCIM/ or NIKON marker found. "
            "Pass FORCE=1 / --force only if you are certain this is the camera SD card root."
        )

    sums_path = release_dir / "SHA256SUMS"
    if sums_path.is_file():
        ok, errors = verify_sha256sums(release_dir)
        if not ok:
            raise ValueError("Source release SHA256SUMS verification failed:\n  " + "\n  ".join(errors))

    sources: list[tuple[str, bytes, str]] = []
    for name in CARD_BINS:
        src = release_dir / name
        if not src.is_file() or src.stat().st_size == 0:
            raise ValueError(f"Missing or empty source card image: {src}")
        data = src.read_bytes()
        sources.append((name, data, sha256(data).hexdigest()))

    deployed: list[tuple[str, int, str]] = []
    for name, data, expected_sha in sources:
        dst = sd_drive / name
        with dst.open("wb") as handle:
            handle.write(data)
            handle.flush()
            try:
                os.fsync(handle.fileno())
            except OSError:
                pass
        # Full readback verification from the target card.
        readback = dst.read_bytes()
        actual_sha = sha256(readback).hexdigest()
        if len(readback) != len(data) or actual_sha != expected_sha:
            raise IOError(
                f"Readback verification FAILED for {dst}: "
                f"size {len(readback)} vs {len(data)}, sha256 {actual_sha} vs {expected_sha}"
            )
        deployed.append((name, len(data), actual_sha))
    return deployed


def cmd_deploy_sd(args: argparse.Namespace) -> int:
    sd_raw = (args.sd_drive or os.environ.get("SD_DRIVE") or "").strip()
    if not sd_raw:
        print(
            "[FAIL] SD_DRIVE is required (e.g. 'make deploy-sd SD_DRIVE=E:/' or '--sd-drive /mnt/e').",
            file=sys.stderr,
        )
        return 1
    out_dir = resolve_repo_path(args.out_dir)
    release_dir = resolve_repo_path(args.release_dir) if args.release_dir else (out_dir / "card-release")
    sd_drive = Path(sd_raw)
    try:
        deployed = deploy_to_sd(release_dir, sd_drive, force=args.force)
    except Exception as exc:
        print(f"[FAIL] {exc}", file=sys.stderr)
        return 1

    print(f"[OK]   Deployed ONLY the 4 card BINs to {sd_drive} (verified exact size + SHA-256 readback):")
    for name, size, digest in deployed:
        print(f"  {name:<14s} {size:>10,d} B  sha256={digest}")
    print("Reminder: safely eject the SD card before removing it.")
    return 0


# ---------------------------------------------------------------------------
# Subcommand: check & clean
# ---------------------------------------------------------------------------

def cmd_check(args: argparse.Namespace) -> int:
    t0 = time.monotonic()
    test_extra = list(args.extra or ())
    if test_extra and test_extra[0] == "--":
        test_extra = test_extra[1:]
    if "--show-toolchain" not in test_extra:
        test_extra = ["--show-toolchain", *test_extra]

    steps: list[tuple[str, callable]] = [
        (
            "doctor",
            lambda: cmd_doctor(
                argparse.Namespace(llvm_bin=args.llvm_bin, skip_host_c=False)
            ),
        ),
        (
            "package",
            lambda: cmd_package(
                argparse.Namespace(
                    out_dir=args.out_dir,
                    baseline=args.baseline,
                    read_chunk_kib=args.read_chunk_kib,
                    menu_scroll_trace=False,
                    llvm_bin=args.llvm_bin,
                )
            ),
        ),
        (
            "budget",
            lambda: cmd_budget(
                argparse.Namespace(
                    out_dir=args.out_dir,
                    baseline=args.baseline,
                    release_dir=None,
                    read_chunk_kib=args.read_chunk_kib,
                    no_build=True,
                    rebuild=False,
                    json=False,
                    llvm_bin=args.llvm_bin,
                )
            ),
        ),
        (
            "stack",
            lambda: cmd_stack(
                argparse.Namespace(
                    limit_main=args.limit_main,
                    limit_slave=args.limit_slave,
                    limit_slave_default=args.limit_slave_default,
                    top=args.top,
                    json=False,
                    llvm_bin=args.llvm_bin,
                )
            ),
        ),
        (
            "guard-host",
            lambda: cmd_guard_host(
                argparse.Namespace(base_ref=args.base_ref, llvm_bin=args.llvm_bin)
            ),
        ),
        (
            "test",
            lambda: cmd_test(
                argparse.Namespace(
                    filter=args.filter,
                    extra=test_extra,
                    llvm_bin=args.llvm_bin,
                )
            ),
        ),
    ]

    for name, fn in steps:
        print(f"\n===> [{name}]", flush=True)
        step_t0 = time.monotonic()
        rc = fn()
        dt = time.monotonic() - step_t0
        if rc != 0:
            print(f"\n[FAIL] Gate '{name}' failed after {dt:.1f}s (rc={rc}).", file=sys.stderr, flush=True)
            return rc
        print(f"===> [{name}] passed ({dt:.1f}s)", flush=True)

    print(f"\n[OK]   All pre-PR gates passed in {time.monotonic() - t0:.1f}s.", flush=True)
    return 0


def cmd_clean(args: argparse.Namespace) -> int:
    out_dir = resolve_repo_path(args.out_dir).resolve()
    compdb = resolve_repo_path(args.compdb).resolve()
    repo = REPO_ROOT.resolve()

    if out_dir == repo or repo.is_relative_to(out_dir):
        print(f"[FAIL] Refusing to remove unsafe OUT_DIR: {out_dir}", file=sys.stderr)
        return 1

    removed: list[str] = []
    if out_dir.exists():
        shutil.rmtree(out_dir)
        removed.append(_rel_posix(out_dir))
    if compdb.is_file():
        compdb.unlink()
        removed.append(_rel_posix(compdb))

    if removed:
        print("[OK]   Removed: " + ", ".join(removed))
    else:
        print("[OK]   Already clean.")
    return 0


# ---------------------------------------------------------------------------
# CLI entrypoint
# ---------------------------------------------------------------------------

def build_parser() -> argparse.ArgumentParser:
    common = argparse.ArgumentParser(add_help=False)
    common.add_argument(
        "--llvm-bin",
        default=argparse.SUPPRESS,
        help="Explicit LLVM bin directory (overrides LLVM_BIN/Z72_LLVM_BIN)",
    )

    parser = argparse.ArgumentParser(
        prog="dev_cli.py",
        description="Z7II Extensions engineering & CI CLI (used by Makefile and Windows PowerShell).",
    )
    parser.add_argument("--llvm-bin", default=None, help="Explicit LLVM bin directory (overrides LLVM_BIN/Z72_LLVM_BIN)")
    sub = parser.add_subparsers(dest="command", required=True)

    p_doc = sub.add_parser("doctor", parents=[common], help="Verify Python, LLVM >= 19 (#embed), and 32-bit host C toolchain")
    p_doc.add_argument("--skip-host-c", action="store_true", help="Skip host 32-bit C test toolchain check")
    p_doc.set_defaults(func=cmd_doctor)

    p_mod = sub.add_parser("modules", parents=[common], help="Build main (Z72APP.BIN) and companion (Z72SLV.BIN) feature modules")
    p_mod.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
    p_mod.add_argument("--menu-scroll-trace", action="store_true")
    p_mod.set_defaults(func=cmd_modules)

    p_pkg = sub.add_parser("package", parents=[common], help="Build modules, package 4 card BINs, and verify SHA256SUMS")
    p_pkg.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
    p_pkg.add_argument("--baseline", default=DEFAULT_BASELINE)
    p_pkg.add_argument("--read-chunk-kib", type=int, choices=(64, 128, 256, 512), default=DEFAULT_READ_CHUNK_KIB)
    p_pkg.add_argument("--menu-scroll-trace", action="store_true")
    p_pkg.set_defaults(func=cmd_package)

    p_test = sub.add_parser("test", parents=[common], help="Run automated test suite (tests/run_tests.py)")
    p_test.add_argument("--filter", action="append", default=[])
    p_test.add_argument("extra", nargs=argparse.REMAINDER, help="Extra arguments forwarded to tests/run_tests.py")
    p_test.set_defaults(func=cmd_test)

    p_cov = sub.add_parser(
        "coverage",
        parents=[common],
        help="Run tests with LLVM/Python coverage and enforce PR diff line gate",
    )
    p_cov.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
    p_cov.add_argument("--coverage-dir", default=None, help="Explicit coverage dir (default: <out-dir>/coverage)")
    p_cov.add_argument("--base-ref", default=DEFAULT_COV_BASE_REF, help="Git base ref for PR diff coverage")
    p_cov.add_argument("--min-diff-line", type=float, default=DEFAULT_MIN_DIFF_LINE, help="Minimum PR diff line coverage %%")
    p_cov.add_argument("--filter", action="append", default=[])
    p_cov.add_argument("extra", nargs=argparse.REMAINDER, help="Extra arguments forwarded to tests/run_tests.py")
    p_cov.set_defaults(func=cmd_coverage)

    p_bnc = sub.add_parser(
        "bench",
        parents=[common],
        help="Run full baseline-vs-HEAD benchmark suite (benchmarks/run_benchmarks.py)",
    )
    p_bnc.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
    p_bnc.add_argument("--baseline", default=DEFAULT_BENCH_BASELINE, help="Baseline git ref for A/B benchmarks")
    p_bnc.add_argument("--suite", action="append", default=[], help="Filter benchmark modules by substring")
    p_bnc.add_argument("--no-unicorn", action="store_true", help="Disable Unicorn and use llvm-mca fallback")
    p_bnc.add_argument("--check-regression", action="store_true", help="Fail on bit-exact mismatch or deterministic regression")
    p_bnc.add_argument("--json", default=None, help="Override JSON output path (default: <out-dir>/bench/results.json)")
    p_bnc.add_argument("--md", default=None, help="Override Markdown output path (default: <out-dir>/bench/report.md)")
    p_bnc.add_argument("extra", nargs=argparse.REMAINDER, help="Extra arguments forwarded to run_benchmarks.py")
    p_bnc.set_defaults(func=cmd_bench)

    p_bqk = sub.add_parser(
        "bench-quick",
        parents=[common],
        help="Run quick deterministic benchmark suite with regression gate",
    )
    p_bqk.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
    p_bqk.add_argument("--baseline", default=DEFAULT_BENCH_BASELINE, help="Baseline git ref for A/B benchmarks")
    p_bqk.add_argument("--suite", action="append", default=[], help="Filter benchmark modules by substring")
    p_bqk.add_argument("--no-unicorn", action="store_true", help="Disable Unicorn and use llvm-mca fallback")
    p_bqk.add_argument("--json", default=None, help="Override JSON output path (default: <out-dir>/bench/quick.json)")
    p_bqk.add_argument("--md", default=None, help="Override Markdown output path (default: <out-dir>/bench/quick.md)")
    p_bqk.add_argument("extra", nargs=argparse.REMAINDER, help="Extra arguments forwarded to run_benchmarks.py")
    p_bqk.set_defaults(func=cmd_bench_quick)

    p_bud = sub.add_parser("budget", parents=[common], help="Print size & RAM delta table vs baseline and enforce hard limits")
    p_bud.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
    p_bud.add_argument("--baseline", default=DEFAULT_BASELINE)
    p_bud.add_argument("--release-dir", default=None, help="Explicit card-release directory to inspect")
    p_bud.add_argument("--read-chunk-kib", type=int, choices=(64, 128, 256, 512), default=DEFAULT_READ_CHUNK_KIB)
    p_bud.add_argument("--no-build", action="store_true", help="Inspect existing images without rebuilding")
    p_bud.add_argument("--rebuild", action="store_true", help="Always rebuild before inspecting")
    p_bud.add_argument("--json", action="store_true", help="Emit JSON output")
    p_bud.set_defaults(func=cmd_budget)

    p_stk = sub.add_parser("stack", parents=[common], help="Run full ARM -fstack-usage audit across all Main & Slave functions")
    p_stk.add_argument("--limit-main", type=int, default=DEFAULT_STACK_LIMIT_MAIN)
    p_stk.add_argument("--limit-slave", type=int, default=DEFAULT_STACK_LIMIT_SLAVE)
    p_stk.add_argument("--limit-slave-default", type=int, default=DEFAULT_STACK_LIMIT_SLAVE_DEFAULT)
    p_stk.add_argument("--top", type=int, default=15)
    p_stk.add_argument("--json", action="store_true", help="Emit JSON output")
    p_stk.set_defaults(func=cmd_stack)

    p_grd = sub.add_parser("guard-host", parents=[common], help="Verify flashed 1.70-r5.1 host files are untouched and build cleanly")
    p_grd.add_argument("--base-ref", default=None, help="Git ref to diff against (default: 7465934 -> origin/main)")
    p_grd.set_defaults(func=cmd_guard_host)

    p_cdb = sub.add_parser("compdb", parents=[common], help="Generate compile_commands.json for clangd / IDE navigation")
    p_cdb.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
    p_cdb.add_argument("--output", default="compile_commands.json")
    p_cdb.add_argument("--read-chunk-kib", type=int, choices=(64, 128, 256, 512), default=DEFAULT_READ_CHUNK_KIB)
    p_cdb.set_defaults(func=cmd_compdb)

    p_chk = sub.add_parser("check", parents=[common], help="Run full pre-PR gate (doctor+package+budget+stack+guard-host+test)")
    p_chk.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
    p_chk.add_argument("--baseline", default=DEFAULT_BASELINE)
    p_chk.add_argument("--read-chunk-kib", type=int, choices=(64, 128, 256, 512), default=DEFAULT_READ_CHUNK_KIB)
    p_chk.add_argument("--limit-main", type=int, default=DEFAULT_STACK_LIMIT_MAIN)
    p_chk.add_argument("--limit-slave", type=int, default=DEFAULT_STACK_LIMIT_SLAVE)
    p_chk.add_argument("--limit-slave-default", type=int, default=DEFAULT_STACK_LIMIT_SLAVE_DEFAULT)
    p_chk.add_argument("--top", type=int, default=15)
    p_chk.add_argument("--base-ref", default=None)
    p_chk.add_argument("--filter", action="append", default=[])
    p_chk.add_argument("extra", nargs=argparse.REMAINDER)
    p_chk.set_defaults(func=cmd_check)

    p_dep = sub.add_parser("deploy-sd", parents=[common], help="Safely deploy ONLY the 4 card BINs to SD_DRIVE with SHA-256 readback")
    p_dep.add_argument("--sd-drive", default=None, help="Target camera card root (or set SD_DRIVE env)")
    p_dep.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
    p_dep.add_argument("--release-dir", default=None, help="Explicit card-release directory")
    p_dep.add_argument("--force", action="store_true", help="Allow target without DCIM/NIKON camera marker")
    p_dep.set_defaults(func=cmd_deploy_sd)

    p_cln = sub.add_parser("clean", parents=[common], help="Remove build output directory and compile_commands.json")
    p_cln.add_argument("--out-dir", default=DEFAULT_OUT_DIR)
    p_cln.add_argument("--compdb", default="compile_commands.json")
    p_cln.set_defaults(func=cmd_clean)

    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    return int(args.func(args))


if __name__ == "__main__":
    raise SystemExit(main())
