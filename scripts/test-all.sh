#!/bin/sh
# Quality gate: builds and tests all components without installing anything.
#
#   scripts/test-all.sh [--quick]
#
# Steps (each with a PASS / FAIL / SKIP status):
#   1. libpsu/psud: -Werror build + tests             (make all test)
#   2. libpsu/psud: tests with -DNDEBUG               (make check-ndebug)
#   3. libpsu/psud: tests with ASan/UBSan             (make check-asan)
#   4. MsiPsuMonitor: configure + build + CTest       (build-test/)
#   5. scripts: sh -n syntax check
#   6. widget: metadata.json is valid
#   7. .desktop file: desktop-file-validate (when available)
#   8. MANIFEST.sha256: files match                   (make-manifest.sh --check)
#   9. psud: integration tests on the simulator       (make test-integration)
#      (about 4 min; ports 19401-19479;
#      no USB and no /var/lib/psud; optional REF_PSUD=psud 1.2.0,
#      REF_PSUD_14=psud 1.4.0, REF_PSUD_16=psud 1.6.0 and REF_PSUD_17=psud 1.7.0
#      binaries enable backward compatibility and
#      database migration tests)
#  10. widget: qmltestrunner, translations, stubs, notifications and
#      sessions (SKIP without qmltestrunner - Arch: qt6-declarative)
#  11. MsiPsuMonitor: screenshots of all views at 1x and 2x under Xvfb on
#      the simulator (about 3 min; port 19187; SKIP without
#      xvfb-run - Arch: xorg-server-xvfb). Screenshots: <logs>/screenshots/.
#  12. installation scripts: install -> upgrade from 1.0.0 -> rollback ->
#      uninstall cycle in a temporary directory (MSIPSU_TEST_ROOT, no
#      sudo and no changes to the system; a few seconds)
# --quick skips steps 2-4 and 9-11.
# Tests that need a physical PSU are not run here; list: docs/TESTING.md.

