# Local HTTP API

- Base address: `http://127.0.0.1:9187`, path version `/api/v1`, UTF-8 JSON.
- Method `GET`. The only writes are `POST /api/v1/sessions/start` and `/stop`
  ([SESSIONS.md](SESSIONS.md)).
- Responses carry `Cache-Control: no-store` and `Connection: close`.
- No authentication, TLS, CORS or WebSocket. Keep it on `127.0.0.1`.
- The `Host` header must name this computer, otherwise `403`.
- `GET /api/v1/version` returns `api.revision`, from which a client can tell which
  endpoints exist. New fields are only appended; existing ones do not change.

| Revision | psud | Added |
|---:|---|---|
| 1 | 1.2.0 | `telemetry/latest`, `telemetry/history`, `energy/*` |
| 2 | 1.3.0 | `quality`, `source`, `debug/raw-frames` |
| 3 | 1.4.0 | `health`, `version`, `diagnostics`, `age_seconds` |
| 4 | 1.5.0 | `telemetry/aggregate`, `export`, `storage` |
| 5 | 1.6.0 | `analytics/*` |
| 6 | 1.7.0 | `events*` |
| 7 | 1.8.0 | `sessions*` |

## Telemetry

### `GET /api/v1/telemetry/latest`

The latest sample from RAM.

```json
{
  "connected": true,
  "telemetry": {
    "timestamp_utc": 1788463200,
    "total_power_w": 150.0,
    "efficiency_percent": 90.75,
    "temperature_c": 29.0,
    "rails": {
      "12v": {"voltage_v": 12.08, "current_a": 9.25},
      "5v": {"voltage_v": 4.89, "current_a": 6.75},
      "3v3": {"voltage_v": 3.34, "current_a": 2.12}
    },
    "fan_rpm": 388.0,
    "quality": 0
  },
  "source": "hardware",
  "age_seconds": 0
}
```

- No sample yet or PSU disconnected: `connected` is `false` and `telemetry` may
  be `null`.
- `quality`: bit mask, 0 = good ([LIBPSU.md](LIBPSU.md)). Treat a sample as bad
  when `quality & 11` is non-zero.
- `source`: `hardware` or `simulated`.
- `age_seconds`: age by the daemon's clock, or `null`.
- NaN and infinity are sent as `null`.

### `GET /api/v1/telemetry/history`

Stored samples. Parameters: `from` (0), `to` (max), `limit` (300, 1–10000). The
newest `limit` rows of the range are returned in ascending order, with flat
names:

```json
{"telemetry": [{"timestamp_utc": 1788463200, "total_power_w": 150.0,
  "efficiency_percent": 90.75, "temperature_c": 29.0,
  "voltage_12v": 12.08, "current_12v": 9.25, "voltage_5v": 4.89,
  "current_5v": 6.75, "voltage_3v3": 3.34, "current_3v3": 2.12,
  "fan_rpm": 388.0, "quality": 0}]}
```

History lags by up to `flush_seconds`. Use `latest` for "now" and merge by
`timestamp_utc`.

### `GET /api/v1/telemetry/aggregate`

| Parameter | Default | Meaning |
|---|---|---|
| `from`, `to` | last 24 h | UTC seconds |
| `resolution` | `auto` | `auto`, `raw` (≤ 7 days), `1m` (≤ 400 days), `1h` |
| `fields` | all 10 | comma-separated |
| `max_points` | 2000 | 1–2000 |

```json
{"from":1797100000,"to":1797186400,"resolution":"1m","bucket_seconds":60,
 "aggregates_complete":true,"fields":["total_power_w","fan_rpm"],
 "values":["min","avg","max"],
 "points":[{"t":1797100020,"samples":60,"flagged":0,"warnings":0,
            "total_power_w":[112.3,326.8,548.2],"fan_rpm":[0,1105.2,1498]}],
 "count":1}
```

Each value is `[min, avg, max]` or `null`. `aggregates_complete: false` means old
data is still being processed.

### `GET /api/v1/export`

Streamed (`Transfer-Encoding: chunked`) CSV or JSON. Parameters: `format`
(`csv`), `from`, `to` (last 24 h), `resolution` (`raw`, `1m`, `1h`), `fields`.
Column layout: [DATA_MANAGEMENT.md](DATA_MANAGEMENT.md).

## Energy

- `GET /api/v1/energy/today` – from local midnight until now.
- `GET /api/v1/energy/history?days=7` – 1–366 days, oldest first, including days
  without data.
- `GET /api/v1/energy/total` – lifetime counter, constant cost.

```json
{
  "timezone": "Europe/Warsaw",
  "energy": {
    "date_local": "2026-09-03",
    "day_start_utc": 1788386400,
    "day_end_utc": 1788472800,
    "valid": true,
    "complete": false,
    "reported_energy_kwh": 1.234,
    "estimated_input_energy_kwh": 1.381,
    "reported_coverage_seconds": 36000,
    "input_coverage_seconds": 35980,
    "expected_seconds": 36020,
    "reported_coverage_percent": 99.94,
    "input_coverage_percent": 99.89,
    "segment_count": 35999,
    "last_sample_utc": 1788422420,
    "updated_at_utc": 1788422420
  }
}
```

`history` returns the same objects in `days`; `total` has `first_minute_utc` and
`last_minute_utc` instead of the day fields. Use `estimated_input_energy_kwh` for
grid consumption, only when `input_coverage_seconds > 0`, and show the coverage.

## State

### `GET /api/v1/health`

Always `200`; the state is in `status`:

| `status` | When |
|---|---|
| `ok` | connected, fresh and good sample, database works |
| `degraded` | sample older than `stale_after_seconds`, or hard quality flag |
| `disconnected` | no connection to the PSU |
| `error` | the database cannot be read or the last write failed |

