#!/usr/bin/env bash
# Rehearse publication using the complete artifact produced by build-card-modules.
set -euo pipefail
stage="$RUNNER_TEMP/z72-card-package"
version=$(python3 -B tools/ci/release.py --package "$stage" --notes "$RUNNER_TEMP/release-notes.md")
mkdir -p "$RUNNER_TEMP/release-assets"
archive="$RUNNER_TEMP/release-assets/z7ii-extensions-$version-latest.zip"
(cd "$stage" && python3 -m zipfile -c "$archive" .)
python3 -m zipfile -t "$archive"
echo "version=$version" >> "$GITHUB_OUTPUT"
