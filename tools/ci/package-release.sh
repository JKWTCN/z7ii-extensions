#!/usr/bin/env bash
# Run the same packaging steps for CI and publication. Only the latter uploads.
set -euo pipefail
version=$(python3 -B tools/ci/release.py --notes "$RUNNER_TEMP/release-notes.md")
mkdir -p "$RUNNER_TEMP/release-assets"
for folder in releases/*/; do
  folder=${folder%/}
  archive="$RUNNER_TEMP/release-assets/z7ii-extensions-$version-${folder##*/}.zip"
  if [[ "$folder" == releases/latest ]]; then
    stage="$RUNNER_TEMP/release-latest"
    mkdir -p "$stage"
    git -c core.autocrlf=false archive --format=tar "HEAD:$folder" | tar -xf - -C "$stage"
    cmp NOTICE "$stage/NOTICE"
    for name in Z72APP.BIN Z72SLV.BIN; do
      binary="$RUNNER_TEMP/z72-card-modules/$name"
      [[ -s "$binary" ]] || { echo "Missing or empty module $name" >&2; exit 1; }
      install -m 644 "$binary" "$stage/"
    done
    (
      cd "$stage"
      sed -E '/  Z72(APP|SLV)\.BIN$/d' SHA256SUMS > SHA256SUMS.new
      mv SHA256SUMS.new SHA256SUMS
      sha256sum Z72APP.BIN Z72SLV.BIN >> SHA256SUMS
      sha256sum -c SHA256SUMS
      python3 -m zipfile -c "$archive" .
      python3 -m zipfile -t "$archive"
    )
  else
    git -c core.autocrlf=false archive --format=zip --output="$archive" "HEAD:$folder"
  fi
done
echo "version=$version" >> "$GITHUB_OUTPUT"
