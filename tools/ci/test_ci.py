"""Exercise the release and build-selection checks with a tiny local repository."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
import zipfile

from release import release_notes, verify_manifest


HERE = Path(__file__).resolve().parent


class Checks(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.latest = self.root / "releases/latest"
        self.latest.mkdir(parents=True)
        (self.root / "Version.md").write_text(
            "<!-- release-compatibility:start -->\nHost r5\n<!-- release-compatibility:end -->\n"
            "## v1.2.3-preview.1\n\nNew build\n\n## v1.2.2\n\nOld build\n")
        header = self.root / "extensions/sdk/core/version.h"
        header.parent.mkdir(parents=True)
        header.write_text('#define Z72_MODULE_VERSION "v1.2.3-preview.1"\n')
        (self.latest / "VERSION").write_text("v1.2.3-preview.1\n")
        (self.root / "NOTICE").write_bytes(b"third-party data")
        shutil.copyfile(self.root / "NOTICE", self.latest / "NOTICE")
        for name in ["Z72APP.BIN", "Z72SLV.BIN", "Z72NPCAL.BIN"]:
            (self.latest / name).write_bytes(b"committed")
        self.manifest = self.latest / "SHA256SUMS"
        self.manifest.write_text("".join(
            f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n" for p in self.latest.iterdir()))

    def git(self, *args):
        return subprocess.check_output(["git", "-c", "user.name=Test", "-c", "user.email=test@example.org",
                                        "-c", "commit.gpgsign=false", *args], cwd=self.root, text=True).strip()

    def commit(self):
        self.git("add", ".")
        self.git("commit", "-qm", "fixture")
        return self.git("rev-parse", "HEAD")

    def test_release_notes_and_version_drift(self):
        version, notes = release_notes(self.root)
        self.assertEqual(version, "v1.2.3-preview.1")
        self.assertEqual(notes, "Host r5\n\n## v1.2.3-preview.1\n\nNew build\n")
        (self.latest / "VERSION").write_text("v1.2.2\n")
        with self.assertRaisesRegex(ValueError, "differs"):
            release_notes(self.root)
        (self.root / "Version.md").write_text("## v1.2.2\n\nNo notice\n")
        with self.assertRaisesRegex(ValueError, "compatibility"):
            release_notes(self.root)

    def test_incomplete_duplicate_and_corrupt_checksums(self):
        version = self.latest / "VERSION"
        line = f"{hashlib.sha256(version.read_bytes()).hexdigest()}  VERSION\n"
        self.manifest.write_text(line)
        with self.assertRaisesRegex(ValueError, "Missing"):
            verify_manifest(self.latest, ["Z72SLV.BIN"])
        self.manifest.write_text(line * 2)
        with self.assertRaisesRegex(ValueError, "duplicate"):
            verify_manifest(self.latest, ["VERSION"])
        version.write_text("changed")
        with self.assertRaisesRegex(ValueError, "mismatch"):
            verify_manifest(self.latest, ["VERSION"])

    def test_zip_uses_new_modules_and_keeps_other_files(self):
        self.git("init", "-q")
        self.commit()
        ci = self.root / "tools/ci"
        ci.mkdir(parents=True)
        shutil.copyfile(HERE / "release.py", ci / "release.py")
        fresh = self.root / "z72-card-modules"
        fresh.mkdir()
        for name in ["Z72APP.BIN", "Z72SLV.BIN"]:
            (fresh / name).write_bytes(name.encode())
        output = self.root / "outputs"
        subprocess.run(["bash", HERE / "package-release.sh"], check=True, cwd=self.root,
                       env={**os.environ, "RUNNER_TEMP": str(self.root), "GITHUB_OUTPUT": str(output)})
        self.assertEqual(output.read_text(), "version=v1.2.3-preview.1\n")
        with zipfile.ZipFile(self.root / "release-assets/z7ii-extensions-v1.2.3-preview.1-latest.zip") as archive:
            self.assertEqual(archive.read("NOTICE"), (self.root / "NOTICE").read_bytes())
            self.assertEqual(archive.read("Z72NPCAL.BIN"), b"committed")
            for p in fresh.iterdir():
                self.assertEqual(archive.read(p.name), p.read_bytes())
                self.assertEqual((self.latest / p.name).read_bytes(), b"committed")
            for line in archive.read("SHA256SUMS").decode().splitlines():
                digest, name = line.split("  ")
                self.assertEqual(hashlib.sha256(archive.read(name)).hexdigest(), digest)

    def test_build_selection(self):
        def scope(base, event="pull_request"):
            result = subprocess.check_output(["bash", HERE / "scope.sh"], cwd=self.root,
                                             env={**os.environ, "BASE": base, "GITHUB_EVENT_NAME": event}, text=True)
            return {line.split("=")[0] for line in result.splitlines() if line.endswith("=true")}

        self.git("init", "-q")
        base = self.commit()
        all_jobs = {"desktop", "modules", "workflows"}
        self.assertEqual(scope(""), all_jobs)
        self.assertEqual(scope("0" * 40), all_jobs)
        for name, jobs in [
            ("docs/help.md", set()), ("tools/desktop/README.md", set()),
            ("tools/desktop/src/ui.rs", {"desktop"}), ("tools/build-master/src/lib.rs", {"desktop"}),
            ("tools/macos/Z7IITools.swift", {"desktop"}), ("tools/windows/build.ps1", {"desktop"}),
            ("tools/ci/test_ci.py", set()), ("tools/af_subject_icons.py", set()),
            (".github/workflows/desktop.yml", {"desktop", "workflows"}),
            ("tools/z7ii_pixelshift/src/main.c", {"desktop"}), ("NOTICE", {"desktop", "modules"}),
            ("extensions/plugins/pixel_merge/core/ps_align.c", {"desktop", "modules"}),
            ("extensions/sdk/core/startup.c", {"modules"}), ("Version.md", {"modules"}),
            ("releases/latest/VERSION", {"desktop", "modules"}), (".github/workflows/ci.yml", {"workflows"}),
        ]:
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("changed")
            head = self.commit()
            self.assertEqual(scope(base), jobs, name)
            if name == "releases/latest/VERSION":
                self.assertEqual(scope(base, "push"), {"desktop"})
            base = head
