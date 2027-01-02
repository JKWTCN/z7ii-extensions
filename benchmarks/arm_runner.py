# SPDX-License-Identifier: MIT
"""Freestanding ARMv7 Thumb-2 build, Unicorn execution, llvm-mca, and size/stack runner.

Zero external dependencies beyond the Python standard library and optional `unicorn`.
When `unicorn` is unavailable or disabled, `llvm-mca` provides static scheduling
throughput/IPC metrics (using `cortex-a9` as a documented proxy when LLVM lacks
an itinerary-free scheduling model for `cortex-a7`).
"""

from __future__ import annotations

from bisect import bisect_left
from dataclasses import dataclass, field
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import time
from typing import Mapping, Sequence
import zlib

BENCH_ROOT = Path(__file__).resolve().parent
ARM_DIR = BENCH_ROOT / "arm"
DEFAULT_LDSCRIPT = ARM_DIR / "bench.ld"
DEFAULT_START_S = ARM_DIR / "start.S"

DEFAULT_BASE_ADDR = 0x00100000
DEFAULT_RAM_SIZE = 0x02000000  # 32 MiB (0x00100000 .. 0x02100000)

_PAGE_SIZE = 0x1000

_ELF_MAGIC = b"\x7fELF"
_ELFCLASS32 = 1
_ELFDATA2LSB = 1
_EM_ARM = 40
_PT_LOAD = 1
_PF_X = 0x1
_PF_W = 0x2
_PF_R = 0x4

_FUNC_HEADER_RE = re.compile(r"^[0-9a-fA-F]+\s+<([^>]+)>:\s*$")
_DISASM_INSN_RE = re.compile(
    r"^\s*([0-9a-fA-F]+):\s+((?:[0-9a-fA-F]{4}|[0-9a-fA-F]{8})(?:\s+[0-9a-fA-F]{4})*)\s+([A-Za-z._][A-Za-z0-9._]*)(?:\s+(.*))?$"
)
_NM_LINE_RE = re.compile(r"^(?:([0-9a-fA-F]+)\s+)?([A-Za-z?])\s+(\S+)\s*$")
_SIZE_SYSV_RE = re.compile(r"^\s*(\.[A-Za-z0-9_.-]+)\s+(\d+)\s+(\d+)\s*$")
_SU_LINE_RE = re.compile(r"^(.+?)\t(\d+)\t(\S+)\s*$")
_MCA_MARKER_RE = re.compile(r"(?:@|#|//)\s*LLVM-MCA-BEGIN(?:\s+(\S+))?")
_MCA_HEADER_RE = re.compile(r"^\[(\d+)\]\s+Code Region\s*-\s*(.+?)\s*$")
_MCA_KV_RE = re.compile(
    r"^(Iterations|Instructions|Total Cycles|Total uOps|Dispatch Width|IPC|Block RThroughput):\s*([0-9.]+)\s*$"
)

_COND_CODES = (
    "eq", "ne", "cs", "hs", "cc", "lo", "mi", "pl",
    "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le", "al",
)
_BRANCH_MNEMONICS = frozenset(
    {"b", "bl", "blx", "bx", "cbz", "cbnz", "tbb", "tbh"}
    | {f"b{c}" for c in _COND_CODES}
    | {f"bl{c}" for c in _COND_CODES}
    | {f"bx{c}" for c in _COND_CODES}
    | {f"blx{c}" for c in _COND_CODES}
)
_LOAD_STORE_PREFIXES = (
    "ldr", "str", "ldm", "stm", "push", "pop",
    "vldr", "vstr", "vldm", "vstm", "vpush", "vpop",
    "vld", "vst", "ldrex", "strex", "swp", "pld", "pli",
)
_SIMD_DSP_PREFIXES = (
    "smla", "smlad", "smlsd", "smmla", "smmls", "smmul", "smuad", "smusd", "smul",
    "ssat", "usat", "sadd", "uadd", "ssub", "usub", "shadd", "uhadd", "shsub", "uhsub",
    "qadd", "qsub", "qdadd", "qdsub", "qasx", "qsax", "sasx", "uasx", "ssax", "usax",
    "sxtab", "sxtah", "uxtab", "uxtah", "pkh", "sel", "usad8", "usada8",
    "vadd", "vsub", "vmul", "vmla", "vmls", "vfma", "vfms", "vdiv", "vsqrt",
    "vabs", "vneg", "vcmp", "vcvt", "vmax", "vmin", "vshr", "vshl", "vand", "vorr", "veor",
)


def _exe(name: str) -> str:
    return f"{name}.exe" if os.name == "nt" and not name.endswith(".exe") else name


def _align_down(value: int, align: int = _PAGE_SIZE) -> int:
    return value & ~(align - 1)


def _align_up(value: int, align: int = _PAGE_SIZE) -> int:
    return (value + align - 1) & ~(align - 1)


def unicorn_available() -> bool:
    try:
        import unicorn  # noqa: F401
        return True
    except Exception:
        return False


