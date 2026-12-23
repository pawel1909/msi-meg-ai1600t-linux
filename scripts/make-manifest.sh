#!/bin/sh
# Generates or checks the project's MANIFEST.sha256.
#
#   scripts/make-manifest.sh            generates MANIFEST.sha256 from scratch
#   scripts/make-manifest.sh --check    checks the files against the manifest
#                                       and reports files outside the manifest
#
# Skipped: build/ and build-*/ directories, *.o, imgui.ini, MANIFEST.sha256 itself.

set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
project_dir=$(CDPATH= cd -- "$script_dir/.." && pwd)
. "$script_dir/_common.sh"

manifest="$project_dir/MANIFEST.sha256"
mode=${1:-generate}

case $mode in
generate)
    tmp=$(mktemp)
    trap 'rm -f "$tmp"' EXIT
    msipsu_find_sources "$project_dir" | (cd "$project_dir" && while IFS= read -r f; do
        sha256sum -- "$f"
    done) > "$tmp"
    mv -- "$tmp" "$manifest"
    trap - EXIT
    printf 'Written %s (%s files).\n' "$manifest" "$(wc -l < "$manifest" | tr -d ' ')"
    ;;
--check)
    [ -f "$manifest" ] || msipsu_die "$manifest is missing"
    status=0
    if ! (cd "$project_dir" && sha256sum --quiet -c MANIFEST.sha256); then
        status=1
    fi
    listed=$(mktemp); present=$(mktemp)
    trap 'rm -f "$listed" "$present"' EXIT
    sed 's/^[0-9a-f]*  //' "$manifest" | LC_ALL=C sort > "$listed"
    msipsu_find_sources "$project_dir" > "$present"
    extra=$(LC_ALL=C comm -13 "$listed" "$present")
    if [ -n "$extra" ]; then
        printf 'Files outside the manifest:\n%s\n' "$extra" >&2
        status=1
    fi
    if [ "$status" -eq 0 ]; then
        printf 'Manifest OK: %s files.\n' "$(wc -l < "$manifest" | tr -d ' ')"
    fi
    exit "$status"
    ;;
*)
    msipsu_die "unknown mode: $mode (use no argument or --check)"
    ;;
esac
