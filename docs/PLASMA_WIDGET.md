# KDE Plasma 6 widget

Id `io.github.pawel.msipsumonitor.power`, name **MSI PSU Power**. Shows one
value on the panel and details in a popup or on the desktop. It reads the local
HTTP API and never touches USB.

![Widget states](images/widget-states.png)

*Rendered by the test harness with stand-ins for Plasma components and simulated
data, so buttons and fonts look different on a real desktop.*

```bash
./scripts/install-user-widget.sh        # install or upgrade, no sudo
```

## States

Every state has its own icon shape, so colour is not needed to tell them apart.

| State | Panel | When |
|---|---|---|
| OK | `412 W` | fresh sample, `/health` = `ok` |
| Warning | icon + value | hard quality flag or `/health` = `degraded` |
| Stale data | icon + dimmed value | sample too old |
| PSU disconnected | icon + `-- W` | `connected: false` |
| psud error | icon + value or `-- W` | `/health` = `error`, HTTP ≠ 200, invalid JSON |
| No service | icon + `-- W` | the API does not answer |

## Mouse

Left: opens MsiPsuMonitor (or the popup, configurable). Middle: refresh. Right:
Plasma menu with widget actions.

## Settings

| Key | Default | Meaning |
|---|---|---|
| `apiUrl` | `http://127.0.0.1:9187` | base address |
| `refreshInterval` | 1 | 1–10 s |
| `compactParameter` | `power` | value on the panel |
| `fullParameters` | power, efficiency, temperature, fan, v12, i12, energyToday, energyTotal | tiles of the full view |
| `clickAction` | `app` | `app` or `popup` |
| `compactStateText` | off | state name next to the value |
| `notifyEnabled`, `notifyEvents`, `notifyCommunication`, `notifyService` | on | notifications: new events, PSU connection, psud not answering for 30 s |
| `notifyMinLevel` | `warning` | `info`, `warning`, `critical` |
| `notifyCooldownSeconds` | 300 | at most one notification of a kind per 30–3600 s; the rest is merged |
| `quietHoursEnabled`, `quietHoursStart`, `quietHoursEnd`, `quietHoursAllowCritical` | off, 22:00, 07:00, on | quiet hours |
| `sessionControls`, `sessionProfile` | off, `custom` | session start/stop button |

Notifications work only while the widget is on a panel or desktop. Two instances
notify twice; disable notifications in one of them.

## Files

Everything is in
`msipsumonitor/packaging/plasma/io.github.pawel.msipsumonitor.power/`:

| File | Role |
|---|---|
| `contents/ui/ApiClient.js` | parsing, states, parameters, formatting; no Qt |
| `contents/ui/Notifier.js` | notification logic; no Qt |
| `contents/ui/main.qml` | polling, texts, tooltip, actions |
| `contents/ui/CompactRepresentation.qml`, `FullRepresentation.qml` | panel and full view |
| `contents/ui/NotificationSender.qml` | sending through KNotifications |
| `contents/ui/configGeneral.qml`, `contents/config/main.xml` | settings |

Source texts are English, wrapped in `i18n()`. Translations are in
`packaging/plasma/translations/`; `msipsumonitor/scripts/update-widget-translations.sh`
rebuilds them.

A compact representation needs explicit `implicitWidth/Height` and `Layout.*`
sizes; without them the Plasma 6.7 panel collapsed it to an empty field.
