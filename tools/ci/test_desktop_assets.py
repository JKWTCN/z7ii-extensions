"""Release checks use local fixtures and never publish."""
import hashlib
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import desktop_assets as assets


class DesktopAssets(unittest.TestCase):
    @patch.object(assets, "api")
    def test_only_successful_pushes_of_the_tagged_commit(self, api):
        run = dict(path=".github/workflows/ci.yml", id=1, head_sha="abc", head_branch="main",
                   event="push", head_repository={"full_name": "owner/repo"}, conclusion="success")
        api.return_value = {"workflow_runs": [run]}
        self.assertEqual(assets.successful_runs("owner/repo", "abc"), {run["path"]: 1})
        for change in [dict(event="pull_request"), dict(head_repository={"full_name": "fork/repo"}),
                       dict(head_branch="topic"), dict(head_sha="def"), dict(conclusion="failure")]:
            with self.subTest(change=change):
                api.return_value = {"workflow_runs": [{**run, **change}]}
                self.assertEqual(assets.successful_runs("owner/repo", "abc"), {})

    def test_windows_archive(self):
        files = {name: b"test" for name in ("Z7IITools.exe", "Identity.cube", "LICENSE",
                                             "menu-font-license.txt", "rawler-LICENSE.txt")}
        files["COMMIT"] = b"abc\n"
        lines = [f"{hashlib.sha256(data).hexdigest()}  {name}\n" for name, data in files.items()]
        files["SHA256SUMS"] = "".join(lines).encode()

        def write_zip(path):
            with zipfile.ZipFile(path, "w") as archive:
                for name, data in files.items():
                    archive.writestr(name, data)

        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "app.zip"
            write_zip(path)
            assets.check_windows(path, "abc")
            with self.assertRaisesRegex(ValueError, "commit"):
                assets.check_windows(path, "def")
            files["Z7IITools.exe"] = b"changed"
            write_zip(path)
            with self.assertRaisesRegex(ValueError, "checksums"):
                assets.check_windows(path, "abc")

    @patch.dict(os.environ, MACOS_RELEASE_REPOSITORY="signer/repo", MACOS_TEAM_ID="A123456789")
    @patch.object(assets, "api")
    @patch.object(assets, "download")
    @patch.object(assets, "check_mac")
    def test_mac_import_needs_only_the_arm64_archive(self, check, download, api):
        asset = dict(name="Z7II-Tools-v1.2.3-macos-arm64.zip", id=42)
        api.side_effect = [dict(tag_name="macos-v1.2.3", draft=False, prerelease=False, assets=[asset]),
                           dict(sha="abc")]
        dest = Path("dist")
        assets.macos("v1.2.3", "abc", dest)
        download.assert_called_once_with("signer/repo", "releases/assets/42", asset, dest / asset["name"])
        check.assert_called_once_with(dest / asset["name"], "v1.2.3", "A123456789")

    @patch.dict(os.environ, MACOS_RELEASE_REPOSITORY="signer/repo", MACOS_TEAM_ID="A123456789")
    @patch.object(assets, "api")
    def test_wrong_mac_tag_fails_before_downloading(self, api):
        api.side_effect = [dict(tag_name="macos-v1.2.3", draft=False, prerelease=False), dict(sha="def")]
        with self.assertRaisesRegex(ValueError, "commit"):
            assets.macos("v1.2.3", "abc", Path("unused"))
