# Shared functions of the MsiPsuSuite maintenance scripts.
# This file is sourced with ". _common.sh"; do not run it directly.

# Directories and files skipped in manifests: build results
# and runtime files that are not part of the sources.
msipsu_find_sources()
{
    # $1 = project directory; prints sorted relative paths "./..."
    (
        cd "$1" &&
        find . \
            \( -type d \( -name build -o -name 'build-*' -o -name '.cache' -o -name .git \) -prune \) -o \
            \( -type f ! -name MANIFEST.sha256 ! -name imgui.ini ! -name '*.o' \
               ! -name '*.swp' ! -name '*~' -print \) |
        LC_ALL=C sort
    )
}

msipsu_compressor()
{
    if command -v zstd >/dev/null 2>&1; then
        printf '%s\n' zst
    else
        printf '%s\n' gz
    fi
}

msipsu_die()
{
    printf 'Error: %s\n' "$*" >&2
    exit 1
}
