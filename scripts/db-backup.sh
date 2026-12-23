#!/bin/sh
# Consistent copy of the psud telemetry database, safe while the service runs (WAL).
#
#   sudo scripts/db-backup.sh [database] [target-directory]
#
# Default: /var/lib/psud/telemetry.db -> /var/backups/psud/
# Uses sqlite3 ".backup" (does not copy the file byte by byte) and then
# runs PRAGMA integrity_check on the copy. The source database is opened
# read-only and is not modified.
# Run it before installing any version that changes the database schema.

set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
. "$script_dir/_common.sh"

db=${1:-/var/lib/psud/telemetry.db}
dest_dir=${2:-/var/backups/psud}

command -v sqlite3 >/dev/null 2>&1 || msipsu_die "command sqlite3 not found (package sqlite)"
[ -f "$db" ] || msipsu_die "no such database: $db"

mkdir -p -- "$dest_dir"
dest="$dest_dir/telemetry-$(date +%Y%m%d-%H%M%S).db"
[ ! -e "$dest" ] || msipsu_die "target file already exists: $dest"

# Paths passed as .backup parameters are quoted by sqlite3.
sqlite3 -readonly "$db" ".backup '$dest'" ||
    msipsu_die "backup failed"

# The copy should be one standalone file: turn WAL off in the copy (not in the source).
sqlite3 "$dest" 'PRAGMA journal_mode=DELETE;' >/dev/null ||
    msipsu_die "cannot switch the copy to journal_mode=DELETE"

result=$(sqlite3 -readonly "$dest" 'PRAGMA integrity_check;')
if [ "$result" != ok ]; then
    msipsu_die "integrity_check of the copy: $result"
fi

rows=$(sqlite3 -readonly "$dest" 'SELECT COUNT(*) FROM telemetry;' 2>/dev/null || echo '?')
(cd "$dest_dir" && sha256sum -- "$(basename -- "$dest")" > "$(basename -- "$dest").sha256")
printf 'Database backup: %s\n' "$dest"
printf 'integrity_check: ok, telemetry rows: %s\n' "$rows"
