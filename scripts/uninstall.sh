#!/bin/sh
# Uninstalls the MsiPsuSuite system components (every version from 1.0.0
# up to the current one).
#
#   sudo sh scripts/uninstall.sh [options]
#   sudo sh /usr/share/msipsusuite/uninstall.sh [options]   (copy installed since 1.9.0)
#
# By default it removes programs, the library, the unit, the udev rule and
# desktop files, but KEEPS data and configuration:
#   /var/lib/psud (telemetry database), the psud user, /etc/psud.conf,
#   /etc/psud.d/, backups in /var/backups/{psud,msipsusuite}.
# After a reinstallation everything continues with the same data.
#
# Options:
#   --dry-run            only show what would be removed
#   --purge-config       also remove /etc/psud.conf and /etc/psud.d/
#   --purge-data         also remove the DATABASE /var/lib/psud and the psud
#                        user - requires typing DELETE (or --yes-delete-data);
#                        makes a database backup first unless
#                        --no-final-backup
#   --yes-delete-data    confirms --purge-data without asking
#   --no-final-backup    no last database backup with --purge-data
#
# The Plasma widget, the msipsumonitor:// handler and autostart are user
# settings - scripts/uninstall-user-widget.sh removes them (without sudo).
#
# Test without a system (docs/TESTING.md): MSIPSU_TEST_ROOT=directory.

set -eu

root=${MSIPSU_TEST_ROOT:-}
dry_run=0
purge_config=0
purge_data=0
yes_data=0
final_backup=1

for argument in "$@"; do
    case $argument in
        --dry-run) dry_run=1 ;;
        --purge-config) purge_config=1 ;;
        --purge-data) purge_data=1 ;;
        --yes-delete-data) yes_data=1 ;;
        --no-final-backup) final_backup=0 ;;
        -h|--help) sed -n '2,31p' "$0"; exit 0 ;;
        *) printf 'Error: unknown option %s (--help)\n' "$argument" >&2; exit 64 ;;
    esac
done

die() { printf 'Error: %s\n' "$*" >&2; exit 1; }
have() { command -v "$1" >/dev/null 2>&1; }

if [ -z "$root" ] && [ "$dry_run" -eq 0 ] && [ "$(id -u)" -ne 0 ]; then
    die 'run with sudo (or with --dry-run to only see the list)'
fi
if [ "$yes_data" -eq 1 ] && [ "$purge_data" -eq 0 ]; then
    die '--yes-delete-data works only together with --purge-data'
fi
if [ -z "$root" ] && have pacman && pacman -Qqo /usr/bin/psud >/dev/null 2>&1; then
    package=$(pacman -Qqo /usr/bin/psud)
    die "MsiPsuSuite is installed as the package $package - remove it with: sudo pacman -R $package (data and configuration stay)"
fi

# Files of all versions (Makefile 1.0.0-1.9.0, cmake --install of the GUI,
# build-stage). Manual installations with PREFIX=/usr/local too.
files="
/usr/bin/psud
/usr/bin/psuctl
/usr/bin/msipsumonitor
/usr/lib/libpsu.so
/usr/lib/libpsu.so.1
/usr/include/psu.h
/usr/lib/systemd/system/psud.service
/usr/lib/udev/rules.d/99-msi-psu.rules
/usr/lib/sysusers.d/psud.conf
/usr/share/psud/rules.conf.example
/usr/share/psud/psud.conf.example
/usr/share/applications/io.github.pawel.msipsumonitor.desktop
/usr/share/msipsusuite/uninstall.sh
/usr/share/msipsusuite/VERSION
/usr/share/msipsusuite/installed-files.txt
/usr/local/bin/psud
/usr/local/bin/psuctl
/usr/local/bin/msipsumonitor
/usr/local/lib/libpsu.so
/usr/local/lib/libpsu.so.1
/usr/local/include/psu.h
/usr/local/share/applications/io.github.pawel.msipsumonitor.desktop
"
for size in 16 22 24 32 48 64 128 256 512; do
    files="$files
/usr/share/icons/hicolor/${size}x${size}/apps/io.github.pawel.msipsumonitor.png
/usr/local/share/icons/hicolor/${size}x${size}/apps/io.github.pawel.msipsumonitor.png"
done
for path in "$root"/usr/lib/libpsu.so.1.* "$root"/usr/local/lib/libpsu.so.1.*; do
    [ -e "$path" ] || [ -L "$path" ] || continue
    files="$files
