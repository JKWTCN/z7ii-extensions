# SPDX-License-Identifier: MIT
"""Shared host-C wrapper, line-preserving transform, and coverage manifest helpers."""

from __future__ import annotations

from collections.abc import Callable, Iterable, Sequence
from contextlib import contextmanager
import difflib
import json
import os
from pathlib import Path
import re
import shutil
import tempfile
import threading
import time
from typing import Any, Iterator

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent

COVERAGE_ENV_VAR = "Z72_COVERAGE_DIR"
MANIFEST_FILENAME = "manifest.json"
PY_COVERAGE_FILENAME = "py_coverage.json"

_INPROC_LOCK = threading.Lock()

_DEFINE_RE = re.compile(r"^([ \t]*#[ \t]*define[ \t]+)([A-Za-z_][A-Za-z0-9_]*)\b")
_ASM_KEYWORDS = ("__asm__", "__asm", "asm")
_ASM_QUALIFIERS = ("__volatile__", "volatile", "__inline__", "inline", "goto")

# Python files tracked by stdlib trace coverage when running tooling tests.
PY_TRACE_TARGETS = (
    "extensions/build_modules.py",
    "tools/dev_cli.py",
    "tools/build_ad_card_host.py",
    "tools/coverage_report.py",
)
PY_TRACE_PREFIXES = (
    "extensions/tools/",
)

TransformItem = tuple[str, str] | Callable[[str], str]


def resolve_coverage_dir(coverage_dir: Path | str | None = None) -> Path | None:
    """Return resolved active coverage directory, or None when coverage is disabled."""
    raw = str(coverage_dir) if coverage_dir is not None else os.environ.get(COVERAGE_ENV_VAR, "")
    raw = raw.strip()
    if not raw:
        return None
    return Path(raw).resolve()


def _empty_manifest() -> dict[str, Any]:
    return {
        "version": 1,
        "binaries": [],
        "wrapper_map": {},
        "wrappers": [],
    }


def _atomic_write_json(path: Path, data: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=f".{path.name}.", suffix=".tmp", dir=str(path.parent))
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as fh:
            json.dump(data, fh, indent=2, sort_keys=True)
            fh.write("\n")
            fh.flush()
            os.fsync(fh.fileno())
        os.replace(tmp_name, path)
    except Exception:
        try:
            os.unlink(tmp_name)
        except OSError:
            pass
        raise


@contextmanager
def _file_lock(lock_path: Path) -> Iterator[None]:
    """Cross-platform advisory lock for manifest / py_coverage updates."""
    lock_path.parent.mkdir(parents=True, exist_ok=True)
    with _INPROC_LOCK:
        if os.name == "posix":
            import fcntl

            with lock_path.open("a+", encoding="utf-8") as fh:
                fcntl.flock(fh.fileno(), fcntl.LOCK_EX)
                try:
                    yield
                finally:
                    fcntl.flock(fh.fileno(), fcntl.LOCK_UN)
        else:
            # Best-effort exclusive lock file with retry on Windows.
            token_path = lock_path.with_suffix(lock_path.suffix + ".held")
            acquired = False
            deadline = time.monotonic() + 30.0
            while time.monotonic() < deadline:
                try:
                    fd = os.open(str(token_path), os.O_CREAT | os.O_EXCL | os.O_WRONLY)
                    os.close(fd)
                    acquired = True
                    break
                except FileExistsError:
                    time.sleep(0.02)
            try:
                yield
            finally:
                if acquired:
                    try:
                        token_path.unlink()
                    except OSError:
                        pass