def find_llvm_bin(llvm_bin: str | Path | None = None) -> Path:
    candidates: list[Path] = []
    if llvm_bin:
        candidates.append(Path(llvm_bin))
    for env_var in ("Z72_LLVM_BIN", "LLVM_BIN"):
        val = os.environ.get(env_var)
        if val:
            candidates.append(Path(val))
    if os.name == "nt":
        candidates.extend([
            Path(r"C:\Program Files\LLVM\bin"),
            Path(r"C:\LLVM\bin"),
        ])
    else:
        candidates.extend([
            Path("/usr/lib/llvm-20/bin"),
            Path("/usr/lib/llvm-19/bin"),
            Path("/usr/local/bin"),
        ])
    which_clang = shutil.which("clang")
    if which_clang:
        candidates.append(Path(which_clang).resolve().parent)

    for cand in candidates:
        if (cand / _exe("clang")).is_file() and (cand / _exe("ld.lld")).is_file():
            return cand.resolve()
    raise FileNotFoundError(
        "Unable to locate LLVM toolchain (clang + ld.lld). Pass --llvm-bin <dir> or set Z72_LLVM_BIN."
    )


@dataclass(frozen=True)
class ElfSegment:
    vaddr: int
    memsz: int
    filesz: int
    flags: int
    data: bytes


@dataclass(frozen=True)
class Elf32Info:
    entry: int
    segments: tuple[ElfSegment, ...]


def parse_elf32(elf_bytes: bytes) -> Elf32Info:
    """Pure-Python minimal ELF32 little-endian ARM PT_LOAD parser."""
    if len(elf_bytes) < 52 or elf_bytes[:4] != _ELF_MAGIC:
        raise ValueError("Not a valid ELF binary")
    ei_class, ei_data = elf_bytes[4], elf_bytes[5]
    if ei_class != _ELFCLASS32 or ei_data != _ELFDATA2LSB:
        raise ValueError(f"Expected ELF32 little-endian, got class={ei_class} data={ei_data}")
    e_type, e_machine, _e_version, e_entry, e_phoff, _e_shoff, _e_flags, _e_ehsize, e_phentsize, e_phnum = (
        struct.unpack_from("<HHIIIIIHHH", elf_bytes, 16)
    )
    _ = e_type
    if e_machine != _EM_ARM:
        raise ValueError(f"Expected EM_ARM ({_EM_ARM}), got {e_machine}")

    segments: list[ElfSegment] = []
    for i in range(e_phnum):
        off = e_phoff + i * e_phentsize
        if off + 32 > len(elf_bytes):
            raise ValueError("Truncated ELF program header")
        p_type, p_offset, p_vaddr, _p_paddr, p_filesz, p_memsz, p_flags, _p_align = (
            struct.unpack_from("<IIIIIIII", elf_bytes, off)
        )
        if p_type != _PT_LOAD or p_memsz == 0:
            continue
        if p_offset + p_filesz > len(elf_bytes):
            raise ValueError("Truncated ELF PT_LOAD segment data")
        seg_data = elf_bytes[p_offset : p_offset + p_filesz]
        segments.append(ElfSegment(vaddr=p_vaddr, memsz=p_memsz, filesz=p_filesz, flags=p_flags, data=seg_data))
    return Elf32Info(entry=e_entry, segments=tuple(segments))


@dataclass(frozen=True)
class ElfSizes:
    text: int = 0
    rodata: int = 0
    data: int = 0
    bss: int = 0

    @property
    def dec(self) -> int:
        return self.text + self.rodata + self.data + self.bss


@dataclass(frozen=True)
class StackUsageEntry:
    function: str
    bytes: int
    qualifier: str
    location: str


@dataclass
class ArmCompileMetrics:
    elf_path: Path | None
    asm_path: Path | None
    object_paths: tuple[Path, ...]
    sizes: ElfSizes
    stack_usage: list[StackUsageEntry]
    peak_stack_bytes: int


@dataclass(frozen=True)
class MemoryMap:
    address: int
    size: int
    data: bytes = b""
    perms: int = 7  # UC_PROT_ALL (r=1, w=2, x=4)


@dataclass
class DisasmAnalysis:
    addrs: list[int]
    pref_total: list[int]
    pref_ls: list[int]
    pref_br: list[int]
    pref_simd: list[int]
    addr_to_kind: dict[int, int]  # 0=other, 1=load_store, 2=branch, 3=simd_dsp
    total_static_insns: int


@dataclass
class McaRegionResult:
    name: str
    iterations: int
    instructions: int
    total_cycles: int
    total_uops: int
    dispatch_width: int
    ipc: float
    block_rthroughput: float
    requested_cpu: str
    mca_cpu: str
    raw_output: str = ""


@dataclass
class ArmRunResult:
    engine: str
    return_value: int
    instructions: int
    load_store_insns: int
    branch_insns: int
    simd_dsp_insns: int
    other_insns: int
    mem_reads: int | None
    mem_writes: int | None
    mem_read_bytes: int | None
    mem_write_bytes: int | None
    host_elapsed_s: float
    crc32: str
    memory_reads: dict[str, bytes]
    symbols: dict[str, int]
    elf_sizes: ElfSizes
    stack_usage: list[StackUsageEntry]
    peak_stack_bytes: int
    elf_path: Path | None = None
    asm_path: Path | None = None


