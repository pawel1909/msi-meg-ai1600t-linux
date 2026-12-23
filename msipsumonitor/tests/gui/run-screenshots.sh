#!/bin/sh
# GUI visual tests - screenshots of every view at 1x and 2x scale under
# Xvfb, on psud in simulator mode with a demo database (synthetic data).
#
#   tests/gui/run-screenshots.sh MSIPSUMONITOR PSUD OUTPUT_DIRECTORY
#
# Requires: xvfb-run, python3. Port 19187 (change with PORT=...). GUI settings
# files go to a temporary HOME, so your own settings are untouched.

set -eu

[ $# -eq 3 ] || { echo "usage: $0 MSIPSUMONITOR PSUD DIRECTORY" >&2; exit 2; }
gui=$1
psud=$2
out=$3
port=${PORT:-19187}
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/msipsu-shots.XXXXXX")
mkdir -p "$out"

python3 -I "$here/make-demo-db.py" "$psud" "$work/telemetry.db" 30
"$psud" --database "$work/telemetry.db" --port "$port" --flush-seconds 30 \
    --simulate "$here/demo-scenario.txt" > "$work/psud.log" 2>&1 &
psud_pid=$!
trap 'kill "$psud_pid" 2>/dev/null; wait "$psud_pid" 2>/dev/null; rm -rf "$work"' EXIT INT TERM
# History aggregates and an active temperature_high event (10 s above the threshold).
sleep 15

export HOME="$work/home"
mkdir -p "$HOME"
export PSU_API_URL="http://127.0.0.1:$port"

shot()
{
    # $1 file name, $2 scale, the rest = msipsumonitor options
    name=$1; scale=$2; shift 2
    if [ "$scale" = 2 ]; then size=2560x1440; else size=1280x720; fi
    xvfb-run -a -s "-screen 0 2600x1500x24" "$gui" --size "$size" --scale "$scale" \
        --screenshot "$out/$name-${scale}x.png" --screenshot-delay 5 "$@"
    echo "$out/$name-${scale}x.png"
}

for scale in 1 2; do
    shot overview "$scale" --view overview
    shot analytics-trend "$scale" --view analytics --tab trend
    shot analytics-load-profile "$scale" --view analytics --tab load-profile
    shot analytics-thermal "$scale" --view analytics --tab thermal
    shot analytics-efficiency "$scale" --view analytics --tab efficiency
    shot analytics-rails "$scale" --view analytics --tab rails
    shot analytics-dynamics "$scale" --view analytics --tab dynamics
    shot analytics-compare "$scale" --view analytics --tab compare
    shot events "$scale" --view events --select-event
    shot sessions "$scale" --view sessions --select-session
    shot sessions-compare "$scale" --view sessions --select-session compare
    shot diagnostics "$scale" --view diagnostics
    shot settings "$scale" --view settings
    shot about "$scale" --view about
done
shot overview-light 1 --view overview --theme light
shot overview-pl 1 --view overview --lang pl
shot events-pl 1 --view events --lang pl --select-event
shot sessions-pl 1 --view sessions --lang pl --select-session compare
