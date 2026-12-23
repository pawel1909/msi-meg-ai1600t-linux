#!/bin/sh
# Installs or upgrades the MsiPsuSuite system components
# (libpsu, psud, psuctl, systemd unit, udev rule, MsiPsuMonitor).
#
#   ./scripts/build-all.sh                          (without sudo, first)
#   sudo ./scripts/install-system-components.sh [options]
#
# Options:
#   --db-backup    consistent database backup before installing (scripts/db-backup.sh)
#   --no-restart   do not restart psud (you will do it yourself)
#
# What it does:
#   1. checks the files in build-stage/ and the current installation (versions);
#   2. backs up everything that will change: /var/backups/msipsusuite/<time>/
#      (configuration, unit, udev rule, previous programs and library);
#   3. /etc/psud.conf: an existing file is kept; the time zone from an old
#      unit (Environment=TZ=...) is moved to the timezone key;
#      the NEW psud checks the result (--check-config) BEFORE anything changes;
#   4. copies the files, refreshes systemd/udev/linker/desktop, restarts psud
#      and checks that the service works.
# The database in /var/lib/psud is not touched. Rollback: docs/INSTALLATION_ARCH.md.
#
# Test without a system (tests only, docs/TESTING.md): MSIPSU_TEST_ROOT=directory
# replaces / with that directory and skips the root check.

set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
project_dir=$(CDPATH= cd -- "$script_dir/.." && pwd)
stage="$project_dir/build-stage"
root=${MSIPSU_TEST_ROOT:-}
db_backup=0
restart=1

for argument in "$@"; do
    case $argument in
        --db-backup) db_backup=1 ;;
        --no-restart) restart=0 ;;
        -h|--help) sed -n '2,25p' "$0"; exit 0 ;;
        *) printf 'Error: unknown option %s (--help)\n' "$argument" >&2; exit 64 ;;
    esac
done

die() { printf 'Error: %s\n' "$*" >&2; exit 1; }
step() { printf '\n[%s] %s\n' "$1" "$2"; }
have() { command -v "$1" >/dev/null 2>&1; }

if [ -z "$root" ] && [ "$(id -u)" -ne 0 ]; then
    die 'run with sudo: sudo ./scripts/install-system-components.sh'
fi
if [ ! -x "$stage/usr/bin/psud" ] || [ ! -x "$stage/usr/bin/msipsumonitor" ]; then
    die 'build-stage/ is missing. Run ./scripts/build-all.sh first (without sudo).'
fi
if [ -n "$root" ]; then
    mkdir -p -- "$root"
fi

# ---------------------------------------------------------------- 1. versions
step 1/7 'Checking the files and the current installation'
new_version=$(LD_LIBRARY_PATH="$stage/usr/lib" "$stage/usr/bin/psud" --version) ||
    die "the new psud does not start ($stage/usr/bin/psud); build again"
printf 'New version:      %s\n' "$new_version"
old_version=''
if [ -x "$root/usr/bin/psud" ]; then
    old_version=$("$root/usr/bin/psud" --version 2>/dev/null | head -n 1) || old_version=''
    # psud < 1.4.0 does not know --version (prints help and fails).
    [ -n "$old_version" ] || old_version='psud < 1.4.0 (probably 1.2.0)'
    printf 'Installed:        %s\n' "$old_version"
else
    printf '%s\n' 'Installed:        none (new installation)'
fi
if have pacman && [ -z "$root" ] && pacman -Qqo /usr/bin/psud >/dev/null 2>&1; then
    die "/usr/bin/psud belongs to the package $(pacman -Qqo /usr/bin/psud). Upgrade with the package (packaging/arch) or first run: sudo pacman -R $(pacman -Qqo /usr/bin/psud)"
fi
if [ -e "$root/etc/systemd/system/psud.service" ]; then
    printf '%s\n' 'NOTE: /etc/systemd/system/psud.service overrides the installed unit.' \
        '      The new settings (Type=notify, watchdog, --config) will not work' \
        '      until you remove it (a backup is made below).'
fi

# ------------------------------------------------------------------ 2. backup
step 2/7 'Backing up the files that will change'
stamp=$(date +%Y%m%d-%H%M%S)
backup_dir="$root/var/backups/msipsusuite/$stamp"
mkdir -p -- "$backup_dir"
chmod 700 -- "$root/var/backups/msipsusuite" "$backup_dir"
backup_file()
{
    # $1 = system path (without $root)
    if [ -e "$root$1" ] || [ -L "$root$1" ]; then
        mkdir -p -- "$backup_dir$(dirname -- "$1")"
        cp -a -- "$root$1" "$backup_dir$1"
    fi
}
(cd "$stage" && find . \( -type f -o -type l \) ! -name .stage-info | sed 's|^\.||') |
while IFS= read -r path; do
    backup_file "$path"
