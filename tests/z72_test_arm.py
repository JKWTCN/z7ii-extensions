# SPDX-License-Identifier: MIT
"""ARM cross-compile, disassembly, symbol, and -fstack-usage helpers for Z7II tests."""

from __future__ import annotations

from dataclasses import dataclass
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
from typing import Iterable, Sequence

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent
SDK_DIR = REPO_ROOT / "extensions" / "sdk"
HOST_DIR = REPO_ROOT / "host"

SDK_INCLUDE_DIRS = (
    SDK_DIR / "abi",
    SDK_DIR / "core",
    SDK_DIR / "menu",
    SDK_DIR / "movie",
    SDK_DIR / "settings",
    SDK_DIR / "playback",
    SDK_DIR / "display",
    SDK_DIR / "network",
    SDK_DIR / "storage",
    SDK_DIR,
)

# Verified against LLVM 20.1.8 llvm-objdump Thumb-2 output (e.g. `mcr p15, #0x0, r0, c7, c6, #0x1`).
ARM_DCIMVAC_RE = r"\bmcr\s+p15,\s*#?(?:0x)?0,\s*\w+,\s*c7,\s*c6,\s*#?(?:0x)?1\b"
ARM_DCCMVAC_RE = r"\bmcr\s+p15,\s*#?(?:0x)?0,\s*\w+,\s*c7,\s*c10,\s*#?(?:0x)?1\b"
ARM_DCCMVAU_RE = r"\bmcr\s+p15,\s*#?(?:0x)?0,\s*\w+,\s*c7,\s*c11,\s*#?(?:0x)?1\b"
ARM_DCCIMVAC_RE = r"\bmcr\s+p15,\s*#?(?:0x)?0,\s*\w+,\s*c7,\s*c14,\s*#?(?:0x)?1\b"
ARM_ICIALLU_RE = r"\bmcr\s+p15,\s*#?(?:0x)?0,\s*\w+,\s*c7,\s*c1,\s*#?(?:0x)?0\b"
ARM_STMIA_RE = r"\bstm(?:ia)?(?:\.w)?\b"
ARM_LDMIA_RE = r"\bldm(?:ia)?(?:\.w)?\b"
ARM_STRB_RE = r"\bstrb(?:\.w)?\b"

_FUNC_HEADER_RE = re.compile(r"^[0-9a-fA-F]+\s+<([^>]+)>:\s*$")
_INSN_LINE_RE = re.compile(r"^\s*[0-9a-fA-F]+:\s+(?:[0-9a-fA-F]{2,8}\s+)+(.+?)\s*$")
_NM_LINE_RE = re.compile(r"^(?:([0-9a-fA-F]+)\s+)?([A-Za-z?])\s+(\S+)\s*$")


@dataclass(frozen=True)
class StackUsageEntry:
    function: str
    bytes: int
    qualifier: str
    location: str


@dataclass(frozen=True)
class ArmSymbol:
    name: str
    kind: str
    address: int | None


@dataclass(frozen=True)
class ArmCompileResult:
    command: tuple[str, ...]
    disassembly: str
    functions: dict[str, str]
    symbols: tuple[ArmSymbol, ...]
    stack_usage: dict[str, StackUsageEntry]
    stderr: str

    def function_disasm(self, name: str) -> str:
        if name not in self.functions:
            avail = ", ".join(sorted(self.functions)) or "(none)"
            raise KeyError(f"Function '{name}' not found in disassembly (available: {avail})")
        return self.functions[name]

    def instructions(self, func_name: str | None = None) -> list[str]:
        text = self.function_disasm(func_name) if func_name is not None else self.disassembly
        return extract_instructions(text)

    def find_instructions(self, pattern: str, func_name: str | None = None,
                          flags: int = re.IGNORECASE) -> list[str]:
        rx = re.compile(pattern, flags)
        return [insn for insn in self.instructions(func_name) if rx.search(insn)]

    def has_instruction(self, pattern: str, func_name: str | None = None,
                        flags: int = re.IGNORECASE) -> bool:
        return bool(self.find_instructions(pattern, func_name, flags=flags))

    def defined_symbols(self) -> set[str]:
        return {s.name for s in self.symbols if s.kind != "U" and not s.name.startswith("$")}

    def undefined_symbols(self) -> set[str]:
        return {s.name for s in self.symbols if s.kind == "U"}


def _exe_name(name: str) -> str:
    if os.name == "nt" and not name.lower().endswith(".exe"):
        return name + ".exe"
    return name


