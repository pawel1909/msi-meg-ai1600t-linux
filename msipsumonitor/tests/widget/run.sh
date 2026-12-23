#!/bin/sh
# Plasma widget tests. They do not need a Plasma session.
#   1. qmltestrunner: ApiClient.js logic (states, parsing, configuration)
#      and Notifier.js (notifications: levels, cooldown, storm, quiet hours)
#   2. translations: .pot/.mo up to date, pl.po complete (requires gettext)
#   3. test on the real widget QML with Plasma stubs: a fake API
#      (all states) + optionally a live psud on the simulator
#
#   sh msipsumonitor/tests/widget/run.sh [PATH/psud] [SCREENSHOT_DIRECTORY]
# QT_BIN variable: directory with qmltestrunner (default /usr/lib/qt6/bin,
# which is also correct on Arch).

set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
qt_bin=${QT_BIN:-/usr/lib/qt6/bin}
psud=${1:-}
shots=${2:-}
rc=0

if [ ! -x "$qt_bin/qmltestrunner" ]; then
    echo "BLOCKED: missing $qt_bin/qmltestrunner (Arch: qt6-declarative; Ubuntu: qt6-declarative-dev-tools)" >&2
    exit 2
fi

echo '== 1. ApiClient.js (qmltestrunner)'
QT_QPA_PLATFORM=offscreen "$qt_bin/qmltestrunner" -input "$here/tst_apiclient.qml" || rc=1
echo '== 1b. Notifier.js (qmltestrunner, notifications)'
QT_QPA_PLATFORM=offscreen "$qt_bin/qmltestrunner" -input "$here/tst_notifier.qml" || rc=1

echo '== 2. translations'
if command -v msgfmt >/dev/null 2>&1; then
    sh "$here/../../scripts/update-widget-translations.sh" --check || rc=1
else
    echo 'SKIP: gettext missing'
fi

echo '== 3. widget QML on stubs'
if command -v python3 >/dev/null 2>&1; then
    set -- python3 -I "$here/run-live-tests.py"
    [ -n "$psud" ] && set -- "$@" --psud "$psud"
    [ -n "$shots" ] && set -- "$@" --shots "$shots"
    QT_BIN="$qt_bin" "$@" || rc=1
else
    echo 'SKIP: python3 missing'
fi

[ "$rc" -eq 0 ] && echo 'WIDGET: PASS' || echo 'WIDGET: FAIL'
exit "$rc"
