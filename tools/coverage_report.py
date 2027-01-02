# SPDX-License-Identifier: MIT
"""Aggregate LLVM C source-based coverage and Python trace coverage for Z7II tests."""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import types
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[1]
TESTS_DIR = REPO_ROOT / "tests"
if str(TESTS_DIR) not in sys.path:
    sys.path.insert(0, str(TESTS_DIR))

import z72_host_harness  # noqa: E402

SUBSYSTEM_ORDER = (
    "sdk_core",
    "sdk_network",
    "sdk_storage",
    "sdk_playback",
    "sdk_settings",
    "sdk_display",
    "sdk_menu",
    "sdk_movie",
    "af_ml",
    "photo_lut_merge",
    "display_osd",
    "video_pipeline",
    "playback_boot",
    "wireless_aux",
    "host",
    "python_tooling",
)

PLUGIN_SUBSYSTEMS: dict[str, str] = {
    # af_ml
    "aircraft_af": "af_ml",
    "bird_af": "af_ml",
    "people_af": "af_ml",
    "pet_af": "af_ml",
    "unified_af": "af_ml",
    "vehicle_af": "af_ml",
    "af_area_shortcut": "af_ml",
    "af_toggle": "af_ml",
    "afc_feedback": "af_ml",
    "afc_tracking": "af_ml",
    "auto_capture": "af_ml",
    "custom_wide_af": "af_ml",
    "dynamic_area_af": "af_ml",
    "subject_boxes": "af_ml",
    "subject_shield": "af_ml",
    "subject_tracking": "af_ml",
    "tracking_reacquire": "af_ml",
    "trap_focus": "af_ml",
    "usb_af": "af_ml",
    # photo_lut_merge
    "c_series": "photo_lut_merge",
    "date_stamp": "photo_lut_merge",
    "flexible_color": "photo_lut_merge",
    "lens_exif": "photo_lut_merge",
    "live_lut": "photo_lut_merge",
    "pixel_merge": "photo_lut_merge",
    "pixel_shift": "photo_lut_merge",
    "pre_capture": "photo_lut_merge",
    "release_mode": "photo_lut_merge",
    "skin_softening": "photo_lut_merge",
    # display_osd
    "battery_percent": "display_osd",
    "composition_reference": "display_osd",
    "control_panel_battery": "display_osd",
    "custom_disp": "display_osd",
    "diagnostics": "display_osd",
    "f2_controls": "display_osd",
    "firmware_info": "display_osd",
    "focal_length": "display_osd",
    "focus_distance": "display_osd",
    "framing_grid": "display_osd",
    "histogram_horizon": "display_osd",
    "hplus": "display_osd",
    "iso_double_click": "display_osd",
    "lcd_hold": "display_osd",
    "menu_scroll": "display_osd",
    "module_menu": "display_osd",
    "new_horizon": "display_osd",
    "non_cpu_focus": "display_osd",
    "non_cpu_lens": "display_osd",
    "operation_improvements": "display_osd",
    "photo_highlights": "display_osd",
    "photo_orientation": "display_osd",
    "photo_xpan": "display_osd",
    "portrait_display": "display_osd",
    "screenshots": "display_osd",
    "self_timer_lamp": "display_osd",
    "shoulder_countdown": "display_osd",
    "shutter_sound": "display_osd",
    "starlight_view": "display_osd",
    # video_pipeline
    "movie_bitrate": "video_pipeline",
    "movie_limit": "video_pipeline",
    "movie_nlog": "video_pipeline",
    "movie_open_gate": "video_pipeline",
    "movie_raw": "video_pipeline",
    "movie_record_countup": "video_pipeline",
    "movie_rotation": "video_pipeline",
    "movie_slow_shutter": "video_pipeline",
    # playback_boot
    "burst_playback": "playback_boot",
    "dng_playback": "playback_boot",
    "filtered_playback": "playback_boot",
    "inverted_playback": "playback_boot",
    # wireless_aux
    "android_mta": "wireless_aux",
    "browser_gallery": "wireless_aux",
    "ftp_upload": "wireless_aux",
    "wifi_settings": "wireless_aux",
}

HIGH_RISK_TARGETS = (
    "extensions/sdk/core/inline_call.c",
    "extensions/sdk/network/wifi_idle.c",
    "extensions/sdk/core/work_buffer.c",
    "extensions/sdk/core/nef_file.c",
    "extensions/sdk/network/tcp_send_ring.h",
    "extensions/tools/module.py",
    "extensions/tools/inline_hooks.py",
)

CODE_EXTENSIONS = {".c", ".h", ".py"}
_HUNK_RE = re.compile(r"^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@")


