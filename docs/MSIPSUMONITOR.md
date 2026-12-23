# MsiPsuMonitor

The desktop application: C++20, Dear ImGui and ImPlot, GLFW/OpenGL 3, libcurl,
nlohmann/json. It reads the local API and needs no USB permissions. The only
thing it writes is the start and stop of a measurement session.

![Overview](images/overview.png)

## Views

`Ctrl+1` … `Ctrl+7`:

| View | Content |
|---|---|
| Overview | live telemetry, energy, history from 1 minute to 30 days |
| Analytics | trend, load profile, thermal, efficiency, rails, dynamics, period comparison; CSV and PNG export |
| Events | filterable list, details and a mini chart of the selected event |
| Sessions | start/stop, session list, statistics, comparison of 2–4 sessions |
| Diagnostics | GUI and daemon checks, JSON/HTML export |
| Settings | GUI settings and a read-only view of the daemon settings |
| About | versions, libraries, licences |

With an older psud a view says which version it needs; the rest keeps working.

| | |
|---|---|
| ![Load profile](images/analytics-load-profile.png) | ![Events](images/events.png) |
| ![Sessions](images/sessions.png) | ![Session comparison](images/sessions-compare.png) |

The screenshots show synthetic data from the simulator.

The status bar always shows the state as an icon **and** text: Unknown,
Disconnected, No data, Critical, Warning or Normal, with the reason, sample age
and number of active events. `src/Core/Status.cpp` decides.

Notes:

- `?` instead of a value means a hard quality flag.
- Charts have a gap where data is missing; long ranges show a min–max band with
  the average line.
- Grid energy is an estimate based on the efficiency reported by the PSU.
- Exports go to the home directory as `msipsumonitor-<name>-<date>.csv|png|…`.

## Command line

```text
msipsumonitor [msipsumonitor://URL] [--view NAME] [--tab NAME] [--scale X]
              [--lang en|pl] [--theme dark|light] [--size WxH]
              [--minimized] [--new-instance] [--version] [--help]
```

Views: `overview`, `analytics`, `events`, `sessions`, `diagnostics`, `settings`,
`about`. `--scale`, `--lang` and `--theme` apply to one session. Settings file:
[CONFIGURATION.md](CONFIGURATION.md), section 3.

One instance runs per user (lock and socket in `$XDG_RUNTIME_DIR`). Another
launch, for example `msipsumonitor://view/events`, shows the existing window. On
Wayland the compositor may only highlight it in the task bar. `--new-instance`
opens a separate window.

`PSU_API_URL=http://127.0.0.1:9190 msipsumonitor` selects another address.

## Refreshing

| Queue (own thread) | Data | Period |
|---|---|---|
| `PSU::WorkerLoop` | `latest` / `health` | 1 s / 2 s |
| `PSU::SlowWorkerLoop` | version, history, energy, Overview aggregates, event summary | 10 s – 5 min |
| `ApiClient` | queries of the views | on demand |

A slow query never delays the latest sample. The window is drawn on demand: only
after input, new data or once per second.

## Language

English is the default; Polish can be selected in Settings or with `--lang pl`.
Texts are in `src/Localization/UiStrings.inc`, one line `UI_TEXT(Id, "pl", "en")`
per text, and for the older Overview panels in `TextId.h` + `Loc.cpp`.

## Extending

- New view: class in `src/Views/` with `Draw()`, entry in `MainWindow::View`,
  icon in `Widgets/Icons.cpp`, texts in `UiStrings.inc`.
- New query: `context.api.Request(key, path, timeout, limit)`, then
  `context.api.Get(key)`; never call curl in the render loop.
- New API field: type in `Core/ApiTypes.h`, parser in `Core/ApiParsers.cpp`, test
  in `tests/test_api_parsers.cpp`.
- Colours only through `Theme::*Color()`; long series through `Core/Decimate.h`.
