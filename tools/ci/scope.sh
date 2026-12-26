#!/usr/bin/env bash
# Compare the proposed tree with its actual base. For a manual run or a shallow
# checkout missing the base of a multi-commit push, exercise everything.
set -euo pipefail
if [[ -z "${BASE:-}" ]] || ! git cat-file -e "$BASE^{commit}" 2>/dev/null; then
    printf '%s\n' workflows=true desktop=true modules=true
    exit 0
fi

changed() {
    ! git diff --quiet --no-renames "$BASE" HEAD -- "$@"
}

workflows=false
desktop=false
modules=false
shared=(.github/workflows/ci.yml tools/ci .gitattributes)
if changed .github/workflows; then
    workflows=true
fi
if changed "${shared[@]}" .github/workflows/desktop.yml LICENSE NOTICE releases/menu-font-license.txt \
        tools/z7ii_pixelshift/src extensions/plugins/pixel_merge/core releases/z7ii-pixelshift-windows-x64.zip \
        releases/latest tools/{desktop,macos,windows,build-master,cube_to_lut,ibis_nefx_repair,parsek_nefx,zrv_cinemadng} \
        ':(exclude,glob)tools/**/*.md'; then
    desktop=true
fi
if changed "${shared[@]}" .github/workflows/{build-card-modules,release}.yml extensions host Version.md NOTICE releases; then
    modules=true
fi
# The separate publisher already runs this build and packaging on release pushes.
# Always exercise them on a pull request, including a draft from a fork.
if [[ "${GITHUB_EVENT_NAME:-}" == push ]] && changed Version.md releases; then
    modules=false
fi
printf 'workflows=%s\ndesktop=%s\nmodules=%s\n' "$workflows" "$desktop" "$modules"
