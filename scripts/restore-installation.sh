#!/bin/sh
# Rolls back a MsiPsuSuite installation/upgrade from the backup made by
# scripts/install-system-components.sh.
#
#   sudo sh scripts/restore-installation.sh /var/backups/msipsusuite/<time>
#
# Restores the previous programs, library, unit, udev rule and configuration
# from the backup; removes files added by the newer version (absent in the backup).
# The database in /var/lib/psud is not touched (for older schema changes
# use a copy made by scripts/db-backup.sh).
#
# Test without a system: MSIPSU_TEST_ROOT=directory.

set -eu

root=${MSIPSU_TEST_ROOT:-}
die() { printf 'Error: %s\n' "$*" >&2; exit 1; }

[ $# -eq 1 ] || die 'usage: sudo sh scripts/restore-installation.sh /var/backups/msipsusuite/<time>'
backup=$(CDPATH= cd -- "$1" 2>/dev/null && pwd) || die "no such backup directory: $1"
[ -f "$backup/README.txt" ] || die "$backup does not look like an installer backup (no README.txt)"
if [ -z "$root" ] && [ "$(id -u)" -ne 0 ]; then
    die 'run with sudo'
fi

sed -n '1,3p' "$backup/README.txt"
if [ -z "$root" ] && command -v systemctl >/dev/null 2>&1; then
    systemctl stop psud.service 2>/dev/null || true
fi

# Files of the new version that did not exist before the installation.
installed="$root/usr/share/msipsusuite/installed-files.txt"
if [ -f "$installed" ]; then
    grep '^/' "$installed" | grep -v '^/etc/' | while IFS= read -r path; do
        if [ ! -e "$backup$path" ] && [ ! -L "$backup$path" ]; then
            rm -f -- "$root$path"
        fi
    done
fi
[ -e "$backup/usr/share/msipsusuite/installed-files.txt" ] || rm -f -- "$installed"

# Restore the backup (keeping permissions and links).
(cd "$backup" && find . ! -name README.txt \( -type f -o -type l \) | sed 's|^\.||') |
while IFS= read -r path; do
    mkdir -p -- "$root$(dirname -- "$path")"
    cp -a -- "$backup$path" "$root$path.msipsu-restore"
    mv -f -- "$root$path.msipsu-restore" "$root$path"
done

if [ -n "$root" ]; then
    printf '%s\n' "Restored to $root (test mode)."
    exit 0
fi
ldconfig
command -v udevadm >/dev/null 2>&1 && udevadm control --reload-rules || true
systemctl daemon-reload
systemctl restart psud.service || {
    journalctl -u psud.service -n 20 --no-pager >&2 || true
    die 'psud did not start after the restore - see the journal above'
}
/usr/bin/psud --version 2>/dev/null || true
printf '%s\n' 'Previous installation restored; psud is running.'
