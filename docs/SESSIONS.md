# Measurement sessions

A session is a named period ("Evening game", "GPU benchmark") for which psud
computes statistics from the stored telemetry: duration, energy, average and
maximum power, temperatures, fan, voltages and events. Two to four sessions can
be compared. A session changes **nothing** in the PSU or in the measurement; it
is only metadata.

## Profiles

`idle`, `gaming`, `high_load`, `benchmark` and `custom` (default) are built in.
Your own profile is any identifier of 1–32 characters `a-z`, `0-9`, `_`, `-`. It
exists as soon as one session uses it.

## Rules

- At most one active session; a second start returns `409` with
  `active_session_id`.
- Name up to 80 bytes, note up to 1000 bytes (UTF-8).
- An active session survives a restart of psud.
- psud never stops or deletes a session on its own.

## Statistics

| Field | Meaning |
|---|---|
| `resolution` | `raw` up to 6 h, `1m` for longer sessions |
| `duration_seconds`, `samples`, `valid_samples`, `coverage_percent` | time and data coverage |
| `energy_wh` | output energy reported by the PSU: Σ power × sampling period / 3600 |
| `fields.<name>.avg/min/max` | the ten telemetry fields |
| `events` | events overlapping the session by level |

Missing data is `null`, never 0. Samples are written every `flush_seconds`
(60 s), so the statistics of a running session lag by up to that much.

## API

Reading:

| Endpoint | Response |
|---|---|
| `GET /api/v1/sessions?from=&to=&limit=&profile=&active=` | sessions overlapping the range, newest first; `limit` 1–500 (100) |
| `GET /api/v1/sessions/current` | `{"session":…\|null,"writable":bool,"source":…}` |
| `GET /api/v1/sessions/profiles` | built-in and used profiles |
| `GET /api/v1/sessions/{id}` | `{"session":…,"stats":…}` |
| `GET /api/v1/sessions/compare?ids=1,2[,3[,4]]` | 2–4 sessions with statistics |

Writing. These are the only write operations in the API:

```bash
curl -s -H 'X-PSU-Client: curl' -H 'Content-Type: application/json' \
     -d '{"profile":"benchmark","name":"3DMark"}' http://127.0.0.1:9187/api/v1/sessions/start
curl -s -H 'X-PSU-Client: curl' -H 'Content-Type: application/json' \
     -d '{}' http://127.0.0.1:9187/api/v1/sessions/stop
```

Start accepts `profile`, `name`, `note`; stop accepts `id`, `note`; all are
optional.

| Requirement | Error |
|---|---|
| psud without `api_read_only` | `403` |
| header `X-PSU-Client` (1–32 characters `A-Za-z0-9._-`) | `403` |
| no `Origin`, or a localhost one | `403` |
| no `Sec-Fetch-Site: cross-site` | `403` |
| `Content-Type: application/json` when there is a body | `415` |
| at most 10 writes per 10 s | `429` |
| JSON object ≤ 2 KiB with known fields only | `400` (body > 4 KiB: `413`) |

The API has no authentication, so these checks protect against web pages opened
in a local browser (CSRF): the custom header and content type force a CORS
preflight that psud never approves. Any local program can start and stop a
session by design; set `api_read_only = yes` to forbid all writes.

## Tools

```bash
psuctl session                                        # current state
psuctl session start --profile gaming --name "Evening game"
psuctl session stop [--id 5] [--note …]
psuctl session show 5
psuctl session compare 4 5 [6 [7]]
psuctl sessions [--from … --to … --profile … --active --limit N --json]
```

MsiPsuMonitor has a Sessions view; the Plasma widget has an optional start/stop
button.
