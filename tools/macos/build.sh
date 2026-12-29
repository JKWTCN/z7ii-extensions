#!/bin/bash
# Build a local, ad-hoc signed Mac app. Run from any directory.
set -euo pipefail
cd "$(dirname "$0")/../.."
if [[ $# -gt 1 || (${1:-} != "" && ${1:-} != --cli-only) ]]; then
    echo "Usage: tools/macos/build.sh [--cli-only]" >&2
    exit 2
fi
if [[ $(uname -s) != Darwin ]]; then
    echo "Run this build on macOS with Rust and Xcode Command Line Tools." >&2
    exit 1
fi
if [[ $(uname -m) != arm64 ]]; then
    echo "Z7II Tools requires Apple silicon. Run this build in a native arm64 shell." >&2
    exit 1
fi
build="$PWD/artifacts/macos-build"
app="$PWD/artifacts/macos/Z7II Tools.app"
bin="$PWD/artifacts/macos/bin"
mkdir -p "$build" "$bin"
export MACOSX_DEPLOYMENT_TARGET=13.0
# Stripping build-time proc macros can leave a misaligned Mach-O string pool
# on macOS 27. This setting doesn't change the shipped executable profiles.
export CARGO_PROFILE_RELEASE_BUILD_OVERRIDE_STRIP=none

helper() {
    cargo build --release --locked --manifest-path "tools/$1/Cargo.toml" \
        --target-dir "$build/rust" --bin "$2"
    install -m 755 "$build/rust/release/$2" "$bin/$2"
    codesign --force --sign - "$bin/$2"
    codesign --verify --strict "$bin/$2"
}

if [[ ${1:-} == --cli-only ]]; then
    helper build-master build-master
    helper cube_to_lut cube-to-lut
    helper parsek_nefx parsek-nefx
    helper ibis_nefx_repair ibis-nefx-repair
    helper zrv_cinemadng zrv-cinemadng
    echo "$bin"
    exit 0
fi

release="releases/latest"
(cd "$release" && shasum -a 256 -c SHA256SUMS)
version=$(cat "$release/VERSION")
[[ "$version" =~ ^v[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?$ ]] || { echo "Invalid module version" >&2; exit 1; }
desktop="$PWD/artifacts/desktop-build/rust"
cargo build --release --locked --manifest-path tools/desktop/Cargo.toml --target-dir "$desktop"
# Stage a clean bundle so upgrading a previous build never ships stale helpers.
stage=$(mktemp -d "$build/package.XXXXXXXX")
contents="$stage/Z7II Tools.app/Contents"
mkdir -p "$contents/MacOS" "$contents/Resources"
install -m 755 "$desktop/release/z7ii-tools" "$contents/MacOS/Z7IITools"
install -m 644 releases/menu-font-license.txt tools/desktop/rawler-LICENSE.txt "$contents/Resources/"
{ cat LICENSE; echo; cat NOTICE; echo; cat releases/latest/LICENSE-BearSSL.txt; } > "$contents/Resources/LICENSE"
cp tools/macos/Info.plist "$contents/Info.plist"
# Keep the full module identifier for preview builds and a numeric Mac version.
numeric=${version%%-*}
plutil -replace CFBundleShortVersionString -string "${numeric#v}" "$contents/Info.plist"
plutil -insert Z7IIModuleVersion -string "$version" "$contents/Info.plist"
xcrun swift -module-cache-path "$build/modules" tools/macos/support/icon.swift \
    tools/macos/AppIcon.svg "$build/AppIcon.iconset"
iconutil -c icns -o "$contents/Resources/AppIcon.icns" "$build/AppIcon.iconset"
codesign --force --sign - "$stage/Z7II Tools.app"
codesign --verify --deep --strict "$stage/Z7II Tools.app"
if [[ -e "$app" ]]; then
    mv "$app" "$stage/previous.app"
fi
mv "$stage/Z7II Tools.app" "$app"
rm -rf "$stage"
echo "$app"
