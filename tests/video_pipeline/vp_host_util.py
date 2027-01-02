# SPDX-License-Identifier: MIT
"""Shared preprocessing and host-C execution helper for video-pipeline tests."""

from __future__ import annotations

from collections.abc import Iterable, Sequence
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


def rewrite_task_wake_h(src: str) -> str:
    """Redirect hardcoded ARM function pointer casts in task_wake.h to harness_call()."""
    return re.sub(
        r"\(\(([^()]+?\(\*\)\([^()]*\))\)(0x10[0-9a-fA-F]+u?)\)",
        r"((\1)harness_call(\2))",
        src,
    )


def strip_arm_asm(src: str) -> str:
    """Neutralize ARM-only inline asm (dmb/dsb) while preserving exact newline count."""

    def _repl(m: re.Match[str]) -> str:
        return "__atomic_thread_fence(__ATOMIC_SEQ_CST);" + ("\n" * m.group(0).count("\n"))

    return re.sub(
        r'__asm__\s+volatile\s*\(\s*"(?:dsb|dmb)[^"]*"\s*:::\s*"memory"\s*\)\s*;',
        _repl,
        src,
    )


def rewrite_naked_functions(src: str, names: Iterable[str]) -> str:
    """Replace ARM-only __attribute__((naked)) function bodies with line-preserving host stubs."""
    for name in names:
        pat = re.compile(
            r"((?:static\s+)?(?:__attribute__\s*\(\([^)]*naked[^)]*\)\)\s+)?[a-zA-Z0-9_\s\*]*?\b"
            + re.escape(name)
            + r"\s*\([^)]*\)\s*)\{",
            re.S,
        )
        m = pat.search(src)
        if not m:
            continue
        # Scan for matching closing brace outside string literals.
        idx = m.end()
        depth = 1
        in_str = False
        esc = False
        while idx < len(src) and depth > 0:
            ch = src[idx]
            if in_str:
                if esc:
                    esc = False
                elif ch == "\\":
                    esc = True
                elif ch == '"':
                    in_str = False
            else:
                if ch == '"':
                    in_str = True
                elif ch == "{":
                    depth += 1
                elif ch == "}":
                    depth -= 1
            idx += 1
        sig = re.sub(r"__attribute__\s*\(\([^)]*naked[^)]*\)\)", "", m.group(1))
        ret_void = bool(re.search(r"\bvoid\s+" + re.escape(name) + r"\b", sig))
        body = "{ }" if ret_void else "{ return 0; }"
        orig_span = src[m.start() : idx]
        orig_nl = orig_span.count("\n")
        new_span = sig + body
        new_nl = new_span.count("\n")
        if orig_nl > new_nl:
            new_span = sig + body + ("\n" * (orig_nl - new_nl))
        elif new_nl > orig_nl:
            # Collapse whitespace newlines inside sig only if needed to preserve exact line count.
            excess = new_nl - orig_nl
            new_span = new_span.replace("\n", " ", excess)
        src = src[: m.start()] + new_span + src[idx:]
    return src


def _wrap_repo_file(
    spec: WrappedFileSpec,
    wrap_dir: Path,
    cov_dir: Path | None,
) -> Path:
    return z72_host_harness.write_wrapped_source(
        spec.repo_rel_path,
        wrap_dir / spec.dest_name,
        transforms=spec.transforms,
        coverage_dir=cov_dir,
        strip_asm=spec.strip_asm,
        guard_macros=spec.guard_macros,
        emit_line_directives=spec.emit_line_directives,
    )


def run_plugin_harness(
    files_to_copy: dict[str, tuple[str, list[tuple[str, str]]]],
    harness_path: Path,
    *,
    wrapped_files: Sequence[WrappedFileSpec] = (),
    extra_headers: dict[str, str] | None = None,
    extra_srcs: tuple[str, ...] = (),
    defines: tuple[str, ...] = (),
    timeout: int = 30,
) -> tuple[bool, str]:
    """Wrap real plugin files via write_wrapped_source with line attribution and run host C test."""
    toolchain = run_tests.detect_host_toolchain(default_arch="i686")
    cov_dir = z72_host_harness.resolve_coverage_dir()
    with tempfile.TemporaryDirectory(prefix="z72-vp-host-") as tmp:
        work = Path(tmp)
        wrap_dir = (
            cov_dir / "wrappers" / _unique_tag(harness_path.stem)
            if cov_dir is not None
            else work
        )
        wrap_dir.mkdir(parents=True, exist_ok=True)

        # Provide minimal generated feature_registry.h and wrapped SDK headers.
        (work / "feature_registry.h").write_text("#define Z72_FEATURE_COUNT 1\n", encoding="utf-8")

        sdk_specs = [
            (
                "extensions/sdk/core/task_wake.h",
                "task_wake.h",
                [rewrite_task_wake_h],
            ),
            (
                "extensions/sdk/movie/movie_raster.h",
                "movie_raster.h",
                [
                    (
                        "#define Z72_RASTER_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                        "#define Z72_RASTER_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
                    ),
                    (
                        "#define Z72_RASTER_WORD(a) (*(volatile z72_u32 *)(a))",
                        "#define Z72_RASTER_WORD(a) (*(volatile z72_u32 *)harness_mem((z72_u32)(a)))",
                    ),
                ],
            ),
            (
                "extensions/sdk/storage/card_slots.h",
                "card_slots.h",
                [
                    (
                        "#define Z72_STORAGE_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                        "#define Z72_STORAGE_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
                    ),
                ],
            ),
        ]
        for rel_src, dest_name, transforms in sdk_specs:
            if (REPO_ROOT / rel_src).is_file():
                _wrap_repo_file(
                    WrappedFileSpec(rel_src, dest_name, transforms=transforms),
                    wrap_dir,
                    cov_dir,
                )

        if extra_headers:
            for name, content in extra_headers.items():
                dest = work / name
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_text(content, encoding="utf-8")

        for rel_src, (dest_name, replacements) in files_to_copy.items():
            _wrap_repo_file(
                WrappedFileSpec(rel_src, dest_name, transforms=replacements),
                wrap_dir,
                cov_dir,
            )

        for spec in wrapped_files:
            _wrap_repo_file(spec, wrap_dir, cov_dir)

        directives = [
            f"/* z72-test: include={wrap_dir} */",
        ]
        if wrap_dir != work:
            directives.append(f"/* z72-test: include={work} */")
        directives.append(
            "/* z72-test: flags=-Wno-sign-compare -Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast */"
        )
        for es in extra_srcs:
            directives.append(f"/* z72-test: extra-src={es} */")
        for df in defines:
            directives.append(f"/* z72-test: define={df} */")

        harness_src = "\n".join(directives) + "\n" + harness_path.read_text(encoding="utf-8")
        harness_file = work / f"test_{harness_path.name}"
        harness_file.write_text(harness_src, encoding="utf-8")

        shim_cache = (
            run_tests.WindowsUcrtShimCache(toolchain, work)
            if toolchain.kind == "llvm-ucrt"
            else None
        )
        ok, _dt, out = run_tests.run_c_test(
            harness_file, toolchain, shim_cache, work, timeout=timeout, arch_override="i686"
        )
        return ok, out
