# SPDX-License-Identifier: MIT
"""Shared preprocessing and host-C execution helper for video-pipeline tests."""

from __future__ import annotations

import re
import sys
import tempfile
from pathlib import Path
from typing import Iterable

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import run_tests  # noqa: E402


def rewrite_task_wake_h(src: str) -> str:
    """Redirect hardcoded ARM function pointer casts in task_wake.h to harness_call()."""
    return re.sub(
        r"\(\(([^()]+?\(\*\)\([^()]*\))\)(0x10[0-9a-fA-F]+u?)\)",
        r"((\1)harness_call(\2))",
        src,
    )


def strip_arm_asm(src: str) -> str:
    """Neutralize ARM-only inline asm (dmb/dsb/naked thunks) for x86 host C execution."""
    src = re.sub(
        r'__asm__\s+volatile\s*\(\s*"(?:dsb|dmb)[^"]*"\s*:::\s*"memory"\s*\)\s*;',
        "__atomic_thread_fence(__ATOMIC_SEQ_CST);",
        src,
    )
    return src


def rewrite_naked_functions(src: str, names: Iterable[str]) -> str:
    """Replace ARM-only __attribute__((naked)) function bodies with harmless host stubs."""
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
        src = src[: m.start()] + sig + body + src[idx:]
    return src


def run_plugin_harness(
    files_to_copy: dict[str, tuple[str, list[tuple[str, str]]]],
    harness_path: Path,
    *,
    extra_headers: dict[str, str] | None = None,
    extra_srcs: tuple[str, ...] = (),
    defines: tuple[str, ...] = (),
    timeout: int = 30,
) -> tuple[bool, str]:
    """Copy real plugin files into a temp dir with hardware-macro hooks and run host C test."""
    toolchain = run_tests.detect_host_toolchain(default_arch="i686")
    with tempfile.TemporaryDirectory(prefix="z72-vp-host-") as tmp:
        work = Path(tmp)
        # Provide minimal generated feature_registry.h and rewritten task_wake.h
        (work / "feature_registry.h").write_text("#define Z72_FEATURE_COUNT 1\n", encoding="utf-8")
        tw_path = REPO_ROOT / "extensions" / "sdk" / "core" / "task_wake.h"
        if tw_path.is_file():
            (work / "task_wake.h").write_text(
                rewrite_task_wake_h(tw_path.read_text(encoding="utf-8")),
                encoding="utf-8",
            )
        mr_path = REPO_ROOT / "extensions" / "sdk" / "movie" / "movie_raster.h"
        if mr_path.is_file():
            mr_src = mr_path.read_text(encoding="utf-8")
            mr_src = mr_src.replace(
                "#define Z72_RASTER_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                "#define Z72_RASTER_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
            ).replace(
                "#define Z72_RASTER_WORD(a) (*(volatile z72_u32 *)(a))",
                "#define Z72_RASTER_WORD(a) (*(volatile z72_u32 *)harness_mem((z72_u32)(a)))",
            )
            (work / "movie_raster.h").write_text(mr_src, encoding="utf-8")
        cs_path = REPO_ROOT / "extensions" / "sdk" / "storage" / "card_slots.h"
        if cs_path.is_file():
            cs_src = cs_path.read_text(encoding="utf-8").replace(
                "#define Z72_STORAGE_CALL(a,r,...) ((r (*)(__VA_ARGS__))(a))",
                "#define Z72_STORAGE_CALL(a,r,...) ((r (*)(__VA_ARGS__))harness_call(a))",
            )
            (work / "card_slots.h").write_text(cs_src, encoding="utf-8")

        if extra_headers:
            for name, content in extra_headers.items():
                dest = work / name
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_text(content, encoding="utf-8")

        for rel_src, (dest_name, replacements) in files_to_copy.items():
            content = (REPO_ROOT / rel_src).read_text(encoding="utf-8")
            for old, new in replacements:
                content = content.replace(old, new)
            dest = work / dest_name
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_text(content, encoding="utf-8")

        directives = [
            f"/* z72-test: include={work} */",
            "/* z72-test: flags=-Wno-sign-compare -Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast */",
        ]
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