def init_coverage_dir(coverage_dir: Path | str) -> Path:
    """Create and clear <cov_dir>/{profraw,bin,wrappers,py_trace_site,manifest.json,py_coverage.json}."""
    cov_dir = Path(coverage_dir).resolve()
    cov_dir.mkdir(parents=True, exist_ok=True)
    for sub in ("profraw", "bin", "wrappers", "py_trace_site"):
        sub_path = cov_dir / sub
        if sub_path.exists():
            shutil.rmtree(sub_path)
        sub_path.mkdir(parents=True, exist_ok=True)
    _atomic_write_json(cov_dir / MANIFEST_FILENAME, _empty_manifest())
    _atomic_write_json(cov_dir / PY_COVERAGE_FILENAME, {"version": 1, "files": {}})
    write_py_trace_sitecustomize(cov_dir)
    return cov_dir


def _load_manifest_unlocked(manifest_path: Path) -> dict[str, Any]:
    if not manifest_path.is_file():
        return _empty_manifest()
    try:
        data = json.loads(manifest_path.read_text(encoding="utf-8"))
        if isinstance(data, dict):
            data.setdefault("version", 1)
            data.setdefault("binaries", [])
            data.setdefault("wrapper_map", {})
            data.setdefault("wrappers", [])
            return data
    except (OSError, json.JSONDecodeError):
        pass
    return _empty_manifest()


def compress_line_map(gen_to_orig: Sequence[int | None]) -> list[list[int]]:
    """Compress 1-indexed gen_to_orig (index 0 unused or passed as 0-based list) into [gen_start, orig_start, count]."""
    runs: list[list[int]] = []
    for gen_idx, orig_line in enumerate(gen_to_orig, start=1):
        if orig_line is None or orig_line <= 0:
            continue
        if runs and runs[-1][0] + runs[-1][2] == gen_idx and runs[-1][1] + runs[-1][2] == orig_line:
            runs[-1][2] += 1
        else:
            runs.append([gen_idx, orig_line, 1])
    return runs


def expand_line_map(runs: Sequence[Sequence[int]]) -> dict[int, int]:
    """Expand compressed [gen_start, orig_start, count] runs into {gen_line: orig_line}."""
    mapping: dict[int, int] = {}
    for run in runs:
        if len(run) != 3:
            continue
        g_start, o_start, count = int(run[0]), int(run[1]), int(run[2])
        for i in range(count):
            mapping[g_start + i] = o_start + i
    return mapping


def record_binary(bin_path: Path | str, coverage_dir: Path | str | None = None) -> None:
    """Register an instrumented test binary in <coverage_dir>/manifest.json."""
    cov_dir = resolve_coverage_dir(coverage_dir)
    if cov_dir is None:
        return
    resolved = str(Path(bin_path).resolve())
    manifest_path = cov_dir / MANIFEST_FILENAME
    lock_path = cov_dir / ".manifest.lock"
    with _file_lock(lock_path):
        data = _load_manifest_unlocked(manifest_path)
        bins: list[str] = data["binaries"]
        if resolved not in bins:
            bins.append(resolved)
        _atomic_write_json(manifest_path, data)


def record_wrapper(
    generated_path: Path | str,
    repo_rel_path: str,
    coverage_dir: Path | str | None = None,
    *,
    strip_asm: bool = False,
    guard_macros: Iterable[str] = (),
    emit_line_directives: bool = True,
    line_map_runs: Sequence[Sequence[int]] | None = None,
) -> None:
    """Record a generated wrapper -> real repo path mapping (and optional line_map) atomically."""
    cov_dir = resolve_coverage_dir(coverage_dir)
    if cov_dir is None:
        return
    gen_resolved = str(Path(generated_path).resolve())
    gen_real = str(Path(os.path.realpath(generated_path)))
    rel_posix = repo_rel_path.replace("\\", "/")
    manifest_path = cov_dir / MANIFEST_FILENAME
    lock_path = cov_dir / ".manifest.lock"
    with _file_lock(lock_path):
        data = _load_manifest_unlocked(manifest_path)
        wmap: dict[str, str] = data["wrapper_map"]
        wmap[gen_resolved] = rel_posix
        if gen_real != gen_resolved:
            wmap[gen_real] = rel_posix
        wrappers: list[dict[str, Any]] = data["wrappers"]
        entry: dict[str, Any] = {
            "generated": gen_resolved,
            "realpath": gen_real,
            "source": rel_posix,
            "strip_asm": bool(strip_asm),
            "guard_macros": list(guard_macros),
            "emit_line_directives": bool(emit_line_directives),
        }
        if line_map_runs is not None:
            entry["line_map"] = [list(r) for r in line_map_runs]
        # Update existing record for the same generated path if present.
        for idx, prev in enumerate(wrappers):
            if prev.get("generated") == gen_resolved:
                wrappers[idx] = entry
                break
        else:
            wrappers.append(entry)
        _atomic_write_json(manifest_path, data)