@dataclass
class ArmKernelResult:
    """Unified result returned by BenchContext.run_arm_kernel for both Unicorn and llvm-mca."""

    engine: str  # "unicorn-armv7" | "llvm-mca"
    cpu: str
    mca_cpu: str = ""
    return_value: int = 0
    instructions: int = 0
    load_store_insns: int = 0
    branch_insns: int = 0
    simd_dsp_insns: int = 0
    other_insns: int = 0
    mem_reads: int | None = None
    mem_writes: int | None = None
    mem_read_bytes: int | None = None
    mem_write_bytes: int | None = None
    host_elapsed_s: float = 0.0
    crc32: str = ""
    memory_reads: dict[str, bytes] = field(default_factory=dict)
    symbols: dict[str, int] = field(default_factory=dict)
    sizes: ElfSizes = field(default_factory=ElfSizes)
    stack_usage: list[StackUsageEntry] = field(default_factory=list)
    peak_stack_bytes: int = 0
    mca_regions: list[McaRegionResult] = field(default_factory=list)
    cycles: int = 0
    ipc: float = 0.0
    block_rthroughput: float = 0.0
    elf_path: Path | None = None
    asm_path: Path | None = None


def _base_arm_cflags(
    cpu: str,
    opt: str,
    include_dirs: Sequence[Path | str],
    defines: Sequence[str],
    extra_cflags: Sequence[str],
    strict_warnings: bool,
    emit_stack_usage: bool = True,
) -> list[str]:
    flags = [
        "--target=arm-none-eabi",
        f"-mcpu={cpu}",
        "-mthumb",
        "-mfloat-abi=soft",
        opt,
        "-ffreestanding",
        "-fno-builtin",
        "-fno-unwind-tables",
        "-fno-asynchronous-unwind-tables",
        "-fno-stack-protector",
    ]
    if emit_stack_usage:
        flags.append("-fstack-usage")
    flags.extend(["-Wall", "-Wextra"])
    if strict_warnings:
        flags.append("-Werror")
    # Always include benchmarks/arm so bench_abi.h is directly reachable.
    inc_list = [ARM_DIR, *(Path(p) for p in include_dirs)]
    for inc in inc_list:
        flags.append(f"-I{inc.as_posix()}")
    for d in defines:
        flags.append(f"-D{d}")
    flags.extend(extra_cflags)
    return flags


def _run_cmd(cmd: Sequence[str], *, input_text: str | None = None, check: bool = True) -> subprocess.CompletedProcess[str]:
    proc = subprocess.run(
        [str(c) for c in cmd],
        input=input_text,
        text=True,
        capture_output=True,
        check=False,
    )
    if check and proc.returncode != 0:
        cmd_str = " ".join(str(c) for c in cmd)
        raise RuntimeError(
            f"Command failed (exit {proc.returncode}): {cmd_str}\n"
            f"--- stdout ---\n{proc.stdout}\n--- stderr ---\n{proc.stderr}"
        )
    return proc


def parse_stack_usage(su_paths: Sequence[Path]) -> list[StackUsageEntry]:
    entries: list[StackUsageEntry] = []
    for su_path in su_paths:
        if not su_path.is_file():
            continue
        for raw_line in su_path.read_text(encoding="utf-8", errors="replace").splitlines():
            m = _SU_LINE_RE.match(raw_line)
            if not m:
                continue
            loc_and_func, nbytes_s, qualifier = m.groups()
            if ":" in loc_and_func:
                location, func = loc_and_func.rsplit(":", 1)
            else:
                location, func = "", loc_and_func
            entries.append(
                StackUsageEntry(
                    function=func,
                    bytes=int(nbytes_s),
                    qualifier=qualifier,
                    location=location,
                )
            )
    entries.sort(key=lambda e: (-e.bytes, e.function))
    return entries


def read_elf_sizes(paths: Sequence[Path], llvm_bin: Path) -> ElfSizes:
    size_bin = llvm_bin / _exe("llvm-size")
    text = rodata = data = bss = 0
    for p in paths:
        proc = _run_cmd([str(size_bin), "-A", str(p)])
        for line in proc.stdout.splitlines():
            m = _SIZE_SYSV_RE.match(line)
            if not m:
                continue
            sec, sz_s, _addr_s = m.groups()
            sz = int(sz_s)
            if sec == ".text" or sec.startswith(".text."):
                text += sz
            elif sec == ".rodata" or sec.startswith(".rodata."):
                rodata += sz
            elif sec == ".data" or sec.startswith(".data."):
                data += sz
            elif sec == ".bss" or sec.startswith(".bss."):
                bss += sz
    return ElfSizes(text=text, rodata=rodata, data=data, bss=bss)


def load_symbols(elf_path: Path, llvm_bin: Path) -> dict[str, int]:
    nm_bin = llvm_bin / _exe("llvm-nm")
    proc = _run_cmd([str(nm_bin), "-n", str(elf_path)])
    symbols: dict[str, int] = {}
    for line in proc.stdout.splitlines():
        m = _NM_LINE_RE.match(line)
        if not m:
            continue
        addr_s, _kind, name = m.groups()
        if addr_s is not None:
            symbols[name] = int(addr_s, 16)
    return symbols


def _classify_mnemonic(mnemonic: str) -> int:
    """Return 0=other, 1=load_store, 2=branch, 3=simd_dsp."""
    m = mnemonic.lower()
    if m.endswith(".w") or m.endswith(".n"):
        m = m[:-2]
    if m in _BRANCH_MNEMONICS:
        return 2
    if m.startswith(_LOAD_STORE_PREFIXES):
        return 1
    if m.startswith(_SIMD_DSP_PREFIXES):
        return 3
    return 0