done
for path in /etc/psud.conf /etc/psud.d /etc/systemd/system/psud.service \
            /etc/systemd/system/psud.service.d /etc/udev/rules.d/99-msi-psu.rules; do
    backup_file "$path"
done
for path in "$root"/usr/lib/libpsu.so.1.*; do
    [ -e "$path" ] && backup_file "${path#"$root"}"
done
{
    printf 'Backup before the MsiPsuSuite installation: %s\n' "$(date '+%Y-%m-%d %H:%M:%S')"
    printf 'Old:  %s\n' "${old_version:-none}"
    printf 'New:  %s\n' "$new_version"
    printf 'Restore: docs/INSTALLATION_ARCH.md, section "Rolling back an upgrade".\n'
} > "$backup_dir/README.txt"
printf 'Backup: %s\n' "${backup_dir#"$root"}"

if [ "$db_backup" -eq 1 ]; then
    if [ -f "$root/var/lib/psud/telemetry.db" ] && [ -z "$root" ]; then
        sh "$script_dir/db-backup.sh"
    else
        printf '%s\n' 'Database backup skipped (no /var/lib/psud/telemetry.db).'
    fi
fi

# --------------------------------------------------------- 3. configuration
step 3/7 'Configuration /etc/psud.conf'
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
if [ -f "$root/etc/psud.conf" ]; then
    cp -- "$root/etc/psud.conf" "$work/psud.conf"
    config_state='kept'
else
    cp -- "$stage/etc/psud.conf" "$work/psud.conf"
    config_state='new (all keys commented out = default values)'
