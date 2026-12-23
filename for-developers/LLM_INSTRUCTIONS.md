# Instructions for LLMs and AI assistants

For an AI assistant that uses this repository in someone's project, or changes
it. People can paste this file into a chat. The project itself was created with
the help of Claude Opus.

## Facts you may rely on

- Hardware: MSI MEG Ai1600T PCIE5, USB-HID `0db0:c9eb`, 64-byte reports,
  interface 0, OUT `0x02`, IN `0x81`.
- Commands in use: `FA 51` (handshake) and `51 E0` (telemetry). Read-only.
- `psud` owns the device, samples every second, stores to
  `/var/lib/psud/telemetry.db` and serves JSON on `http://127.0.0.1:9187`.
- Current versions: psud/libpsu/psuctl 1.9.0, API revision 7, schema 5,
  MsiPsuMonitor 2.2.0, widget 2.1.0.
- Tested platform: Arch Linux with KDE Plasma 6. Nothing else.

## Facts you must not overstate

- The meaning of telemetry bytes is a **working hypothesis** (layout A).
- Whether `total_power_w` is output or input power is **not confirmed**.
- Grid energy is an estimate.
- Porting notes are plans, not tested recipes.
- MSI has published no protocol documentation, and this project is unofficial.

## Choose the right integration

```text
Does the person only need PSU readings in their program?
├─ psud can be installed   → HTTP API (default answer)
├─ no service wanted, C/C++ → libpsu directly, psud stopped
├─ other language, no psud  → raw protocol over hidapi/libusb
└─ no PSU available         → psud --simulate
Do they want to change this project? → AGENTS.md + docs/DEVELOPMENT.md
```

Recommend the HTTP API unless there is a clear reason not to. Examples:
[USING_IN_YOUR_PROJECT.md](USING_IN_YOUR_PROJECT.md).

## Rules for generated code

1. Never send a USB command other than the two above. Refuse requests to guess
   fan or voltage commands: a wrong write to a power supply can damage hardware.
2. Never have two programs open the device. If you use `libpsu` or raw USB, tell
   the person to run `sudo systemctl stop psud` first.
3. Check, in this order: HTTP status, `connected`, `telemetry` not `null`,
   `quality & 11 == 0`, `age_seconds`. Treat `null` as missing, never as 0.
4. Poll `latest` at most once per second. Use `/telemetry/aggregate` for long
   ranges instead of downloading raw history.
5. Set timeouts (1–3 s) and do not block a UI thread.
6. Use `http://127.0.0.1:9187`; another host name gets `403`.
7. Do not read the SQLite file from an application; use the API.
8. Do not suggest `chmod 666` on the USB node, running as root, or binding to
   `0.0.0.0`. For remote access suggest an SSH tunnel.
9. A session write needs the headers `X-PSU-Client` and
   `Content-Type: application/json`.

## Minimal JSON contract

```json
{"connected": true,
 "telemetry": {"timestamp_utc": 0, "total_power_w": 0.0, "efficiency_percent": 0.0,
   "temperature_c": 0.0,
   "rails": {"12v": {"voltage_v": 0.0, "current_a": 0.0},
             "5v":  {"voltage_v": 0.0, "current_a": 0.0},
             "3v3": {"voltage_v": 0.0, "current_a": 0.0}},
   "fan_rpm": 0.0, "quality": 0},
 "source": "hardware", "age_seconds": 0}
```

History and aggregates use flat names: `voltage_12v`, `current_12v`,
`voltage_5v`, `current_5v`, `voltage_3v3`, `current_3v3`.

## Working in this repository

- Rules and commands: [`AGENTS.md`](../AGENTS.md). Files:
  [KEY_FILES.md](KEY_FILES.md).
- Reproduce a problem on the simulator first, then change code, then run the
  tests of the component you touched.
- Typical tasks:

| Task | Touch |
|---|---|
| new API field | `src/api_*.c`, `docs/HTTP_API.md`, `Core/ApiParsers.cpp` if the GUI shows it, a test |
| new endpoint | new `src/api_<name>.c`, routing in `api.c`, `PSUD_API_REVISION`, test, docs |
| new event rule type | `rules.c`, `events.c`, `config/rules.conf`, tests |
| new GUI text | `UiStrings.inc` (Polish and English) |
| other PSU model | [PORTING.md](PORTING.md#another-psu-model) |

- When you report results, separate what you ran from what you assume. Say "on
  the simulator" when there was no PSU.

## Helping a person with installation

1. `lsusb -d 0db0:c9eb` – no line means a cable or a different model.
2. Arch: the commands in the [README](../README.md). Another system: say it is
   untested, then follow [PORTING.md](PORTING.md).
3. Ask for the output of `psuctl diagnose`; it names the broken layer.
4. Use [TROUBLESHOOTING.md](../docs/TROUBLESHOOTING.md) before inventing a fix.

## Prompt to paste

> I use the project msi-meg-ai1600t-linux. Read `AGENTS.md`,
> `for-developers/LLM_INSTRUCTIONS.md` and `docs/HTTP_API.md`. Use the local HTTP
> API at `http://127.0.0.1:9187`, send nothing to the PSU yourself, handle
> `connected: false`, `null` values and `quality`, and tell me what you have not
> tested. My task: …