def merge_py_coverage(
    file_counts: dict[str, dict[str, int]],
    coverage_dir: Path | str | None = None,
) -> None:
    """Atomically merge Python line execution counts into <coverage_dir>/py_coverage.json."""
    cov_dir = resolve_coverage_dir(coverage_dir)
    if cov_dir is None or not file_counts:
        return
    out_path = cov_dir / PY_COVERAGE_FILENAME
    lock_path = cov_dir / ".py_cov.lock"
    with _file_lock(lock_path):
        data: dict[str, Any] = {"version": 1, "files": {}}
        if out_path.is_file():
            try:
                loaded = json.loads(out_path.read_text(encoding="utf-8"))
                if isinstance(loaded, dict) and isinstance(loaded.get("files"), dict):
                    data = loaded
            except (OSError, json.JSONDecodeError):
                pass
        files: dict[str, dict[str, int]] = data["files"]
        for rel_path, counts in file_counts.items():
            norm = rel_path.replace("\\", "/")
            dst = files.setdefault(norm, {})
            for lineno_str, hit_count in counts.items():
                key = str(int(lineno_str))
                dst[key] = int(dst.get(key, 0)) + int(hit_count)
        _atomic_write_json(out_path, data)


def _is_ident_char(ch: str) -> bool:
    return ch.isalnum() or ch == "_"