def analyze_disassembly(elf_path: Path, llvm_bin: Path) -> DisasmAnalysis:
    objdump_bin = llvm_bin / _exe("llvm-objdump")
    proc = _run_cmd([str(objdump_bin), "-d", str(elf_path)])

    addrs: list[int] = []
    pref_total: list[int] = [0]
    pref_ls: list[int] = [0]
    pref_br: list[int] = [0]
    pref_simd: list[int] = [0]
    addr_to_kind: dict[int, int] = {}

    for line in proc.stdout.splitlines():
        if _FUNC_HEADER_RE.match(line):
            continue
        m = _DISASM_INSN_RE.match(line)
        if not m:
            continue
        addr_s, _hex_words, mnemonic, _ops = m.groups()
        if mnemonic.startswith(".") or mnemonic.startswith("<"):
            continue
        addr = int(addr_s, 16)
        kind = _classify_mnemonic(mnemonic)
        addrs.append(addr)
        addr_to_kind[addr] = kind
        pref_total.append(pref_total[-1] + 1)
        pref_ls.append(pref_ls[-1] + (1 if kind == 1 else 0))
        pref_br.append(pref_br[-1] + (1 if kind == 2 else 0))
        pref_simd.append(pref_simd[-1] + (1 if kind == 3 else 0))

    return DisasmAnalysis(
        addrs=addrs,
        pref_total=pref_total,
        pref_ls=pref_ls,
        pref_br=pref_br,
        pref_simd=pref_simd,
        addr_to_kind=addr_to_kind,
        total_static_insns=len(addrs),
    )


_MEM_STUBS_SOURCE = r"""/* Optional weak freestanding memory stubs for standalone ARM benchmarks. */
#include <stddef.h>
#include <stdint.h>

__attribute__((weak)) void *memset(void *dst, int c, size_t n) {
    uint8_t *p = (uint8_t *)dst;
    uint8_t v = (uint8_t)c;
    for (size_t i = 0; i < n; ++i) p[i] = v;
    return dst;
}

__attribute__((weak)) void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}

__attribute__((weak)) void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d < s) {
        for (size_t i = 0; i < n; ++i) d[i] = s[i];
    } else if (d > s) {
        for (size_t i = n; i > 0; --i) d[i - 1] = s[i - 1];
    }
    return dst;
}

__attribute__((weak)) void __aeabi_memclr(void *dst, size_t n) { memset(dst, 0, n); }
__attribute__((weak)) void __aeabi_memclr4(void *dst, size_t n) { memset(dst, 0, n); }
__attribute__((weak)) void __aeabi_memclr8(void *dst, size_t n) { memset(dst, 0, n); }
__attribute__((weak)) void __aeabi_memset(void *dst, size_t n, int c) { memset(dst, c, n); }
__attribute__((weak)) void __aeabi_memset4(void *dst, size_t n, int c) { memset(dst, c, n); }
__attribute__((weak)) void __aeabi_memset8(void *dst, size_t n, int c) { memset(dst, c, n); }
__attribute__((weak)) void __aeabi_memcpy(void *dst, const void *src, size_t n) { memcpy(dst, src, n); }
__attribute__((weak)) void __aeabi_memcpy4(void *dst, const void *src, size_t n) { memcpy(dst, src, n); }
__attribute__((weak)) void __aeabi_memcpy8(void *dst, const void *src, size_t n) { memcpy(dst, src, n); }
__attribute__((weak)) void __aeabi_memmove(void *dst, const void *src, size_t n) { memmove(dst, src, n); }
__attribute__((weak)) void __aeabi_memmove4(void *dst, const void *src, size_t n) { memmove(dst, src, n); }
__attribute__((weak)) void __aeabi_memmove8(void *dst, const void *src, size_t n) { memmove(dst, src, n); }
"""


def compile_arm_asm(
    source: Path | str,
    out_dir: Path,
    *,
    name: str = "kernel",
    cpu: str = "cortex-a9",
    opt: str = "-Os",
    include_dirs: Sequence[Path | str] = (),
    defines: Sequence[str] = (),
    extra_cflags: Sequence[str] = (),
    strict_warnings: bool = True,
    llvm_bin: str | Path | None = None,
) -> Path:
    """Compile a single C source to ARMv7 Thumb-2 assembly (.s) for llvm-mca analysis."""
    llvm_dir = find_llvm_bin(llvm_bin)
    clang = llvm_dir / _exe("clang")
    out_dir.mkdir(parents=True, exist_ok=True)
    asm_path = out_dir / f"{name}.s"
    cflags = _base_arm_cflags(
        cpu=cpu,
        opt=opt,
        include_dirs=include_dirs,
        defines=defines,
        extra_cflags=extra_cflags,
        strict_warnings=strict_warnings,
        emit_stack_usage=False,
    )
    _run_cmd([str(clang), *cflags, "-S", str(Path(source)), "-o", str(asm_path)])
    return asm_path


