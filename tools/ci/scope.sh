#!/usr/bin/env bash
# Compare the proposed tree with its actual base. For a manual run or a shallow
# checkout missing the base of a multi-commit push, run all desktop checks.
set -euo pipefail
if [[ -z "${BASE:-}" ]] || ! git cat-file -e "$BASE^{commit}" 2>/dev/null; then
    printf '%s\n' workflows=true desktop=true
    exit 0
fi

changed() {
    ! git diff --quiet --no-renames "$BASE" HEAD -- "$@"
}

workflows=false
desktop=false
if changed .github/workflows; then
    workflows=true
fi
# Keep these app inputs in sync with the workflow path filter.
# Changes to CI scripts alone can skip the desktop builds.
if changed .gitattributes .github/workflows/desktop.yml LICENSE NOTICE releases/menu-font-license.txt \
        tools/z7ii_pixelshift/src extensions/plugins/pixel_merge/core releases/z7ii-pixelshift-windows-x64.zip \
        releases/latest tools/{desktop,macos,windows,build-master,cube_to_lut,ibis_nefx_repair,parsek_nefx,zrv_cinemadng} \
        ':(exclude,glob)**/*.md'; then
    desktop=true
fi
printf 'workflows=%s\ndesktop=%s\n' "$workflows" "$desktop"
