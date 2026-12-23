#!/bin/sh

set -eu

widget_id="io.github.pawel.msipsumonitor.power"
script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
package_dir="$script_dir/../packaging/plasma/$widget_id"
installed_dir="${XDG_DATA_HOME:-$HOME/.local/share}/plasma/plasmoids/$widget_id"

if ! command -v kpackagetool6 >/dev/null 2>&1; then
    printf '%s\n' 'Error: kpackagetool6 not found (package plasma-workspace).' >&2
    exit 1
fi

if ! command -v xdg-mime >/dev/null 2>&1; then
    printf '%s\n' 'Error: xdg-mime not found (package xdg-utils).' >&2
    exit 1
fi

if [ -d "$installed_dir" ]; then
    # Copy of the installed version before an upgrade (e.g. 1.0.4 -> 2.0.0).
    # The configuration of widget instances lives in ~/.config/plasma-org.kde.plasma.desktop-appletsrc
    # and is not changed by an upgrade.
    backup_root="${XDG_DATA_HOME:-$HOME/.local/share}/msipsumonitor/widget-backups"
    old_version=$(sed -n 's/.*"Version": *"\([^"]*\)".*/\1/p' "$installed_dir/metadata.json" 2>/dev/null | head -n 1)
    backup_dir="$backup_root/${old_version:-unknown}_$(date +%Y%m%d-%H%M%S)"
    mkdir -p "$backup_root"
    cp -a "$installed_dir" "$backup_dir"
    printf 'Backup of the previous widget: %s\n' "$backup_dir"
    kpackagetool6 --type Plasma/Applet --upgrade "$package_dir"
else
    kpackagetool6 --type Plasma/Applet --install "$package_dir"
fi

xdg-mime default \
    io.github.pawel.msipsumonitor.desktop \
    x-scheme-handler/msipsumonitor

registered_handler=$(xdg-mime query default x-scheme-handler/msipsumonitor)

if [ "$registered_handler" != "io.github.pawel.msipsumonitor.desktop" ]; then
    printf '%s\n' 'Error: could not register the msipsumonitor:// protocol.' >&2
    exit 1
fi

printf '%s\n' 'Widget installed. Add "MSI PSU Power" in the Plasma panel edit mode.'
printf '%s\n' 'After an upgrade: if the panel shows the old version, run: systemctl --user restart plasma-plasmashell.service'
