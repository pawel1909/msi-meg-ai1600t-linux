#!/bin/sh

set -eu

# psuctl does the full diagnostics (daemon + this computer).
# Without psuctl (installation < 1.4.0) the basic checks below are used.
# psuctl exit code: 0 OK, 1 warnings, 2 errors, 3 no API.
if command -v psuctl >/dev/null 2>&1 && [ "${VERIFY_LEGACY:-0}" != 1 ]; then
    status=0
    psuctl diagnose "$@" || status=$?
    case $status in
        0) printf '%s\n' 'The installation passed all checks.' ;;
        1) printf '%s\n' 'The installation works; there are warnings (WARNING) above.' ;;
        *) printf '%s\n' 'At least one check failed. See docs/TROUBLESHOOTING.md.' >&2 ;;
    esac
    # Warnings are not an installation error.
    [ "$status" -le 1 ] && exit 0
    exit 1
fi

failed=0

check_command()
{
    label=$1
    shift
    if "$@" >/dev/null 2>&1; then
        printf '[OK] %s\n' "$label"
    else
        printf '[ERROR] %s\n' "$label" >&2
        failed=1
    fi
}

check_command 'psud.service is running' systemctl is-active --quiet psud.service
check_command 'the API answers' curl -fsS --max-time 2 \
    http://127.0.0.1:9187/api/v1/telemetry/latest
check_command 'msipsumonitor is in PATH' command -v msipsumonitor
check_command 'the desktop file is installed' test -f \
    /usr/share/applications/io.github.pawel.msipsumonitor.desktop
check_command 'the Plasma widget is installed' kpackagetool6 \
    --type Plasma/Applet --show io.github.pawel.msipsumonitor.power

handler=$(xdg-mime query default x-scheme-handler/msipsumonitor || true)
if [ "$handler" = 'io.github.pawel.msipsumonitor.desktop' ]; then
    printf '%s\n' '[OK] handler msipsumonitor:// is registered'
else
    printf '[ERROR] handler msipsumonitor://: %s\n' \
        "${handler:-none}" >&2
    failed=1
fi

if [ "$failed" -ne 0 ]; then
    printf '%s\n' 'At least one check failed. See docs/TROUBLESHOOTING.md.' >&2
    exit 1
fi

printf '%s\n' 'The installation passed all checks.'