def _candidate_llvm_dirs() -> list[Path]:
    dirs: list[Path] = []
    env_bin = os.environ.get("Z72_LLVM_BIN")
    if env_bin:
        dirs.append(Path(env_bin))
    for which_name in ("clang", "llvm-objdump"):
        found = shutil.which(which_name)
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
        dirs.extend((Path("/usr/bin"), Path("/usr/local/bin"), Path("/opt/homebrew/opt/llvm/bin")))

    unique: list[Path] = []
    seen: set[str] = set()
    for d in dirs:
        key = str(d).lower() if os.name == "nt" else str(d)
        if key not in seen:
            seen.add(key)
            unique.append(d)
    return unique


def find_llvm_bin() -> Path:
    """Locate the directory containing clang, ld.lld, llvm-objdump, and llvm-nm."""
    required = (_exe_name("clang"), _exe_name("llvm-objdump"), _exe_name("llvm-nm"))
    for directory in _candidate_llvm_dirs():
        if directory.is_dir() and all((directory / tool).is_file() for tool in required):
            return directory
    searched = ", ".join(str(d) for d in _candidate_llvm_dirs())
    raise FileNotFoundError(
        f"Could not locate LLVM bin directory (need clang, llvm-objdump, llvm-nm). "
        f"Set Z72_LLVM_BIN or install LLVM. Searched: {searched}"
    )


def find_tool(name: str) -> Path:
    """Find a specific LLVM binary (e.g. 'clang', 'ld.lld', 'lld-link', 'llvm-objdump')."""
    llvm_bin = find_llvm_bin()
    candidate = llvm_bin / _exe_name(name)
    if candidate.is_file():
        return candidate
    found = shutil.which(name)
    if found:
        return Path(found)
    raise FileNotFoundError(f"LLVM tool '{name}' not found in {llvm_bin} or PATH")


def llvm_env(base_env: dict[str, str] | None = None) -> dict[str, str]:
    """Return an environment dictionary with LLVM bin prepended to PATH."""
    env = dict(os.environ if base_env is None else base_env)
    llvm_bin = str(find_llvm_bin())
    current = env.get("PATH", "")
    parts = [p for p in current.split(os.pathsep) if p]
    if not any(os.path.normcase(p) == os.path.normcase(llvm_bin) for p in parts):
        env["PATH"] = llvm_bin + (os.pathsep + current if current else "")
    return env


def parse_disassembly_by_function(disasm: str) -> dict[str, str]:
    """Split `llvm-objdump -d` text into per-function chunks keyed by symbol name."""
    functions: dict[str, list[str]] = {}
    current: str | None = None
    for line in disasm.splitlines():
        match = _FUNC_HEADER_RE.match(line)
        if match:
            current = match.group(1)
            functions.setdefault(current, []).append(line)
        elif current is not None:
            if line.startswith("Disassembly of section "):
                current = None
            else:
                functions[current].append(line)
    return {name: "\n".join(lines).rstrip() for name, lines in functions.items()}


def extract_instructions(disasm_text: str) -> list[str]:
    """Extract normalized `mnemonic operands` strings from `llvm-objdump -d` output."""
    out: list[str] = []
    for line in disasm_text.splitlines():
        match = _INSN_LINE_RE.match(line)
        if not match:
            continue
        body = match.group(1)
        if "@" in body:
            body = body.split("@", 1)[0]
        if ";" in body:
            body = body.split(";", 1)[0]
        body = re.sub(r"\s+", " ", body).strip()
        if body:
            out.append(body)
    return out


def parse_stack_usage(su_text: str) -> dict[str, StackUsageEntry]:
    """Parse Clang/GCC `-fstack-usage` (.su) output keyed by function name."""
    entries: dict[str, StackUsageEntry] = {}
    for raw in su_text.splitlines():
        line = raw.strip()
        if not line:
            continue
        parts = line.split("\t")
        if len(parts) < 3:
            continue
        loc_and_fn, bytes_str, qualifier = parts[0], parts[1], parts[2]
        # Format: path/to/file.c:line:col:func or path/to/file.c:line:func
        fn = loc_and_fn.rsplit(":", 1)[-1].strip()
        location = loc_and_fn.rsplit(":", 1)[0].strip()
        entries[fn] = StackUsageEntry(
            function=fn,
            bytes=int(bytes_str.strip()),
            qualifier=qualifier.strip(),
            location=location,
        )
    return entries


def parse_nm(nm_text: str) -> list[ArmSymbol]:
    """Parse `llvm-nm` output into structured ArmSymbol entries."""
    symbols: list[ArmSymbol] = []
    for raw in nm_text.splitlines():
        match = _NM_LINE_RE.match(raw.strip())
        if not match:
            continue
        addr_s, kind, name = match.groups()
        symbols.append(ArmSymbol(name=name, kind=kind, address=int(addr_s, 16) if addr_s else None))
    return symbols


