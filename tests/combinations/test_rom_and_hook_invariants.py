#!/usr/bin/env python3
"""Static and stock C 1.70 ROM-backed invariant tests for all plugins.

Audits all plugins under ``extensions/`` for:
1. Inline hook sites (``struct z72_inline_site``): uniqueness, no Thumb-2
   patch-window overlaps, legacy ``.island`` duplicates, and exact byte match
   against stock Nikon Z 7II C 1.70 Master EG ROM (``eg1840_mas_01700.bin``).
2. Shared movie RAM hook slots (``z72_movie_hook_replace``): ensures every
   multi-owner slot is covered by ``z72_movie_mode_claim`` mutual exclusion or
   SDK continuation leases.
3. Worker task priorities & Core affinity (``z72_native_task_start`` /
   ``0x103dc46b``) against the real C 1.70 task tables in ROM.
4. Blocking mutex calls (``0x10360f19``): return-value checking, known lock
   ordering against stock C 1.70 callers, and priority-inversion exposure.

ROM-binary assertions are skipped via ``unittest.skipUnless(ROM_PATH.is_file(),
...)`` so CI environments without proprietary firmware stay green.
"""

from __future__ import annotations

import pathlib
import re
import struct
import unittest
from collections import defaultdict

REPO_ROOT = pathlib.Path(__file__).resolve().parents[2]
EXTENSIONS_DIR = REPO_ROOT / "extensions"
ROM_PATH = pathlib.Path("/home/dev/z72-qemu/.local/firmware/eg1840_mas_01700.bin")

ROM_BASE_VA = 0x10020000
DATA_ROM_VA = 0x12399F94
DATA_RAM_VA = 0xB1800000
DATA_LEN = 0xAEDB8
TASK_TABLE_0_VA = 0xB18AB564
TASK_TABLE_1_VA = 0xB18AC5E8
TASK_ENTRY_SIZE = 28

# Legacy `.island` field is ignored by extensions/sdk/core/inline_call.c (the
# SDK owns a dynamic pool at 0x0ff00000u). Track known stale duplicates so any
# new accidental reuse fails immediately.
KNOWN_LEGACY_ISLAND_DUPLICATES: dict[int, set[tuple[str, int]]] = {
    0x100FF868: {
        ("extensions/plugins/dng_playback/dng.c", 0x104B5A82),
        ("extensions/plugins/non_cpu_lens/profiles.c", 0x104E5A92),
    },
}

# Known stock C 1.70 task priorities verified directly from eg1840_mas_01700.bin.
EXPECTED_TASKS: list[tuple[int, str, int, int]] = [
    # (task_id, name, core, prio)
    (0x00021, "MOVS_RM", 2, 20),
    (0x00022, "MOVS_RF", 2, 16),
    (0x00023, "MOVS_RA", 2, 16),
    (0x00024, "MOVS_RW", 2, 16),
    (0x00029, "MOVS_CM", 2, 16),
    (0x0002A, "MOVFS_R", 2, 20),
    (0x00037, "GUISRV", 1, 26),
    (0x00042, "SWSRV", 1, 20),
    (0x10005, "AUTOOP", 1, 12),
    (0x1000A, "APPLV", 1, 28),
    (0x10034, "MRAP_M", 2, 24),
    (0x1003D, "BE_REC", 2, 24),
    (0x10058, "LVMIPU", 2, 16),
    (0x1005B, "LVENC", 2, 16),
]

# Core 2 workers confirmed to inherit template 0x10005 prio=12 (above all
# native Core 2 movie tasks LVMIPU/LVENC/MOVS_RW=16, MRAP_M/BE_REC=24).
CORE2_TASK_LAUNCHES: list[tuple[str, str, int | None]] = [
    # (rel_path, worker_name, explicit_prio_or_None)
    ("extensions/plugins/movie_open_gate/movie_open_gate.c", "worker", 30),
    ("extensions/plugins/movie_nlog/record.h", "card_worker", None),
    ("extensions/plugins/movie_raw/record.c", "card_worker", None),
    ("extensions/plugins/pixel_merge/job.c", "merge_worker", None),
    ("extensions/plugins/c_series/burst.c", "fx_input_worker", None),
    ("extensions/plugins/movie_slow_shutter/movie_slow_shutter.c", "worker", None),
]