def compile_arm_elf(
    sources: Sequence[Path | str],
    out_dir: Path,
    *,
    name: str = "bench",
    cpu: str = "cortex-a9",
    opt: str = "-Os",
    include_dirs: Sequence[Path | str] = (),
    defines: Sequence[str] = (),
    extra_cflags: Sequence[str] = (),
    ldscript: Path = DEFAULT_LDSCRIPT,
    include_start: bool = True,
    with_mem_stubs: bool = False,
    gc_sections: bool = False,
    strict_warnings: bool = True,
    emit_asm_for_first: bool = True,
    llvm_bin: str | Path | None = None,
) -> ArmCompileMetrics:
    """Compile and link standalone ARMv7 Thumb-2 ELF using firmware-matched flags."""
    llvm_dir = find_llvm_bin(llvm_bin)
    clang = llvm_dir / _exe("clang")
    lld = llvm_dir / _exe("ld.lld")
    out_dir.mkdir(parents=True, exist_ok=True)

    cflags = _base_arm_cflags(
        cpu=cpu,
        opt=opt,
        include_dirs=include_dirs,
        defines=defines,
        extra_cflags=extra_cflags,
        strict_warnings=strict_warnings,
        emit_stack_usage=True,
    )

    obj_paths: list[Path] = []
    su_paths: list[Path] = []
    asm_path: Path | None = None

    if include_start:
        start_obj = out_dir / f"{name}_start.o"
        _run_cmd([
            str(clang), "--target=arm-none-eabi", f"-mcpu={cpu}", "-mthumb",
            "-c", str(DEFAULT_START_S), "-o", str(start_obj),
        ])
        obj_paths.append(start_obj)

    all_sources = [Path(s) for s in sources]
    if with_mem_stubs:
        stub_c = out_dir / f"{name}_mem_stubs.c"
        stub_c.write_text(_MEM_STUBS_SOURCE, encoding="utf-8")
        all_sources.append(stub_c)

    first_c_done = False
    for idx, src in enumerate(all_sources):
        stem = f"{name}_{idx}_{src.stem}"
        obj = out_dir / f"{stem}.o"
        if src.suffix.lower() in (".s", ".asm"):
            _run_cmd([
                str(clang), "--target=arm-none-eabi", f"-mcpu={cpu}", "-mthumb",
                "-c", str(src), "-o", str(obj),
            ])
        else:
            _run_cmd([str(clang), *cflags, "-c", str(src), "-o", str(obj)])
            su = out_dir / f"{stem}.su"
            if su.is_file():
                su_paths.append(su)
            if emit_asm_for_first and not first_c_done:
                asm_path = out_dir / f"{name}.s"
                asm_flags = _base_arm_cflags(
                    cpu=cpu,
                    opt=opt,
                    include_dirs=include_dirs,
                    defines=defines,
                    extra_cflags=extra_cflags,
                    strict_warnings=strict_warnings,
                    emit_stack_usage=False,
                )
                _run_cmd([str(clang), *asm_flags, "-S", str(src), "-o", str(asm_path)])
                first_c_done = True
        obj_paths.append(obj)

    elf_path = out_dir / f"{name}.elf"
    ld_cmd = [str(lld), "-T", str(ldscript), "--no-undefined"]
    if gc_sections:
        ld_cmd.append("--gc-sections")
    ld_cmd.extend([*(str(o) for o in obj_paths), "-o", str(elf_path)])
    _run_cmd(ld_cmd)

    sizes = read_elf_sizes([elf_path], llvm_dir)
    stack_usage = parse_stack_usage(su_paths)
    peak_stack = max((e.bytes for e in stack_usage), default=0)
    return ArmCompileMetrics(
        elf_path=elf_path,
        asm_path=asm_path,
        object_paths=tuple(obj_paths),
        sizes=sizes,
        stack_usage=stack_usage,
        peak_stack_bytes=peak_stack,
    )


def compile_arm_metrics(
    sources: Sequence[Path | str],
    out_dir: Path,
    *,
    name: str = "metrics",
    cpu: str = "cortex-a9",
    opt: str = "-Os",
    include_dirs: Sequence[Path | str] = (),
    defines: Sequence[str] = (),
    extra_cflags: Sequence[str] = (),
    link: bool = False,
    ldscript: Path = DEFAULT_LDSCRIPT,
    include_start: bool = True,
    with_mem_stubs: bool = False,
    strict_warnings: bool = True,
    llvm_bin: str | Path | None = None,
) -> ArmCompileMetrics:
    """Measure .text/.rodata/.data/.bss sizes and -fstack-usage for ARMv7 TUs.

    With `link=False` (default), compiles `.o` files only so firmware TUs with
    external SDK symbols can be sized and stack-audited cleanly (e.g. `-O3` vs `-Os`).
    """
    if link:
        return compile_arm_elf(
            sources,
            out_dir,
            name=name,
            cpu=cpu,
            opt=opt,
            include_dirs=include_dirs,
            defines=defines,
            extra_cflags=extra_cflags,
            ldscript=ldscript,
            include_start=include_start,
            with_mem_stubs=with_mem_stubs,
            strict_warnings=strict_warnings,
            llvm_bin=llvm_bin,
        )

    llvm_dir = find_llvm_bin(llvm_bin)
    clang = llvm_dir / _exe("clang")
    out_dir.mkdir(parents=True, exist_ok=True)
    cflags = _base_arm_cflags(
        cpu=cpu,
        opt=opt,
        include_dirs=include_dirs,
        defines=defines,
        extra_cflags=extra_cflags,
        strict_warnings=strict_warnings,
        emit_stack_usage=True,
    )
    obj_paths: list[Path] = []
    su_paths: list[Path] = []
    for idx, raw_src in enumerate(sources):
        src = Path(raw_src)
        stem = f"{name}_{idx}_{src.stem}"
        obj = out_dir / f"{stem}.o"
        if src.suffix.lower() in (".s", ".asm"):
            _run_cmd([
                str(clang), "--target=arm-none-eabi", f"-mcpu={cpu}", "-mthumb",
                "-c", str(src), "-o", str(obj),
            ])
        else:
            _run_cmd([str(clang), *cflags, "-c", str(src), "-o", str(obj)])
            su = out_dir / f"{stem}.su"
            if su.is_file():
                su_paths.append(su)
        obj_paths.append(obj)

    sizes = read_elf_sizes(obj_paths, llvm_dir)
    stack_usage = parse_stack_usage(su_paths)
    peak_stack = max((e.bytes for e in stack_usage), default=0)
    return ArmCompileMetrics(
        elf_path=None,
        asm_path=None,
        object_paths=tuple(obj_paths),
        sizes=sizes,
        stack_usage=stack_usage,
        peak_stack_bytes=peak_stack,
    )