def strip_inline_asm(text: str) -> str:
    """Replace C inline asm statements with ((void)0), preserving exact newline count.

    Skips comments, string/char literals, and `register ... __asm__("r0")` bindings.
    """
    n = len(text)
    out: list[str] = []
    i = 0
    prev_token = ""
    stmt_saw_register = False

    while i < n:
        ch = text[i]
        # Line comment
        if ch == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            if j == -1:
                out.append(text[i:])
                break
            out.append(text[i:j])
            i = j
            continue
        # Block comment
        if ch == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            end = n if j == -1 else j + 2
            out.append(text[i:end])
            i = end
            continue
        # String or char literal
        if ch in ('"', "'"):
            quote = ch
            j = i + 1
            while j < n:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == quote:
                    j += 1
                    break
                j += 1
            out.append(text[i:j])
            prev_token = quote
            i = j
            continue
        # Identifier / keyword
        if ch.isalpha() or ch == "_":
            j = i + 1
            while j < n and _is_ident_char(text[j]):
                j += 1
            word = text[i:j]
            if word in _ASM_KEYWORDS and not stmt_saw_register:
                # Look ahead past whitespace and optional qualifiers for '('
                k = j
                while True:
                    while k < n and text[k] in " \t\r\n\\":
                        if text[k] == "\\" and k + 1 < n and text[k + 1] == "\n":
                            k += 2
                        elif text[k] == "\\":
                            break
                        else:
                            k += 1
                    if k < n and (text[k].isalpha() or text[k] == "_"):
                        q = k + 1
                        while q < n and _is_ident_char(text[q]):
                            q += 1
                        qual = text[k:q]
                        if qual in _ASM_QUALIFIERS:
                            k = q
                            continue
                    break
                # Only treat as inline asm statement when followed by '(' and not a register var binding.
                if k < n and text[k] == "(" and prev_token not in ("register",):
                    # Also ensure prev_token wasn't an identifier of a variable declaration
                    # (statement starts follow ; { } : ) or control keywords like else/do/then).
                    is_stmt_ctx = (
                        prev_token in ("", ";", "{", "}", ":", ")", "\n", "else", "do")
                        or prev_token.startswith("#")
                    )
                    if is_stmt_ctx:
                        depth = 0
                        m = k
                        while m < n:
                            c = text[m]
                            if c == "/" and m + 1 < n and text[m + 1] == "/":
                                nl = text.find("\n", m)
                                m = n if nl == -1 else nl + 1
                                continue
                            if c == "/" and m + 1 < n and text[m + 1] == "*":
                                cl = text.find("*/", m + 2)
                                m = n if cl == -1 else cl + 2
                                continue
                            if c in ('"', "'"):
                                qc = c
                                m += 1
                                while m < n:
                                    if text[m] == "\\":
                                        m += 2
                                        continue
                                    if text[m] == qc:
                                        m += 1
                                        break
                                    m += 1
                                continue
                            if c == "(":
                                depth += 1
                            elif c == ")":
                                depth -= 1
                                if depth == 0:
                                    m += 1
                                    break
                            m += 1
                        if depth == 0:
                            orig_span = text[i:m]
                            nl_count = orig_span.count("\n")
                            if nl_count == 0:
                                out.append("((void)0)")
                            else:
                                # Preserve backslash continuations inside macro definitions.
                                span_lines = orig_span.splitlines()
                                had_cont = any(ln.rstrip().endswith("\\") for ln in span_lines[:-1])
                                if had_cont:
                                    out.append("((void)0)" + " \\\n" * nl_count)
                                else:
                                    out.append("((void)0)" + "\n" * nl_count)
                            i = m
                            prev_token = ")"
                            continue
            if word == "register":
                stmt_saw_register = True
            prev_token = word
            out.append(word)
            i = j
            continue

        if ch in (";", "{", "}"):
            stmt_saw_register = False
            prev_token = ch
        elif ch == "\\" and i + 1 < n and text[i + 1] == "\n":
            pass
        elif not ch.isspace():
            prev_token = ch
        out.append(ch)
        i += 1

    result = "".join(out)
    assert result.count("\n") == text.count("\n"), "strip_inline_asm must preserve newline count"
    return result


def _compute_line_map_from_diff(orig_lines: Sequence[str], new_lines: Sequence[str]) -> list[int | None]:
    """Fallback line mapping when a callable transform alters line counts."""
    mapping: list[int | None] = [None] * len(new_lines)
    sm = difflib.SequenceMatcher(a=orig_lines, b=new_lines, autojunk=False)
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag == "equal":
            for k in range(j2 - j1):
                mapping[j1 + k] = i1 + k + 1
        elif tag == "replace":
            span_orig = i2 - i1
            span_new = j2 - j1
            if span_orig == span_new:
                for k in range(span_new):
                    mapping[j1 + k] = i1 + k + 1
            elif span_orig > 0:
                for k in range(span_new):
                    mapping[j1 + k] = i1 + min(k, span_orig - 1) + 1
    return mapping


def _apply_guard_macros(
    lines: list[str],
    gen_to_orig: list[int | None],
    guard_macros: set[str],
    *,
    real_abs_posix: str,
    emit_line_directives: bool,
) -> tuple[list[str], list[int | None]]:
    """Wrap matching #define MACRO blocks (including backslash continuations) with #ifndef MACRO."""
    if not guard_macros:
        return lines, gen_to_orig
    out_lines: list[str] = []
    out_map: list[int | None] = []
    i = 0
    total = len(lines)
    while i < total:
        line = lines[i]
        m = _DEFINE_RE.match(line)
        if m and m.group(2) in guard_macros:
            macro = m.group(2)
            # Collect full continued #define block.
            end = i
            while end < total:
                stripped = lines[end].rstrip("\r\n")
                if stripped.rstrip().endswith("\\") and end + 1 < total:
                    end += 1
                else:
                    break
            block_orig_start = gen_to_orig[i]
            block_orig_end = gen_to_orig[end]
            out_lines.append(f"#ifndef {macro}\n")
            out_map.append(None)
            if emit_line_directives and block_orig_start is not None:
                out_lines.append(f'#line {block_orig_start} "{real_abs_posix}"\n')
                out_map.append(None)
            for k in range(i, end + 1):
                out_lines.append(lines[k])
                out_map.append(gen_to_orig[k])
            if not out_lines[-1].endswith("\n"):
                out_lines[-1] += "\n"
            out_lines.append("#endif\n")
            out_map.append(None)
            if emit_line_directives and block_orig_end is not None and end + 1 < total:
                next_orig = gen_to_orig[end + 1] or (block_orig_end + 1)
                out_lines.append(f'#line {next_orig} "{real_abs_posix}"\n')
                out_map.append(None)
            i = end + 1
            continue
        out_lines.append(line)
        out_map.append(gen_to_orig[i])
        i += 1
    return out_lines, out_map