@dataclass
class FileCoverage:
    path: str
    kind: str  # "c" | "py"
    lines: dict[int, int] = field(default_factory=dict)  # lineno -> summed hit count (only mapped lines)
    branches: dict[tuple[int, int, int, int], list[int]] = field(default_factory=dict)  # -> [true_sum, false_sum]
    functions: dict[str, int] = field(default_factory=dict)  # name -> summed hit count
    regions: dict[tuple[int, int, int, int], int] = field(default_factory=dict)  # -> summed hit count

    def line_stats(self) -> tuple[int, int]:
        total = len(self.lines)
        covered = sum(1 for c in self.lines.values() if c > 0)
        return covered, total

    def branch_stats(self) -> tuple[int, int]:
        total = len(self.branches) * 2
        covered = sum((1 if tc > 0 else 0) + (1 if fc > 0 else 0) for tc, fc in self.branches.values())
        return covered, total

    def function_stats(self) -> tuple[int, int]:
        total = len(self.functions)
        covered = sum(1 for c in self.functions.values() if c > 0)
        return covered, total

    def region_stats(self) -> tuple[int, int]:
        total = len(self.regions)
        covered = sum(1 for c in self.regions.values() if c > 0)
        return covered, total

    def to_summary(self) -> dict[str, Any]:
        lc, lt = self.line_stats()
        bc, bt = self.branch_stats()
        fc, ft = self.function_stats()
        rc, rt = self.region_stats()
        return {
            "path": self.path,
            "kind": self.kind,
            "subsystem": classify_subsystem(self.path),
            "lines": _metric_dict(lc, lt),
            "branches": _metric_dict(bc, bt),
            "functions": _metric_dict(fc, ft),
            "regions": _metric_dict(rc, rt),
        }


def _metric_dict(covered: int, total: int) -> dict[str, Any]:
    pct = (100.0 * covered / total) if total > 0 else None
    return {
        "covered": covered,
        "total": total,
        "percent": round(pct, 2) if pct is not None else None,
    }


def _fmt_metric(covered: int, total: int) -> str:
    if total == 0:
        return "n/a (0/0)"
    return f"{100.0 * covered / total:.1f}% ({covered}/{total})"


def classify_subsystem(rel_path: str) -> str:
    p = rel_path.replace("\\", "/")
    if p.startswith("extensions/sdk/core/") or p.startswith("extensions/sdk/abi/"):
        return "sdk_core"
    if p.startswith("extensions/sdk/network/"):
        return "sdk_network"
    if p.startswith("extensions/sdk/storage/"):
        return "sdk_storage"
    if p.startswith("extensions/sdk/playback/"):
        return "sdk_playback"
    if p.startswith("extensions/sdk/settings/"):
        return "sdk_settings"
    if p.startswith("extensions/sdk/display/"):
        return "sdk_display"
    if p.startswith("extensions/sdk/menu/"):
        return "sdk_menu"
    if p.startswith("extensions/sdk/movie/"):
        return "sdk_movie"
    if p.startswith("host/"):
        return "host"
    if p.startswith("extensions/tools/") or p == "extensions/build_modules.py" or p.startswith("tools/"):
        return "python_tooling"
    if p.startswith("extensions/plugins/"):
        parts = p.split("/")
        if len(parts) >= 3:
            return PLUGIN_SUBSYSTEMS.get(parts[2], "other")
    return "other"


def find_llvm_tool(tool_name: str, llvm_bin_arg: str | None) -> Path:
    exe_name = tool_name + (".exe" if os.name == "nt" else "")
    candidates: list[Path] = []
    if llvm_bin_arg:
        candidates.append(Path(llvm_bin_arg) / exe_name)
    env_bin = os.environ.get("Z72_LLVM_BIN", "").strip()
    if env_bin:
        candidates.append(Path(env_bin) / exe_name)
    candidates.append(Path("/usr/lib/llvm-20/bin") / exe_name)
    for cand in candidates:
        if cand.is_file():
            return cand
    found = shutil.which(tool_name)
    if found:
        return Path(found)
    raise FileNotFoundError(
        f"Could not find LLVM tool '{tool_name}'. Pass --llvm-bin or set Z72_LLVM_BIN."
    )


def _norm_abs(path_str: str) -> str:
    return str(Path(os.path.normpath(path_str)))


def _build_wrapper_lookup(manifest: dict[str, Any]) -> tuple[dict[str, str], dict[str, dict[int, int]]]:
    wmap: dict[str, str] = {}
    line_maps: dict[str, dict[int, int]] = {}
    for raw_key, rel in (manifest.get("wrapper_map") or {}).items():
        rel_posix = str(rel).replace("\\", "/")
        wmap[raw_key] = rel_posix
        wmap[_norm_abs(raw_key)] = rel_posix
        try:
            wmap[str(Path(os.path.realpath(raw_key)))] = rel_posix
        except OSError:
            pass
    for entry in manifest.get("wrappers") or []:
        if not isinstance(entry, dict):
            continue
        gen = entry.get("generated")
        real = entry.get("realpath")
        runs = entry.get("line_map")
        src = entry.get("source")
        if src:
            src_posix = str(src).replace("\\", "/")
            if gen:
                wmap[str(gen)] = src_posix
                wmap[_norm_abs(str(gen))] = src_posix
            if real:
                wmap[str(real)] = src_posix
                wmap[_norm_abs(str(real))] = src_posix
        if runs:
            expanded = z72_host_harness.expand_line_map(runs)
            if gen:
                line_maps[str(gen)] = expanded
                line_maps[_norm_abs(str(gen))] = expanded
            if real:
                line_maps[str(real)] = expanded
                line_maps[_norm_abs(str(real))] = expanded
    return wmap, line_maps


