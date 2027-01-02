# SPDX-License-Identifier: MIT
"""Unit and integration tests for module builder, inline hook checks, and coverage tooling."""

from __future__ import annotations

import binascii
from hashlib import sha256
import io
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import types
import unittest
from unittest import mock

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
for _p in (str(TESTS_DIR), str(REPO_ROOT)):
    if _p not in sys.path:
        sys.path.insert(0, _p)

from extensions.tools import inline_hooks  # noqa: E402
from extensions.tools import module as mod_packer  # noqa: E402
from extensions.tools import module_registry  # noqa: E402
from extensions.tools import wifi_aux  # noqa: E402
from tools import build_ad_card_host  # noqa: E402
from tools import coverage_report  # noqa: E402


def _make_elf32_arm(
    *,
    ident: bytes = b"\x7fELF\x01\x01\x01" + bytes(9),
    e_machine: int = 40,
    e_entry: int = 1,
    e_shentsize: int = 40,
    image_size: int = 32,
    memory_size: int | None = None,
    alloc_sections: list[tuple[int, int, bytes, int]] | None = None,
    extra_symbols: list[tuple[str, int, int]] | None = None,
    relocs: list[tuple[int, int]] | None = None,
    reloc_target_flags: int = 2,
    include_null_sym: bool = True,
    include_non_alloc_section: bool = False,
) -> bytes:
    """Build a minimal little-endian ELF32 ARM image matching module.from_elf's parser."""
    if memory_size is None:
        memory_size = image_size
    if alloc_sections is None:
        alloc_sections = [(1, 0, b"\x00" * min(image_size, 16), 2)]

    # Section table layout:
    # 0: SHT_NULL
    # 1..: alloc_sections (kind, addr, payload, flags)
    # optional non-alloc section
    # strtab (sh_type=3)
    # symtab (sh_type=2)
    # optional rel section (sh_type=9)
    shdrs: list[tuple[int, ...]] = [(0, 0, 0, 0, 0, 0, 0, 0, 0, 0)]
    body = bytearray()
    header_size = 52

    def append_blob(raw: bytes) -> tuple[int, int]:
        off = header_size + len(body)
        body.extend(raw)
        return off, len(raw)

    for kind, addr, payload, flags in alloc_sections:
        if kind == 8:
            shdrs.append((0, kind, flags, addr, header_size + len(body), len(payload), 0, 0, 4, 0))
        else:
            off, sz = append_blob(payload)
            shdrs.append((0, kind, flags, addr, off, sz, 0, 0, 4, 0))

    target_sec_idx = 1 if alloc_sections else 0
    if include_non_alloc_section:
        off, sz = append_blob(b"note")
        shdrs.append((0, 1, 0, 0, off, sz, 0, 0, 1, 0))

    strtab = bytearray(b"\x00")
    sym_entries = bytearray()
    if include_null_sym:
        sym_entries.extend(struct.pack("<IIIBBH", 0, 0, 0, 0, 0, 0))

    symbols: list[tuple[str, int, int]] = []
    if image_size is not None:
        symbols.append(("__image_end", image_size, 1))
    if memory_size is not None:
        symbols.append(("__memory_end", memory_size, 1))
    symbols.extend(extra_symbols or ())

    for name, value, shndx in symbols:
        name_off = len(strtab)
        strtab.extend(name.encode("utf-8") + b"\x00")
        sym_entries.extend(struct.pack("<IIIBBH", name_off, value, 0, 0, 0, shndx))

    str_off, str_sz = append_blob(bytes(strtab))
    strtab_idx = len(shdrs)
    shdrs.append((0, 3, 0, 0, str_off, str_sz, 0, 0, 1, 0))

    sym_off, sym_sz = append_blob(bytes(sym_entries))
    symtab_idx = len(shdrs)
    shdrs.append((0, 2, 0, 0, sym_off, sym_sz, strtab_idx, 1, 4, 16))

    if relocs is not None:
        rel_blob = b"".join(struct.pack("<II", addr, info) for addr, info in relocs)
        rel_off, rel_sz = append_blob(rel_blob)
        rel_target = target_sec_idx
        if reloc_target_flags == 0:
            off_n, sz_n = append_blob(b"\x00\x00\x00\x00")
            rel_target = len(shdrs)
            shdrs.append((0, 1, 0, 0, off_n, sz_n, 0, 0, 4, 0))
        shdrs.append((0, 9, 0, 0, rel_off, rel_sz, symtab_idx, rel_target, 4, 8))

    shoff = header_size + len(body)
    sh_table = b"".join(struct.pack("<10I", *s) for s in shdrs)
    ehdr = struct.pack(
        "<16sHHIIIIIHHHHHH",
        ident,
        2,  # ET_EXEC
        e_machine,
        1,  # EV_CURRENT
        e_entry,
        0,  # e_phoff
        shoff,
        0,  # e_flags
        header_size,
        0,  # e_phentsize
        0,  # e_phnum
        e_shentsize,
        len(shdrs),
        0,  # e_shstrndx
    )
    return ehdr + bytes(body) + sh_table


def _valid_registry_features() -> list[str]:
    names: list[str] = [*module_registry.REQUIRED, *module_registry.SERVICES]
    for _, members, *_ in module_registry.MODULES:
        names.extend(members.split())
    return [f"z72_{name}" for name in names]