# Core 1 workers confirmed to inherit template 0x10005 prio=12 (above
# SWSRV=20, GUISRV=26, APPLV=28, APPMENU=28, APPPLAY=28).
CORE1_TASK_LAUNCHES: list[tuple[str, str, int | None]] = [
    ("extensions/plugins/android_mta/send_main.c", "task", None),
    ("extensions/plugins/browser_gallery/service.c", "gallery_worker", None),
    ("extensions/plugins/burst_playback/index.h", "index_worker", None),
    ("extensions/plugins/c_series/burst.c", "worker", None),
    ("extensions/plugins/control_panel_battery/panel.c", "worker", None),
    ("extensions/plugins/flexible_color/render.c", "cloud_init_task", None),
    ("extensions/plugins/ftp_upload/service.c", "ftp_worker", None),
    ("extensions/plugins/lens_exif/service.c", "lx_worker", None),
    ("extensions/plugins/menu_scroll/trace.c", "worker", None),
    ("extensions/plugins/movie_nlog/record.h", "capture_worker", 30),
    ("extensions/plugins/movie_raw/record.c", "capture_worker", 30),
    ("extensions/plugins/pixel_merge/job.c", "menu_watcher", None),
    ("extensions/plugins/pixel_merge/job.c", "merge_helper", 30),
    ("extensions/plugins/pixel_merge/link_platform.h", "worker", 30),
    ("extensions/plugins/pixel_shift/capture.c", "pixel_worker", None),
    ("extensions/plugins/pixel_shift/capture.c", "pixel_capture_worker", None),
    ("extensions/plugins/pre_capture/capture.c", "worker", None),
    ("extensions/plugins/screenshots/capture.c", "worker", None),
    ("extensions/plugins/shoulder_countdown/countdown.c", "worker", None),
]

# Confirmed blocking 0x10360f19 calls that cast the return value to void and
# unconditionally unlock with 0x10360f13 even if acquire fails.
MUTEX_SITES_IGNORING_RETURN: list[tuple[str, int, str]] = [
    ("extensions/plugins/movie_limit/movie_limit.c", 92, "0xb188abd8u"),
    ("extensions/plugins/movie_raw/record.c", 1408, "0xb188abd8u"),
    ("extensions/plugins/movie_raw/record.c", 1807, "0xb188abdcu"),
    ("extensions/plugins/movie_raw/record.c", 1811, "0xb188abdcu"),
    ("extensions/plugins/movie_raw/movie_raw_directory.h", 16, "0xb188ac4cu"),
    ("extensions/plugins/movie_raw/movie_raw_mov_sink.h", 24, "0xb188ac4cu"),
]


def _strip_comments_preserve_lines(text: str) -> str:
    text = re.sub(
        r"/\*.*?\*/",
        lambda m: "\n" * m.group(0).count("\n"),
        text,
        flags=re.S,
    )
    return re.sub(r"//[^\n]*", "", text)


def _parse_int(token: str) -> int:
    return int(token.strip().rstrip("uUlL"), 0)


def _parse_inline_site_body(body: str) -> dict[str, int] | None:
    parts = [p.strip() for p in body.split(",") if p.strip()]
    if not parts:
        return None
    if any("=" in p for p in parts):
        fields: dict[str, int] = {}
        for p in parts:
            if "=" not in p:
                return None
            k, v = p.split("=", 1)
            k = k.strip().lstrip(".")
            if k in ("site", "original", "continuation", "island"):
                try:
                    fields[k] = _parse_int(v)
                except ValueError:
                    return None
        if {"site", "original", "continuation"} <= fields.keys():
            fields.setdefault("island", 0)
            return fields
        return None
    if len(parts) in (3, 4):
        try:
            vals = [_parse_int(p) for p in parts]
        except ValueError:
            return None
        if 0x10020000 <= vals[0] <= 0x12497B78:
            return {
                "site": vals[0],
                "original": vals[1],
                "continuation": vals[2],
                "island": vals[3] if len(vals) == 4 else 0,
            }
    return None


