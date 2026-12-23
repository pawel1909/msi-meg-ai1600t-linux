#!/bin/sh
# install -> upgrade -> rollback -> uninstall cycle of the MsiPsuSuite
# scripts in a temporary directory instead of / (MSIPSU_TEST_ROOT).
#
#   sh scripts/tests/test-install-cycle.sh [BUILD_DIR_psud]
#
# No sudo, no systemd and no changes to the system: in test mode the scripts
# skip systemctl/udev/ldconfig. Checks files, backups, the time zone
# migration and that data is preserved. The full cycle with real systemd
# (Arch): docs/TESTING.md.

set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
project=$(CDPATH= cd -- "$here/../.." && pwd)
build=${1:-$project/libpsu-psud/build}
# A relative path would refer to libpsu-psud (make -C) - turn it into an
# absolute one relative to the current directory.
case $build in /*) ;; *) build=$(pwd)/$build ;; esac
[ -x "$build/psud" ] || { echo "Error: no $build/psud (run make first)" >&2; exit 1; }

tmp=$(mktemp -d "${TMPDIR:-/tmp}/msipsu-install-test.XXXXXX")
chmod 755 "$tmp"   # step 8 may run as nobody
[ "${MSIPSU_KEEP_TEST:-0}" = 1 ] || trap 'rm -rf -- "$tmp"' EXIT
failures=0
pass() { printf '[PASS] %s\n' "$1"; }
fail() { printf '[FAIL] %s\n' "$1"; failures=$((failures + 1)); }
check() { if eval "$2"; then pass "$1"; else fail "$1"; fi; }

# --- a copy of the project with build-stage made of the current psud build --
copy="$tmp/project"
mkdir -p "$copy"
cp -a "$project/scripts" "$project/VERSION" "$copy/"
stage="$copy/build-stage"
make -s -C "$project/libpsu-psud" install DESTDIR="$stage" PREFIX=/usr SYSCONFDIR=/etc \
    BUILD_DIR="$build" >/dev/null
# GUI stand-in (building MsiPsuMonitor is not needed here).
install -Dm755 /dev/null "$stage/usr/bin/msipsumonitor"
printf '#!/bin/sh\necho "msipsumonitor 2.2.0-test"\n' > "$stage/usr/bin/msipsumonitor"
install -Dm644 "$project/msipsumonitor/packaging/io.github.pawel.msipsumonitor.desktop" \
    "$stage/usr/share/applications/io.github.pawel.msipsumonitor.desktop"
install -Dm755 "$project/scripts/uninstall.sh" "$stage/usr/share/msipsusuite/uninstall.sh"
install -Dm644 "$project/VERSION" "$stage/usr/share/msipsusuite/VERSION"

# --- the "old" 1.0.0 installation (psud 1.2.0): unit with TZ, PSUD_OPTIONS ---
root="$tmp/root"
mkdir -p "$root/usr/bin" "$root/usr/lib/systemd/system" "$root/etc" "$root/var/lib/psud" \
    "$root/usr/share/zoneinfo/Europe" "$root/usr/local/bin"
printf '#!/bin/sh\necho "Usage: psud [options]" >&2\nexit 1\n' > "$root/usr/bin/psud"
chmod 755 "$root/usr/bin/psud"
printf 'old-lib\n' > "$root/usr/lib/libpsu.so.1.2.0"
ln -s libpsu.so.1.2.0 "$root/usr/lib/libpsu.so.1"
cat > "$root/usr/lib/systemd/system/psud.service" <<'EOF'
[Service]
Type=simple
EnvironmentFile=-/etc/psud.conf
Environment=TZ=Europe/Warsaw
ExecStart=/usr/bin/psud $PSUD_OPTIONS
EOF
printf 'PSUD_OPTIONS="--database /var/lib/psud/telemetry.db --sample-ms 1000 --flush-seconds 60 --listen 127.0.0.1 --port 9187"\n' \
    > "$root/etc/psud.conf"
printf 'USER-DATA\n' > "$root/var/lib/psud/telemetry.db"
cp /usr/share/zoneinfo/Europe/Warsaw "$root/usr/share/zoneinfo/Europe/Warsaw" 2>/dev/null ||
    printf 'TZif' > "$root/usr/share/zoneinfo/Europe/Warsaw"
old_conf_sum=$(sha256sum < "$root/etc/psud.conf")

export MSIPSU_TEST_ROOT="$root"

# --- 1. upgrade 1.0.0 -> new ---------------------------------------------------
if sh "$copy/scripts/install-system-components.sh" > "$tmp/install1.log" 2>&1; then
    pass 'install over 1.0.0: exit 0'
else
    fail 'install over 1.0.0: exit 0'; sed 's/^/    /' "$tmp/install1.log"
fi
check 'old version recognised' "grep -q 'psud < 1.4.0' '$tmp/install1.log'"
check 'new psud installed' "LD_LIBRARY_PATH='$root/usr/lib' '$root/usr/bin/psud' --version 2>/dev/null | grep -q '^psud 1\\.9\\.'"
check 'new unit' "grep -q '^Type=notify' '$root/usr/lib/systemd/system/psud.service'"
check 'PSUD_OPTIONS zachowane' "grep -q '^PSUD_OPTIONS=.*--port 9187' '$root/etc/psud.conf'"
check 'time zone moved from the old unit' "grep -q '^timezone = Europe/Warsaw$' '$root/etc/psud.conf'"
check 'data untouched' "grep -q USER-DATA '$root/var/lib/psud/telemetry.db'"
check 'rules.conf utworzony' "test -f '$root/etc/psud.d/rules.conf'"
check 'old libpsu removed, new one present' "test ! -e '$root/usr/lib/libpsu.so.1.2.0' && test -L '$root/usr/lib/libpsu.so.1'"
backup=$(ls -d "$root"/var/backups/msipsusuite/* | head -n 1)
check 'backup: configuration, unit, old psud and libpsu' \
    "test -f '$backup/etc/psud.conf' && test -f '$backup/usr/lib/systemd/system/psud.service' && test -f '$backup/usr/bin/psud' && test -f '$backup/usr/lib/libpsu.so.1.2.0'"
check 'configuration backup = original' "[ \"\$(sha256sum < '$backup/etc/psud.conf')\" = '$old_conf_sum' ]"
check 'list of installed files' "grep -qx /usr/bin/psuctl '$root/usr/share/msipsusuite/installed-files.txt'"
check 'konfiguracja przechodzi --check-config' \
    "TZDIR='$root/usr/share/zoneinfo' '$build/psud' --config '$root/etc/psud.conf' --check-config >/dev/null"

# --- 2. repeated installation (same version) - idempotent ----------------------
sleep 1   # a different backup directory name (seconds)
sh "$copy/scripts/install-system-components.sh" > "$tmp/install2.log" 2>&1 ||
    fail 'ponowna instalacja: kod 0'
check 'timezone added only once' "[ \"\$(grep -c '^timezone' '$root/etc/psud.conf')\" = 1 ]"
check 'dwie kopie' "[ \"\$(ls '$root/var/backups/msipsusuite' | wc -l)\" = 2 ]"

# --- 3. bad configuration: the installer stops and changes nothing -------------
printf 'sampel_ms = 5\n' >> "$root/etc/psud.conf"
sum_before=$(sha256sum < "$root/etc/psud.conf")
unit_before=$(sha256sum < "$root/usr/lib/systemd/system/psud.service")
if sh "$copy/scripts/install-system-components.sh" > "$tmp/install3.log" 2>&1; then
    fail 'bad configuration: the installer stops'
else
    pass 'bad configuration: the installer stops'
fi
check 'komunikat z numerem linii' "grep -q \"unknown key 'sampel_ms'\" '$tmp/install3.log'"
check 'configuration and unit unchanged' \
    "[ \"\$(sha256sum < '$root/etc/psud.conf')\" = \"$sum_before\" ] && [ \"\$(sha256sum < '$root/usr/lib/systemd/system/psud.service')\" = \"$unit_before\" ]"
sed -i '/^sampel_ms/d' "$root/etc/psud.conf"

# --- 4. rollback to 1.0.0 from the first backup --------------------------------
sh "$copy/scripts/restore-installation.sh" "$backup" > "$tmp/restore.log" 2>&1 ||
    fail 'rollback: exit 0'
check 'rollback: old unit' "grep -q '^Type=simple' '$root/usr/lib/systemd/system/psud.service'"
check 'rollback: old psud and libpsu' "grep -q 'Usage' '$root/usr/bin/psud' && test -f '$root/usr/lib/libpsu.so.1.2.0'"
check 'rollback: configuration as before' "[ \"\$(sha256sum < '$root/etc/psud.conf')\" = '$old_conf_sum' ]"
check 'rollback: files of the new version removed' "test ! -e '$root/usr/bin/psuctl' && test ! -e '$root/usr/lib/libpsu.so.1.9.0'"
check 'rollback: data untouched' "grep -q USER-DATA '$root/var/lib/psud/telemetry.db'"

# --- 5. reinstall and uninstall without removing data --------------------------
sh "$copy/scripts/install-system-components.sh" > "$tmp/install4.log" 2>&1 ||
    fail 'install after rollback: exit 0'
sh "$root/usr/share/msipsusuite/uninstall.sh" --dry-run > "$tmp/dry.log" 2>&1 ||
    fail 'uninstall --dry-run: kod 0'
check 'dry-run removes nothing' "test -x '$root/usr/bin/psud'"
check 'dry-run shows the list' "grep -q '/usr/bin/psuctl' '$tmp/dry.log'"
printf 'x\n' > "$root/usr/local/bin/psud"   # an old manual installation in /usr/local
sh "$root/usr/share/msipsusuite/uninstall.sh" > "$tmp/uninstall.log" 2>&1 ||
    fail 'uninstall: kod 0'
remaining=$(cd "$root" && find usr -type f -o -type l | grep -v '^usr/share/zoneinfo' || true)
check 'uninstall: all program files removed' "[ -z \"$remaining\" ]"
[ -z "$remaining" ] || printf '    left over: %s\n' $remaining
check 'uninstall: data and configuration stay' \
    "grep -q USER-DATA '$root/var/lib/psud/telemetry.db' && test -f '$root/etc/psud.conf' && test -f '$root/etc/psud.d/rules.conf'"

# --- 6. purge: refused without confirmation, with it a backup + removal --------
if sh "$copy/scripts/uninstall.sh" --purge-data < /dev/null > "$tmp/purge1.log" 2>&1; then
    fail 'purge without confirmation: refused'
else
    pass 'purge without confirmation: refused'
fi
check 'purge without confirmation: data stays' "test -f '$root/var/lib/psud/telemetry.db'"
sh "$copy/scripts/uninstall.sh" --purge-data --purge-config --yes-delete-data \
    > "$tmp/purge2.log" 2>&1 || fail 'purge: kod 0'
check 'purge: last database backup' "ls '$root'/var/backups/psud/telemetry-before-uninstall-*.db >/dev/null 2>&1"
check 'purge: data and configuration removed' "test ! -e '$root/var/lib/psud' && test ! -e '$root/etc/psud.conf' && test ! -e '$root/etc/psud.d'"

# --- 7. fresh installation (no old configuration and unit) ---------------------
sh "$copy/scripts/install-system-components.sh" > "$tmp/install5.log" 2>&1 ||
    fail 'fresh installation: exit 0'
check 'fresh: new configuration file, system time zone' \
    "grep -q 'key = value' '$root/etc/psud.conf' && ! grep -q '^timezone' '$root/etc/psud.conf'"

# --- 8. user script (widget, handler, autostart) -------------------------------
home="$tmp/home"
mkdir -p "$home/.config/autostart" "$home/.local/share/plasma/plasmoids/io.github.pawel.msipsumonitor.power"
printf '[Default Applications]\nx-scheme-handler/msipsumonitor=io.github.pawel.msipsumonitor.desktop\ntext/html=firefox.desktop\n' \
    > "$home/.config/mimeapps.list"
printf '[Desktop Entry]\n' > "$home/.config/autostart/io.github.pawel.msipsumonitor.desktop"
mkdir -p "$home/.config/msipsumonitor"
if [ "$(id -u)" -eq 0 ]; then
    runner='env'
    # the script refuses to run as root - test as nobody when available
    if command -v setpriv >/dev/null 2>&1; then
        chown -R nobody "$home" 2>/dev/null || true
        runner='setpriv --reuid=nobody --regid=nogroup --clear-groups env'
    fi
else
    runner='env'
fi
if $runner HOME="$home" XDG_CONFIG_HOME= XDG_DATA_HOME= PATH=/usr/bin:/bin \
        sh "$copy/scripts/uninstall-user-widget.sh" > "$tmp/user.log" 2>&1; then
    check 'user: widget, autostart and handler removed' \
        "test ! -e '$home/.local/share/plasma/plasmoids/io.github.pawel.msipsumonitor.power' && test ! -e '$home/.config/autostart/io.github.pawel.msipsumonitor.desktop' && ! grep -q msipsumonitor '$home/.config/mimeapps.list'"
    check 'user: other associations and GUI settings stay' \
        "grep -q 'text/html=firefox.desktop' '$home/.config/mimeapps.list' && test -d '$home/.config/msipsumonitor'"
else
    fail 'user: script exit 0'; sed 's/^/    /' "$tmp/user.log"
fi

if [ "$failures" -eq 0 ]; then
    echo 'test-install-cycle: OK'
    exit 0
fi
echo "test-install-cycle: FAIL ($failures)" >&2
exit 1
