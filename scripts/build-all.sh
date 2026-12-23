#!/bin/sh
# Builds and tests all components and prepares the installation tree.
# Run WITHOUT sudo:   ./scripts/build-all.sh
#
# Result: build-stage/ - ready files in the system layout (usr/, etc/)
# which scripts/install-system-components.sh copies to / (so installing
# needs neither make nor cmake, and it is known exactly what will be written).

set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
project_dir=$(CDPATH= cd -- "$script_dir/.." && pwd)
jobs=${JOBS:-$(nproc)}
stage="$project_dir/build-stage"

if [ "$(id -u)" -eq 0 ] && [ "${MSIPSU_ALLOW_ROOT_BUILD:-0}" != 1 ]; then
    printf '%s\n' 'Error: run without sudo (sudo is needed only for the installation).' >&2
    exit 1
fi

for command_name in make cmake pkg-config; do
    if ! command -v "$command_name" >/dev/null 2>&1; then
        printf 'Error: command %s not found. Install the dependencies from docs/INSTALLATION_ARCH.md.\n' \
            "$command_name" >&2
        exit 1
    fi
done

printf '%s\n' '[1/5] Building libpsu, psud and psuctl'
make -C "$project_dir/libpsu-psud" -j "$jobs"

printf '%s\n' '[2/5] Testing libpsu, energy, SQLite, API and configuration'
make -C "$project_dir/libpsu-psud" test

printf '%s\n' '[3/5] Configuring MsiPsuMonitor'
cmake -S "$project_dir/msipsumonitor" \
    -B "$project_dir/msipsumonitor/build-release" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DMSIPSU_BUILD_TESTS=OFF

printf '%s\n' '[4/5] Building MsiPsuMonitor'
cmake --build "$project_dir/msipsumonitor/build-release" -j "$jobs"

printf '%s\n' '[5/5] Preparing files for installation (build-stage/)'
rm -rf -- "$stage"
make -C "$project_dir/libpsu-psud" install DESTDIR="$stage" PREFIX=/usr SYSCONFDIR=/etc >/dev/null
DESTDIR="$stage" cmake --install "$project_dir/msipsumonitor/build-release" >/dev/null
# The uninstall script and version - they stay in the system even after the
# project directory is deleted.
install -Dm755 "$project_dir/scripts/uninstall.sh" "$stage/usr/share/msipsusuite/uninstall.sh"
install -Dm644 "$project_dir/VERSION" "$stage/usr/share/msipsusuite/VERSION"
psud_version=$(LD_LIBRARY_PATH="$stage/usr/lib" "$stage/usr/bin/psud" --version)
gui_version=$("$stage/usr/bin/msipsumonitor" --version 2>/dev/null || echo 'msipsumonitor ?')
printf '%s\n%s\n' "$psud_version" "$gui_version" > "$stage/.stage-info"

printf '%s\n' "Done: $psud_version; $gui_version."
printf '%s\n' 'Install: sudo ./scripts/install-system-components.sh'