def _collect_inline_sites() -> list[tuple[str, int, dict[str, int]]]:
    """Parse every ``struct z72_inline_site`` initializer under ``extensions/``."""
    brace_re = re.compile(r"\{([^{}]+)\}")
    sites: list[tuple[str, int, dict[str, int]]] = []
    seen: set[tuple[str, int, int]] = set()
    files = sorted(
        list(EXTENSIONS_DIR.rglob("*.c")) + list(EXTENSIONS_DIR.rglob("*.h"))
    )
    for path in files:
        rel = path.relative_to(REPO_ROOT).as_posix()
        clean = _strip_comments_preserve_lines(path.read_text(errors="replace"))
        for m in brace_re.finditer(clean):
            body = m.group(1)
            if "0x10" not in body and "0X10" not in body:
                continue
            parsed = _parse_inline_site_body(body)
            if not parsed:
                continue
            ctx = clean[max(0, m.start() - 250) : m.start()]
            is_designated = ".site" in body
            has_island = 0x100FF000 <= parsed["island"] < 0x10100000
            in_inline_ctx = (
                "z72_inline_site" in ctx
                or "sites" in ctx.lower()
                or "hooks" in ctx.lower()
            )
            if not (is_designated or has_island or (in_inline_ctx and 0x10020000 <= parsed["site"] < 0x10900000)):
                continue
            # Exclude plain caller-address lists (e.g. delete_hooks.c:plain[])
            if not (is_designated or has_island) and (
                0x10020000 <= parsed["original"] < 0x10900000
                and 0x10020000 <= parsed["continuation"] < 0x10900000
                and parsed["island"] == 0
            ):
                continue
            line = clean[: m.start()].count("\n") + 1
            key = (rel, line, parsed["site"])
            if key not in seen:
                seen.add(key)
                sites.append((rel, line, parsed))
    return sites


def _read_rom_u32(rom: bytes, va: int) -> int:
    off = va - ROM_BASE_VA
    if off < 0 or off + 4 > len(rom):
        raise ValueError(f"VA 0x{va:08x} outside ROM range")
    return struct.unpack_from("<I", rom, off)[0]


def _read_task_tables(rom: bytes) -> dict[int, tuple[str, int, int, int]]:
    """Return mapping ``task_id -> (name, core, prio, stack)`` from C 1.70 ROM."""
    data_off = DATA_ROM_VA - ROM_BASE_VA
    data = rom[data_off : data_off + DATA_LEN]
    tasks: dict[int, tuple[str, int, int, int]] = {}
    for table_va, base_id in ((TASK_TABLE_0_VA, 0x00000), (TASK_TABLE_1_VA, 0x10000)):
        for idx in range(256):
            off = (table_va - DATA_RAM_VA) + idx * TASK_ENTRY_SIZE
            if off + TASK_ENTRY_SIZE > len(data):
                break
            raw = data[off : off + TASK_ENTRY_SIZE]
            core = raw[0]
            if core not in (1, 2):
                break
            prio = struct.unpack_from("<I", raw, 4)[0]
            stack = struct.unpack_from("<I", raw, 8)[0]
            name = raw[16:24].split(b"\x00", 1)[0].decode("ascii", "replace")
            tasks[base_id + idx] = (name, core, prio, stack)
    return tasks


def _collect_shared_movie_slots() -> dict[int, list[tuple[str, str]]]:
    """Collect RAM function-pointer slots used by movie hook replacement."""
    slot_re = re.compile(r"\b([A-Z_][A-Z0-9_]*(?:SLOT|CB|DRIVER))\s*=\s*(0x[0-9a-fA-F]+u?)")
    by_addr: dict[int, list[tuple[str, str]]] = defaultdict(list)
    for path in sorted(list(EXTENSIONS_DIR.rglob("*.c")) + list(EXTENSIONS_DIR.rglob("*.h"))):
        rel = path.relative_to(REPO_ROOT).as_posix()
        txt = path.read_text(errors="replace")
        for m in slot_re.finditer(txt):
            addr = int(m.group(2).rstrip("uU"), 16)
            if 0xB1000000 <= addr < 0xB4000000:
                by_addr[addr].append((m.group(1), rel))
    return {addr: owners for addr, owners in by_addr.items() if len(owners) > 1}