def _canonicalize_path(
    raw_path: str,
    wmap: dict[str, str],
    line_maps: dict[str, dict[int, int]],
    cache: dict[str, tuple[str, dict[int, int] | None, bool]] | None = None,
) -> tuple[str, dict[int, int] | None, bool]:
    """Return (canonical_path, line_map_or_none, is_repo_file)."""
    if cache is not None:
        hit = cache.get(raw_path)
        if hit is not None:
            return hit

    norm = _norm_abs(raw_path)
    try:
        real = str(Path(os.path.realpath(raw_path)))
    except OSError:
        real = norm

    res: tuple[str, dict[int, int] | None, bool] | None = None
    for key in (raw_path, norm, real):
        if key in wmap:
            res = (wmap[key], line_maps.get(key), True)
            break

    if res is None:
        for key in (real, norm):
            try:
                rel = Path(key).relative_to(REPO_ROOT).as_posix()
                res = (rel, None, True)
                break
            except ValueError:
                continue

    if res is None:
        res = (norm.replace("\\", "/"), None, False)

    if cache is not None:
        cache[raw_path] = res
    return res


def _segments_to_line_counts(segments: list[list[Any]]) -> dict[int, int]:
    """Compute per-line execution counts matching LLVM's LineCoverageStats logic."""
    if not segments:
        return {}
    by_line: dict[int, list[list[Any]]] = {}
    for seg in segments:
        if len(seg) < 6:
            continue
        lineno = int(seg[0])
        by_line.setdefault(lineno, []).append(seg)

    sorted_lines = sorted(by_line.keys())
    if not sorted_lines:
        return {}

    line_counts: dict[int, int] = {}
    wrapped: list[Any] | None = None
    max_line = sorted_lines[-1]

    for line in range(sorted_lines[0], max_line + 1):
        line_segs = by_line.get(line, ())

        has_count = False
        count = 0
        if wrapped is not None and bool(wrapped[3]) and not bool(wrapped[5]):
            has_count = True
            count = int(wrapped[2])
        for seg in line_segs:
            if bool(seg[3]) and bool(seg[4]) and not bool(seg[5]):
                sc = int(seg[2])
                if not has_count or sc > count:
                    count = sc
                has_count = True

        if has_count:
            line_counts[line] = count

        if line_segs:
            wrapped = line_segs[-1]

    return line_counts


def _merge_llvm_export_data(
    payload: dict[str, Any],
    repo_files: dict[str, FileCoverage],
    unmapped_files: set[str],
    wmap: dict[str, str],
    line_maps: dict[str, dict[int, int]],
    canon_cache: dict[str, tuple[str, dict[int, int] | None, bool]] | None = None,
) -> None:
    if canon_cache is None:
        canon_cache = {}
    for export_item in payload.get("data") or []:
        # 1. File segments & branches
        for fobj in export_item.get("files") or []:
            raw_name = str(fobj.get("filename", ""))
            if not raw_name:
                continue
            canon, lmap, is_repo = _canonicalize_path(raw_name, wmap, line_maps, canon_cache)
            if not is_repo:
                unmapped_files.add(canon)
                continue
            if not (canon.startswith("extensions/") or canon.startswith("host/")):
                continue

            fc = repo_files.setdefault(canon, FileCoverage(path=canon, kind="c"))

            raw_line_counts = _segments_to_line_counts(fobj.get("segments") or [])
            for gen_line, hit_count in raw_line_counts.items():
                if lmap is not None:
                    orig_line = lmap.get(gen_line)
                    if orig_line is None:
                        continue
                else:
                    orig_line = gen_line
                fc.lines[orig_line] = fc.lines.get(orig_line, 0) + hit_count

            for br in fobj.get("branches") or []:
                if len(br) < 9:
                    continue
                file_id = int(br[6])
                kind = int(br[8])
                # In LLVM coverage JSON, kind == 4 is BranchRegion; skip MC/DC
                # DecisionRegion (5) and non-branch entries, and skip expansion copies.
                if file_id != 0 or kind != 4:
                    continue
                ls, cs, le, ce = int(br[0]), int(br[1]), int(br[2]), int(br[3])
                tc, fc_val = int(br[4]), int(br[5])
                if lmap is not None:
                    mls = lmap.get(ls)
                    mle = lmap.get(le)
                    if mls is None:
                        continue
                    ls = mls
                    le = mle if mle is not None else mls
                key = (ls, cs, le, ce)
                cur = fc.branches.get(key)
                if cur is None:
                    fc.branches[key] = [tc, fc_val]
                else:
                    cur[0] += tc
                    cur[1] += fc_val

        # 2. Functions & regions
        for fn_obj in export_item.get("functions") or []:
            fn_name = str(fn_obj.get("name", ""))
            fn_count = int(fn_obj.get("count", 0))
            filenames = fn_obj.get("filenames") or []
            if not filenames:
                continue
            resolved_fns = [
                _canonicalize_path(str(x), wmap, line_maps, canon_cache)
                for x in filenames
            ]
            primary_canon, _primary_lmap, primary_is_repo = resolved_fns[0]
            if primary_is_repo and (primary_canon.startswith("extensions/") or primary_canon.startswith("host/")):
                fc = repo_files.setdefault(primary_canon, FileCoverage(path=primary_canon, kind="c"))
                fc.functions[fn_name] = fc.functions.get(fn_name, 0) + fn_count

            num_fns = len(resolved_fns)
            for reg in fn_obj.get("regions") or []:
                if len(reg) < 8:
                    continue
                fid = int(reg[5])
                if fid < 0 or fid >= num_fns:
                    continue
                r_canon, r_lmap, r_is_repo = resolved_fns[fid]
                if not r_is_repo or not (r_canon.startswith("extensions/") or r_canon.startswith("host/")):
                    continue
                ls, cs, le, ce, cnt = int(reg[0]), int(reg[1]), int(reg[2]), int(reg[3]), int(reg[4])
                if r_lmap is not None:
                    mls = r_lmap.get(ls)
                    mle = r_lmap.get(le)
                    if mls is None:
                        continue
                    ls = mls
                    le = mle if mle is not None else mls
                rc = repo_files.setdefault(r_canon, FileCoverage(path=r_canon, kind="c"))
                rkey = (ls, cs, le, ce)
                rc.regions[rkey] = rc.regions.get(rkey, 0) + cnt