def _extract_mca_function(asm_text: str, function: str) -> str:
    """Extract a single function's instructions wrapped in LLVM-MCA region markers."""
    lines = asm_text.splitlines()
    label_re = re.compile(rf"^{re.escape(function)}:\s*(?:@.*)?$")
    end_re = re.compile(rf"^\s*\.size\s+{re.escape(function)}\s*,")
    in_fn = False
    body: list[str] = []
    skip_directives = (
        ".fnstart", ".fnend", ".pad", ".save", ".setfp", ".vsave",
        ".cfi_", ".loc ", ".file ", ".type ", ".size ", ".p2align",
        ".align", ".globl", ".global", ".thumb_func", ".code ",
    )
    pool_directives = (".long", ".word", ".short", ".byte", ".hword", ".asciz", ".ascii", ".zero", ".space")
    for line in lines:
        if not in_fn:
            if label_re.match(line):
                in_fn = True
            continue
        stripped = line.strip()
        if end_re.match(line) or stripped == ".fnend":
            break
        if not stripped or stripped.startswith("@") or stripped.startswith("//"):
            continue
        if stripped.startswith(pool_directives):
            break
        if stripped.startswith(skip_directives):
            continue
        body.append(line)
    if not body:
        raise ValueError(f"Could not extract instructions for function '{function}' from assembly")
    header = ".syntax unified\n.thumb\n"
    return f"{header}@ LLVM-MCA-BEGIN {function}\n" + "\n".join(body) + f"\n@ LLVM-MCA-END {function}\n"


def _parse_mca_output(raw: str, requested_cpu: str, mca_cpu: str) -> list[McaRegionResult]:
    regions: list[McaRegionResult] = []
    cur_name: str | None = None
    cur_kv: dict[str, str] = {}

    def flush() -> None:
        if cur_name is None:
            return
        regions.append(
            McaRegionResult(
                name=cur_name,
                iterations=int(float(cur_kv.get("Iterations", "0"))),
                instructions=int(float(cur_kv.get("Instructions", "0"))),
                total_cycles=int(float(cur_kv.get("Total Cycles", "0"))),
                total_uops=int(float(cur_kv.get("Total uOps", "0"))),
                dispatch_width=int(float(cur_kv.get("Dispatch Width", "0"))),
                ipc=float(cur_kv.get("IPC", "0")),
                block_rthroughput=float(cur_kv.get("Block RThroughput", "0")),
                requested_cpu=requested_cpu,
                mca_cpu=mca_cpu,
                raw_output=raw,
            )
        )

    for line in raw.splitlines():
        hm = _MCA_HEADER_RE.match(line.strip())
        if hm:
            flush()
            cur_name = hm.group(2).strip()
            cur_kv = {}
            continue
        if cur_name is None:
            # Handle unmarked single-region output.
            km = _MCA_KV_RE.match(line.strip())
            if km:
                cur_name = "default"
                cur_kv = {km.group(1): km.group(2)}
            continue
        km = _MCA_KV_RE.match(line.strip())
        if km:
            cur_kv[km.group(1)] = km.group(2)
    flush()
    return regions


def run_llvm_mca(
    asm_path: Path,
    *,
    cpu: str = "cortex-a9",
    mca_cpu: str | None = None,
    function: str | None = "bench_main",
    iterations: int = 100,
    llvm_bin: str | Path | None = None,
) -> list[McaRegionResult]:
    """Run llvm-mca on an ARMv7 Thumb-2 assembly file.

    If `LLVM-MCA-BEGIN` markers are present, invokes llvm-mca directly on `asm_path`.
    Otherwise extracts `function` and wraps its instructions in region markers.
    When `cpu == 'cortex-a7'` (whose legacy itinerary is unsupported by LLVM 20 llvm-mca),
    falls back cleanly to `mca_cpu or 'cortex-a9'` and records both CPUs.
    """
    llvm_dir = find_llvm_bin(llvm_bin)
    mca_bin = llvm_dir / _exe("llvm-mca")
    asm_text = asm_path.read_text(encoding="utf-8", errors="replace")
    has_markers = bool(_MCA_MARKER_RE.search(asm_text))

    if has_markers:
        input_text: str | None = None
        target_args = [str(asm_path)]
    elif function:
        input_text = _extract_mca_function(asm_text, function)
        target_args = []
    else:
        input_text = None
        target_args = [str(asm_path)]

    model_cpu = mca_cpu or cpu
    cmd = [
        str(mca_bin),
        "-mtriple=arm-none-eabi",
        f"-mcpu={model_cpu}",
        f"-iterations={iterations}",
        "-skip-unsupported-instructions=lack-sched",
        *target_args,
    ]
    proc = _run_cmd(cmd, input_text=input_text, check=False)
    if proc.returncode != 0 and mca_cpu is None and "itineraries are currently unsupported" in proc.stderr:
        model_cpu = "cortex-a9"
        cmd = [
            str(mca_bin),
            "-mtriple=arm-none-eabi",
            f"-mcpu={model_cpu}",
            f"-iterations={iterations}",
            "-skip-unsupported-instructions=lack-sched",
            *target_args,
        ]
        proc = _run_cmd(cmd, input_text=input_text, check=True)
    elif proc.returncode != 0:
        raise RuntimeError(
            f"llvm-mca failed (exit {proc.returncode}): {' '.join(cmd)}\n"
            f"--- stdout ---\n{proc.stdout}\n--- stderr ---\n{proc.stderr}"
        )

    regions = _parse_mca_output(proc.stdout, requested_cpu=cpu, mca_cpu=model_cpu)
    if not regions:
        raise RuntimeError(f"llvm-mca produced no parseable region summary:\n{proc.stdout}")
    return regions