set -u

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
project_dir=$(CDPATH= cd -- "$script_dir/.." && pwd)
lib_dir="$project_dir/libpsu-psud"
gui_dir="$project_dir/msipsumonitor"
log_dir=${TEST_LOG_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/msipsu-test.XXXXXX")}
jobs=${JOBS:-$(nproc 2>/dev/null || echo 2)}
quick=0
[ "${1:-}" = --quick ] && quick=1

results=''
failed=0

record()
{
    # $1 status, $2 name
    results="$results$1	$2
"
    [ "$1" = FAIL ] && failed=1
    printf '[%s] %s\n' "$1" "$2"
}

run_step()
{
    # $1 name, $2 log file, the rest = command
    name=$1; log=$2; shift 2
    if "$@" > "$log_dir/$log" 2>&1; then
        record PASS "$name"
    else
        record FAIL "$name (log: $log_dir/$log)"
        tail -n 20 "$log_dir/$log" | sed 's/^/    /' >&2
    fi
}

skip_step()
{
    record SKIP "$1"
}

mkdir -p -- "$log_dir" || { printf 'Error: cannot create %s\n' "$log_dir" >&2; exit 1; }
printf 'Logs: %s\n' "$log_dir"

run_step 'libpsu/psud: -Werror build and tests' 01-make-test.log \
    make -C "$lib_dir" all test

if [ "$quick" -eq 0 ]; then
    run_step 'libpsu/psud: tests with -DNDEBUG' 02-ndebug.log \
        make -C "$lib_dir" check-ndebug
    run_step 'libpsu/psud: tests with ASan/UBSan' 03-asan.log \
        make -C "$lib_dir" check-asan

    if command -v cmake >/dev/null 2>&1; then
        gui_build="$gui_dir/build-test"
        run_step 'MsiPsuMonitor: build and CTest' 04-gui.log sh -c '
            cmake -S "$1" -B "$2" -DCMAKE_BUILD_TYPE=Debug -DMSIPSU_BUILD_TESTS=ON &&
            cmake --build "$2" -j "$3" &&
            ctest --test-dir "$2" --output-on-failure
        ' sh "$gui_dir" "$gui_build" "$jobs"
    else
        skip_step 'MsiPsuMonitor: build and CTest (no cmake)'
    fi
else
    skip_step 'libpsu/psud: -DNDEBUG (--quick)'
    skip_step 'libpsu/psud: ASan/UBSan (--quick)'
    skip_step 'MsiPsuMonitor: build and CTest (--quick)'
fi

run_step 'scripts: syntax sh -n' 05-sh-syntax.log sh -c '
    status=0
    for f in "$1"/scripts/*.sh "$1"/scripts/tests/*.sh "$1"/msipsumonitor/scripts/*.sh; do
        sh -n "$f" || { echo "syntax error: $f"; status=1; }
    done
    exit $status
' sh "$project_dir"

metadata="$gui_dir/packaging/plasma/io.github.pawel.msipsumonitor.power/metadata.json"
if command -v python3 >/dev/null 2>&1; then
    run_step 'widget: metadata.json valid' 06-metadata.log \
        python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d["KPlugin"]["Id"]=="io.github.pawel.msipsumonitor.power"' "$metadata"
elif command -v jq >/dev/null 2>&1; then
    run_step 'widget: metadata.json valid' 06-metadata.log jq -e . "$metadata"
else
    skip_step 'widget: metadata.json (no python3 or jq)'
fi

if command -v desktop-file-validate >/dev/null 2>&1; then
    run_step '.desktop file valid' 07-desktop.log \
        desktop-file-validate "$gui_dir/packaging/io.github.pawel.msipsumonitor.desktop"
else
    skip_step '.desktop file (no desktop-file-validate)'
fi

run_step 'MANIFEST.sha256 matches' 08-manifest.log \
    sh "$script_dir/make-manifest.sh" --check

if [ "$quick" -eq 0 ] && command -v python3 >/dev/null 2>&1; then
    run_step 'psud: integration tests (simulator)' 09-integration.log \
        make -C "$lib_dir" test-integration
elif [ "$quick" -eq 0 ]; then
    skip_step 'psud: integration tests (no python3)'
else
    skip_step 'psud: integration tests (--quick)'
fi

qt_bin=${QT_BIN:-/usr/lib/qt6/bin}
if [ "$quick" -eq 0 ] && [ -x "$qt_bin/qmltestrunner" ]; then
    run_step 'widget: tests (qmltestrunner, translations, stubs)' 10-widget.log \
        sh "$gui_dir/tests/widget/run.sh" "$lib_dir/build/psud"
elif [ "$quick" -eq 0 ]; then
    skip_step "widget: tests (no $qt_bin/qmltestrunner)"
else
    skip_step 'widget: tests (--quick)'
fi

if [ "$quick" -eq 0 ] && command -v xvfb-run >/dev/null 2>&1 &&
   [ -x "$gui_dir/build-test/msipsumonitor" ] && command -v python3 >/dev/null 2>&1; then
    run_step 'MsiPsuMonitor: view screenshots under Xvfb (1x and 2x)' 11-gui-screenshots.log sh -c '
        sh "$1/tests/gui/run-screenshots.sh" "$1/build-test/msipsumonitor" "$2" "$3" &&
        test "$(ls "$3"/*.png | wc -l)" -eq 32
    ' sh "$gui_dir" "$lib_dir/build/psud" "$log_dir/screenshots"
elif [ "$quick" -eq 0 ]; then
    skip_step 'MsiPsuMonitor: view screenshots (no xvfb-run, python3 or GUI binary)'
else
    skip_step 'MsiPsuMonitor: view screenshots (--quick)'
fi

run_step 'installation scripts: cycle in a test directory' 12-install-cycle.log \
    sh "$script_dir/tests/test-install-cycle.sh" "$lib_dir/build"

printf '\nSummary:\n%s' "$results"
if [ "$failed" -ne 0 ]; then
    printf '%s\n' 'RESULT: FAIL' >&2
    exit 1
fi
printf '%s\n' 'RESULT: PASS (hardware tests are not part of this gate)'