def _run_llvm_cov_batch(
    llvm_cov: Path,
    profdata: Path,
    bins: list[Path],
) -> tuple[dict[str, Any] | None, str]:
    cmd = [
        str(llvm_cov),
        "export",
        "--format=text",
        "--skip-expansions",
        "--ignore-filename-regex=^(/usr/|/lib/)",
        f"--instr-profile={profdata}",
        str(bins[0]),
    ]
    for b in bins[1:]:
        cmd.extend(["-object", str(b)])
    proc = subprocess.run(cmd, capture_output=True)
    if proc.returncode != 0:
        err = (proc.stderr or proc.stdout).decode("utf-8", errors="replace").strip()
        return None, err
    try:
        return json.loads(proc.stdout), ""
    except json.JSONDecodeError as exc:
        return None, f"Invalid JSON from llvm-cov: {exc}"


def _python_executable_lines(py_path: Path) -> set[int]:
    try:
        src = py_path.read_text(encoding="utf-8")
        code = compile(src, str(py_path), "exec")
    except (OSError, SyntaxError):
        return set()
    exec_lines: set[int] = set()
    stack: list[types.CodeType] = [code]
    while stack:
        co = stack.pop()
        for _start, _end, lineno in co.co_lines():
            if lineno is not None and lineno > 0:
                exec_lines.add(lineno)
        for const in co.co_consts:
            if isinstance(const, types.CodeType):
                stack.append(const)
    return exec_lines


def _load_python_coverage(cov_dir: Path, repo_files: dict[str, FileCoverage]) -> None:
    py_cov_path = cov_dir / z72_host_harness.PY_COVERAGE_FILENAME
    raw_files: dict[str, dict[str, int]] = {}
    if py_cov_path.is_file():
        try:
            loaded = json.loads(py_cov_path.read_text(encoding="utf-8"))
            if isinstance(loaded, dict) and isinstance(loaded.get("files"), dict):
                raw_files = loaded["files"]
        except (OSError, json.JSONDecodeError):
            pass

    # Ensure every tracked Python tooling file is represented even at 0% if executed via tests.
    tracked: set[str] = set(z72_host_harness.PY_TRACE_TARGETS)
    tools_dir = REPO_ROOT / "extensions" / "tools"
    if tools_dir.is_dir():
        for p in sorted(tools_dir.glob("*.py")):
            if p.name == "__init__.py":
                continue
            tracked.add(p.relative_to(REPO_ROOT).as_posix())
    tracked.update(raw_files.keys())

    for rel in sorted(tracked):
        full = REPO_ROOT / rel
        if not full.is_file():
            continue
        exec_lines = _python_executable_lines(full)
        hits = raw_files.get(rel, {})
        fc = repo_files.setdefault(rel, FileCoverage(path=rel, kind="py"))
        for ln in exec_lines:
            fc.lines[ln] = fc.lines.get(ln, 0)
        for ln_str, cnt in hits.items():
            try:
                ln = int(ln_str)
            except ValueError:
                continue
            if ln in exec_lines or ln in fc.lines:
                fc.lines[ln] = fc.lines.get(ln, 0) + int(cnt)


def _c_executable_line_mask(path: Path) -> set[int]:
    """Return 1-indexed lines containing non-blank, non-comment code tokens (handles block comments)."""
    try:
        text = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return set()
    code_lines: set[int] = set()
    in_block = False
    for lineno, raw_line in enumerate(text.splitlines(), start=1):
        i = 0
        n = len(raw_line)
        has_code = False
        in_str: str | None = None
        while i < n:
            ch = raw_line[i]
            if in_block:
                end = raw_line.find("*/", i)
                if end == -1:
                    break
                in_block = False
                i = end + 2
                continue
            if in_str is not None:
                if ch == "\\":
                    i += 2
                    continue
                if ch == in_str:
                    in_str = None
                i += 1
                has_code = True
                continue
            if ch == "/" and i + 1 < n and raw_line[i + 1] == "/":
                break
            if ch == "/" and i + 1 < n and raw_line[i + 1] == "*":
                in_block = True
                i += 2
                continue
            if ch in ('"', "'"):
                in_str = ch
                has_code = True
                i += 1
                continue
            if not ch.isspace():
                has_code = True
            i += 1
        if has_code:
            code_lines.add(lineno)
    return code_lines