class TestModuleBuilder(unittest.TestCase):
    def test_seal_and_valid_main_and_slave_modules(self) -> None:
        # Image holds two pointers (at offset 4 -> image offset 8, at offset 8 -> BSS offset 20).
        payload = bytearray(16)
        struct.pack_into("<I", payload, 4, 8)
        struct.pack_into("<I", payload, 8, 20)
        elf = _make_elf32_arm(
            e_entry=1,  # Thumb bit set, offset 0
            image_size=16,
            memory_size=32,
            alloc_sections=[
                (1, 0, bytes(payload), 2),  # PROGBITS
                (8, 16, bytes(16), 3),  # NOBITS (BSS)
            ],
            extra_symbols=[("entry", 1, 1), ("$t", 0, 1)],
            # Out-of-order R_ARM_ABS32 relocs + relative reloc (R_ARM_THM_CALL=10, R_ARM_NONE=0)
            relocs=[(8, 2), (4, 2), (0, 10), (2, 0)],
            include_non_alloc_section=True,
        )

        main_bin, main_report = mod_packer.from_elf(elf, slave=False)
        self.assertEqual(main_bin[:4], b"Z72M")
        magic, ver, target, file_size, img_sz, bss_sz, entry_off, nrel = struct.unpack_from("<4s7I", main_bin, 0)
        self.assertEqual((magic, ver, target), (b"Z72M", 1, mod_packer.TARGET))
        self.assertEqual((file_size, img_sz, bss_sz, entry_off, nrel), (len(main_bin), 16, 16, 0, 2))
        self.assertEqual(main_report["relocations"], [4, 8])
        self.assertIn("entry", main_report["symbols"])
        self.assertNotIn("$t", main_report["symbols"])

        # Verify CRC32 integrity in header bytes 32..36.
        stored_crc, = struct.unpack_from("<I", main_bin, 32)
        zeroed = bytearray(main_bin)
        zeroed[32:36] = bytes(4)
        self.assertEqual(stored_crc, binascii.crc32(zeroed))
        self.assertEqual(mod_packer.seal(zeroed), main_bin)

        # Slave image magic must be Z72S.
        slave_bin, _ = mod_packer.from_elf(elf, slave=True)
        self.assertEqual(slave_bin[:4], b"Z72S")

        # Relocations targeting non-allocated sections are ignored even if unsupported type.
        elf_ignored_rel = _make_elf32_arm(
            e_entry=1,
            image_size=16,
            memory_size=16,
            relocs=[(0, 99)],
            reloc_target_flags=0,
        )
        _, ignored_report = mod_packer.from_elf(elf_ignored_rel)
        self.assertEqual(ignored_report["relocations"], [])

    def test_from_elf_rejects_malformed_headers_symbols_bounds_and_relocs(self) -> None:
        bad_cases = [
            ("bad magic", _make_elf32_arm(ident=b"\x7fBAD\x01\x01\x01" + bytes(9)), "little-endian ELF32 ARM"),
            ("ELF64 class", _make_elf32_arm(ident=b"\x7fELF\x02\x01\x01" + bytes(9)), "little-endian ELF32 ARM"),
            ("big-endian", _make_elf32_arm(ident=b"\x7fELF\x01\x02\x01" + bytes(9)), "little-endian ELF32 ARM"),
            ("non-ARM arch", _make_elf32_arm(e_machine=3), "little-endian ELF32 ARM"),
            ("bad shsize", _make_elf32_arm(e_shentsize=44), "Unexpected section format"),
            ("undefined sym", _make_elf32_arm(extra_symbols=[("missing_fn", 0, 0)]), "Undefined module symbol: missing_fn"),
            ("zero image", _make_elf32_arm(image_size=0, memory_size=16, alloc_sections=[]), "Invalid module image or Thumb entry"),
            ("bss < image", _make_elf32_arm(image_size=16, memory_size=8), "Invalid module image or Thumb entry"),
            ("non-Thumb entry", _make_elf32_arm(e_entry=0, image_size=16), "Invalid module image or Thumb entry"),
            ("entry OOB", _make_elf32_arm(e_entry=17, image_size=16), "Invalid module image or Thumb entry"),
            (
                "alloc outside image",
                _make_elf32_arm(image_size=16, alloc_sections=[(1, 12, b"\x00" * 8, 2)]),
                "Allocated section outside image",
            ),
            (
                "unaligned ABS32",
                _make_elf32_arm(image_size=16, relocs=[(2, 2)]),
                "Unaligned or out-of-bounds pointer relocation",
            ),
            (
                "OOB ABS32",
                _make_elf32_arm(image_size=16, relocs=[(16, 2)]),
                "Unaligned or out-of-bounds pointer relocation",
            ),
            (
                "ABS32 target outside memory",
                _make_elf32_arm(
                    image_size=16,
                    memory_size=24,
                    alloc_sections=[(1, 0, struct.pack("<I", 24) + bytes(12), 2)],
                    relocs=[(0, 2)],
                ),
                "Absolute pointer outside module",
            ),
            (
                "unsupported reloc",
                _make_elf32_arm(image_size=16, relocs=[(4, 99)]),
                "Unsupported ARM relocation 99 at 0x4",
            ),
            (
                "duplicate reloc",
                _make_elf32_arm(image_size=16, relocs=[(4, 2), (4, 2)]),
                "Duplicate relocation",
            ),
        ]
        for label, elf, expected in bad_cases:
            with self.subTest(case=label):
                with self.assertRaisesRegex(ValueError, expected):
                    mod_packer.from_elf(elf)

        # >MAX_MEMORY limit (both default 12 MiB and explicit custom limit).
        over_custom = _make_elf32_arm(image_size=16, memory_size=(2 << 20) + 4)
        with self.assertRaisesRegex(ValueError, "2 MiB memory limit"):
            mod_packer.from_elf(over_custom, max_memory=2 << 20)

        over_default = _make_elf32_arm(image_size=16, memory_size=mod_packer.MAX_MEMORY + 4)
        with self.assertRaisesRegex(ValueError, "12 MiB memory limit"):
            mod_packer.from_elf(over_default)

        # >MAX_FILE (4 MiB) limit: image fits in MAX_MEMORY, but HEADER + image exceeds MAX_FILE.
        over_file = _make_elf32_arm(
            image_size=mod_packer.MAX_FILE,
            memory_size=mod_packer.MAX_FILE,
            alloc_sections=[],
        )
        with self.assertRaisesRegex(ValueError, "4 MiB file limit"):
            mod_packer.from_elf(over_file)

    def test_parse_stack_usage(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-su-test-") as tmp:
            td = Path(tmp)
            self.assertEqual(mod_packer._parse_stack_usage(td / "missing.su"), {})
            su = td / "sample.su"
            su.write_text(
                "\n"
                "malformed-line-no-tabs\n"
                "only\ttwo\n"
                "/src/foo.c:12:5:foo_fn\t64\tstatic\n"
                "bar.c:40:1:bar_fn\t128\tdynamic,bounded\n",
                encoding="utf-8",
            )
            parsed = mod_packer._parse_stack_usage(su)
            self.assertEqual(parsed, {"foo_fn": (64, "static"), "bar_fn": (128, "dynamic,bounded")})

    def test_build_mocked_options_and_windows_linker_name(self) -> None:
        elf = _make_elf32_arm(e_entry=1, image_size=16, memory_size=24)
        commands: list[list[str]] = []
        hook_calls: list[tuple[list[str], tuple[Path, ...]]] = []

        def fake_run(cmd: list[object], check: bool = False) -> subprocess.CompletedProcess[str]:
            self.assertTrue(check)
            s_cmd = [str(c) for c in cmd]
            commands.append(s_cmd)
            out_path = Path(s_cmd[s_cmd.index("-o") + 1])
            if s_cmd[0].startswith("ld.lld"):
                out_path.write_bytes(elf)
            else:
                out_path.write_bytes(b"obj")
                out_path.with_suffix(".su").write_text("a.c:1:1:z72_entry\t32\tstatic\n", encoding="utf-8")
            return subprocess.CompletedProcess(s_cmd, 0)

        with tempfile.TemporaryDirectory(prefix="z72-modbuild-mock-") as tmp:
            td = Path(tmp)
            src = td / "entry.c"
            src.write_text("int z72_entry(void) { return 0; }\n", encoding="utf-8")
            elf_out = td / "saved.elf"
            with mock.patch.object(mod_packer.subprocess, "run", side_effect=fake_run):
                with mock.patch.object(mod_packer, "os", types.SimpleNamespace(name="nt", cpu_count=os.cpu_count)):
                    packed, report = mod_packer.build(
                        src,
                        slave=True,
                        include_dirs=(td / "inc",),
                        defines=("FOO=1",),
                        keep=("z72_entry",),
                        source_flags=((src, ("-O2",)), (src, ("-DEXTRA=1",))),
                        check_sources=lambda compiler, sources: hook_calls.append((list(compiler), tuple(sources))),
                        elf_output=elf_out,
                        stack_usage=True,
                    )
            self.assertEqual(packed[:4], b"Z72S")
            self.assertEqual(elf_out.read_bytes(), elf)
            self.assertEqual(report["stack_usage"][str(src)], {"z72_entry": (32, "static")})
            self.assertEqual(len(hook_calls), 1)
            cc_cmd = next(c for c in commands if c[0] == "clang")
            self.assertIn("-mcpu=cortex-a7", cc_cmd)
            self.assertIn("-fno-pic", cc_cmd)
            self.assertIn("-fstack-usage", cc_cmd)
            self.assertIn("-O2", cc_cmd)
            self.assertIn("-DEXTRA=1", cc_cmd)
            self.assertIn("-DFOO=1", cc_cmd)
            self.assertTrue(any("sdk/abi" in arg.replace("\\", "/") for arg in cc_cmd if arg.startswith("-I")))
            ld_cmd = next(c for c in commands if c[0].startswith("ld.lld"))
            self.assertEqual(ld_cmd[0], "ld.lld.exe")
            self.assertIn("--gc-sections", ld_cmd)
            self.assertIn("--undefined=z72_entry", ld_cmd)

    def test_build_and_cli_main_real_minimal_module(self) -> None:
        llvm_bin = os.environ.get("Z72_LLVM_BIN", "").strip() or "/usr/lib/llvm-20/bin"
        if not (Path(llvm_bin) / "clang").is_file():
            self.skipTest("LLVM clang not available")
        with tempfile.TemporaryDirectory(prefix="z72-mod-cli-") as tmp:
            td = Path(tmp)
            src = td / "tiny.c"
            src.write_text(
                "static int counter;\n"
                "int z72_main(void) { return ++counter; }\n",
                encoding="utf-8",
            )
            out_bin = td / "TINY.BIN"
            new_env = {**os.environ, "PATH": f"{llvm_bin}{os.pathsep}{os.environ.get('PATH', '')}"}
            stdout_buf = io.StringIO()
            with mock.patch.dict(os.environ, new_env, clear=False):
                with mock.patch.object(sys, "argv", ["module.py", str(src), "--output", str(out_bin)]):
                    with mock.patch.object(sys, "stdout", stdout_buf):
                        mod_packer.main()
            self.assertTrue(out_bin.is_file())
            self.assertEqual(out_bin.read_bytes()[:4], b"Z72M")
            report = json.loads(stdout_buf.getvalue())
            self.assertGreater(report["image_bytes"], 0)
            self.assertGreaterEqual(report["bss_bytes"], 4)

            # Existing output path is refused via 'xb' open mode.
            with mock.patch.dict(os.environ, new_env, clear=False):
                with mock.patch.object(sys, "argv", ["module.py", str(src), "--output", str(out_bin)]):
                    with self.assertRaises(FileExistsError):
                        mod_packer.main()


class TestInlineHooks(unittest.TestCase):
    def test_clean_multi_unit_pass_and_allowed_read_exception(self) -> None:
        ir_map = {
            "a.c": (
                f'@hook_a = internal constant %struct.z72_inline_site '
                f'{{ i32 {0x10000100}, i32 0, i32 0, i32 0 }}\n'
                f'define void @reader_after_patch() {{\n'
                f'  %v = load i16, ptr inttoptr (i32 {0x10000104} to ptr)\n'
                f'  %outside = load i32, ptr inttoptr (i32 {0x0FFFFFF0} to ptr)\n'
                f'  ret void\n'
                f'}}\n'
            ).encode("utf-8"),
            "extensions/sdk/core/inline_call.c": (
                f'@property_reader = internal constant [2 x %struct.z72_inline_site] ['
                f'%struct.z72_inline_site {{ i32 {0x10000108}, i32 1, i32 2, i32 3 }}, '
                f'%struct.z72_inline_site {{ i32 {0x10000200}, i32 4, i32 5, i32 6 }}]\n'
                f'define i32 @z72_property_reader_ready() {{\n'
                f'  %p = load ptr, ptr inttoptr (i32 {0x10000108} to ptr)\n'
                f'  ret i32 1\n'
                f'}}\n'
            ).encode("utf-8"),
        }

        def fake_check_output(cmd: list[str]) -> bytes:
            return ir_map[cmd[-3]]

        with mock.patch.object(inline_hooks.subprocess, "check_output", side_effect=fake_check_output):
            inline_hooks.check(["clang"], list(ir_map.keys()))

    def test_malformed_sites_and_alloca_rejected(self) -> None:
        cases = [
            (
                "non-constant descriptor",
                b'@bad = internal constant %struct.z72_inline_site { i32 ptrtoint (ptr @f to i32), i32 0, i32 0, i32 0 }\n',
                r"unit\.c \(bad\): expected constant z72_inline_site descriptors",
            ),
            (
                "partially constant array",
                (
                    f'@arr = internal constant [2 x %struct.z72_inline_site] ['
                    f'%struct.z72_inline_site {{ i32 {0x10000010}, i32 0, i32 0, i32 0 }}, '
                    f'%struct.z72_inline_site {{ i32 undef, i32 0, i32 0, i32 0 }}]\n'
                ).encode("utf-8"),
                r"unit\.c \(arr\): expected constant z72_inline_site descriptors",
            ),
            (
                "stack alloca site",
                (
                    b"define void @bad_fn() {\n"
                    b"  %s = alloca %struct.z72_inline_site\n"
                    b"  ret void\n"
                    b"}\n"
                ),
                r"unit\.c \(bad_fn\): use a static const z72_inline_site",
            ),
        ]
        for label, payload, pattern in cases:
            with self.subTest(case=label):
                with mock.patch.object(inline_hooks.subprocess, "check_output", return_value=payload):
                    with self.assertRaisesRegex(inline_hooks.HookConflict, pattern):
                        inline_hooks.inspect_unit(["clang"], "unit.c")

    def test_conflicts_invalid_site_duplicate_overlap_and_patched_read(self) -> None:
        # 1. Invalid site addresses: odd, below CODE_START, above CODE_END - 8.
        for bad_addr in (0x10000001, 0x0FFFFFFE, 0x108FFFFA):
            with self.subTest(bad_addr=hex(bad_addr)):
                ir = f"@h = constant %struct.z72_inline_site {{ i32 {bad_addr}, i32 0, i32 0, i32 0 }}\n".encode()
                with mock.patch.object(inline_hooks.subprocess, "check_output", return_value=ir):
                    with self.assertRaisesRegex(inline_hooks.HookConflict, f"invalid site {bad_addr:#010x}"):
                        inline_hooks.check(["clang"], ["bad.c"])

        # 2. Duplicate hook address conflict formatting.
        dup_ir = {
            "a.c": f"@ha = constant %struct.z72_inline_site {{ i32 {0x10001000}, i32 0, i32 0, i32 0 }}\n".encode(),
            "b.c": f"@hb = constant %struct.z72_inline_site {{ i32 {0x10001000}, i32 0, i32 0, i32 0 }}\n".encode(),
        }
        with mock.patch.object(inline_hooks.subprocess, "check_output", side_effect=lambda c: dup_ir[c[-3]]):
            with self.assertRaises(inline_hooks.HookConflict) as ctx:
                inline_hooks.check(["clang"], ["a.c", "b.c"])
        self.assertIn("Inline hook overlap at 0x10001000", str(ctx.exception))
        self.assertIn("a.c (ha, hook 0x10001000)", str(ctx.exception))
        self.assertIn("b.c (hb, hook 0x10001000)", str(ctx.exception))

        # 3. Overlapping instruction range within 8-byte slot (0x10001000 vs 0x10001006).
        ov_ir = {
            "a.c": f"@ha = constant %struct.z72_inline_site {{ i32 {0x10001000}, i32 0, i32 0, i32 0 }}\n".encode(),
            "b.c": f"@hb = constant %struct.z72_inline_site {{ i32 {0x10001006}, i32 0, i32 0, i32 0 }}\n".encode(),
        }
        with mock.patch.object(inline_hooks.subprocess, "check_output", side_effect=lambda c: ov_ir[c[-3]]):
            with self.assertRaises(inline_hooks.HookConflict) as ctx:
                inline_hooks.check(["clang"], ["a.c", "b.c"])
        self.assertIn("Inline hook overlap at 0x10001006", str(ctx.exception))

        # 4. Reading patched bytes from a non-exempt function fails with actionable message.
        rd_ir = {
            "a.c": f"@ha = constant %struct.z72_inline_site {{ i32 {0x10002000}, i32 0, i32 0, i32 0 }}\n".encode(),
            "b.c": (
                f"define i32 @probe() {{\n"
                f"  %v = load volatile i32, ptr inttoptr (i32 {0x10002002} to ptr)\n"
                f"  ret i32 %v\n"
                f"}}\n"
            ).encode(),
        }
        with mock.patch.object(inline_hooks.subprocess, "check_output", side_effect=lambda c: rd_ir[c[-3]]):
            with self.assertRaises(inline_hooks.HookConflict) as ctx:
                inline_hooks.check(["clang"], ["a.c", "b.c"])
        self.assertIn("b.c (probe) reads patched code at 0x10002002", str(ctx.exception))
        self.assertIn("Use a shared SDK readiness check.", str(ctx.exception))


class TestCoverageReport(unittest.TestCase):
    def test_metrics_and_subsystem_classification(self) -> None:
        self.assertEqual(coverage_report._metric_dict(0, 0), {"covered": 0, "total": 0, "percent": None})
        self.assertEqual(coverage_report._metric_dict(3, 4), {"covered": 3, "total": 4, "percent": 75.0})
        self.assertEqual(coverage_report._fmt_metric(0, 0), "n/a (0/0)")
        self.assertEqual(coverage_report._fmt_metric(1, 2), "50.0% (1/2)")

        cases = [
            ("extensions/sdk/core/runtime.c", "sdk_core"),
            ("extensions/sdk/abi/slave_peer.h", "sdk_core"),
            ("extensions/sdk/network/wifi_idle.c", "sdk_network"),
            ("extensions/sdk/storage/exif_ifd.h", "sdk_storage"),
            ("extensions/sdk/playback/x.c", "sdk_playback"),
            ("extensions/sdk/settings/x.c", "sdk_settings"),
            ("extensions/sdk/display/x.c", "sdk_display"),
            ("extensions/sdk/menu/x.c", "sdk_menu"),
            ("extensions/sdk/movie/x.c", "sdk_movie"),
            ("host/host.c", "host"),
            ("extensions/tools/module.py", "python_tooling"),
            ("extensions/build_modules.py", "python_tooling"),
            ("tools/coverage_report.py", "python_tooling"),
            ("extensions/plugins/unified_af/unified_af.c", "af_ml"),
            ("extensions/plugins/live_lut/still_jpeg.c", "photo_lut_merge"),
            ("extensions/plugins/menu_scroll/live_thumb.h", "display_osd"),
            ("extensions/plugins/movie_raw/record.c", "video_pipeline"),
            ("extensions/plugins/burst_playback/burst.c", "playback_boot"),
            ("extensions/plugins/ftp_upload/service.c", "wireless_aux"),
            ("extensions/plugins/unknown_plugin/a.c", "other"),
            ("docs/readme.md", "other"),
        ]
        for rel, expected in cases:
            with self.subTest(path=rel):
                self.assertEqual(coverage_report.classify_subsystem(rel), expected)

    def test_find_llvm_tool_resolution_order(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-llvm-find-") as tmp:
            td = Path(tmp)
            exe = "llvm-cov.exe" if os.name == "nt" else "llvm-cov"
            arg_dir = td / "arg"
            arg_dir.mkdir()
            (arg_dir / exe).write_text("", encoding="utf-8")
            env_dir = td / "env"
            env_dir.mkdir()
            (env_dir / exe).write_text("", encoding="utf-8")

            self.assertEqual(coverage_report.find_llvm_tool("llvm-cov", str(arg_dir)), arg_dir / exe)
            with mock.patch.dict(os.environ, {"Z72_LLVM_BIN": str(env_dir)}, clear=False):
                self.assertEqual(coverage_report.find_llvm_tool("llvm-cov", None), env_dir / exe)

            with mock.patch.object(Path, "is_file", return_value=False):
                with mock.patch.object(coverage_report.shutil, "which", return_value="/usr/bin/llvm-cov"):
                    self.assertEqual(coverage_report.find_llvm_tool("llvm-cov", None), Path("/usr/bin/llvm-cov"))
                with mock.patch.object(coverage_report.shutil, "which", return_value=None):
                    with self.assertRaises(FileNotFoundError):
                        coverage_report.find_llvm_tool("llvm-cov", None)

    def test_wrapper_lookup_remapping_and_multi_binary_merge(self) -> None:
        gen_a = "/tmp/z72-wrap/a_wifi_idle.c"
        gen_b = "/tmp/z72-wrap/b_wifi_idle.c"
        manifest = {
            "wrapper_map": {"/tmp/z72-wrap/direct.c": "extensions/sdk/core/work_buffer.c"},
            "wrappers": [
                "ignore-non-dict",
                {
                    "generated": gen_a,
                    "realpath": gen_a,
                    "source": "extensions/sdk/network/wifi_idle.c",
                    # gen lines 3..5 -> orig lines 18..20; gen line 6..7 -> orig lines 25..26
                    "line_map": [[3, 18, 3], [6, 25, 2]],
                },
                {
                    "generated": gen_b,
                    "realpath": gen_b,
                    "source": "extensions/sdk/network/wifi_idle.c",
                    "line_map": [[1, 18, 3], [4, 25, 2]],
                },
            ],
        }
        wmap, line_maps = coverage_report._build_wrapper_lookup(manifest)
        self.assertEqual(
            coverage_report._canonicalize_path(str(REPO_ROOT / "host/host.c"), wmap, line_maps),
            ("host/host.c", None, True),
        )
        self.assertEqual(
            coverage_report._canonicalize_path("/tmp/z72-wrap/direct.c", wmap, line_maps),
            ("extensions/sdk/core/work_buffer.c", None, True),
        )
        self.assertEqual(
            coverage_report._canonicalize_path("/usr/include/stdio.h", wmap, line_maps),
            ("/usr/include/stdio.h", None, False),
        )

        # Binary 1 hits orig lines 18 (1), 19 (1), 25 (0), 26 (0); line 1 is unmapped wrapper glue.
        payload_1 = {
            "data": [
                {
                    "files": [
                        {"filename": "", "segments": []},
                        {"filename": "/tmp/z72-other/wifi_idle.c", "segments": [[1, 1, 1, True, True, False]]},
                        {"filename": "docs/ignored.c", "segments": []},
                        {
                            "filename": gen_a,
                            "segments": [
                                [1, 1],  # short segment ignored
                                [1, 1, 9, True, True, False],  # unmapped line 1 -> dropped
                                [2, 1, 0, False, True, False],  # close unmapped region before line 3
                                [3, 1, 1, True, True, False],
                                [4, 1, 1, True, True, True],  # gap ignored
                                [5, 1, 1, True, True, False],
                                [6, 1, 0, True, True, False],
                                [8, 1, 0, False, True, False],
                            ],
                            "branches": [
                                [3, 1, 3, 5, 1, 0, 0, 0, 4],
                                [1, 1, 1, 5, 1, 1, 0, 0, 4],  # unmapped ls -> dropped
                                [3, 1, 99, 5, 2, 0, 0, 0, 4],  # unmapped le -> falls back to mls
                                [3, 1, 3, 5, 9, 9, 1, 0, 4],  # file_id != 0 -> skipped
                                [3, 1, 3, 5, 9, 9, 0, 0, 5],  # MC/DC DecisionRegion -> skipped
                                [3, 1],  # short -> skipped
                            ],
                        },
                    ],
                    "functions": [
                        {"name": "empty", "count": 1, "filenames": []},
                        {
                            "name": "holds_wifi",
                            "count": 2,
                            "filenames": [gen_a, "/usr/include/x.h"],
                            "regions": [
                                [3, 1, 5, 2, 2, 0, 0, 0],
                                [1, 1, 2, 2, 5, 0, 0, 0],  # unmapped ls
                                [3, 1, 99, 2, 3, 0, 0, 0],  # unmapped le -> mls
                                [3, 1, 5, 2, 1, 1, 0, 0],  # external file
                                [3, 1, 5, 2, 1, 9, 0, 0],  # invalid fid
                                [3, 1],  # short
                            ],
                        },
                    ],
                }
            ]
        }
        # Binary 2 hits orig lines 18 (2), 19 (3), 25 (4) via different generated line offsets!
        payload_2 = {
            "data": [
                {
                    "files": [
                        {
                            "filename": gen_b,
                            "segments": [
                                [1, 1, 2, True, True, False],
                                [2, 1, 3, True, True, False],
                                [4, 1, 4, True, True, False],
                            ],
                            "branches": [[1, 1, 1, 5, 0, 5, 0, 0, 4]],
                        }
                    ],
                    "functions": [
                        {
                            "name": "holds_wifi",
                            "count": 3,
                            "filenames": [gen_b],
                            "regions": [[1, 1, 3, 2, 3, 0, 0, 0]],
                        }
                    ],
                }
            ]
        }

        repo_files: dict[str, coverage_report.FileCoverage] = {}
        unmapped: set[str] = set()
        coverage_report._merge_llvm_export_data(payload_1, repo_files, unmapped, wmap, line_maps)
        coverage_report._merge_llvm_export_data(payload_2, repo_files, unmapped, wmap, line_maps)

        self.assertIn("/tmp/z72-other/wifi_idle.c", unmapped)
        fc = repo_files["extensions/sdk/network/wifi_idle.c"]
        # Unique lines only: {18, 19, 20, 25, 26} (line 26 inherits wrapped count 0 from line 25) -> denom 5, NOT 8!
        self.assertEqual(sorted(fc.lines.keys()), [18, 19, 20, 25, 26])
        self.assertEqual(fc.lines[18], 3)  # 1 + 2
        self.assertEqual(fc.lines[19], 4)  # 1 (wrapped) + 3
        self.assertEqual(fc.lines[20], 4)  # 1 + 3 (wrapped from gen line 2 in payload_2)
        self.assertEqual(fc.lines[25], 5)  # 1 (wrapped from gen line 5) + 4
        self.assertEqual(fc.lines[26], 0)  # wrapped from gen line 6 in payload_1
        self.assertEqual(fc.line_stats(), (4, 5))
        self.assertEqual(fc.branches[(18, 1, 18, 5)], [3, 5])  # (1+2, 0) + (0, 5)
        self.assertEqual(fc.branch_stats(), (2, 2))
        self.assertEqual(fc.functions["holds_wifi"], 5)  # 2 + 3
        self.assertEqual(fc.regions[(18, 1, 20, 2)], 5)
        summary = fc.to_summary()
        self.assertEqual(summary["subsystem"], "sdk_network")
        self.assertEqual(summary["regions"]["covered"], 2)

        # Edge cases for _segments_to_line_counts
        self.assertEqual(coverage_report._segments_to_line_counts([]), {})
        self.assertEqual(coverage_report._segments_to_line_counts([[1, 2]]), {})

    def test_run_llvm_cov_batch_and_source_masks(self) -> None:
        ok = subprocess.CompletedProcess([], 0, stdout=b'{"data": []}', stderr=b"")
        with mock.patch.object(coverage_report.subprocess, "run", return_value=ok) as mrun:
            payload, err = coverage_report._run_llvm_cov_batch(
                Path("llvm-cov"), Path("m.profdata"), [Path("a"), Path("b")]
            )
            self.assertEqual((payload, err), ({"data": []}, ""))
            self.assertIn("-object", mrun.call_args.args[0])

        fail = subprocess.CompletedProcess([], 1, stdout=b"", stderr=b"boom")
        with mock.patch.object(coverage_report.subprocess, "run", return_value=fail):
            payload, err = coverage_report._run_llvm_cov_batch(Path("llvm-cov"), Path("m.profdata"), [Path("a")])
            self.assertIsNone(payload)
            self.assertEqual(err, "boom")

        bad_json = subprocess.CompletedProcess([], 0, stdout=b"{nope", stderr=b"")
        with mock.patch.object(coverage_report.subprocess, "run", return_value=bad_json):
            payload, err = coverage_report._run_llvm_cov_batch(Path("llvm-cov"), Path("m.profdata"), [Path("a")])
            self.assertIsNone(payload)
            self.assertIn("Invalid JSON", err)

        with tempfile.TemporaryDirectory(prefix="z72-masks-") as tmp:
            td = Path(tmp)
            py_bad = td / "bad.py"
            py_bad.write_text("def broken(:\n", encoding="utf-8")
            self.assertEqual(coverage_report._python_executable_lines(py_bad), set())
            py_ok = td / "ok.py"
            py_ok.write_text("def f():\n    x = 1\n    return x\n", encoding="utf-8")
            self.assertTrue({1, 2, 3}.issubset(coverage_report._python_executable_lines(py_ok)))

            c_file = td / "sample.c"
            c_file.write_text(
                "// comment\n"
                "/* block\n"
                "   continued */ int a = 1;\n"
                "const char *s = \"/* not comment \\\" // */\";\n"
                "int b = 2; // trailing\n"
                "   \n",
                encoding="utf-8",
            )
            self.assertEqual(coverage_report._c_executable_line_mask(c_file), {3, 4, 5})
            self.assertEqual(coverage_report._c_executable_line_mask(td / "missing.c"), set())

    def test_git_diff_ghost_detection_py_merge_and_main_gates(self) -> None:
        diff_stdout = "\n".join([
            "+++ b/extensions/tools/module.py",
            "@@ -1 +19,2 @@",
            "@@ -10,2 +30,0 @@",
            "@@ bad hunk",
            "+++ b/extensions/sdk/network/wifi_idle.c",
            "@@ -1 +18 @@",
            "+++ /dev/null",
            "@@ -1 +1,5 @@",
            "+++ b/extensions/docs/notes.md",
            "@@ -1 +1,2 @@",
        ])
        with mock.patch.object(
            coverage_report.subprocess,
            "run",
            return_value=subprocess.CompletedProcess([], 0, stdout=diff_stdout, stderr=""),
        ):
            added, mod_files = coverage_report._git_diff_added_lines("7465934")
        self.assertEqual(added["extensions/tools/module.py"], {19, 20})
        self.assertEqual(added["extensions/sdk/network/wifi_idle.c"], {18})
        self.assertEqual(mod_files, ["extensions/sdk/network/wifi_idle.c", "extensions/tools/module.py"])

        with mock.patch.object(
            coverage_report.subprocess,
            "run",
            return_value=subprocess.CompletedProcess([], 128, stdout="", stderr="bad ref"),
        ):
            with self.assertRaisesRegex(RuntimeError, "git diff failed"):
                coverage_report._git_diff_added_lines("badref")

        ghosts, temp_tests, external = coverage_report._classify_unmapped_files({
            "/tmp/z72-old/wifi_idle.c",
            "/tmp/z72-old/test_sample.c",
            "/tmp/z72-old/helper.c",
            "/tmp/z72-old/scratch.c",
            "/usr/include/stdlib.h",
        })
        self.assertEqual(ghosts, ["/tmp/z72-old/wifi_idle.c"])
        self.assertEqual(sorted(temp_tests), ["/tmp/z72-old/helper.c", "/tmp/z72-old/scratch.c", "/tmp/z72-old/test_sample.c"])
        self.assertEqual(external, ["/usr/include/stdlib.h"])

        # End-to-end main() tests: empty dir, py-only, batch fallback, >200 profraws, --min-diff-line pass/fail.
        with tempfile.TemporaryDirectory(prefix="z72-cov-main-") as tmp:
            cov_dir = Path(tmp) / "cov"
            cov_dir.mkdir()

            # 1. Empty directory fails.
            with mock.patch.object(sys, "stderr", io.StringIO()):
                self.assertEqual(coverage_report.main(["--coverage-dir", str(cov_dir)]), 1)

            # 2. Python-only directory succeeds and merges py_coverage.json (ignoring bad line keys).
            py_cov = {
                "version": 1,
                "files": {
                    "extensions/tools/module.py": {"19": 2, "20": 3, "bad": 1},
                    "extensions/tools/does_not_exist.py": {"1": 1},
                },
            }
            (cov_dir / "py_coverage.json").write_text(json.dumps(py_cov), encoding="utf-8")
            with mock.patch.object(
                coverage_report,
                "_git_diff_added_lines",
                return_value=({"extensions/tools/module.py": {19, 20}, "extensions/sdk/network/wifi_idle.c": {18}},
                              ["extensions/sdk/network/wifi_idle.c", "extensions/tools/module.py"]),
            ):
                with mock.patch.object(sys, "stdout", io.StringIO()):
                    rc_pass = coverage_report.main([
                        "--coverage-dir", str(cov_dir),
                        "--min-diff-line", "90.0",
                    ])
                self.assertEqual(rc_pass, 0)
                summary = json.loads((cov_dir / "summary.json").read_text(encoding="utf-8"))
                self.assertEqual(summary["pr_diff_coverage"]["instrumented"]["percent"], 100.0)
                self.assertEqual(summary["pr_diff_coverage"]["untested_changed_files_count"], 1)
                self.assertIn("No C profraws/binaries found", (cov_dir / "report.md").read_text(encoding="utf-8"))

            # 3. C binaries + >200 profraws response file + batch fallback + ghost path + --min-diff-line fail.
            prof_dir = cov_dir / "profraw"
            prof_dir.mkdir()
            for i in range(201):
                (prof_dir / f"p{i}.profraw").write_bytes(b"")
            bin_a = cov_dir / "bin_a"
            bin_b = cov_dir / "bin_b"
            bin_a.write_bytes(b"")
            bin_b.write_bytes(b"")
            manifest = {
                "version": 1,
                "binaries": [str(bin_a), str(bin_a), str(bin_b), str(cov_dir / "missing_bin")],
                "wrapper_map": {},
                "wrappers": [],
            }
            (cov_dir / "manifest.json").write_text(json.dumps(manifest), encoding="utf-8")

            c_payload = {
                "data": [{
                    "files": [
                        {
                            "filename": str(REPO_ROOT / "extensions/sdk/network/wifi_idle.c"),
                            "segments": [[18, 1, 0, True, True, False]],
                        },
                        {
                            "filename": "/tmp/z72-ghost/wifi_idle.c",
                            "segments": [[1, 1, 1, True, True, False]],
                        },
                    ],
                    "functions": [],
                }]
            }

            def fake_batch(_cov: Path, _prof: Path, bins: list[Path]) -> tuple[dict | None, str]:
                if len(bins) > 1:
                    return None, "batch error"
                if bins[0] == bin_a.resolve():
                    return c_payload, ""
                return None, "corrupt bin"

            with mock.patch.object(coverage_report, "find_llvm_tool", side_effect=lambda name, _arg: Path(name)):
                with mock.patch.object(
                    coverage_report.subprocess,
                    "run",
                    return_value=subprocess.CompletedProcess([], 0, stdout="", stderr=""),
                ) as mprof:
                    with mock.patch.object(coverage_report, "_run_llvm_cov_batch", side_effect=fake_batch):
                        with mock.patch.object(
                            coverage_report,
                            "_git_diff_added_lines",
                            return_value=(
                                {"extensions/tools/module.py": {19, 20}, "extensions/sdk/network/wifi_idle.c": {18}},
                                ["extensions/sdk/network/wifi_idle.c", "extensions/tools/module.py"],
                            ),
                        ):
                            with mock.patch.object(sys, "stdout", io.StringIO()), mock.patch.object(sys, "stderr", io.StringIO()):
                                rc_fail = coverage_report.main([
                                    "--coverage-dir", str(cov_dir),
                                    "--batch-size", "2",
                                    "--min-diff-line", "80.0",
                                ])
                self.assertIn("-f", mprof.call_args.args[0])
            self.assertEqual(rc_fail, 1)
            summary2 = json.loads((cov_dir / "summary.json").read_text(encoding="utf-8"))
            self.assertEqual(summary2["ghost_temp_repo_candidates"], ["/tmp/z72-ghost/wifi_idle.c"])
            self.assertTrue(any("Missing recorded binary" in w for w in summary2["warnings"]))
            self.assertTrue(any("Skipped binary bin_b" in w for w in summary2["warnings"]))
            self.assertIn("Ghost Temp Repo-Candidate Paths", (cov_dir / "report.md").read_text(encoding="utf-8"))
            # 2 covered (module.py 19,20) / 3 total (plus wifi_idle.c 18 uncovered) = 66.67%
            self.assertEqual(summary2["pr_diff_coverage"]["instrumented"]["covered"], 2)
            self.assertEqual(summary2["pr_diff_coverage"]["instrumented"]["total"], 3)

            # 4. llvm-profdata merge failure returns 1.
            with mock.patch.object(coverage_report, "find_llvm_tool", side_effect=lambda name, _arg: Path(name)):
                with mock.patch.object(
                    coverage_report.subprocess,
                    "run",
                    return_value=subprocess.CompletedProcess([], 2, stdout="", stderr="merge failed"),
                ):
                    with mock.patch.object(sys, "stderr", io.StringIO()):
                        self.assertEqual(coverage_report.main(["--coverage-dir", str(cov_dir)]), 1)


class TestOtherPythonTooling(unittest.TestCase):
    def test_module_registry_write_and_validation_errors(self) -> None:
        features = _valid_registry_features()
        with tempfile.TemporaryDirectory(prefix="z72-reg-test-") as tmp:
            td = Path(tmp)
            module_registry.write(td, features)
            reg_h = (td / "module_registry.h").read_text(encoding="utf-8")
            ids_h = (td / "module_ids.h").read_text(encoding="ascii")
            self.assertIn("static const u32 any_of[][WORDS]={", reg_h)
            self.assertIn("z72_feature_start_order[Z72_FEATURE_COUNT]=", reg_h)
            self.assertIn("#define Z72_INDEX_hplus ", ids_h)
            self.assertIn("#define Z72_MODULE_ROW_hplus 0u", ids_h)
            # Services must appear at the front of z72_feature_start_order.
            order_line = reg_h.splitlines()[-1]
            order = [int(x.strip()) for x in order_line.split("{", 1)[1].split("}", 1)[0].split(",")]
            names = [f.removeprefix("z72_") for f in features]
            self.assertIn(names[order[0]], module_registry.SERVICES)
            self.assertNotIn(names[order[-1]], module_registry.SERVICES)

            with self.assertRaisesRegex(ValueError, "Module/feature mismatch"):
                module_registry.write(td, features[:-1])

            with mock.patch.object(module_registry, "MODULES", ((0, "a", "A", "A", "A"),)):
                with self.assertRaisesRegex(ValueError, "Invalid or repeated module ID: 0"):
                    module_registry.write(td, features)

            with mock.patch.object(
                module_registry,
                "MODULES",
                ((1, "a", "A", "A", "A"), (2, "a", "B", "B", "B")),
            ):
                with self.assertRaisesRegex(ValueError, "Feature registered twice: a"):
                    module_registry.write(td, ["z72_a"])

            with mock.patch.object(module_registry, "SERVICES", {**module_registry.SERVICES, "wireless": ()}):
                with self.assertRaisesRegex(ValueError, "Expected unconditional module clients"):
                    module_registry.write(td, features)

            with mock.patch.object(module_registry, "REQUIRES_ANY", {"missing_req": ("bird_af",)}):
                with self.assertRaisesRegex(KeyError, "missing_req"):
                    module_registry.write(td, features)

            with mock.patch.object(module_registry, "REQUIRES_ANY", {"module_menu": ("bird_af",)}):
                with self.assertRaisesRegex(ValueError, "Invalid conditional module: module_menu"):
                    module_registry.write(td, features)

    def test_wifi_aux_build_and_header_generation(self) -> None:
        raw_image = bytes(range(20))
        report = {
            "image_bytes": len(raw_image),
            "bss_bytes": 64,
            "relocations": [4, 12],
            "symbols": {
                "wifi_aux_ap": 0x11,
                "wifi_aux_sta": 0x21,
                "wifi_aux_control": 0x30,
                "wifi_aux_init": 0x41,
                "wifi_aux_radio_stop": 0x51,
                "wifi_aux_ap_stop": 0x61,
                "wifi_aux_services_enabled": 0x70,
            },
        }
        packed = b"\x00" * mod_packer.HEADER + raw_image + b"\x00" * 8
        with mock.patch.object(wifi_aux, "build_module", return_value=(packed, report)) as mbuild:
            img, out_rep = wifi_aux.build("wifi.c", defines=("X=1",))
        self.assertEqual(img, raw_image)
        self.assertEqual(out_rep, report)
        self.assertEqual(mbuild.call_args.kwargs["target_cpu"], "arm926ej-s")

        hdr = wifi_aux.header(img, report)
        self.assertIn("#define WIFI_AUX_IMAGE_BYTES 20u", hdr)
        self.assertIn("#define WIFI_AUX_AP_OFFSET 16u", hdr)
        self.assertIn("#define WIFI_AUX_INIT_OFFSET 64u", hdr)
        self.assertIn("#define WIFI_AUX_RADIO_STOP_OFFSET 80u", hdr)
        self.assertIn("#define WIFI_AUX_AP_STOP_OFFSET 96u", hdr)
        self.assertIn("#define WIFI_AUX_ENABLE_OFFSET 112u", hdr)
        self.assertIn("4u,12u", hdr)

        minimal_rep = {
            "bss_bytes": 0,
            "relocations": [],
            "symbols": {"wifi_aux_ap": 1, "wifi_aux_sta": 3, "wifi_aux_control": 8},
        }
        minimal_hdr = wifi_aux.header(b"\xaa", minimal_rep)
        self.assertIn("static const unsigned int wifi_aux_relocations[]={\n    0u\n};", minimal_hdr)
        self.assertNotIn("WIFI_AUX_INIT_OFFSET", minimal_hdr)

    def test_build_ad_card_host_helpers_and_main(self) -> None:
        def make_z72s(image_b: int, bss_b: int, *, magic: bytes = b"Z72S", fake_size: int | None = None) -> bytes:
            total = max(128, mod_packer.HEADER + image_b)
            sz = total if fake_size is None else fake_size
            hdr = struct.pack("<4s15I", magic, 1, mod_packer.TARGET, sz, image_b, bss_b, 0, 0, 0, *([0] * 7))
            return hdr + bytes(total - mod_packer.HEADER)

        # Invalid magic / too short / size mismatch / >15 MiB rejected.
        with self.assertRaisesRegex(ValueError, "Invalid published slave image"):
            build_ad_card_host.stage_companion({"Z72SLV.BIN": b"BAD!" + bytes(200)})
        with self.assertRaisesRegex(ValueError, "15 MiB"):
            build_ad_card_host.stage_companion({"Z72SLV.BIN": make_z72s(128, 64, fake_size=999)})
        with self.assertRaisesRegex(ValueError, "15 MiB"):
            build_ad_card_host.stage_companion({"Z72SLV.BIN": make_z72s(1024, 15 << 20)})

        with mock.patch.object(
            build_ad_card_host,
            "build",
            return_value=(b"LOADER", {"image_bytes": 64, "bss_bytes": 32}),
        ) as mbuild:
            _, rep = build_ad_card_host.build_card_host(read_chunk_kib=128)
            self.assertEqual(rep["bss_bytes"], 32)
            self.assertIn("Z72_READ_CHUNK=131072u", mbuild.call_args.kwargs["defines"])
            self.assertEqual(mbuild.call_args.kwargs["target_cpu"], "cortex-a7")

            with tempfile.TemporaryDirectory(prefix="z72-card-pkg-") as tmp:
                td = Path(tmp)
                fake_root = td / "repo"
                (fake_root / "extensions/sdk/core").mkdir(parents=True)
                (fake_root / "extensions/plugins/android_mta/third_party").mkdir(parents=True)
                (fake_root / "docs").mkdir(parents=True)
                (fake_root / "extensions/sdk/core/version.h").write_text(
                    '#define Z72_MODULE_VERSION "v9.9.9"\n', encoding="utf-8"
                )
                (fake_root / "NOTICE").write_text("notice\n", encoding="utf-8")
                (fake_root / "extensions/plugins/android_mta/third_party/LICENSE-BearSSL.txt").write_text("b\n", encoding="utf-8")
                (fake_root / "extensions/plugins/android_mta/third_party/LICENSE-Menu-Font.txt").write_text("m\n", encoding="utf-8")
                (fake_root / "docs/card-installation.md").write_text("# card\n", encoding="utf-8")

                baseline = td / "baseline"
                baseline.mkdir()
                base_names = ("Z72NPCAL.BIN", *(f"SHUTTER{i}.WAV" for i in range(1, 6)), "LICENSE")
                sums = []
                for name in base_names:
                    data = f"data-{name}".encode("ascii")
                    (baseline / name).write_bytes(data)
                    sums.append(f"{sha256(data).hexdigest()}  {name}")
                (baseline / "SHA256SUMS").write_text("\n".join(sums) + "\n", encoding="ascii")

                mod_dir = td / "modules"
                mod_dir.mkdir()
                (mod_dir / "Z72APP.BIN").write_bytes(b"MAINAPP")
                (mod_dir / "Z72SLV.BIN").write_bytes(make_z72s(128, 64))

                out_dir = td / "out"
                argv = [
                    "build_ad_card_host.py",
                    "--baseline", str(baseline),
                    "--modules-dir", str(mod_dir),
                    "--output-dir", str(out_dir),
                ]
                with mock.patch.object(build_ad_card_host, "ROOT", fake_root):
                    with mock.patch.object(sys, "argv", argv), mock.patch.object(sys, "stdout", io.StringIO()):
                        build_ad_card_host.main()
                    self.assertTrue((out_dir / "SHA256SUMS").is_file())
                    self.assertEqual((out_dir / "Z72MAIN.BIN").read_bytes(), b"MAINAPP")
                    self.assertEqual((out_dir / "Z72APP.BIN").read_bytes(), b"LOADER")
                    self.assertEqual((out_dir / "Z72SLV.BIN").read_bytes(), b"LOADER")
                    self.assertEqual((out_dir / "VERSION").read_text(encoding="ascii"), "v9.9.9\n")

                    # Existing output dir is rejected by argparse.
                    with mock.patch.object(sys, "argv", argv), mock.patch.object(sys, "stderr", io.StringIO()):
                        with self.assertRaises(SystemExit):
                            build_ad_card_host.main()

                    # Missing Z72_MODULE_VERSION rejected.
                    (fake_root / "extensions/sdk/core/version.h").write_text("/* empty */\n", encoding="utf-8")
                    argv_bad_ver = [*argv[:-1], str(td / "out2")]
                    with mock.patch.object(sys, "argv", argv_bad_ver):
                        with self.assertRaisesRegex(ValueError, "Missing Z72_MODULE_VERSION"):
                            build_ad_card_host.main()

                    # Checksum mismatch rejected.
                    (baseline / "LICENSE").write_bytes(b"corrupted")
                    argv_bad_sum = [*argv[:-1], str(td / "out3")]
                    with mock.patch.object(sys, "argv", argv_bad_sum):
                        with self.assertRaisesRegex(ValueError, "checksum mismatch"):
                            build_ad_card_host.main()


if __name__ == "__main__":
    unittest.main()