def _default_target_config(target: str) -> tuple[str, tuple[Path, ...], tuple[str, ...], tuple[str, ...]]:
    if target == "main":
        return ("cortex-a9", SDK_INCLUDE_DIRS, (), ("-fPIC",))
    if target == "slave":
        return ("cortex-a7", SDK_INCLUDE_DIRS, ("Z72_SUBJECT_AF_SLAVE",), ("-fPIC",))
    if target == "card_host":
        return (
            "cortex-a7",
            (SDK_DIR / "abi", SDK_DIR / "menu", SDK_DIR / "core", SDK_DIR / "settings",
             SDK_DIR / "storage", HOST_DIR, REPO_ROOT / "tools" / "usb_gdb", SDK_DIR),
            ("Z72_CARD_LOADER", "Z72_CARD_DUAL_PRIVATE", "Z72_CARD_DEV_PAIR"),
            ("-fPIC",),
        )
    if target == "card_slave":
        return (
            "cortex-a7",
            (HOST_DIR, SDK_DIR / "abi", SDK_DIR),
            (),
            ("-fPIC",),
        )
    if target == "aux":
        return ("arm926ej-s", (SDK_DIR / "abi", SDK_DIR / "network", SDK_DIR / "storage", SDK_DIR), (), ("-fno-pic",))
    raise ValueError(f"Unknown Z7II ARM target preset '{target}' (expected main|slave|card_host|card_slave|aux)")


def compile_arm_object(
    source_or_code: str | Path,
    *,
    is_code: bool = False,
    target: str = "slave",
    cpu: str | None = None,
    thumb: bool = True,
    opt: str = "-Os",
    include_dirs: Iterable[str | Path] = (),
    defines: Iterable[str] = (),
    extra_flags: Sequence[str] = (),
    stack_usage: bool = True,
    werror: bool = True,
) -> ArmCompileResult:
    """Compile a C file or snippet with exact Z7II ARM flags and inspect objdump/nm/stack-usage."""
    clang = find_tool("clang")
    objdump = find_tool("llvm-objdump")
    nm = find_tool("llvm-nm")

    preset_cpu, preset_inc, preset_defs, preset_flags = _default_target_config(target)
    use_cpu = cpu or preset_cpu

    # Caller-provided include_dirs are placed first so tests can override headers cleanly.
    all_includes = [Path(p) for p in include_dirs] + list(preset_inc)
    all_defines = [*preset_defs, *defines]

    with tempfile.TemporaryDirectory(prefix="z72-arm-test-") as tmp:
        work = Path(tmp)
        if is_code:
            src_path = work / "snippet.c"
            src_path.write_text(str(source_or_code), encoding="utf-8")
        else:
            src_path = Path(source_or_code)
            if not src_path.is_absolute():
                src_path = (REPO_ROOT / src_path).resolve()

        obj_path = work / "unit.o"
        cmd = [
            str(clang),
            "--target=arm-none-eabi",
            f"-mcpu={use_cpu}",
            "-mthumb" if thumb else "-marm",
            "-mfloat-abi=soft",
            opt,
            *preset_flags,
            "-fvisibility=hidden",
            "-ffreestanding",
            "-fno-builtin",
            "-fno-unwind-tables",
            "-fno-asynchronous-unwind-tables",
            "-fno-stack-protector",
            "-Wall",
            "-Wextra",
        ]
        if werror:
            cmd.append("-Werror")
        if stack_usage:
            cmd.append("-fstack-usage")
        for inc in all_includes:
            cmd.append(f"-I{inc}")
        for d in all_defines:
            cmd.append(f"-D{d}")
        cmd.extend(extra_flags)
        cmd.extend(["-c", str(src_path), "-o", str(obj_path)])

        proc = subprocess.run(cmd, capture_output=True, text=True)
        if proc.returncode != 0:
            raise RuntimeError(
                f"ARM compile failed (rc={proc.returncode}): {' '.join(cmd)}\n"
                f"{proc.stdout}{proc.stderr}"
            )

        disasm_full = subprocess.run(
            [str(objdump), "-d", str(obj_path)],
            capture_output=True,
            text=True,
            check=True,
        ).stdout

        nm_out = subprocess.run(
            [str(nm), str(obj_path)],
            capture_output=True,
            text=True,
            check=True,
        ).stdout

        su_map: dict[str, StackUsageEntry] = {}
        su_path = obj_path.with_suffix(".su")
        if stack_usage and su_path.is_file():
            su_map = parse_stack_usage(su_path.read_text(encoding="utf-8", errors="replace"))

        return ArmCompileResult(
            command=tuple(cmd),
            disassembly=disasm_full,
            functions=parse_disassembly_by_function(disasm_full),
            symbols=tuple(parse_nm(nm_out)),
            stack_usage=su_map,
            stderr=proc.stderr,
        )