class TestInlineHookInvariants(unittest.TestCase):
    """Static and ROM-backed invariants for all z72_inline_site declarations."""

    def test_inline_sites_found_and_unique(self) -> None:
        sites = _collect_inline_sites()
        self.assertGreaterEqual(
            len(sites), 200, f"Expected >=200 inline sites, found {len(sites)}"
        )

        by_site: dict[int, list[tuple[str, int]]] = defaultdict(list)
        for rel, line, entry in sites:
            by_site[entry["site"]].append((rel, line))

        duplicates = {
            f"0x{va:08x}": locs for va, locs in by_site.items() if len(locs) > 1
        }
        self.assertEqual(duplicates, {}, f"Duplicate inline hook sites: {duplicates}")

        sorted_vas = sorted(by_site)
        overlaps = [
            (hex(a), hex(b), by_site[a], by_site[b])
            for a, b in zip(sorted_vas, sorted_vas[1:])
            if b - a < 4
        ]
        self.assertEqual(overlaps, [], f"Overlapping Thumb-2 hook windows: {overlaps}")

    def test_inline_site_legacy_islands_no_new_duplicates(self) -> None:
        sites = _collect_inline_sites()
        by_island: dict[int, set[tuple[str, int]]] = defaultdict(set)
        for rel, _line, entry in sites:
            if entry["island"]:
                by_island[entry["island"]].add((rel, entry["site"]))

        unexpected: dict[str, list[tuple[str, str]]] = {}
        for island, owners in sorted(by_island.items()):
            if len(owners) > 1 and owners != KNOWN_LEGACY_ISLAND_DUPLICATES.get(island):
                unexpected[f"0x{island:08x}"] = sorted(
                    (rel, f"0x{site:08x}") for rel, site in owners
                )
        self.assertEqual(
            unexpected,
            {},
            f"Unexpected duplicate legacy .island values: {unexpected}",
        )

    @unittest.skipUnless(ROM_PATH.is_file(), "stock C 1.70 master ROM not present locally")
    def test_inline_sites_match_stock_c170_rom(self) -> None:
        rom = ROM_PATH.read_bytes()
        sites = _collect_inline_sites()
        self.assertGreaterEqual(len(sites), 200)

        mismatches: list[str] = []
        for rel, line, entry in sites:
            rom_orig = _read_rom_u32(rom, entry["site"])
            rom_cont = _read_rom_u32(rom, entry["site"] + 4)
            if rom_orig != entry["original"] or rom_cont != entry["continuation"]:
                mismatches.append(
                    f"{rel}:{line} site=0x{entry['site']:08x} "
                    f"code=(0x{entry['original']:08x}, 0x{entry['continuation']:08x}) "
                    f"rom=(0x{rom_orig:08x}, 0x{rom_cont:08x})"
                )
        self.assertEqual(mismatches, [], "ROM byte mismatches:\n" + "\n".join(mismatches))


class TestMovieHookSlotMatrix(unittest.TestCase):
    """Ensure shared RAM hook slots are guarded by mutual exclusion or leases."""

    def test_shared_movie_hook_slots_are_coordinated(self) -> None:
        shared = _collect_shared_movie_slots()
        # Every multi-owner slot must be guarded either by z72_movie_mode_claim
        # (OPEN_GATE excludes RAW/NLOG/SLOW; RAW excludes NLOG) or by the SDK
        # frame_producers lease dispatcher.
        expected_guarded: dict[int, set[str]] = {
            0xB1D41B2C: {"movie_open_gate", "movie_slow_shutter"},
            0xB1F58DFC: {"movie_open_gate", "movie_slow_shutter"},
            0xB2BD0FA4: {"movie_open_gate", "movie_slow_shutter"},
            0xB2BCF490: {"movie_open_gate", "movie_nlog", "frame_producers.c"},
            0xB2BD0F98: {"movie_open_gate", "movie_nlog", "frame_producers.c"},
        }
        for addr, owners in sorted(shared.items()):
            self.assertIn(
                addr,
                expected_guarded,
                f"Uncoordinated shared RAM slot 0x{addr:08x}: {owners}",
            )
            owner_tags = {
                (
                    pathlib.Path(rel).name
                    if "/sdk/" in rel
                    else pathlib.Path(rel).parts[2]
                )
                for _name, rel in owners
            }
            self.assertTrue(
                owner_tags <= expected_guarded[addr],
                f"New owner on slot 0x{addr:08x}: {owner_tags} vs {expected_guarded[addr]}",
            )

    def test_movie_mode_claim_excludes_open_gate_and_recorders(self) -> None:
        src = (REPO_ROOT / "extensions/sdk/movie/movie_capture.c").read_text()
        self.assertIn("Z72_MOVIE_RAW|Z72_MOVIE_NLOG", src)
        self.assertIn("if (mode==Z72_MOVIE_OPEN_GATE) return recorders|Z72_MOVIE_SLOW|mode;", src)
        self.assertIn("return Z72_MOVIE_OPEN_GATE|(mode==Z72_MOVIE_SLOW ? mode : recorders);", src)
        self.assertIn("__atomic_compare_exchange_n(target,&expected,replacement", src)