def _git_diff_added_lines(base_ref: str) -> tuple[dict[str, set[int]], list[str]]:
    """Return ({repo_rel_path: set(added_or_modified_linenos)}, modified_code_files)."""
    diff_cmd = ["git", "diff", "-U0", "--no-color", f"{base_ref}...HEAD", "--", "extensions", "host"]
    proc = subprocess.run(diff_cmd, cwd=str(REPO_ROOT), capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(f"git diff failed against '{base_ref}': {proc.stderr.strip()}")

    added: dict[str, set[int]] = {}
    current_file: str | None = None
    for line in proc.stdout.splitlines():
        if line.startswith("+++ b/"):
            rel = line[6:].strip()
            current_file = rel
            added.setdefault(rel, set())
        elif line.startswith("+++ /dev/null"):
            current_file = None
        elif line.startswith("@@ ") and current_file is not None:
            m = _HUNK_RE.match(line)
            if not m:
                continue
            start = int(m.group(1))
            count = int(m.group(2)) if m.group(2) is not None else 1
            if count > 0:
                bucket = added.setdefault(current_file, set())
                bucket.update(range(start, start + count))

    mod_code_files = sorted(
        rel for rel in added if Path(rel).suffix.lower() in CODE_EXTENSIONS and (REPO_ROOT / rel).is_file()
    )
    return added, mod_code_files


def _classify_unmapped_files(unmapped_files: set[str]) -> tuple[list[str], list[str], list[str]]:
    """Split unmapped files into (ghost_repo_candidates, synthetic_temp_tests, external_system)."""
    repo_basenames: set[str] = set()
    for root in (REPO_ROOT / "extensions", REPO_ROOT / "host"):
        if root.is_dir():
            for p in root.rglob("*"):
                if p.suffix.lower() in (".c", ".h"):
                    repo_basenames.add(p.name)

    ghosts: list[str] = []
    temp_tests: list[str] = []
    external: list[str] = []

    temp_prefixes = ("/tmp/", "/var/tmp/", str(REPO_ROOT / "build").replace("\\", "/") + "/")
    for path_str in sorted(unmapped_files):
        lower = path_str.lower()
        name = Path(path_str).name
        is_temp = any(path_str.startswith(pfx) for pfx in temp_prefixes) or "/temp/" in lower
        if is_temp:
            if name.startswith("test_") or name.endswith("_harness.c") or name in ("helper.c", "vmem_harness.h"):
                temp_tests.append(path_str)
            elif name in repo_basenames:
                ghosts.append(path_str)
            else:
                temp_tests.append(path_str)
        else:
            external.append(path_str)
    return ghosts, temp_tests, external


def _compute_diff_coverage(
    added_lines: dict[str, set[int]],
    mod_code_files: list[str],
    repo_files: dict[str, FileCoverage],
) -> dict[str, Any]:
    inst_covered = 0
    inst_total = 0
    untested_files: list[dict[str, Any]] = []
    untested_code_lines = 0
    per_file: list[dict[str, Any]] = []

    for rel in mod_code_files:
        diff_set = added_lines.get(rel, set())
        if not diff_set:
            continue
        full = REPO_ROOT / rel
        ext = full.suffix.lower()
        fc = repo_files.get(rel)
        if ext == ".py":
            exec_mask = _python_executable_lines(full)
        else:
            exec_mask = _c_executable_line_mask(full)
        candidate_lines = sorted(ln for ln in diff_set if ln in exec_mask)
        if not candidate_lines:
            continue

        if fc is None or not fc.lines:
            untested_files.append({"path": rel, "diff_code_lines": len(candidate_lines)})
            untested_code_lines += len(candidate_lines)
            per_file.append(
                {
                    "path": rel,
                    "subsystem": classify_subsystem(rel),
                    "instrumented": False,
                    "covered": 0,
                    "total": 0,
                    "diff_code_lines": len(candidate_lines),
                    "percent": None,
                }
            )
            continue

        file_inst = [ln for ln in candidate_lines if ln in fc.lines]
        file_cov = [ln for ln in file_inst if fc.lines[ln] > 0]
        inst_total += len(file_inst)
        inst_covered += len(file_cov)
        per_file.append(
            {
                "path": rel,
                "subsystem": classify_subsystem(rel),
                "instrumented": len(file_inst) > 0,
                "covered": len(file_cov),
                "total": len(file_inst),
                "diff_code_lines": len(candidate_lines),
                "percent": round(100.0 * len(file_cov) / len(file_inst), 2) if file_inst else None,
            }
        )

    eff_denom = inst_total + untested_code_lines
    return {
        "instrumented": _metric_dict(inst_covered, inst_total),
        "effective_incl_untested": _metric_dict(inst_covered, eff_denom),
        "untested_changed_files_count": len(untested_files),
        "untested_changed_code_lines": untested_code_lines,
        "untested_changed_files": untested_files,
        "files": per_file,
    }


def _compute_subsystems(repo_files: dict[str, FileCoverage]) -> dict[str, dict[str, Any]]:
    acc: dict[str, dict[str, int]] = {
        sub: {"files": 0, "lc": 0, "lt": 0, "bc": 0, "bt": 0, "fc": 0, "ft": 0}
        for sub in SUBSYSTEM_ORDER
    }
    for rel, fc in repo_files.items():
        sub = classify_subsystem(rel)
        if sub not in acc:
            acc[sub] = {"files": 0, "lc": 0, "lt": 0, "bc": 0, "bt": 0, "fc": 0, "ft": 0}
        lc, lt = fc.line_stats()
        bc, bt = fc.branch_stats()
        fnc, fnt = fc.function_stats()
        b = acc[sub]
        b["files"] += 1
        b["lc"] += lc
        b["lt"] += lt
        b["bc"] += bc
        b["bt"] += bt
        b["fc"] += fnc
        b["ft"] += fnt

    out: dict[str, dict[str, Any]] = {}
    for sub in (*SUBSYSTEM_ORDER, *(k for k in sorted(acc) if k not in SUBSYSTEM_ORDER)):
        b = acc[sub]
        out[sub] = {
            "files": b["files"],
            "lines": _metric_dict(b["lc"], b["lt"]),
            "branches": _metric_dict(b["bc"], b["bt"]),
            "functions": _metric_dict(b["fc"], b["ft"]),
        }
    return out


def _compute_lowest_20(
    mod_code_files: list[str],
    added_lines: dict[str, set[int]],
    repo_files: dict[str, FileCoverage],
) -> list[dict[str, Any]]:
    candidates = sorted(set(mod_code_files) | set(HIGH_RISK_TARGETS))
    rows: list[dict[str, Any]] = []
    for rel in candidates:
        full = REPO_ROOT / rel
        if not full.is_file():
            continue
        fc = repo_files.get(rel)
        diff_count = len(added_lines.get(rel, set()))
        if fc is not None and fc.lines:
            lc, lt = fc.line_stats()
            bc, bt = fc.branch_stats()
            fnc, fnt = fc.function_stats()
            pct = 100.0 * lc / lt
            status = "instrumented"
        else:
            lc = lt = bc = bt = fnc = fnt = 0
            pct = -1.0  # sort uninstrumented ahead of 0.1%
            status = "uninstrumented"
        rows.append(
            {
                "path": rel,
                "subsystem": classify_subsystem(rel),
                "status": status,
                "diff_lines": diff_count,
                "lines": _metric_dict(lc, lt),
                "branches": _metric_dict(bc, bt),
                "functions": _metric_dict(fnc, fnt),
                "_sort_key": (0 if status == "uninstrumented" else 1, pct, -diff_count, rel),
            }
        )
    rows.sort(key=lambda r: r["_sort_key"])
    for r in rows:
        r.pop("_sort_key", None)
    return rows[:20]


def _compute_high_risk_targets(repo_files: dict[str, FileCoverage]) -> list[dict[str, Any]]:
    rows: list[dict[str, Any]] = []
    for rel in HIGH_RISK_TARGETS:
        fc = repo_files.get(rel)
        if fc is None or not fc.lines:
            rows.append(
                {
                    "path": rel,
                    "status": "uninstrumented",
                    "lines": _metric_dict(0, 0),
                    "branches": _metric_dict(0, 0),
                    "functions": _metric_dict(0, 0),
                }
            )
        else:
            lc, lt = fc.line_stats()
            bc, bt = fc.branch_stats()
            fnc, fnt = fc.function_stats()
            rows.append(
                {
                    "path": rel,
                    "status": "instrumented",
                    "lines": _metric_dict(lc, lt),
                    "branches": _metric_dict(bc, bt),
                    "functions": _metric_dict(fnc, fnt),
                }
            )
    return rows


def _render_markdown(summary: dict[str, Any]) -> str:
    diff = summary["pr_diff_coverage"]
    lines: list[str] = []
    lines.append("# Z7II Coverage Report")
    lines.append("")
    lines.append(f"- Base ref: `{summary['base_ref']}`")
    lines.append(f"- Coverage dir: `{summary['coverage_dir']}`")
    lines.append(f"- Instrumented binaries: `{summary['binary_count']}` (profraws: `{summary['profraw_count']}`)")
    lines.append(f"- Tracked repo files with data: `{summary['repo_file_count']}`")
    lines.append(
        f"- **PR Diff Line Coverage (instrumented C/Py):** "
        f"`{_fmt_metric(diff['instrumented']['covered'], diff['instrumented']['total'])}`"
    )
    lines.append(
        f"- PR Diff Line Coverage (incl. {diff['untested_changed_files_count']} uninstrumented changed files, "
        f"{diff['untested_changed_code_lines']} code lines): "
        f"`{_fmt_metric(diff['effective_incl_untested']['covered'], diff['effective_incl_untested']['total'])}`"
    )
    lines.append(
        f"- Unmapped temp repo-candidate ghost paths: `{len(summary['ghost_temp_repo_candidates'])}` "
        f"(synthetic temp test files: `{len(summary['synthetic_temp_tests'])}`)"
    )
    lines.append("")

    if summary["warnings"]:
        lines.append("## Warnings")
        lines.append("")
        for w in summary["warnings"]:
            lines.append(f"- {w}")
        lines.append("")

    lines.append("## Per-Subsystem Coverage")
    lines.append("")
    lines.append("| Subsystem | Files | Lines | Branches | Functions |")
    lines.append("| --- | ---: | --- | --- | --- |")
    for sub in SUBSYSTEM_ORDER:
        info = summary["subsystems"].get(sub)
        if not info:
            continue
        lines.append(
            f"| `{sub}` | {info['files']} "
            f"| {_fmt_metric(info['lines']['covered'], info['lines']['total'])} "
            f"| {_fmt_metric(info['branches']['covered'], info['branches']['total'])} "
            f"| {_fmt_metric(info['functions']['covered'], info['functions']['total'])} |"
        )
    lines.append("")

    lines.append("## Named High-Risk Targets")
    lines.append("")
    lines.append("| Target | Status | Lines | Branches | Functions |")
    lines.append("| --- | --- | --- | --- | --- |")
    for row in summary["high_risk_targets"]:
        lines.append(
            f"| `{row['path']}` | {row['status']} "
            f"| {_fmt_metric(row['lines']['covered'], row['lines']['total'])} "
            f"| {_fmt_metric(row['branches']['covered'], row['branches']['total'])} "
            f"| {_fmt_metric(row['functions']['covered'], row['functions']['total'])} |"
        )
    lines.append("")

    lines.append("## Top-20 Lowest-Coverage Modified / High-Risk Files")
    lines.append("")
    lines.append("| File | Subsystem | Status | Diff Lines | Lines | Branches | Functions |")
    lines.append("| --- | --- | --- | ---: | --- | --- | --- |")
    for row in summary["lowest_20_files"]:
        lines.append(
            f"| `{row['path']}` | `{row['subsystem']}` | {row['status']} | {row['diff_lines']} "
            f"| {_fmt_metric(row['lines']['covered'], row['lines']['total'])} "
            f"| {_fmt_metric(row['branches']['covered'], row['branches']['total'])} "
            f"| {_fmt_metric(row['functions']['covered'], row['functions']['total'])} |"
        )
    lines.append("")

    if summary["ghost_temp_repo_candidates"]:
        lines.append("## Ghost Temp Repo-Candidate Paths (Unmapped)")
        lines.append("")
        for p in summary["ghost_temp_repo_candidates"]:
            lines.append(f"- `{p}`")
        lines.append("")

    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--coverage-dir", default="build/coverage", help="Coverage directory (default: build/coverage)")
    parser.add_argument("--base-ref", default="7465934", help="Git base ref for PR diff coverage (default: 7465934)")
    parser.add_argument("--llvm-bin", default=None, help="Directory containing llvm-profdata and llvm-cov")
    parser.add_argument(
        "--min-diff-line",
        type=float,
        default=None,
        help="Optional gate: exit non-zero if instrumented PR diff line coverage %% is below this threshold",
    )
    parser.add_argument("--json", dest="json_out", default=None, help="Output JSON path (default: <cov-dir>/summary.json)")
    parser.add_argument("--md", dest="md_out", default=None, help="Output Markdown path (default: <cov-dir>/report.md)")
    parser.add_argument("--batch-size", type=int, default=100, help="Objects per llvm-cov export call (default: 100)")
    args = parser.parse_args(argv)

    raw_cov = Path(args.coverage_dir)
    cov_dir = (raw_cov if raw_cov.is_absolute() else (REPO_ROOT / raw_cov)).resolve()
    manifest_path = cov_dir / z72_host_harness.MANIFEST_FILENAME
    manifest: dict[str, Any] = {"version": 1, "binaries": [], "wrapper_map": {}, "wrappers": []}
    if manifest_path.is_file():
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))

    wmap, line_maps = _build_wrapper_lookup(manifest)
    canon_cache: dict[str, tuple[str, dict[int, int] | None, bool]] = {}
    repo_files: dict[str, FileCoverage] = {}
    unmapped_files: set[str] = set()
    warnings: list[str] = []

    profraws = sorted((cov_dir / "profraw").glob("*.profraw")) if (cov_dir / "profraw").is_dir() else []
    seen_bins: set[str] = set()
    bins: list[Path] = []
    for raw_b in manifest.get("binaries") or []:
        bp = Path(raw_b)
        if not bp.is_file():
            warnings.append(f"Missing recorded binary: {raw_b}")
            continue
        key = str(bp.resolve())
        if key not in seen_bins:
            seen_bins.add(key)
            bins.append(bp.resolve())

    if profraws and bins:
        llvm_profdata = find_llvm_tool("llvm-profdata", args.llvm_bin)
        llvm_cov = find_llvm_tool("llvm-cov", args.llvm_bin)
        merged_profdata = cov_dir / "merged.profdata"

        if len(profraws) > 200:
            with tempfile.NamedTemporaryFile("w", encoding="utf-8", delete=False, suffix=".lst") as lst:
                for pr in profraws:
                    lst.write(f"{pr}\n")
                lst_path = Path(lst.name)
            try:
                merge_cmd = [str(llvm_profdata), "merge", "-sparse", "-f", str(lst_path), "-o", str(merged_profdata)]
                proc = subprocess.run(merge_cmd, capture_output=True, text=True)
            finally:
                lst_path.unlink(missing_ok=True)
        else:
            merge_cmd = [str(llvm_profdata), "merge", "-sparse", *[str(p) for p in profraws], "-o", str(merged_profdata)]
            proc = subprocess.run(merge_cmd, capture_output=True, text=True)

        if proc.returncode != 0:
            print(f"ERROR: llvm-profdata merge failed:\n{proc.stderr}{proc.stdout}", file=sys.stderr)
            return 1

        batch_size = max(1, args.batch_size)
        batches = [bins[i : i + batch_size] for i in range(0, len(bins), batch_size)]
        if len(batches) == 1:
            batch_results = [_run_llvm_cov_batch(llvm_cov, merged_profdata, batches[0])]
        else:
            max_workers = min(4, len(batches))
            with ThreadPoolExecutor(max_workers=max_workers) as pool:
                batch_results = list(
                    pool.map(lambda b: _run_llvm_cov_batch(llvm_cov, merged_profdata, b), batches)
                )

        for batch_idx, (batch, (payload, err)) in enumerate(zip(batches, batch_results)):
            if payload is not None:
                _merge_llvm_export_data(payload, repo_files, unmapped_files, wmap, line_maps, canon_cache)
                continue
            warnings.append(f"Batch {batch_idx} export failed ({len(batch)} objs): {err}; retrying singly")
            for single in batch:
                s_payload, s_err = _run_llvm_cov_batch(llvm_cov, merged_profdata, [single])
                if s_payload is not None:
                    _merge_llvm_export_data(s_payload, repo_files, unmapped_files, wmap, line_maps, canon_cache)
                else:
                    warnings.append(f"Skipped binary {single.name}: {s_err}")
    elif not (cov_dir / z72_host_harness.PY_COVERAGE_FILENAME).is_file():
        print(f"ERROR: No profraws/binaries or py_coverage.json found in {cov_dir}", file=sys.stderr)
        return 1
    else:
        warnings.append("No C profraws/binaries found; reporting Python tooling coverage only.")

    _load_python_coverage(cov_dir, repo_files)

    added_lines, mod_code_files = _git_diff_added_lines(args.base_ref)
    diff_cov = _compute_diff_coverage(added_lines, mod_code_files, repo_files)
    subsystems = _compute_subsystems(repo_files)
    lowest_20 = _compute_lowest_20(mod_code_files, added_lines, repo_files)
    high_risk = _compute_high_risk_targets(repo_files)
    ghosts, temp_tests, external = _classify_unmapped_files(unmapped_files)

    total_lc = sum(fc.line_stats()[0] for fc in repo_files.values())
    total_lt = sum(fc.line_stats()[1] for fc in repo_files.values())
    total_bc = sum(fc.branch_stats()[0] for fc in repo_files.values())
    total_bt = sum(fc.branch_stats()[1] for fc in repo_files.values())
    total_fc = sum(fc.function_stats()[0] for fc in repo_files.values())
    total_ft = sum(fc.function_stats()[1] for fc in repo_files.values())

    summary: dict[str, Any] = {
        "version": 1,
        "base_ref": args.base_ref,
        "coverage_dir": str(cov_dir),
        "binary_count": len(bins),
        "profraw_count": len(profraws),
        "repo_file_count": len(repo_files),
        "totals": {
            "lines": _metric_dict(total_lc, total_lt),
            "branches": _metric_dict(total_bc, total_bt),
            "functions": _metric_dict(total_fc, total_ft),
        },
        "pr_diff_coverage": diff_cov,
        "subsystems": subsystems,
        "high_risk_targets": high_risk,
        "lowest_20_files": lowest_20,
        "ghost_temp_repo_candidates": ghosts,
        "synthetic_temp_tests": temp_tests,
        "external_file_count": len(external),
        "warnings": warnings,
        "files": {rel: repo_files[rel].to_summary() for rel in sorted(repo_files)},
    }

    json_path = Path(args.json_out) if args.json_out else (cov_dir / "summary.json")
    md_path = Path(args.md_out) if args.md_out else (cov_dir / "report.md")
    json_path.parent.mkdir(parents=True, exist_ok=True)
    md_path.parent.mkdir(parents=True, exist_ok=True)
    json_path.write_text(json.dumps(summary, indent=2, sort_keys=True) + "\n", encoding="utf-8", newline="\n")
    md_path.write_text(_render_markdown(summary), encoding="utf-8", newline="\n")

    inst_diff = diff_cov["instrumented"]
    eff_diff = diff_cov["effective_incl_untested"]
    print(f"Coverage summary ({cov_dir}):")
    print(f"  Binaries / profraws:     {len(bins)} / {len(profraws)}")
    print(f"  Repo files instrumented: {len(repo_files)}")
    print(f"  Overall lines / br / fn: {_fmt_metric(total_lc, total_lt)} | {_fmt_metric(total_bc, total_bt)} | {_fmt_metric(total_fc, total_ft)}")
    print(f"  PR diff lines (inst):    {_fmt_metric(inst_diff['covered'], inst_diff['total'])}")
    print(
        f"  PR diff (incl untested): {_fmt_metric(eff_diff['covered'], eff_diff['total'])} "
        f"({diff_cov['untested_changed_files_count']} untested files, {diff_cov['untested_changed_code_lines']} lines)"
    )
    print(f"  Ghost temp repo paths:   {len(ghosts)} (synthetic temp tests: {len(temp_tests)})")
    print(f"  Wrote: {json_path} and {md_path}")

    if args.min_diff_line is not None:
        pct = inst_diff["percent"] if inst_diff["percent"] is not None else 0.0
        if pct < args.min_diff_line:
            print(
                f"FAIL: PR diff line coverage {pct:.2f}% is below threshold {args.min_diff_line:.2f}%",
                file=sys.stderr,
            )
            return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
