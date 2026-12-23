# `psud`, SQLite and energy

## Daemon loop

`psud` uses `timerfd`, `signalfd` and `epoll`, with no busy waiting. The default
period is 1000 ms (`sample_ms`, 100–60000). Samples go to a 4096-entry ring
buffer and are written every 60 s (`flush_seconds`, 30–3600) in one
`BEGIN IMMEDIATE` / `COMMIT` transaction.

Buffer protection:

- if `flush_seconds` is longer than half of the time needed to fill the buffer,
  it is shortened at start and logged (`…using N s instead`);
- at 75 % use the buffer is written early;
- an overwritten sample is counted in `ring_overwrites`.

Maintenance (aggregate backfill, optional retention, `incremental_vacuum`) runs
in the same thread between samples, at most 200 ms per loop iteration.

All options: [CONFIGURATION.md](CONFIGURATION.md) or `psud --help`.

## Tables

| Table | Content |
|---|---|
| `telemetry` | one row per sample: `timestamp_utc`, `total_power_w`, `efficiency_percent`, `temperature_c`, voltages and currents of three rails, `fan_rpm`, `quality` ([LIBPSU.md](LIBPSU.md)) |
| `energy_minute` | one row per UTC minute: Wh reported, Wh estimated from the grid, seconds of coverage, segment count |
| `energy_total` | one row (`singleton=1`): lifetime totals, updated in the same transaction |
| `agg_minute`, `agg_hour` | 60 s and 3600 s buckets with min/sum/max of each field ([DATA_MANAGEMENT.md](DATA_MANAGEMENT.md)) |
| `events` | events and anomalies ([EVENTS_AND_ANOMALIES.md](EVENTS_AND_ANOMALIES.md)) |
| `sessions` | measurement sessions ([SESSIONS.md](SESSIONS.md)) |
| `diagnostics` | stored `/api/v1/diagnostics` reports |
| `raw_frames` | captured USB frames, empty unless `capture_raw_frames` is set |
| `psud_meta` | key–value pairs, e.g. `data_source` = `hardware` or `simulated` |

The daemon refuses to mix simulated and hardware data in one database.

## Migrations

The schema version is in `PRAGMA user_version` (currently 5). Each step in
`src/db_migrate.c` only adds columns or tables, and missing steps run in one
transaction, so the database is either fully migrated or unchanged. Back up
first with `sudo sh scripts/db-backup.sh`.

| Schema | psud | Added |
|---|---|---|
| 0 → 1 | 1.3.0 | `telemetry.quality`, `psud_meta`, `raw_frames` |
| 1 → 2 | 1.4.0 | `diagnostics` |
| 2 → 3 | 1.5.0 | `agg_minute`, `agg_hour` |
| 3 → 4 | 1.7.0 | `events` |
| 4 → 5 | 1.8.0 | `sessions` |

## SQLite settings

```sql
PRAGMA journal_mode=WAL;
PRAGMA synchronous=NORMAL;
PRAGMA cache_size=-1024;
PRAGMA temp_store=MEMORY;
PRAGMA foreign_keys=ON;
```

New databases also get `auto_vacuum=INCREMENTAL`. A power failure can lose the
last batch that was still in RAM; the database itself stays consistent.

## Energy

For two consecutive samples `P0` and `P1`, `dt` seconds apart, the trapezoidal
rule is used:

```text
E[Wh] = (P0 + P1) / 2 * dt / 3600
```

Segments crossing a minute boundary are split and interpolated. Grid energy is
**estimated** from the efficiency reported by the PSU:

```text
P_input = total_power_w * 100 / efficiency_percent
```

and only when the efficiency at both ends of the segment is within `(0, 100]`.
A gap longer than three sampling periods (at least 5 s) is skipped, not counted
as zero. The `*_coverage_*` fields show how much of the time has real data; read
the kWh value together with them.

## Time zone

All timestamps are UTC. Day boundaries use the `timezone` key or, by default,
the system time zone; a day with a clock change has 23 or 25 hours.

## Size

One sample per second is about 86,400 rows or 9 MB per day, 3.4 GB per year.
Nothing is deleted by default. See [DATA_MANAGEMENT.md](DATA_MANAGEMENT.md) for
retention.

Copy a live database with `scripts/db-backup.sh` or sqlite3 `.backup`. Do not
`cp` the main file alone while WAL is active.

## Logging

Repeated hardware, database and overflow errors are limited to one journal entry
per 300 s; recovery is logged at once. Counters (`reads_ok`, `timeouts`,
`protocol_errors`, `naks`, …) are in `/api/v1/health` and `psuctl status`.