class TestTaskPriorityInvariants(unittest.TestCase):
    """Audit plugin worker priorities against stock C 1.70 task tables."""

    @unittest.skipUnless(ROM_PATH.is_file(), "stock C 1.70 master ROM not present locally")
    def test_rom_task_table_template_0x10005_and_native_priorities(self) -> None:
        rom = ROM_PATH.read_bytes()
        tasks = _read_task_tables(rom)
        self.assertGreater(len(tasks), 150)
        for tid, expected_name, expected_core, expected_prio in EXPECTED_TASKS:
            self.assertIn(tid, tasks, f"Missing task 0x{tid:05x} ({expected_name})")
            name, core, prio, _stack = tasks[tid]
            self.assertEqual(name, expected_name, f"Task 0x{tid:05x} name mismatch")
            self.assertEqual(core, expected_core, f"Task {name} core mismatch")
            self.assertEqual(prio, expected_prio, f"Task {name} priority mismatch")

    def test_movie_open_gate_worker_lowers_core2_priority(self) -> None:
        src = (REPO_ROOT / "extensions/plugins/movie_open_gate/movie_open_gate.c").read_text()
        self.assertRegex(src, r"task_descriptor\[1\]\s*=\s*30u\s*;")

    def test_task_launch_inventory_matches_repo(self) -> None:
        discovered: set[str] = set()
        pat = re.compile(r"103dc46b|z72_native_task_start", re.I)
        for path in sorted((EXTENSIONS_DIR / "plugins").rglob("*.[ch]")):
            if pat.search(path.read_text(errors="replace")):
                discovered.add(path.relative_to(REPO_ROOT).as_posix())
        expected = {p for p, _, _ in CORE2_TASK_LAUNCHES} | {
            p for p, _, _ in CORE1_TASK_LAUNCHES
        }
        self.assertEqual(
            discovered,
            expected,
            f"Plugin task-launch files changed: added={discovered - expected}, removed={expected - discovered}",
        )

    @unittest.expectedFailure
    def test_core2_workers_do_not_inherit_autoop_priority(self) -> None:
        """Known bugs: 5 Core 2 workers inherit 0x10005 (AUTOOP, prio=12).

        Above Core 2 native movie tasks LVMIPU/LVENC/MOVS_RW/RF/RA/CM (16),
        AF_AREA (18), MOVS_RM/MOVFS_R (20), MRAP_M/BE_REC (24), AWB (26):
        - extensions/plugins/movie_nlog/record.h:268 (card_worker)
        - extensions/plugins/movie_raw/record.c:1723 (card_worker)
        - extensions/plugins/pixel_merge/job.c:244 (merge_worker)
        - extensions/plugins/c_series/burst.c:247 (fx_input_worker)
        - extensions/plugins/movie_slow_shutter/movie_slow_shutter.c:994 (worker)
        """
        violators = [
            f"{rel} ({name}): inherits 0x10005 prio=12 on Core 2"
            for rel, name, prio in CORE2_TASK_LAUNCHES
            if prio is None or prio < 27
        ]
        self.assertEqual(violators, [], "\n".join(violators))

    @unittest.expectedFailure
    def test_core1_workers_do_not_inherit_autoop_priority(self) -> None:
        """Known issue: 14 Core 1 workers inherit 0x10005 (AUTOOP, prio=12).

        Above Core 1 native tasks LENSSVC/BVRSVC (14), BE_COM/VRCALC (18),
        SWSRV (20), STGREC (22), BE_RECPC (24), GUISRV/AESVC (26),
        APPLV/APPMENU/APPPLAY (28).
        """
        violators = [
            f"{rel} ({name}): inherits 0x10005 prio=12 on Core 1"
            for rel, name, prio in CORE1_TASK_LAUNCHES
            if prio is None or prio < 29
        ]
        self.assertEqual(violators, [], "\n".join(violators))