def _resolve_addr(target: int | str, symbols: Mapping[str, int]) -> int:
    if isinstance(target, int):
        return target
    if target not in symbols:
        raise KeyError(f"Symbol '{target}' not found in ELF symbol table")
    return symbols[target]


def run_arm_elf(
    elf_path: Path,
    *,
    args: Sequence[int] = (),
    base_addr: int = DEFAULT_BASE_ADDR,
    ram_size: int = DEFAULT_RAM_SIZE,
    memory_maps: Sequence[MemoryMap] = (),
    symbol_writes: Mapping[str, bytes] | None = None,
    readback: Sequence[tuple[str, int | str, int]] = (),
    track_mem: bool = False,
    count_mode: str = "block",
    enable_vfp: bool = False,
    timeout_s: float = 60.0,
    max_instructions: int = 0,
    llvm_bin: str | Path | None = None,
    sizes: ElfSizes | None = None,
    stack_usage: list[StackUsageEntry] | None = None,
    asm_path: Path | None = None,
) -> ArmRunResult:
    """Execute a linked freestanding ARMv7 Thumb-2 ELF in Unicorn."""
    from unicorn import (
        UC_ARCH_ARM,
        UC_HOOK_BLOCK,
        UC_HOOK_CODE,
        UC_HOOK_MEM_READ,
        UC_HOOK_MEM_WRITE,
        UC_MODE_THUMB,
        UC_PROT_ALL,
        Uc,
    )
    from unicorn import arm_const

    if count_mode not in ("block", "code"):
        raise ValueError(f"count_mode must be 'block' or 'code', got {count_mode!r}")

    llvm_dir = find_llvm_bin(llvm_bin)
    elf_bytes = elf_path.read_bytes()
    elf = parse_elf32(elf_bytes)
    symbols = load_symbols(elf_path, llvm_dir)
    disasm = analyze_disassembly(elf_path, llvm_dir)

    if sizes is None:
        sizes = read_elf_sizes([elf_path], llvm_dir)
    su_list = stack_usage if stack_usage is not None else []
    peak_stack = max((e.bytes for e in su_list), default=0)

    # Compute main RAM region covering base..base+ram_size and all PT_LOAD segments.
    ram_start = _align_down(base_addr)
    ram_end = _align_up(base_addr + ram_size)
    for seg in elf.segments:
        seg_start = _align_down(seg.vaddr)
        seg_end = _align_up(seg.vaddr + seg.memsz)
        if seg_start < ram_start:
            ram_start = seg_start
        if seg_end > ram_end:
            ram_end = seg_end

    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    uc.mem_map(ram_start, ram_end - ram_start, UC_PROT_ALL)
    mapped_ranges: list[tuple[int, int]] = [(ram_start, ram_end)]

    for mmap in memory_maps:
        m_start = _align_down(mmap.address)
        m_end = _align_up(mmap.address + mmap.size)
        overlaps = any(not (m_end <= a or m_start >= b) for a, b in mapped_ranges)
        if not overlaps:
            uc.mem_map(m_start, m_end - m_start, mmap.perms)
            mapped_ranges.append((m_start, m_end))
        if mmap.data:
            uc.mem_write(mmap.address, mmap.data)

    # Load PT_LOAD segments (.bss stays zero-initialized from mem_map).
    for seg in elf.segments:
        if seg.data:
            uc.mem_write(seg.vaddr, seg.data)

    if symbol_writes:
        for sym_name, payload in symbol_writes.items():
            addr = _resolve_addr(sym_name, symbols)
            uc.mem_write(addr, payload)

    if enable_vfp:
        # Enable CP10/CP11 full access in CPACR and set FPEXC.EN.
        cpacr_reg = getattr(arm_const, "UC_ARM_REG_C1_C0_2", None)
        fpexc_reg = getattr(arm_const, "UC_ARM_REG_FPEXC", None)
        if cpacr_reg is not None:
            cpacr = uc.reg_read(cpacr_reg)
            uc.reg_write(cpacr_reg, cpacr | (0xF << 20))
        if fpexc_reg is not None:
            uc.reg_write(fpexc_reg, 0x40000000)

    # Set initial argument registers r0-r3 (default 0).
    arg_regs = (
        arm_const.UC_ARM_REG_R0,
        arm_const.UC_ARM_REG_R1,
        arm_const.UC_ARM_REG_R2,
        arm_const.UC_ARM_REG_R3,
    )
    for i, reg in enumerate(arg_regs):
        uc.reg_write(reg, args[i] if i < len(args) else 0)

    # Initialize SP if __stack_top symbol exists (start.S also loads it).
    if "__stack_top" in symbols:
        uc.reg_write(arm_const.UC_ARM_REG_SP, symbols["__stack_top"])

    # Determine halt address (_bench_halt preferred; else fall back to sentinel LR).
    if "_bench_halt" in symbols:
        halt_addr = symbols["_bench_halt"] & ~1
    else:
        halt_addr = 0xFFFFFFFE
        uc.reg_write(arm_const.UC_ARM_REG_LR, halt_addr | 1)

    # Exact dynamic instruction counters.
    counts = [0, 0, 0, 0]  # total, load_store, branch, simd_dsp
    addrs = disasm.addrs
    p_tot = disasm.pref_total
    p_ls = disasm.pref_ls
    p_br = disasm.pref_br
    p_simd = disasm.pref_simd
    kind_map = disasm.addr_to_kind
    block_cache: dict[tuple[int, int], tuple[int, int, int, int]] = {}

    if count_mode == "block":
        def _block_hook(_uc: Uc, address: int, size: int, _ud: object) -> None:
            key = (address, size)
            hit = block_cache.get(key)
            if hit is None:
                if size <= 0:
                    k = kind_map.get(address)
                    if k is None:
                        hit = (0, 0, 0, 0)
                    else:
                        hit = (1, 1 if k == 1 else 0, 1 if k == 2 else 0, 1 if k == 3 else 0)
                else:
                    i0 = bisect_left(addrs, address)
                    i1 = bisect_left(addrs, address + size)
                    hit = (
                        p_tot[i1] - p_tot[i0],
                        p_ls[i1] - p_ls[i0],
                        p_br[i1] - p_br[i0],
                        p_simd[i1] - p_simd[i0],
                    )
                block_cache[key] = hit
            counts[0] += hit[0]
            counts[1] += hit[1]
            counts[2] += hit[2]
            counts[3] += hit[3]

        uc.hook_add(UC_HOOK_BLOCK, _block_hook)
    else:
        def _code_hook(_uc: Uc, address: int, _size: int, _ud: object) -> None:
            k = kind_map.get(address)
            if k is None:
                return
            counts[0] += 1
            if k == 1:
                counts[1] += 1
            elif k == 2:
                counts[2] += 1
            elif k == 3:
                counts[3] += 1

        uc.hook_add(UC_HOOK_CODE, _code_hook)

    mem_stats = [0, 0, 0, 0]  # reads, writes, read_bytes, write_bytes
    if track_mem:
        def _mem_read_hook(_uc: Uc, _access: int, _addr: int, size: int, _val: int, _ud: object) -> None:
            mem_stats[0] += 1
            mem_stats[2] += size

        def _mem_write_hook(_uc: Uc, _access: int, _addr: int, size: int, _val: int, _ud: object) -> None:
            mem_stats[1] += 1
            mem_stats[3] += size

        uc.hook_add(UC_HOOK_MEM_READ, _mem_read_hook)
        uc.hook_add(UC_HOOK_MEM_WRITE, _mem_write_hook)

    entry_addr = elf.entry | 1
    timeout_us = int(max(0.0, timeout_s) * 1_000_000)

    t0 = time.perf_counter()
    uc.emu_start(entry_addr, halt_addr, timeout=timeout_us, count=max_instructions)
    elapsed_s = time.perf_counter() - t0

    ret_val = uc.reg_read(arm_const.UC_ARM_REG_R0) & 0xFFFFFFFF

    # Ensure we actually reached halt_addr rather than timing out silently.
    pc_after = uc.reg_read(arm_const.UC_ARM_REG_PC) & ~1
    if max_instructions == 0 and pc_after != (halt_addr & ~1):
        raise RuntimeError(
            f"Unicorn execution did not reach halt address 0x{halt_addr:08x} "
            f"(stopped at PC=0x{pc_after:08x} after {elapsed_s:.3f}s, {counts[0]} insns)"
        )

    memory_reads: dict[str, bytes] = {}
    crc = 0
    if readback:
        for label, target, length in readback:
            addr = _resolve_addr(target, symbols)
            blob = bytes(uc.mem_read(addr, length))
            memory_reads[label] = blob
            crc = zlib.crc32(blob, crc)
    else:
        crc = zlib.crc32(struct.pack("<I", ret_val), 0)
    crc &= 0xFFFFFFFF

    total_insns, ls_insns, br_insns, simd_insns = counts
    other_insns = total_insns - ls_insns - br_insns - simd_insns

    return ArmRunResult(
        engine="unicorn-armv7",
        return_value=ret_val,
        instructions=total_insns,
        load_store_insns=ls_insns,
        branch_insns=br_insns,
        simd_dsp_insns=simd_insns,
        other_insns=other_insns,
        mem_reads=mem_stats[0] if track_mem else None,
        mem_writes=mem_stats[1] if track_mem else None,
        mem_read_bytes=mem_stats[2] if track_mem else None,
        mem_write_bytes=mem_stats[3] if track_mem else None,
        host_elapsed_s=elapsed_s,
        crc32=f"0x{crc:08x}",
        memory_reads=memory_reads,
        symbols=symbols,
        elf_sizes=sizes,
        stack_usage=su_list,
        peak_stack_bytes=peak_stack,
        elf_path=elf_path,
        asm_path=asm_path,
    )
