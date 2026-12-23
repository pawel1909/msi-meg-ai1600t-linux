#!/bin/sh
# psud integration tests. Run by: make test-integration
#
#   sh tests/integration/run-all.sh [BUILD_DIR]
#
# psud runs in simulation mode (--simulate) on a temporary database and on
# test ports 19401-19489; it never touches USB or /var/lib/psud.
# REF_PSUD=/path/to/psud-1.2.0 (optional) adds the "old version reads a new
# database" test. REF_PSUD_14=/path/to/psud-1.4.0 (optional) enables the
# migration/backfill/retention tests on a legacy database;
# without it they are reported as NOT TESTED. REF_PSUD_16=psud 1.6.0
# (optional) checks that the old version reads a v4 database.
# REF_PSUD_17=psud 1.7.0 (optional) - the old version reads a
# v5 database with a sessions table. Ports 19480-19484: sessions, 19485-19489:
# configuration, time zone, sd_notify/watchdog, psuctl diagnose.
set -u

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
build=${1:-build}
case $build in /*) ;; *) build="$root/$build" ;; esac
psud="$build/psud"

command -v python3 >/dev/null 2>&1 || { echo 'SKIP: python3 missing'; exit 0; }
[ -x "$psud" ] || { echo "Error: $psud missing (run make all first)" >&2; exit 1; }

status=0
echo '== analyze-capture --self-test'
python3 -I -B "$root/tools/analyze-capture.py" --self-test || status=1
echo '== test_slow_client'
python3 -I -B "$here/test_slow_client.py" "$psud" || status=1
echo '== test_replay_scenarios'
if [ -n "${REF_PSUD:-}" ]; then
    python3 -I -B "$here/test_replay_scenarios.py" "$psud" "$REF_PSUD" || status=1
else
    python3 -I -B "$here/test_replay_scenarios.py" "$psud" || status=1
fi
echo '== test_api_diagnostics'
python3 -I -B "$here/test_api_diagnostics.py" "$build" || status=1
echo '== test_data_management'
python3 -I -B "$here/test_data_management.py" "$build" "${REF_PSUD:-}" "${REF_PSUD_14:-}" || status=1
echo '== test_analytics'
python3 -I -B "$here/test_analytics.py" "$build" || status=1
echo '== test_events'
python3 -I -B "$here/test_events.py" "$build" "${REF_PSUD_16:-}" || status=1
echo '== test_sessions'
python3 -I -B "$here/test_sessions.py" "$build" "${REF_PSUD_17:-}" || status=1
echo '== test_config_system'
python3 -I -B "$here/test_config_system.py" "$build" || status=1
[ "$status" -eq 0 ] && echo 'test-integration: OK' || echo 'test-integration: FAIL' >&2
exit "$status"
