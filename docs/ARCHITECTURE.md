# Architecture

## Data flow

```mermaid
flowchart TD
    PSU["MSI PSU USB-HID<br/>0db0:c9eb"] --> LIB["libpsu.so<br/>64-byte frames, LINEAR11"]
    LIB --> D["psud<br/>timerfd + epoll"]
    D --> RAM["RAM ring buffer<br/>4096 samples"]
    D --> LIVE["latest sample<br/>mutex"]
    RAM --> DB["SQLite WAL<br/>telemetry + energy<br/>+ 1 min / 1 h aggregates"]
    LIVE --> API["HTTP 127.0.0.1:9187"]
    DB --> API
    API --> GUI["MsiPsuMonitor"]
    API --> W["Plasma widget"]
    API --> CLI["psuctl"]
    API --> YOU["your own client"]
```

`psud` is the only process that opens the USB device. Everything else is an
HTTP client, so clients never compete for the hardware and never interrupt the
recorded history.

## Responsibilities

### `libpsu.so`

Knows USB and the device protocol and nothing else. It finds the VID/PID,
claims interface 0, performs the handshake, exchanges full 64-byte reports on
endpoints `0x02 OUT` and `0x81 IN`, checks the response header and decodes PMBus
LINEAR11 values. It keeps no history, no database and no server.

The device sits behind a transport interface (`src/psu_transport.h`): real USB
(`transport_usb.c`) or a simulator (`transport_replay.c`). Above the transport
are NAK detection, optional drain/retry (off by default) and range validation
(`psu_model.c`, `psu_validate.c`), which gives every sample a quality mask.

### `psud`

- **Sampling.** A monotonic timer wakes the loop (1 s by default); samples are
  stamped with `CLOCK_REALTIME` as UTC epoch seconds. A good sample goes to the
  ring buffer and to the copy served by `/telemetry/latest`.
- **Storage.** Every 60 s (or at 75 % buffer use) the buffer is written in one
  SQLite transaction together with energy and aggregates. A database error does
  not drop samples from RAM.
- **Reconnecting.** After a disconnect the handle is closed and retried after
  1, 2, 4, 8, 16, 32 and at most 60 s.
- **Events.** `rules.c` parses `rules.conf`; `events.c` is a pure engine
  (thresholds with hysteresis, median/MAD changes, communication, gaps, service
  events); `db_events.c` stores the result.
- **Configuration and systemd.** `config.c` reads `/etc/psud.conf`;
  `sd_notify.c` sends `READY=1`, `STATUS=` and `WATCHDOG=1` without libsystemd.
  The watchdog is fed from the same epoll loop as sampling, so a stuck loop ends
  in a restart.

### HTTP API

Runs in its own thread, non-blocking (`epoll`, up to 32 connections with time
limits), so a slow client does not block others. `api.c` routes, `api_*.c`
build responses, `json_out.c` formats JSON. `latest` is copied from RAM; other
endpoints use a separate read-only SQLite connection. Requests with a foreign
`Host` header get `403`.

The main thread publishes a copy of its state to the API after every tick, and
the API never reads the main loop's data directly. The main thread is the only
writer of telemetry, energy, aggregates, events and diagnostics. The one
deliberate exception: session start/stop writes (table `sessions` only) are done
by the API thread over a separate connection, see [SESSIONS.md](SESSIONS.md).

### `psuctl`

Command line client in C without libusb or SQLite. It talks to the HTTP API and
adds checks the daemon cannot do itself (systemd, udev, files, versions,
widget). See [DIAGNOSTICS.md](DIAGNOSTICS.md).

### MsiPsuMonitor

C++20, Dear ImGui/ImPlot. Never opens USB or SQLite. Three independent HTTP
queues with their own threads (fast: `latest` and `/health`; slow: history and
energy; `ApiClient`: queries of the views) publish copies under a mutex, and
the render loop draws only after new data or user input. See
[MSIPSUMONITOR.md](MSIPSUMONITOR.md).

### Plasma widget

Polls `latest` and `/health`, energy once a minute, events every 15 s. The
logic is plain JavaScript (`ApiClient.js`, `Notifier.js`) without Qt or Plasma,
so it can be tested and reused. See [PLASMA_WIDGET.md](PLASMA_WIDGET.md).

## Failure behaviour

| Situation | Reaction |
|---|---|
| USB unplugged or timeout | handle closed, `connected=false`, exponential backoff |
| incomplete or wrong frame | protocol error, reconnect (with `--usb-retry` one retry first) |
| NAK response | sample skipped, no reconnect |
| value out of range or NaN | stored with a quality flag, excluded from energy and charts |
| SQLite error | samples stay in RAM, the batch is retried |
| buffer 75 % full | early write |
| buffer full (4096) | oldest sample overwritten, `ring_overwrites` counter, throttled journal entry |
| `SIGTERM` / `SIGINT` | API stopped, final flush, USB and SQLite closed |
| main loop stuck > 30 s | systemd kills and restarts the service; unsaved buffer samples are lost, the database stays consistent |
| invalid configuration | psud does not start (exit 1, message with the line number) |
| database unavailable to the API | `/health` = `error`, reopen attempted every 2 s |

## Threads and memory

`psud` has the main event loop and one API thread. Project code does not
allocate memory in the sampling path and the buffer has a fixed size. The GUI
has the render thread and three HTTP threads with bounded responses.
