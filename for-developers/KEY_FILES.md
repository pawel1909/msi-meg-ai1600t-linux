# Key files

## If you read only five files

| File | Why |
|---|---|
| [`libpsu-psud/src/psu.c`](../libpsu-psud/src/psu.c) | the protocol: handshake, request, LINEAR11 decoding, frame layout |
| [`libpsu-psud/src/transport_usb.c`](../libpsu-psud/src/transport_usb.c) | all libusb code: interface, endpoints, transfers |
| [`libpsu-psud/include/psu.h`](../libpsu-psud/include/psu.h) | public C API, VID/PID, error codes, quality flags |
| [`libpsu-psud/src/psud.c`](../libpsu-psud/src/psud.c) | the daemon's main loop |
| [`docs/HTTP_API.md`](../docs/HTTP_API.md) | the contract between the daemon and all clients |

## Library (`libpsu-psud/`)

| File | Role |
|---|---|
| `src/psu_transport.h` | interface between protocol and transport; the place to add another USB backend |
| `src/transport_replay.c` | simulator |
| `src/psu_model.c` | table of supported models: VID/PID, name, physical limits |
| `src/psu_validate.c` | plausibility warnings (ATX ±5 % etc.) |

## Daemon

| File | Role |
|---|---|
| `src/config.c` | `/etc/psud.conf`, command line, time zone |
| `src/ring.c`, `src/stats.c`, `src/capture.c` | sample buffer, counters, raw frame capture |
| `src/db.c`, `src/db_migrate.c` | SQLite writes, schema migrations |
| `src/energy.c`, `src/aggregate.c`, `src/db_retention.c` | energy integration, 1 min/1 h aggregates, optional deletion |
| `src/rules.c`, `src/events.c`, `src/db_events.c` | event rules, engine, storage |
| `src/http.c` | non-blocking HTTP server, limits, streaming |
| `src/api.c`, `src/api_*.c`, `src/json_out.c` | routing, endpoints, JSON |
| `src/analytics.c`, `src/sessions.c` | analytics (1600 W constant is in `analytics.h`), sessions |
| `src/sd_notify.c` | systemd readiness and watchdog without libsystemd |

## Tools

| File | Role |
|---|---|
| `tools/psuctl.c` | command line client and installation checks |
| `tools/analyze-capture.py` | compares frame layouts on captured data |

## System integration

| File | Role |
|---|---|
| `packaging/systemd/psud.service` | service with hardening |
| `packaging/udev/99-msi-psu.rules` | USB access for the group `psud` |
| `packaging/sysusers/psud.conf` | system user |
| `config/psud.conf`, `config/rules.conf` | configuration templates |
| [`../packaging/arch/PKGBUILD`](../packaging/arch/PKGBUILD) | Arch package, also the best list of dependencies |
| [`../scripts/`](../scripts) | build, install, rollback, uninstall, test, backup |

(The first four are in `libpsu-psud/`.)

## Desktop application (`msipsumonitor/`)

| File | Role |
|---|---|
| `src/main.cpp` | window, on-demand rendering, options |
| `src/PSU.cpp` | threads reading live data and history |
| `src/Core/Http.cpp`, `Core/ApiClient.cpp` | HTTP client and queue |
| `src/Core/Parsers.cpp`, `Core/ApiParsers.cpp` | validated JSON parsing |
| `src/Views/`, `src/Panels/` | screens |
| `src/Core/SingleInstance.cpp`, `Autostart.cpp`, `Launch.cpp` | Linux desktop integration |
| `src/Localization/UiStrings.inc` | texts |
| `external/` | Dear ImGui and ImPlot, unmodified |

## Plasma widget

In `msipsumonitor/packaging/plasma/io.github.pawel.msipsumonitor.power/`:
`contents/ui/ApiClient.js` and `Notifier.js` hold the logic in plain JavaScript
without Qt; `main.qml` and the other `.qml` files are the Plasma part.

## Where is PSU model specific data?

| What | Where |
|---|---|
| VID/PID | `include/psu.h` (`PSU_DEFAULT_VID/PID`), `src/psu_model.c`, `packaging/udev/99-msi-psu.rules`, `tools/psuctl.c` (udev check), `scripts/install-system-components.sh` (udevadm trigger) |
| physical limits | `src/psu_model.c`, `msipsumonitor/src/Core/Parsers.cpp` |
| warning limits | `src/psu_validate.c` |
| frame layout, commands | `src/psu.c` |
| endpoints, interface | `src/transport_usb.c` |
| rated power 1600 W | `src/analytics.h`, `src/rules.c` (`power_high`), texts in `UiStrings.inc` |
| names in texts | `tools/psuctl.c`, `UiStrings.inc`, `Loc.cpp` |
