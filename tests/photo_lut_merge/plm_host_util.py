# SPDX-License-Identifier: MIT
"""Shared write_wrapped_source host-C runner helpers for photo_lut_merge tests."""

from __future__ import annotations

from collections.abc import Sequence
from dataclasses import dataclass
import os
from pathlib import Path
import re
import sys
import tempfile
import time
import uuid

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402
import z72_host_harness  # noqa: E402


@dataclass(frozen=True)
class WrappedFileSpec:
    """Line-attributed wrapped copy of a repository source or header."""

    repo_rel_path: str
    dest_name: str
    transforms: Sequence[z72_host_harness.TransformItem] = ()
    strip_asm: bool = False
    guard_macros: Sequence[str] = ()
    emit_line_directives: bool = True


def _unique_tag(stem: str) -> str:
    return f"{os.getpid()}_{time.monotonic_ns()}_{uuid.uuid4().hex[:8]}_{stem}"


def keep_only_spans(src: str, spans: Sequence[tuple[int, int]]) -> str:
    """Blank everything outside sorted char spans while preserving exact newline count."""
    merged: list[tuple[int, int]] = []
    for start, end in sorted(spans):
        if start < 0 or end <= start:
            continue
        if merged and start <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(merged[-1][1], end))
        else:
            merged.append((start, end))
    out: list[str] = []
    cursor = 0
    for start, end in merged:
        out.append("\n" * src[cursor:start].count("\n"))
        out.append(src[start:end])
        cursor = end
    out.append("\n" * src[cursor:].count("\n"))
    result = "".join(out)
    assert result.count("\n") == src.count("\n")
    return result


def keep_only_regexes(src: str, patterns: Sequence[str]) -> str:
    """Keep only regex-matched function blocks at their exact original line numbers."""
    spans: list[tuple[int, int]] = []
    for pat in patterns:
        m = re.search(pat, src, re.DOTALL)
        if m is None:
            raise ValueError(f"Pattern not found while slicing source: {pat!r}")
        spans.append((m.start(), m.end()))
    return keep_only_spans(src, spans)


def rewrite_regex_preserve_lines(src: str, pattern: str, repl: str | object) -> str:
    """Apply re.sub while padding each replacement with newlines to preserve exact line count."""

    def _wrap(m: re.Match[str]) -> str:
        orig = m.group(0)
        new = repl(m) if callable(repl) else m.expand(str(repl))
        orig_nl = orig.count("\n")
        new_nl = new.count("\n")
        if orig_nl > new_nl:
            return new + ("\n" * (orig_nl - new_nl))
        if new_nl > orig_nl:
            return new.replace("\n", " ", new_nl - orig_nl)
        return new

    return re.sub(pattern, _wrap, src, flags=re.DOTALL)


def run_wrapped_host_c(
    code: str,
    name: str,
    *,
    wrapped_files: Sequence[WrappedFileSpec] = (),
    stubs: dict[str, str] | None = None,
    include_dirs: Sequence[Path | str] = (),
    defines: Sequence[str] = (),
    flags: Sequence[str] = (),
    timeout: int = 30,
) -> tuple[bool, str]:
    """Compile and execute a host C test with wrapped real repo sources and non-ghost stubs."""
    toolchain = run_tests.detect_host_toolchain(default_arch="i686")
    cov_dir = z72_host_harness.resolve_coverage_dir()
    with tempfile.TemporaryDirectory(prefix=f"z72-plm-{name}-") as td:
        tmp = Path(td)
        wrap_dir = (
            cov_dir / "wrappers" / _unique_tag(name)
            if cov_dir is not None
            else tmp / "wrap"
        )
        wrap_dir.mkdir(parents=True, exist_ok=True)

        if stubs:
            for rel_name, content in stubs.items():
                dest = tmp / rel_name
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_text(content, encoding="utf-8")

        for spec in wrapped_files:
            z72_host_harness.write_wrapped_source(
                spec.repo_rel_path,
                wrap_dir / spec.dest_name,
                transforms=spec.transforms,
                coverage_dir=cov_dir,
                strip_asm=spec.strip_asm,
                guard_macros=spec.guard_macros,
                emit_line_directives=spec.emit_line_directives,
            )

        directives = [
            f"/* z72-test: include={wrap_dir} */",
            f"/* z72-test: include={tmp} */",
        ]
        for d in include_dirs:
            directives.append(f"/* z72-test: include={d} */")
        for df in defines:
            directives.append(f"/* z72-test: define={df} */")
        for fl in flags:
            directives.append(f"/* z72-test: flags={fl} */")

        src = tmp / f"{name}.c"
        src.write_text("\n".join(directives) + "\n" + code, encoding="utf-8")
        shim_cache = (
            run_tests.WindowsUcrtShimCache(toolchain, tmp)
            if toolchain.kind == "llvm-ucrt"
            else None
        )
        ok, _dt, out = run_tests.run_c_test(
            src, toolchain, shim_cache, tmp, timeout=timeout, arch_override="i686"
        )
        return ok, out
