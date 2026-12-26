"""Stage already tested ZIPs for an existing release. Only the workflow uploads them."""
import base64
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import stat
import subprocess
import tempfile
import zipfile


def require(ok, message):
    if not ok:
        raise ValueError(message)


def api(repo, path):
    return json.loads(subprocess.check_output(["gh", "api", f"repos/{repo}/{path}"]))


def download(repo, endpoint, metadata, dest):
    # Release assets need the binary media type. Actions redirects its ZIP endpoint directly.
    headers = ["-H", "Accept: application/octet-stream"] if endpoint.startswith("releases/") else []
    with dest.open("xb") as out:
        subprocess.run(["gh", "api", f"repos/{repo}/{endpoint}", *headers], stdout=out, check=True)
    digest = hashlib.sha256(dest.read_bytes()).hexdigest()
    require(metadata["digest"] == f"sha256:{digest}", f"GitHub digest mismatch for {dest.name}")
    print(f"{digest}  {dest.name}")


def successful_runs(repo, commit):
    runs = api(repo, f"actions/runs?head_sha={commit}&event=push&branch=main&status=success&per_page=100")
    result = {}
    for run in runs["workflow_runs"]:
        if (run["head_repository"]["full_name"] == repo and run["head_branch"] == "main"
                and run["head_sha"] == commit and run["event"] == "push" and run["conclusion"] == "success"):
            result.setdefault(run["path"], run["id"])
    return result


def version_at(repo, commit):
    version = api(repo, f"contents/releases/latest/VERSION?ref={commit}")
    return base64.b64decode(version["content"]).decode("utf-8-sig").strip()


def check_windows(path, commit):
    files = {"Z7IITools.exe", "Identity.cube", "LICENSE", "menu-font-license.txt", "rawler-LICENSE.txt", "COMMIT"}
    with zipfile.ZipFile(path) as archive:
        require(sorted(archive.namelist()) == sorted(files | {"SHA256SUMS"}), "Unexpected Windows ZIP contents")
        require(archive.read("COMMIT").decode().strip() == commit, "Wrong Windows commit")
        # Windows and Linux sort filenames differently. Check every line, including duplicates.
        expected = [f"{hashlib.sha256(archive.read(name)).hexdigest()}  {name}" for name in files]
        actual = archive.read("SHA256SUMS").decode().splitlines()
        require(sorted(actual) == sorted(expected), "Invalid Windows checksums")


def windows(repo, run_id, tag, commit, dest):
    artifacts = api(repo, f"actions/runs/{run_id}/artifacts?name=Z7II-Tools-windows-x64")
    eligible = [a for a in artifacts["artifacts"] if not a["expired"] and a["name"] == "Z7II-Tools-windows-x64"]
    require(len(eligible) == 1, "Expected one unexpired Windows build from the release commit's CI run")
    artifact = eligible[0]
    path = dest / f"Z7II-Tools-{tag}-windows-x64.zip"
    download(repo, f"actions/artifacts/{artifact['id']}/zip", artifact, path)
    check_windows(path, commit)


def check_mac(path, tag, team):
    # Reject links and paths outside this single app before restoring Apple metadata.
    with zipfile.ZipFile(path) as archive:
        for entry in archive.infolist():
            name = entry.filename
            require(name.startswith("Z7II Tools.app/") and ".." not in Path(name).parts
                    and not stat.S_ISLNK(entry.external_attr >> 16), "Unexpected Mac ZIP entry")
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(["ditto", "-x", "-k", path, tmp], check=True)
        app = Path(tmp) / "Z7II Tools.app"
        contents = app / "Contents"
        info = plistlib.loads((contents / "Info.plist").read_bytes())
        require(info["Z7IIModuleVersion"] == tag and info["CFBundleExecutable"] == "Z7IITools"
                and info["CFBundleIdentifier"] == "local.z7ii.extensions.tools", "Wrong app or version")
        cpu = subprocess.check_output(["lipo", "-archs", contents / "MacOS/Z7IITools"], text=True).strip()
        require(cpu == "arm64", "Expected an arm64 Mac executable")
        requirement = ('anchor apple generic and identifier "local.z7ii.extensions.tools" and '
                       'certificate leaf[field.1.2.840.113635.100.6.1.13] exists and '
                       f'certificate leaf[subject.OU] = "{team}"')
        subprocess.run(["codesign", "--verify", "--deep", "--strict", f"-R={requirement}", app], check=True)
        subprocess.run(["xcrun", "stapler", "validate", app], check=True)
        subprocess.run(["spctl", "--assess", "--type", "execute", app], check=True)


def published(repo, tag):
    release = api(repo, f"releases/tags/{tag}")
    require(release["tag_name"] == tag and not release["draft"] and not release["prerelease"],
            "Expected a published stable release")
    return release


def macos(tag, commit, dest):
    source, team = os.environ["MACOS_RELEASE_REPOSITORY"], os.environ["MACOS_TEAM_ID"]
    require(re.fullmatch(r"[A-Za-z0-9-]+/[A-Za-z0-9_.-]+", source), "Configure MACOS_RELEASE_REPOSITORY")
    require(re.fullmatch(r"[A-Z0-9]{10}", team), "Configure MACOS_TEAM_ID")
    release = published(source, f"macos-{tag}")
    require(api(source, f"commits/refs/tags/macos-{tag}")["sha"] == commit, "Wrong Mac source commit")
    path = dest / f"Z7II-Tools-{tag}-macos-arm64.zip"
    matches = [a for a in release["assets"] if a["name"] == path.name]
    require(len(matches) == 1, f"Expected one {path.name} in the signing release")
    asset = matches[0]
    download(source, f"releases/assets/{asset['id']}", asset, path)
    check_mac(path, tag, team)


def main():
    repo = os.environ["GITHUB_REPOSITORY"]
    commit, tag = os.environ["COMMIT"], os.environ["VERSION"]
    if commit:
        # Either workflow can finish first. Never poll or wait in the firmware publisher.
        runs = successful_runs(repo, commit)
        if not {".github/workflows/ci.yml", ".github/workflows/release.yml"} <= runs.keys():
            print("No matching pair of successful main builds yet.")
            return
        tag = version_at(repo, commit)
        if "-" in tag:
            print("Skipping preview release.")
            return
    require(re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", tag), "Expected a stable version such as v1.2.3")
    target = api(repo, f"commits/refs/tags/{tag}")["sha"]
    if commit and commit != target:
        print("This push did not create the release tag.")
        return
    if not commit:
        require(version_at(repo, target) == tag, "The bundled module version differs from the release tag")
    release = published(repo, tag)
    require(not release.get("immutable"), "The published release is immutable")
    dest = Path("dist")
    dest.mkdir()
    if os.environ["PLATFORM"] == "macos":
        macos(tag, target, dest)
    else:
        if not commit:
            runs = successful_runs(repo, target)
        require(".github/workflows/ci.yml" in runs, "No successful main CI run for this tag")
        windows(repo, runs[".github/workflows/ci.yml"], tag, target, dest)
    with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as out:
        print(f"tag={tag}\ncommit={target}\nrelease={release['id']}", file=out)


if __name__ == "__main__":
    main()