${path#"$root"}"
done
# Files written by the 1.9.0+ installer (in case of future additions).
if [ -f "$root/usr/share/msipsusuite/installed-files.txt" ]; then
    files="$files
$(grep '^/' "$root/usr/share/msipsusuite/installed-files.txt" | grep -v '^/etc/' || true)"
fi

present=$(printf '%s\n' "$files" | sed '/^$/d' | LC_ALL=C sort -u |
    while IFS= read -r path; do
        if [ -e "$root$path" ] || [ -L "$root$path" ]; then
            printf '%s\n' "$path"
        fi
    done)

printf '%s\n' 'MsiPsuSuite - uninstall'
if [ -x "$root/usr/bin/psud" ]; then
    printf 'Installed: %s\n' "$("$root/usr/bin/psud" --version 2>/dev/null | head -n 1 || echo 'psud < 1.4.0')"
fi
printf '\nFiles to remove:\n'
if [ -n "$present" ]; then
    printf '%s\n' "$present" | sed 's/^/  /'
else
    printf '%s\n' '  (none - the components are not installed)'
fi
printf '\nKept:\n'
for path in /var/lib/psud /etc/psud.conf /etc/psud.d /var/backups/psud /var/backups/msipsusuite; do
    if [ -e "$root$path" ]; then
        case $path in
            /var/lib/psud) [ "$purge_data" -eq 1 ] && continue ;;
            /etc/psud.conf|/etc/psud.d) [ "$purge_config" -eq 1 ] && continue ;;
        esac
        printf '  %s\n' "$path"
    fi
done
[ "$purge_config" -eq 1 ] && printf '\nConfiguration to remove: /etc/psud.conf, /etc/psud.d/, /etc/psud.conf.backup.*\n'
if [ "$purge_data" -eq 1 ]; then
    printf '\nDATA TO REMOVE: /var/lib/psud (telemetry database'
    if [ -f "$root/var/lib/psud/telemetry.db" ]; then
        printf ', %s' "$(du -sh -- "$root/var/lib/psud" | cut -f1)"
    fi
    printf ') and the psud user\n'
fi

if [ "$dry_run" -eq 1 ]; then
    printf '\n%s\n' '--dry-run mode: nothing was removed.'
    exit 0
fi

if [ "$purge_data" -eq 1 ] && [ "$yes_data" -eq 0 ]; then
    if [ ! -t 0 ]; then
        die '--purge-data without a terminal requires --yes-delete-data'
    fi
    printf '\nThe telemetry database will be DELETED. Type DELETE to confirm: '
    read -r answer
    case $answer in
        DELETE) ;;
        *) die 'not confirmed - nothing was removed' ;;
    esac
fi

# 1. service
if [ -z "$root" ] && have systemctl; then
    systemctl disable --now psud.service 2>/dev/null || true
fi

# 2. last database backup before it is removed
if [ "$purge_data" -eq 1 ] && [ "$final_backup" -eq 1 ] &&
   [ -f "$root/var/lib/psud/telemetry.db" ]; then
    mkdir -p -- "$root/var/backups/psud"
    copy="$root/var/backups/psud/telemetry-before-uninstall-$(date +%Y%m%d-%H%M%S).db"
    # Consistent copy by sqlite3 (WAL); if that fails - a file copy
    # (the service is already stopped).
    if ! have sqlite3 ||
       ! sqlite3 -readonly "$root/var/lib/psud/telemetry.db" ".backup '$copy'" 2>/dev/null; then
        rm -f -- "$copy"
        cp -- "$root/var/lib/psud/telemetry.db" "$copy" ||
            die 'could not copy the database - the service is stopped but no files were removed'
        for suffix in -wal -shm; do
            [ -f "$root/var/lib/psud/telemetry.db$suffix" ] &&
                cp -- "$root/var/lib/psud/telemetry.db$suffix" "$copy$suffix"
        done
    fi
    printf 'Last database backup: %s\n' "${copy#"$root"}"
fi

# 3. files
if [ -n "$present" ]; then
    printf '%s\n' "$present" | while IFS= read -r path; do
        rm -f -- "$root$path"
    done
fi
for directory in /usr/share/psud /usr/share/msipsusuite; do
    rmdir -- "$root$directory" 2>/dev/null || true
done
if [ -e "$root/etc/systemd/system/psud.service" ] || [ -d "$root/etc/systemd/system/psud.service.d" ]; then
    printf '%s\n' 'Note: local unit changes were left in /etc/systemd/system/psud.service(.d) - remove them by hand if they are not needed.'
fi

# 4. configuration and data (only on request)
if [ "$purge_config" -eq 1 ]; then
    rm -f -- "$root/etc/psud.conf" "$root"/etc/psud.conf.backup.*
    rm -rf -- "$root/etc/psud.d"
fi
if [ "$purge_data" -eq 1 ]; then
    rm -rf -- "$root/var/lib/psud"
    if [ -z "$root" ]; then
        userdel psud 2>/dev/null || true
        groupdel psud 2>/dev/null || true
    fi
fi

# 5. refresh the system
if [ -z "$root" ]; then
    have systemctl && systemctl daemon-reload || true
    have systemctl && systemctl reset-failed psud.service 2>/dev/null || true
    have ldconfig && ldconfig || true
    have udevadm && udevadm control --reload-rules || true
    have update-desktop-database && update-desktop-database /usr/share/applications || true
    have gtk-update-icon-cache && gtk-update-icon-cache -f /usr/share/icons/hicolor >/dev/null 2>&1 || true
fi

printf '\n%s\n' 'System components removed.'
[ "$purge_data" -eq 0 ] && [ -d "$root/var/lib/psud" ] &&
    printf '%s\n' 'Data kept in /var/lib/psud - a new installation will keep using it.'
printf '%s\n' 'Widget, handler msipsumonitor:// and autostart (per user): sh scripts/uninstall-user-widget.sh (without sudo).'
