# SPDX-License-Identifier: MIT
"""Automated verification tests for Makefile and tools/dev_cli.py engineering workflow."""

from __future__ import annotations

from hashlib import sha256
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

TESTS_DIR = Path(__file__).resolve().parents[1]
REPO_ROOT = TESTS_DIR.parent
for p in (str(TESTS_DIR), str(REPO_ROOT)):
    if p not in sys.path:
        sys.path.insert(0, p)

from extensions.tools import module as mod_packer  # noqa: E402
from tools import dev_cli  # noqa: E402


def _make_fake_bin(
    *,
    magic: bytes,
    image_bytes: int,
    bss_bytes: int,
    reloc_count: int = 0,
    corrupt_crc: bool = False,
) -> bytes:
    file_size = mod_packer.HEADER + image_bytes + 4 * reloc_count
    header = struct.pack(
        "<4s15I",
        magic,
        1,
        mod_packer.TARGET,
        file_size,
        image_bytes,
        bss_bytes,
        0,
        reloc_count,
        0,
        *([0] * 7),
    )
    body = bytes(image_bytes) + bytes(4 * reloc_count)
    sealed = bytearray(mod_packer.seal(header + body))
    if corrupt_crc:
        sealed[32] ^= 0xFF
    return bytes(sealed)


def _run_cli(*cli_args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, "-B", str(REPO_ROOT / "tools" / "dev_cli.py"), *cli_args],
        cwd=str(REPO_ROOT),
        capture_output=True,
        text=True,
    )