fi
# Time zone: up to 1.8.0 the unit set Environment=TZ=Europe/Warsaw. The new
# unit does not, so - to keep the day boundaries in place - the value
# goes to the timezone key (a drop-in takes precedence over the unit).
legacy_tz=''
for unit in "$root"/etc/systemd/system/psud.service.d/*.conf \
            "$root/etc/systemd/system/psud.service" \
            "$root/usr/lib/systemd/system/psud.service"; do
    [ -f "$unit" ] || continue
    value=$(sed -n 's/^[[:space:]]*Environment=["]\{0,1\}TZ=\([A-Za-z0-9_+\/-]*\)["]\{0,1\}[[:space:]]*$/\1/p' "$unit" | tail -n 1)
    if [ -n "$value" ]; then
        legacy_tz=$value
        break
    fi
done
if grep -Eq '^[[:space:]]*timezone[[:space:]]*=' "$work/psud.conf"; then
    printf '%s\n' 'Time zone: the timezone key is already in the file - no change.'
elif [ -n "$legacy_tz" ]; then
    {
        printf '\n# Added by the MsiPsuSuite installer (%s): time zone from the old\n' "$stamp"
        printf '# psud.service unit (Environment=TZ=%s), so that day boundaries do not move.\n' "$legacy_tz"
        printf '# Delete this line to use the system time zone (timedatectl).\n'
        printf 'timezone = %s\n' "$legacy_tz"
    } >> "$work/psud.conf"
    config_state="$config_state; added timezone = $legacy_tz (from the old unit)"
else
    printf '%s\n' 'Time zone: system (/etc/localtime).'
fi
printf 'File: %s\n' "$config_state"
printf '%s\n' 'Check with the new psud (--check-config):'
if ! TZDIR="${TZDIR:-$root/usr/share/zoneinfo}" LD_LIBRARY_PATH="$stage/usr/lib" \
        "$stage/usr/bin/psud" --config "$work/psud.conf" --check-config > "$work/check.txt" 2>&1; then
    sed 's/^/    /' "$work/check.txt" >&2
    die 'the new psud rejects /etc/psud.conf - fix the file (docs/CONFIGURATION.md) and run again. Nothing was changed.'
fi
grep -E '^(WARNING|NOTE|Result)' "$work/check.txt" | sed 's/^/    /' || true

# ------------------------------------------------------------- 4. files
step 4/7 'Copying files'
(cd "$stage" && find . -type d | sed 's|^\.||') | while IFS= read -r directory; do
    [ -n "$directory" ] && mkdir -p -- "$root$directory"
    :
done
(cd "$stage" && find . \( -type f -o -type l \) ! -name .stage-info | sed 's|^\.||' | LC_ALL=C sort) > "$work/files"
while IFS= read -r path; do
    case $path in
        /etc/psud.conf) continue ;;   # handled in step 3
    esac
    if [ -L "$stage$path" ]; then
        ln -sfn -- "$(readlink -- "$stage$path")" "$root$path"
    else
        mode=$(stat -c %a -- "$stage$path")
        # Temporary file + mv: a running program is not overwritten in place.
        install -m "$mode" -- "$stage$path" "$root$path.msipsu-new"
        [ -z "$root" ] && chown root:root -- "$root$path.msipsu-new"
        mv -f -- "$root$path.msipsu-new" "$root$path"
    fi
done < "$work/files"
# Previous library versions (they are in the backup from step 2) - only the new one stays.
for path in "$root"/usr/lib/libpsu.so.1.*; do
    [ -e "$path" ] || continue
    [ -e "$stage/usr/lib/$(basename -- "$path")" ] || rm -f -- "$path"
done
install -m 644 -- "$work/psud.conf" "$root/etc/psud.conf.msipsu-new"
[ -z "$root" ] && chown root:root -- "$root/etc/psud.conf.msipsu-new"
mv -f -- "$root/etc/psud.conf.msipsu-new" "$root/etc/psud.conf"
printf 'Installed %s files (list: /usr/share/msipsusuite/installed-files.txt).\n' \
    "$(wc -l < "$work/files" | tr -d ' ')"
install -m 644 -- "$work/files" "$root/usr/share/msipsusuite/installed-files.txt"
# The event rules file is created only when it does not exist yet.
if [ ! -e "$root/etc/psud.d/rules.conf" ]; then
    install -Dm644 -- "$root/usr/share/psud/rules.conf.example" "$root/etc/psud.d/rules.conf"
    printf '%s\n' 'Created /etc/psud.d/rules.conf (default rules).'
else
    printf '%s\n' 'Kept the existing /etc/psud.d/rules.conf.'
fi

if [ -n "$root" ]; then
    printf '\n%s\n' "Test mode (MSIPSU_TEST_ROOT=$root): systemd, udev and the restart were skipped."
    exit 0
fi

# ---------------------------------------------------- 5. system integration
step 5/7 'psud user, linker, USB rules, desktop'
systemd-sysusers
ldconfig
if have udevadm; then
    udevadm control --reload-rules || true
    udevadm trigger --subsystem-match=usb \
        --attr-match=idVendor=0db0 --attr-match=idProduct=c9eb || true
fi
if have update-desktop-database; then
    update-desktop-database /usr/share/applications || true
fi
if have gtk-update-icon-cache; then
    gtk-update-icon-cache -f /usr/share/icons/hicolor >/dev/null 2>&1 || true
fi

# ------------------------------------------------------------- 6. service
step 6/7 'psud service'
systemctl daemon-reload
if have systemd-analyze; then
    systemd-analyze verify /usr/lib/systemd/system/psud.service 2>&1 | sed 's/^/    /' || true
fi
systemctl enable psud.service
if [ "$restart" -eq 0 ]; then
    printf '%s\n' 'Restart skipped (--no-restart). Run: sudo systemctl restart psud'
    exit 0
fi
# Type=notify: restart returns only after READY=1 (or after a start error).
if ! systemctl restart psud.service; then
    printf '%s\n' 'ERROR: psud did not start. Last journal entries:' >&2
    journalctl -u psud.service -n 20 --no-pager >&2 || true
    printf 'Rollback: sudo sh %s/scripts/restore-installation.sh %s\n' \
        "$project_dir" "$backup_dir" >&2
    exit 1
fi

# --------------------------------------------------------- 7. check
step 7/7 'Check'
ok=0
for _ in 1 2 3 4 5 6 7 8 9 10; do
    # psuctl version: 0 = the API answers (the PSU state does not matter here).
    if /usr/bin/psuctl version >/dev/null 2>&1; then
        ok=1
        break
    fi
    sleep 1
done
systemctl --no-pager --lines=0 status psud.service | sed -n '1,6p' || true
if [ "$ok" -eq 1 ]; then
    /usr/bin/psuctl version || true
    /usr/bin/psuctl status 2>/dev/null | head -n 3 || true
    printf '\n%s\n' 'System components installed and psud is running.'
else
    printf '\n%s\n' 'NOTE: psud is running but the API does not answer yet; check: psuctl diagnose' >&2
fi
printf '%s\n' 'Next (without sudo): ./scripts/install-user-widget.sh, then ./scripts/verify-installation.sh'