class TestBlockingMutexInvariants(unittest.TestCase):
    """Audit remaining 0x10360f19 blocking mutex calls across extensions/."""

    @unittest.skipUnless(ROM_PATH.is_file(), "stock C 1.70 master ROM not present locally")
    def test_rom_mutex_primitives_and_native_lock_order(self) -> None:
        rom = ROM_PATH.read_bytes()
        # 0x10360f18: push {r4, lr}; ldr r0, [r0]; mov.w r1, #-1; blx 0x101046f8;
        # returns 0 on error, 1 on success.
        self.assertEqual(_read_rom_u32(rom, 0x10360F18), 0x6800B510)
        self.assertEqual(_read_rom_u32(rom, 0x10360F1C), 0x31FFF04F)
        # 0x10360f12: ldr r0, [r0]; b.w 0x101049ec (unlock).
        self.assertEqual(_read_rom_u32(rom, 0x10360F12) & 0xFFFF, 0x6800)
        # 0x10457bbc acquires 0xb188abd8 then calls 0x104572f4 (same order as movie_limit_ui).
        self.assertEqual(_read_rom_u32(rom, 0x10457BC0), 0xF7091F00)
        # 0x104863a6 acquires 0xb1811778 (OG_RECORD_MUTEX/VIDEO_MUTEX) before queue ops.
        self.assertEqual(_read_rom_u32(rom, 0x104863A2), 0x000CF105)

    def test_movie_limit_record_uses_trylock(self) -> None:
        src = (REPO_ROOT / "extensions/plugins/movie_limit/movie_limit.c").read_text()
        self.assertIn("ML_CALL(0x10360f2fu,int,z72_u32,z72_u32)(0xb188abd8u,0u)", src)

    def test_movie_slow_shutter_unlocks_queue_before_video_mutex(self) -> None:
        src = (
            REPO_ROOT / "extensions/plugins/movie_slow_shutter/movie_slow_shutter_frames.h"
        ).read_text()
        idx_q_unlock = src.index("CALL(0x10360f13u,void,u32)(VIDEO_QUEUE+0x20u);")
        idx_m_lock = src.index("CALL(0x10360f19u,int,u32)(VIDEO_MUTEX)")
        self.assertLess(
            idx_q_unlock,
            idx_m_lock,
            "VIDEO_QUEUE+0x20 must be released before acquiring VIDEO_MUTEX",
        )

    @unittest.expectedFailure
    def test_blocking_mutex_return_values_checked(self) -> None:
        """Known bugs: 6 blocking 0x10360f19 calls ignore return value and unlock unconditionally.

        0x10360f19 returns 1 on success and 0 on failure; casting to void and
        calling 0x10360f13 unconditionally risks spurious unlock on error:
        - movie_limit/movie_limit.c:92 (0xb188abd8u)
        - movie_raw/record.c:1408 (0xb188abd8u, also Core 2 prio=12 vs Core 1 prio=28 inversion)
        - movie_raw/record.c:1807, 1811 (0xb188abdcu)
        - movie_raw/movie_raw_directory.h:16 (0xb188ac4cu)
        - movie_raw/movie_raw_mov_sink.h:24 (0xb188ac4cu)
        """
        void_locks: list[str] = []
        for path in sorted(EXTENSIONS_DIR.rglob("*.[ch]")):
            rel = path.relative_to(REPO_ROOT).as_posix()
            for lineno, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
                if re.search(r"0x10360f19u\s*,\s*void\b", line):
                    void_locks.append(f"{rel}:{lineno}: {line.strip()}")
        self.assertEqual(
            void_locks,
            [],
            f"Found {len(void_locks)} blocking mutex calls ignoring return value:\n"
            + "\n".join(void_locks),
        )

    def test_void_blocking_mutex_inventory_matches_known_sites(self) -> None:
        found: list[tuple[str, int]] = []
        for path in sorted(EXTENSIONS_DIR.rglob("*.[ch]")):
            rel = path.relative_to(REPO_ROOT).as_posix()
            for lineno, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
                if re.search(r"0x10360f19u\s*,\s*void\b", line):
                    found.append((rel, lineno))
        expected = [(rel, lineno) for rel, lineno, _ in MUTEX_SITES_IGNORING_RETURN]
        self.assertEqual(
            sorted(found),
            sorted(expected),
            f"Void 0x10360f19 call sites changed: found={found}, expected={expected}",
        )


if __name__ == "__main__":
    unittest.main()