def write_wrapped_source(
    repo_rel_path: str | Path,
    out_path: str | Path,
    transforms: Sequence[TransformItem] = (),
    coverage_dir: Path | str | None = None,
    *,
    strip_asm: bool = False,
    guard_macros: Iterable[str] = (),
    emit_line_directives: bool = True,
) -> Path:
    """Materialize a wrapped copy of a repo C/H source with exact line attribution.

    - Tuple transforms `(old, new)` preserve exact newline count (raises ValueError on mismatch).
    - `strip_asm=True` replaces ARM inline asm statements with `((void)0)` while preserving exact newline count.
    - `guard_macros` wraps `#define MACRO` blocks in `#ifndef MACRO ... #endif` (and records an exact
      physical-to-original `line_map` in `manifest.json` because Clang/llvm-cov tracks physical line
      numbers rather than `#line` presumed locations).
    - `emit_line_directives=True` emits `#line` directives pointing at the real absolute file path
      so compiler diagnostics and `__LINE__` also report the original source location.
    """
    rel_str = Path(repo_rel_path).as_posix() if isinstance(repo_rel_path, Path) else str(repo_rel_path).replace("\\", "/")
    rel_path = Path(rel_str)
    if rel_path.is_absolute():
        real_path = rel_path.resolve()
        try:
            rel_str = real_path.relative_to(REPO_ROOT).as_posix()
        except ValueError:
            rel_str = real_path.as_posix()
    else:
        real_path = (REPO_ROOT / rel_path).resolve()

    orig_raw = real_path.read_text(encoding="utf-8")
    orig_text = orig_raw.replace("\r\n", "\n").replace("\r", "\n")
    orig_nl_count = orig_text.count("\n")
    text = orig_text

    line_count_preserved = True
    for item in transforms:
        if callable(item):
            before = text
            text = item(text).replace("\r\n", "\n").replace("\r", "\n")
            if text.count("\n") != before.count("\n"):
                line_count_preserved = False
        else:
            old, new = item
            old_n = old.replace("\r\n", "\n").replace("\r", "\n")
            new_n = new.replace("\r\n", "\n").replace("\r", "\n")
            if old_n.count("\n") != new_n.count("\n"):
                raise ValueError(
                    f"Transform on {rel_str} changes newline count "
                    f"({old_n.count(chr(10))} -> {new_n.count(chr(10))}); "
                    "keep transforms line-count-preserving."
                )
            text = text.replace(old_n, new_n)

    if strip_asm:
        text = strip_inline_asm(text)

    if line_count_preserved:
        assert text.count("\n") == orig_nl_count, (
            f"Wrapped transform altered newline count for {rel_str}: "
            f"{orig_nl_count} -> {text.count(chr(10))}"
        )

    lines = text.splitlines(keepends=True)
    if line_count_preserved:
        gen_to_orig: list[int | None] = list(range(1, len(lines) + 1))
    else:
        gen_to_orig = _compute_line_map_from_diff(
            orig_text.splitlines(keepends=True),
            lines,
        )

    real_abs_posix = real_path.as_posix()
    macro_set = {m.strip() for m in guard_macros if m and m.strip()}
    if macro_set:
        lines, gen_to_orig = _apply_guard_macros(
            lines,
            gen_to_orig,
            macro_set,
            real_abs_posix=real_abs_posix,
            emit_line_directives=emit_line_directives,
        )

    if emit_line_directives:
        lines = [f'#line 1 "{real_abs_posix}"\n', *lines]
        gen_to_orig = [None, *gen_to_orig]

    final_text = "".join(lines)
    if not emit_line_directives and not macro_set and line_count_preserved:
        assert final_text.count("\n") == orig_nl_count, (
            f"Line count mismatch for {rel_str}: {orig_nl_count} -> {final_text.count(chr(10))}"
        )

    out = Path(out_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(final_text, encoding="utf-8", newline="\n")

    line_map_runs = compress_line_map(gen_to_orig)
    record_wrapper(
        out,
        rel_str,
        coverage_dir=coverage_dir,
        strip_asm=strip_asm,
        guard_macros=sorted(macro_set),
        emit_line_directives=emit_line_directives,
        line_map_runs=line_map_runs,
    )
    return out.resolve()


_SITECUSTOMIZE_CODE = r'''# SPDX-License-Identifier: MIT
"""Auto-generated coverage trace hook for Z7II Python tooling tests."""
from __future__ import annotations

import atexit
import os
from pathlib import Path
import sys
import trace

if os.environ.get("Z72_PY_TRACE") == "1" and os.environ.get("Z72_COVERAGE_DIR"):
    _COV_DIR = Path(os.environ["Z72_COVERAGE_DIR"]).resolve()
    _REPO_ROOT = Path(os.environ.get("Z72_REPO_ROOT", "")).resolve()
    if str(_REPO_ROOT / "tests") not in sys.path:
        sys.path.insert(0, str(_REPO_ROOT / "tests"))

    _TARGETS = {
        "extensions/build_modules.py",
        "tools/dev_cli.py",
        "tools/build_ad_card_host.py",
        "tools/coverage_report.py",
    }
    _PREFIXES = ("extensions/tools/",)

    _TRACER = trace.Trace(
        count=True,
        trace=False,
        ignoredirs=[sys.prefix, sys.exec_prefix],
    )
    # Activate tracing on current and subsequent frames via trace.Trace's localtrace/globaltrace.
    sys.settrace(_TRACER.globaltrace)
    import threading
    threading.settrace(_TRACER.globaltrace)

    def _flush_trace() -> None:
        sys.settrace(None)
        threading.settrace(None)
        results = _TRACER.results()
        counts: dict[str, dict[str, int]] = {}
        for (filename, lineno), hit in results.counts.items():
            if not filename or hit <= 0:
                continue
            try:
                p = Path(filename).resolve()
                rel = p.relative_to(_REPO_ROOT).as_posix()
            except (OSError, ValueError):
                continue
            if rel in _TARGETS or any(rel.startswith(pfx) for pfx in _PREFIXES):
                bucket = counts.setdefault(rel, {})
                k = str(int(lineno))
                bucket[k] = bucket.get(k, 0) + int(hit)
        if counts:
            try:
                import z72_host_harness
                z72_host_harness.merge_py_coverage(counts, coverage_dir=_COV_DIR)
            except Exception:
                pass

    atexit.register(_flush_trace)
'''


def write_py_trace_sitecustomize(coverage_dir: Path | str) -> Path:
    """Write sitecustomize.py under <coverage_dir>/py_trace_site for stdlib trace capture."""
    cov_dir = Path(coverage_dir).resolve()
    site_dir = cov_dir / "py_trace_site"
    site_dir.mkdir(parents=True, exist_ok=True)
    sc_path = site_dir / "sitecustomize.py"
    sc_path.write_text(_SITECUSTOMIZE_CODE, encoding="utf-8", newline="\n")
    return site_dir
