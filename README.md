# MSI MEG Ai1600T on Linux (MsiPsuSuite)

Monitoring for the **MSI MEG Ai1600T PCIE5** power supply (USB-HID `0db0:c9eb`)
on Linux: a C library, a background daemon with history, a local HTTP API, a
command line tool, a desktop application and a KDE Plasma 6 widget.

> ### 🤖 Created with the help of Claude Opus
>
> This project was created with the help of **Claude Opus**, an AI model by
> [Anthropic](https://www.anthropic.com/). The code, tests and documentation were
> written with it under human direction. Review the code before you rely on it,
> as you would with any software that talks to your hardware.

> ### 🐧 Works on Arch Linux. Not tested on any other system.
>
> The project was built and used on **Arch Linux** with KDE Plasma 6 and a real
> MEG Ai1600T. Other distributions **have not been tested**. They may work, see
> [Porting](for-developers/PORTING.md).

![Overview of the desktop application, simulator data](docs/images/overview.png)

## What you get

| Component | What it does |
|---|---|
| `libpsu.so` | talks to the PSU over USB and decodes telemetry (C) |
| `psud` | systemd service: reads every second, stores history in SQLite, detects events |
| HTTP API | JSON on `http://127.0.0.1:9187` for any program of yours |
| `psuctl` | status, diagnostics, export, events, sessions in the terminal |
| MsiPsuMonitor | desktop application with charts, analytics and events |
| Plasma widget | current power on the panel, KDE notifications |

You can read total power, efficiency, temperature, fan speed and voltage and
current of the 12 V, 5 V and 3.3 V rails, plus energy per day and in total.

It is **read-only towards the PSU**: it sends only a handshake and a telemetry
request. There is no fan control and no way to change PSU settings.

## Install on Arch Linux

```bash
# 1. is the PSU visible? (must print one line)
lsusb -d 0db0:c9eb

# 2. dependencies
sudo pacman -S --needed git base-devel cmake libusb sqlite glfw curl \
  nlohmann-json plasma-workspace xdg-utils desktop-file-utils jq

# 3. source
git clone https://github.com/pawel1909/msi-meg-ai1600t-linux.git
cd msi-meg-ai1600t-linux

# 4. build, install, widget, check
./scripts/build-all.sh                         # no sudo
sudo ./scripts/install-system-components.sh
./scripts/install-user-widget.sh               # no sudo, KDE Plasma only
./scripts/verify-installation.sh
```

Then add **MSI PSU Power** to the panel (edit mode → Add widgets) and start
**MSI PSU Monitor** from the menu.

Prefer a pacman package? `cd packaging/arch && makepkg -si`. Upgrading, rollback
and removal are in the [full Arch guide](docs/INSTALLATION_ARCH.md).

## First steps

```bash
psuctl status        # current readings
psuctl diagnose      # checks everything and gives hints
psuctl export --from -24h --output last-day.csv
curl -s http://127.0.0.1:9187/api/v1/telemetry/latest | jq
```

No PSU at hand? Run everything on the [built-in simulator](docs/TESTING.md).

## For developers, porters and LLMs

The [`for-developers/`](for-developers/README.md) folder is the place to start if
you want to change, port or reuse this project:

| Document | For |
|---|---|
| [KEY_FILES.md](for-developers/KEY_FILES.md) | where the important code is |
| [PORTING.md](for-developers/PORTING.md) | another distribution, desktop, operating system or PSU model |
| [USING_IN_YOUR_PROJECT.md](for-developers/USING_IN_YOUR_PROJECT.md) | HTTP API, `libpsu` or just the protocol in your own program |
| [LLM_INSTRUCTIONS.md](for-developers/LLM_INSTRUCTIONS.md) | ready instructions for AI assistants |

AI tools can start from [`AGENTS.md`](AGENTS.md) or [`llms.txt`](llms.txt).

## Documentation

| Topic | Document |
|---|---|
| Installation, upgrade, removal | [INSTALLATION_ARCH.md](docs/INSTALLATION_ARCH.md) |
| Problems | [TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md), [DIAGNOSTICS.md](docs/DIAGNOSTICS.md) |
| Settings | [CONFIGURATION.md](docs/CONFIGURATION.md) |
| Application and widget | [MSIPSUMONITOR.md](docs/MSIPSUMONITOR.md), [PLASMA_WIDGET.md](docs/PLASMA_WIDGET.md) |
| USB protocol | [PROTOCOL_AI1600T.md](docs/PROTOCOL_AI1600T.md) |
| HTTP API and C library | [HTTP_API.md](docs/HTTP_API.md), [LIBPSU.md](docs/LIBPSU.md) |
| How it works | [ARCHITECTURE.md](docs/ARCHITECTURE.md), [PSUD_AND_DATABASE.md](docs/PSUD_AND_DATABASE.md) |
| Data | [DATA_MANAGEMENT.md](docs/DATA_MANAGEMENT.md), [ANALYTICS.md](docs/ANALYTICS.md), [EVENTS_AND_ANOMALIES.md](docs/EVENTS_AND_ANOMALIES.md), [SESSIONS.md](docs/SESSIONS.md) |
| Operations and security | [OPERATIONS_AND_SECURITY.md](docs/OPERATIONS_AND_SECURITY.md) |
| Development | [DEVELOPMENT.md](docs/DEVELOPMENT.md), [TESTING.md](docs/TESTING.md), [REFERENCES.md](docs/REFERENCES.md) |

## Known limits

- **The protocol is not documented by MSI.** Readings look right on a real
  Ai1600T, but the meaning of each field has not been confirmed with independent
  measurements ([details](docs/PROTOCOL_AI1600T.md)).
- Only `0db0:c9eb` is supported. Other MSI models need
  [porting](for-developers/PORTING.md).
- Grid energy is an estimate based on the efficiency reported by the PSU.
- The API has no authentication and must stay on `127.0.0.1`.
- History grows by about 3.4 GB per year unless you enable
  [retention](docs/DATA_MANAGEMENT.md).

## Keywords

MSI MEG Ai1600T, MEG Ai1600T PCIE5, MSI power supply Linux, MSI PSU monitoring,
MSI Center alternative for Linux, PSU telemetry, digital power supply, USB HID
`0db0:c9eb`, PMBus LINEAR11, libusb, Arch Linux, KDE Plasma 6 widget, plasmoid,
Wayland, systemd daemon, SQLite, REST API, Dear ImGui, ImPlot, hardware
monitoring, power consumption, 12V-2x6, ATX 3.x.

## Licence and disclaimer

MIT, see [LICENSE](LICENSE); bundled components are listed in
[THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).

This is an unofficial project, not affiliated with or endorsed by MSI
(Micro-Star International) or Anthropic. It comes without any warranty; you use
it at your own risk.
