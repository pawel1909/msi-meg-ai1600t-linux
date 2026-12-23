# History and data management

## Aggregates

`agg_minute` (60 s) and `agg_hour` (3600 s) store `_min`, `_sum` and `_max` of
the 10 telemetry fields plus `sample_count`, `flagged_count` (hard quality flag)
and `warning_count`.

- Average = `_sum / (sample_count - flagged_count)`; flagged samples do not enter
  min/avg/max.
- They are updated in the same transaction as the samples, inside a `SAVEPOINT`:
  an aggregation error never blocks storing samples.
- Data recorded before aggregates existed is processed in the background in
  portions of 10,000 rows (`psuctl storage` shows the progress). A year of 1 Hz
  data takes about 10 minutes of idle time.
- Buckets are aligned to UTC.

`GET /api/v1/telemetry/aggregate` returns at most 2000 points and picks the
resolution itself. Measured on a synthetic one-year database (31.5 M rows,
3.4 GB): 24 h in 12 ms, 30 days in 84 ms, a year in 40 ms.

## Export

```bash
psuctl export --from 2026-12-01 --to 2026-12-13 --output december.csv
psuctl export --resolution 1h --fields total_power_w,temperature_c \
    --format json --from 2026-01-01 --to 2026-12-31 --output year.json
```

The response is streamed, so exporting a year does not use daemon memory.

```text
raw:   timestamp_utc,time_local,total_power_w,…,fan_rpm,quality
1m/1h: bucket_start_utc,time_local,bucket_seconds,sample_count,flagged_count,
       warning_count,total_power_w_min,total_power_w_avg,total_power_w_max,…
```

## Database state

```bash
psuctl storage          # file size, WAL, rows, oldest/newest entry
psuctl storage --json   # raw /api/v1/storage response
```

The `telemetry` row count is estimated from the `id` range (marked `~`), because
`COUNT(*)` on tens of millions of rows takes seconds.

## Retention (off by default)

**Without these keys nothing is ever deleted.**

| Key in `/etc/psud.conf` | Default | Deletes |
|---|---:|---|
| `retention_raw_days` | 0 (off) | `telemetry` older than N days, only rows already aggregated |
| `retention_minute_days` | 0 | `agg_minute` |
| `retention_hour_days` | 0 | `agg_hour` |
| `retention_debug_days` | 0 | `diagnostics` and `raw_frames` |

`energy_minute`, `energy_total`, `events` and `sessions` are never deleted. A
reasonable starting point is 30 days of raw samples, 2 years of minute
aggregates and unlimited hour aggregates.

1. Back up: `sudo sh scripts/db-backup.sh`.
2. Preview, which deletes nothing:
   `psuctl retention preview --raw-days 30 --minute-days 730`.
3. Add the keys, run `psud --config /etc/psud.conf --check-config`, then
   `sudo systemctl restart psud`.

The first pass runs after the backfill, the next ones every hour.

### File size (VACUUM)

Deleted rows free pages inside the file. New databases return them to the system
(`incremental_vacuum`); databases created before psud 1.5.0 stop growing but do
not shrink. To shrink one, once, with free space equal to its size:

```bash
sudo systemctl stop psud
sudo sh scripts/db-backup.sh
sudo -u psud sqlite3 /var/lib/psud/telemetry.db \
  'PRAGMA auto_vacuum=INCREMENTAL; VACUUM;'
sudo systemctl start psud
```

## Backup and restore

```bash
sudo sh scripts/db-backup.sh                 # to /var/backups/psud/
```

It uses sqlite3 `.backup` (safe while the service runs), checks integrity and
writes a SHA-256 file. To restore:

```bash
sudo systemctl stop psud
sudo mv /var/lib/psud/telemetry.db /var/lib/psud/telemetry.db.old
sudo rm -f /var/lib/psud/telemetry.db-wal /var/lib/psud/telemetry.db-shm
sudo install -o psud -g psud -m 640 \
  /var/backups/psud/telemetry-YYYYMMDD-HHMMSS.db /var/lib/psud/telemetry.db
sudo systemctl start psud
```