Other fields: `reasons[]`, `source`, `connected`, `server_time_utc`,
`last_sample` (`timestamp_utc`, `age_seconds`, `quality`, `stale`),
`sample_interval_ms`, `stale_after_seconds`, `uptime_seconds`, `started_utc`,
`last_error` (`code`, `name`, `message`, `utc`), `last_success_utc`,
`reconnect_in_seconds`, `database` (`api_connection`, `schema_version`,
`last_flush_utc`, `last_flush_ok`, `last_write_error`, `pending_samples`,
`flush_seconds`), `counters`, `capture`.

### `GET /api/v1/version`

```json
{"daemon": "1.9.0", "libpsu": "1.9.0",
 "api": {"path": "/api/v1", "revision": 7},
 "database": {"schema_version": 5, "schema_supported": 5},
 "psu_model": {"name": "MSI MEG Ai1600T PCIE5", "vendor_id": "0db0", "product_id": "c9eb"},
 "source": "hardware", "sqlite": "3.47.2", "timezone": "Europe/Warsaw"}
```

### `GET /api/v1/diagnostics`

`overall`, `counts` and `checks[]` (`id`, `level`, `title`, `detail`). List of
checks: [DIAGNOSTICS.md](DIAGNOSTICS.md).

### `GET /api/v1/storage`

`database`, `tables.<name>`, `aggregates`, `retention`. With `preview=1` and/or
`raw_days`, `minute_days`, `hour_days`, `debug_days` it adds `preview`: what
retention would delete, without deleting it.

### `GET /api/v1/debug/raw-frames`

Only when frame capture is enabled (otherwise `404`). For diagnostics; may
change.

## Analytics: `GET /api/v1/analytics/…`

`load-profile`, `thermal`, `efficiency`, `rails`, `dynamics`, `compare`.
Definitions: [ANALYTICS.md](ANALYTICS.md).

| Parameter | Default | Meaning |
|---|---|---|
| `from`, `to` | last 7 days (`dynamics`: 24 h) | UTC seconds |
| `resolution` | `auto` (`dynamics`: `raw`) | `raw`, `1m`, `1h` |
| `bin_w` | 50 | power bin 25–400 W (`load-profile`, `thermal`, `efficiency`) |
| `points` | 0 | `thermal` only: scatter points, up to 2000 |
| `preset` | `week` | `compare` only: `day`, `week`, `month`, or all of `a_from`, `a_to`, `b_from`, `b_to` |

No data gives `200` with `null` values and empty lists.

## Events

### `GET /api/v1/events`

| Parameter | Default | Meaning |
|---|---|---|
| `from`, `to` | last 7 days | events overlapping the range |
| `type` | all | list of `threshold`, `statistical`, `communication`, `invalid_reading`, `no_data`, `service` |
| `level` | all | list of `info`, `warning`, `critical` |
| `active` | all | `1` ongoing, `0` finished |
| `limit` | 200 | 1–1000, `truncated: true` when there was more |

```json
{"from":1699495200,"to":1700100000,"limit":200,"events":[
 {"id":2,"type":"threshold","rule":"temperature_high","parameter":"temperature_c",
  "level":"critical","start_utc":1700096400,"end_utc":1700097000,"active":false,
  "duration_seconds":600,"value":87.5,"threshold":85,"occurrences":2,
  "acknowledged":false,"acknowledged_utc":null,
  "description":"Threshold exceeded: temperature_c above 85 C (critical) for at least 10 s; peak 87.5 C",
  "updated_utc":1700097010}],
 "count":1,"truncated":false}
```

`GET /api/v1/events/summary` counts by type, level and rule and reports active
events and the state of the rules. `GET /api/v1/events/rules` lists the rules in
force.

## Sessions

`GET /api/v1/sessions`, `/current`, `/profiles`, `/{id}`, `/compare?ids=1,2`,
`POST /start`, `POST /stop`. See [SESSIONS.md](SESSIONS.md) for the required
headers.

## Server limits

| Limit | Value | When exceeded |
|---|---:|---|
| simultaneous connections | 32 | `503 {"error":"server busy"}` |
| time to send the request | 1 s | connection closed |
| time to receive the response | 10 s (`export`: 10 s without progress) | connection closed |
| unsent responses in total | 16 MiB | `503` |

## Status codes

Errors have the form `{"error":"description"}`.

| Status | Meaning |
|---:|---|
| 200 | success, also for an empty history |
| 400 | bad parameters or request body |
| 403 | foreign `Host`, rejected or disabled write |
| 404 | unknown endpoint or session |
| 405 | wrong method |
| 409 | session state conflict |
| 413 / 415 / 429 | body too large / wrong content type / too many writes |
| 503 | database unavailable or server overloaded |

## Writing a client

Set connection and total timeouts, limit the response size, do not follow
redirects, check the status and `Content-Type`, and validate the type and range
of each field. Never block a render loop. `msipsumonitor/src/Core/Http.cpp` and
`Core/Parsers.cpp` are a working C++ example,
`…/contents/ui/ApiClient.js` a JavaScript one.

Web pages cannot use the API directly: there is no CORS and foreign `Host`
headers are rejected. Use a small local proxy.

## Access from another computer

Do not expose the port. Use an SSH tunnel:

```bash
ssh -L 9187:127.0.0.1:9187 user@computer
```

or a reverse proxy with HTTPS and authentication that sends
`Host: 127.0.0.1:9187`. `listen` outside 127.0.0.0/8 needs
`allow_non_loopback = yes` **and** an override of `IPAddressAllow` /
`IPAddressDeny` in the systemd unit. Both barriers are intentional.
