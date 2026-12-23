#!/bin/sh
# Removes the MsiPsuSuite parts stored for the current user (without sudo):
# the Plasma widget, the msipsumonitor:// handler, MsiPsuMonitor autostart.
#
#   sh scripts/uninstall-user-widget.sh [--purge-settings] [--dry-run]
#
# First remove the widget from the panel (right click -> Remove), otherwise
# Plasma shows a missing-element message in its place.
# GUI settings (~/.config/msipsumonitor) and backups of previous widgets
# (~/.local/share/msipsumonitor) stay unless --purge-settings is given.

set -eu

widget_id="io.github.pawel.msipsumonitor.power"
config_home=${XDG_CONFIG_HOME:-$HOME/.config}
data_home=${XDG_DATA_HOME:-$HOME/.local/share}
purge=0
dry_run=0

for argument in "$@"; do
    case $argument in
        --purge-settings) purge=1 ;;
        --dry-run) dry_run=1 ;;
        -h|--help) sed -n '2,12p' "$0"; exit 0 ;;
        *) printf 'Error: unknown option %s\n' "$argument" >&2; exit 64 ;;
    esac
done

if [ "$(id -u)" -eq 0 ]; then
    printf '%s\n' 'Error: run as a normal user (without sudo) - these are that user settings.' >&2
    exit 1
fi

run()
{
    if [ "$dry_run" -eq 1 ]; then
        printf '  [dry-run] %s\n' "$*"
    else
        "$@"
    fi
}

widget_dir="$data_home/plasma/plasmoids/$widget_id"
if [ -d "$widget_dir" ]; then
    printf 'Widget: %s\n' "$widget_dir"
    if command -v kpackagetool6 >/dev/null 2>&1; then
        run kpackagetool6 --type Plasma/Applet --remove "$widget_id"
    else
        run rm -rf -- "$widget_dir"
    fi
else
    printf '%s\n' 'Widget: not installed for this user.'
fi

autostart="$config_home/autostart/io.github.pawel.msipsumonitor.desktop"
if [ -f "$autostart" ]; then
    printf 'Autostart: %s\n' "$autostart"
    run rm -f -- "$autostart"
fi

# The msipsumonitor:// handler written by xdg-mime to mimeapps.list.
mimeapps="$config_home/mimeapps.list"
if [ -f "$mimeapps" ] && grep -q '^x-scheme-handler/msipsumonitor=' "$mimeapps"; then
    printf 'Handler msipsumonitor://: %s\n' "$mimeapps"
    if [ "$dry_run" -eq 0 ]; then
        cp -- "$mimeapps" "$mimeapps.msipsu-backup"
        sed '/^x-scheme-handler\/msipsumonitor=/d' "$mimeapps.msipsu-backup" > "$mimeapps"
        printf '  backup: %s\n' "$mimeapps.msipsu-backup"
    else
        printf '  [dry-run] remove line x-scheme-handler/msipsumonitor=\n'
    fi
fi

if [ "$purge" -eq 1 ]; then
    for path in "$config_home/msipsumonitor" "$data_home/msipsumonitor"; do
        if [ -e "$path" ]; then
            printf 'Settings: %s\n' "$path"
            run rm -rf -- "$path"
        fi
    done
fi

if [ "$dry_run" -eq 1 ]; then
    printf '%s\n' '--dry-run mode: nothing was changed.'
else
    printf '%s\n' 'Done. If the panel still shows the widget: systemctl --user restart plasma-plasmashell.service'
fi