class TestMakefileAndDevCli(unittest.TestCase):
    def test_makefile_structure_tabs_lf_and_real_make_when_present(self) -> None:
        makefile = REPO_ROOT / "Makefile"
        self.assertTrue(makefile.is_file(), "Repository root Makefile must exist")
        raw = makefile.read_bytes()
        self.assertNotIn(b"\r\n", raw, "Makefile must use LF line endings for Linux/WSL GNU make")
        text = raw.decode("utf-8")
        self.assertIn(".DEFAULT_GOAL := help", text)

        required_targets = (
            "help",
            "all",
            "doctor",
            "modules",
            "package",
            "test",
            "budget",
            "stack",
            "guard-host",
            "compdb",
            "check",
            "deploy-sd",
            "clean",
        )
        documented = dict(re.findall(r"^([a-zA-Z0-9_-]+):.*?##\s*(.+)$", text, re.MULTILINE))
        for target in required_targets:
            self.assertIn(target, documented, f"Makefile missing documented target '{target}'")

        # Every recipe line under a target must use a leading TAB (never leading spaces).
        self.assertIn("\n\t$(DEV_CLI) doctor", text)
        self.assertIn("\n\t$(DEV_CLI) check", text)

        # When GNU make is available (e.g. GitHub Actions ubuntu-latest, Linux, macOS), execute it!
        make_bin = shutil.which("make")
        if make_bin:
            help_proc = subprocess.run([make_bin, "help"], cwd=str(REPO_ROOT), capture_output=True, text=True)
            self.assertEqual(help_proc.returncode, 0, f"make help failed:\n{help_proc.stdout}{help_proc.stderr}")
            for target in required_targets:
                self.assertIn(f"make {target}", help_proc.stdout)

            doc_proc = subprocess.run([make_bin, "doctor"], cwd=str(REPO_ROOT), capture_output=True, text=True)
            self.assertEqual(doc_proc.returncode, 0, f"make doctor failed:\n{doc_proc.stdout}{doc_proc.stderr}")

    def test_doctor_succeeds(self) -> None:
        proc = _run_cli("doctor")
        self.assertEqual(proc.returncode, 0, f"dev_cli doctor failed:\n{proc.stdout}{proc.stderr}")
        self.assertIn("C23 #embed compile probe passed", proc.stdout)

    def test_compdb_valid_targets_and_clang_syntax_check(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-compdb-test-") as tmp:
            td = Path(tmp)
            out_dir = td / "build"
            compdb_path = td / "compile_commands.json"
            proc = _run_cli("compdb", "--out-dir", str(out_dir), "--output", str(compdb_path))
            self.assertEqual(proc.returncode, 0, f"dev_cli compdb failed:\n{proc.stdout}{proc.stderr}")
            self.assertTrue(compdb_path.is_file())

            entries = json.loads(compdb_path.read_text(encoding="utf-8"))
            self.assertIsInstance(entries, list)
            self.assertGreater(len(entries), 100, "Expected 100+ compile_commands.json entries")

            by_tag: dict[str, list[dict[str, object]]] = {}
            for item in entries:
                src = Path(str(item["file"]))
                self.assertTrue(src.is_file(), f"compdb source does not exist: {src}")
                args = item["arguments"]
                self.assertIsInstance(args, list)
                self.assertIn("--target=arm-none-eabi", args)
                tag = Path(str(item["output"])).relative_to((out_dir / "compdb-obj").resolve()).parts[0]
                by_tag.setdefault(tag, []).append(item)

            for required_tag in ("main", "slave", "card-host", "card-slave", "aux"):
                self.assertGreater(
                    len(by_tag.get(required_tag, ())),
                    0,
                    f"compdb missing entries for target '{required_tag}'",
                )

            # Verify one real source per target actually parses cleanly with clang -fsyntax-only.
            samples = {
                "main": "extensions/sdk/core/startup.c",
                "slave": "extensions/sdk/core/subject_af_slave.c",
                "card-host": "host/host.c",
                "card-slave": "host/card_slave.c",
            }
            for tag, rel_suffix in samples.items():
                matched = [
                    e for e in by_tag[tag]
                    if str(e["file"]).replace("\\", "/").endswith(rel_suffix)
                ]
                self.assertTrue(matched, f"Expected {rel_suffix} in compdb target '{tag}'")
                raw_args = list(matched[0]["arguments"])
                # Replace `-c <src> -o <obj>` with `-fsyntax-only <src>` so no output dir is needed.
                idx_o = raw_args.index("-o")
                syntax_cmd = [
                    *[a for a in raw_args[:idx_o] if a != "-c"],
                    "-fsyntax-only",
                ]
                sproc = subprocess.run(syntax_cmd, cwd=str(REPO_ROOT), capture_output=True, text=True)
                self.assertEqual(
                    sproc.returncode,
                    0,
                    f"clang -fsyntax-only failed for {tag}:{rel_suffix}:\n{sproc.stdout}{sproc.stderr}",
                )

    def test_budget_inspects_baseline_and_rejects_over_budget_images(self) -> None:
        # 1. Real inspection of releases/latest baseline succeeds with zero deltas.
        proc = _run_cli(
            "budget",
            "--no-build",
            "--release-dir",
            "releases/latest",
            "--baseline",
            "releases/latest",
            "--json",
        )
        self.assertEqual(proc.returncode, 0, f"budget on releases/latest failed:\n{proc.stdout}{proc.stderr}")
        report = json.loads(proc.stdout)
        self.assertTrue(report["ok"])
        self.assertEqual(len(report["images"]), 4)
        for img in report["images"]:
            self.assertEqual(img["file_delta"], 0)
            self.assertEqual(img["ram_delta"], 0)

        # 2. Unit checks for hard limit enforcement (4 MiB file, 47 MiB Main RAM, 15 MiB Slave RAM+staging).
        ok_headers = {
            "Z72APP.BIN": dev_cli.ModuleHeader("Z72APP.BIN", b"Z72M", 1, mod_packer.TARGET, 30_000, 29_000, 90_000, 0, 10),
            "Z72MAIN.BIN": dev_cli.ModuleHeader("Z72MAIN.BIN", b"Z72M", 1, mod_packer.TARGET, 2_100_000, 2_050_000, 9_700_000, 0, 5000),
            "Z72SLV.BIN": dev_cli.ModuleHeader("Z72SLV.BIN", b"Z72S", 1, mod_packer.TARGET, 2_000, 1_900, 4, 0, 1),
            "Z72SMAIN.BIN": dev_cli.ModuleHeader("Z72SMAIN.BIN", b"Z72S", 1, mod_packer.TARGET, 710_000, 708_000, 6_200_000, 0, 350),
        }
        ok, violations, _ = dev_cli.evaluate_budget(ok_headers)
        self.assertTrue(ok, f"Valid headers unexpectedly failed: {violations}")

        # Over 4 MiB file size
        over_file = dict(ok_headers)
        over_file["Z72MAIN.BIN"] = dev_cli.ModuleHeader(
            "Z72MAIN.BIN", b"Z72M", 1, mod_packer.TARGET, (4 << 20) + 64, 4 << 20, 1_000_000, 0, 0
        )
        ok, violations, _ = dev_cli.evaluate_budget(over_file)
        self.assertFalse(ok)
        self.assertTrue(any("4 MiB" in v for v in violations))

        # Over 47 MiB Main RAM
        over_main_ram = dict(ok_headers)
        over_main_ram["Z72MAIN.BIN"] = dev_cli.ModuleHeader(
            "Z72MAIN.BIN", b"Z72M", 1, mod_packer.TARGET, 2_000_000, 2_000_000, (47 << 20) - 1_000_000, 0, 0
        )
        ok, violations, _ = dev_cli.evaluate_budget(over_main_ram)
        self.assertFalse(ok)
        self.assertTrue(any("47 MiB" in v for v in violations))

        # Over 15 MiB Slave RAM + 64B-aligned file staging
        over_slave_ram = dict(ok_headers)
        over_slave_ram["Z72SMAIN.BIN"] = dev_cli.ModuleHeader(
            "Z72SMAIN.BIN", b"Z72S", 1, mod_packer.TARGET, 1 << 20, 1 << 20, 14 << 20, 0, 0
        )
        ok, violations, _ = dev_cli.evaluate_budget(over_slave_ram)
        self.assertFalse(ok)
        self.assertTrue(any("15 MiB" in v for v in violations))

        # Corrupt CRC rejected by CLI
        with tempfile.TemporaryDirectory(prefix="z72-bad-bin-") as tmp:
            td = Path(tmp)
            (td / "Z72APP.BIN").write_bytes(_make_fake_bin(magic=b"Z72M", image_bytes=128, bss_bytes=64, corrupt_crc=True))
            (td / "Z72MAIN.BIN").write_bytes(_make_fake_bin(magic=b"Z72M", image_bytes=128, bss_bytes=64))
            (td / "Z72SLV.BIN").write_bytes(_make_fake_bin(magic=b"Z72S", image_bytes=128, bss_bytes=4))
            (td / "Z72SMAIN.BIN").write_bytes(_make_fake_bin(magic=b"Z72S", image_bytes=128, bss_bytes=64))
            bad_proc = _run_cli("budget", "--no-build", "--release-dir", str(td))
            self.assertNotEqual(bad_proc.returncode, 0)
            self.assertIn("CRC-32 mismatch", bad_proc.stderr)

    def test_stack_audit_enforces_dynamic_and_per_task_limits(self) -> None:
        valid_main = {
            str(REPO_ROOT / "extensions/plugins/pixel_merge/adopt.c"): {"adopt_append": (2096, "static")},
            str(REPO_ROOT / "extensions/sdk/core/startup.c"): {"z72_main": (1160, "static")},
        }
        valid_slave = {
            str(REPO_ROOT / "extensions/plugins/pixel_merge/core/ps_merge.c"): {
                "mg_peer_worker": (5784, "static"),
                "ps_merge": (968, "static"),
            },
            str(REPO_ROOT / "extensions/plugins/people_af/slave.c"): {"z72_people_af_infer": (624, "static")},
        }
        ok, violations, _, _ = dev_cli.audit_stack_usage(valid_main, valid_slave)
        self.assertTrue(ok, f"Expected valid stack usage to pass: {violations}")

        # 1. Dynamic stack frame must always fail
        dyn_main = {
            str(REPO_ROOT / "extensions/sdk/core/startup.c"): {"bad_vla": (128, "dynamic,bounded")},
        }
        ok, violations, _, _ = dev_cli.audit_stack_usage(dyn_main, valid_slave)
        self.assertFalse(ok)
        self.assertTrue(any("dynamic" in v for v in violations))

        # 2. Main limit breach fails
        ok, violations, _, _ = dev_cli.audit_stack_usage(valid_main, valid_slave, limit_main=2000)
        self.assertFalse(ok)
        self.assertTrue(any("adopt_append" in v for v in violations))

        # 3. Slave mg_peer_worker limit breach fails
        ok, violations, _, _ = dev_cli.audit_stack_usage(valid_main, valid_slave, limit_slave=5000)
        self.assertFalse(ok)
        self.assertTrue(any("mg_peer_worker" in v for v in violations))

        # 4. Non-exempt Slave function exceeding ordinary 8 KiB task budget fails even when limit_slave=6144
        bloated_slave = dict(valid_slave)
        bloated_slave[str(REPO_ROOT / "extensions/plugins/people_af/slave.c")] = {
            "z72_people_af_infer": (2500, "static"),
        }
        ok, violations, _, _ = dev_cli.audit_stack_usage(valid_main, bloated_slave, limit_slave=6144)
        self.assertFalse(ok)
        self.assertTrue(any("z72_people_af_infer" in v for v in violations))

    def test_guard_host_passes_and_handles_missing_base_gracefully(self) -> None:
        proc = _run_cli("guard-host")
        self.assertEqual(proc.returncode, 0, f"dev_cli guard-host failed:\n{proc.stdout}{proc.stderr}")
        self.assertIn("Flashed host/host.c (single, no Z72_CARD_LOADER)", proc.stdout)
        self.assertIn("Flashed host/host.c (dual, no Z72_CARD_LOADER)", proc.stdout)

    def test_deploy_sd_safety_and_readback_verification(self) -> None:
        with tempfile.TemporaryDirectory(prefix="z72-deploy-test-") as tmp:
            td = Path(tmp)
            rel_dir = td / "card-release"
            rel_dir.mkdir()
            payloads = {
                "Z72APP.BIN": b"Z72M" + b"app-payload" * 16,
                "Z72MAIN.BIN": b"Z72M" + b"main-payload" * 32,
                "Z72SLV.BIN": b"Z72S" + b"slv-payload" * 8,
                "Z72SMAIN.BIN": b"Z72S" + b"smain-payload" * 24,
                "README.md": b"should not be copied to SD root\n",
                "Z72NPCAL.BIN": b"baseline calibration should not be overwritten\n",
            }
            sums = []
            for name, data in sorted(payloads.items()):
                (rel_dir / name).write_bytes(data)
                sums.append(f"{sha256(data).hexdigest()}  {name}")
            (rel_dir / "SHA256SUMS").write_text("\n".join(sums) + "\n", encoding="ascii", newline="\n")

            # 1. Refuses non-camera directory without --force
            plain_dir = td / "not-a-card"
            plain_dir.mkdir()
            refuse = _run_cli("deploy-sd", "--release-dir", str(rel_dir), "--sd-drive", str(plain_dir))
            self.assertNotEqual(refuse.returncode, 0)
            self.assertIn("DCIM", refuse.stderr)
            self.assertEqual(list(plain_dir.iterdir()), [])

            # 2. Refuses missing SD_DRIVE
            missing = _run_cli("deploy-sd", "--release-dir", str(rel_dir))
            self.assertNotEqual(missing.returncode, 0)

            # 3. Succeeds on mock camera card, copies ONLY the 4 BINs, preserves DCIM/ & EXTENSIONS/
            card_dir = td / "mock-card"
            (card_dir / "DCIM" / "100NCZ_7").mkdir(parents=True)
            (card_dir / "DCIM" / "100NCZ_7" / "DSC_0001.JPG").write_bytes(b"precious-photo")
            (card_dir / "EXTENSIONS").mkdir()
            (card_dir / "EXTENSIONS" / "MODULES.CFG").write_bytes(b"user-settings")

            ok_proc = _run_cli("deploy-sd", "--release-dir", str(rel_dir), "--sd-drive", str(card_dir))
            self.assertEqual(ok_proc.returncode, 0, f"deploy-sd failed:\n{ok_proc.stdout}{ok_proc.stderr}")

            root_files = sorted(p.name for p in card_dir.iterdir() if p.is_file())
            self.assertEqual(root_files, sorted(dev_cli.CARD_BINS))
            for name in dev_cli.CARD_BINS:
                self.assertEqual((card_dir / name).read_bytes(), payloads[name])
            self.assertEqual((card_dir / "DCIM" / "100NCZ_7" / "DSC_0001.JPG").read_bytes(), b"precious-photo")
            self.assertEqual((card_dir / "EXTENSIONS" / "MODULES.CFG").read_bytes(), b"user-settings")

            # 4. Works with --force on empty directory
            force_proc = _run_cli("deploy-sd", "--release-dir", str(rel_dir), "--sd-drive", str(plain_dir), "--force")
            self.assertEqual(force_proc.returncode, 0, f"deploy-sd --force failed:\n{force_proc.stdout}{force_proc.stderr}")
            self.assertEqual(sorted(p.name for p in plain_dir.iterdir()), sorted(dev_cli.CARD_BINS))


if __name__ == "__main__":
    unittest.main()
