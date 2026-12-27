"""Verify desktop release inputs and the card package used by the publisher."""
import argparse
import hashlib
from pathlib import Path
import re


CARD_FILES = ("Z72APP.BIN", "Z72MAIN.BIN", "Z72SLV.BIN", "Z72SMAIN.BIN")


def release_notes(root):
    changelog = (root / "Version.md").read_text(encoding="utf-8-sig")
    _, start, remainder = changelog.partition("<!-- release-compatibility:start -->")
    notice, end, _ = remainder.partition("<!-- release-compatibility:end -->")
    notice = notice.strip()
    if not start or not end or not notice:
        raise ValueError("Version.md needs a nonempty release-compatibility block.")

    heading = re.search(r"^## (v[0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.-]+)?)[ \t]*$", changelog, re.MULTILINE)
    if heading is None:
        raise ValueError("Version.md needs a version heading such as '## v0.1.0-preview.53'.")

    version = heading[1]
    body = re.split(r"^#{1,2}[ \t]+", changelog[heading.end():], maxsplit=1, flags=re.MULTILINE)[0]
    if not body.strip():
        raise ValueError(f"Version.md has no release notes for {version}.")
    package_version = (root / "releases/latest/VERSION").read_text(encoding="utf-8-sig").strip()
    if version != package_version:
        raise ValueError(f"Version.md ({version}) differs from releases/latest/VERSION ({package_version}).")

    header = (root / "extensions/sdk/core/version.h").read_text(encoding="utf-8-sig")
    module_version = re.search(r'^#define\s+Z72_MODULE_VERSION\s+"([^"]+)"', header, re.MULTILINE)
    if not module_version or module_version[1] != version:
        raise ValueError(f"Z72_MODULE_VERSION must match the release version ({version}).")
    return version, f"{notice}\n\n{heading[0]}{body.rstrip()}\n"


def verify_manifest(directory, required):
    """Check the files embedded in the desktop app and distributed separately."""
    manifest = directory / "SHA256SUMS"
    seen = set()
    for line in manifest.read_text(encoding="utf-8").splitlines():
        entry = re.fullmatch(r"([0-9a-f]{64})  ([^/\\]+)", line)
        if not entry or entry[2] in seen:
            raise ValueError(f"Malformed or duplicate entry in {manifest}: {line}")
        digest, name = entry.groups()
        path = directory / name
        if path.is_symlink() or not path.is_file():
            raise ValueError(f"Expected a regular release file: {path}")
        if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise ValueError(f"SHA-256 mismatch for {path}")
        seen.add(name)
    missing = set(required) - seen
    if missing:
        raise ValueError(f"Missing entries in {manifest}: {', '.join(sorted(missing))}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--notes", type=Path, help="Write the notes used by the release workflow")
    parser.add_argument("--package", type=Path, help="Verify a complete card package from the module build")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    version, notes = release_notes(root)
    if args.notes:
        args.notes.write_text(notes, encoding="utf-8")
    releases = root / "releases"
    if args.package is None:
        verify_manifest(releases, [p.name for p in releases.glob("*.exe")] + ["z7ii-pixelshift-windows-x64.zip"])
    stage = args.package or releases / "latest"
    verify_manifest(stage, ["VERSION", "NOTICE", "LICENSE-BearSSL.txt", "Z72NPCAL.BIN", *CARD_FILES])
    if ((stage / "VERSION").read_text().strip() != version
            or (stage / "NOTICE").read_bytes() != (root / "NOTICE").read_bytes()):
        raise ValueError("Card package version or NOTICE differs from the source tree")
    for name in CARD_FILES:
        if not (stage / name).stat().st_size:
            raise ValueError(f"Empty card file: {name}")
    print(version)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as error:
        raise SystemExit(str(error)) from error
