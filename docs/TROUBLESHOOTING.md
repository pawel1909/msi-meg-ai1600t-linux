# Troubleshooting

Start with one command, which checks every layer and gives hints:

```bash
psuctl diagnose
psuctl diagnose --html ~/psu-report.html
```

By hand, go from the bottom up and fix the lowest broken layer first:

```bash
lsusb -d 0db0:c9eb
systemctl status psud.service --no-pager -l
journalctl -u psud.service -b --no-pager -n 100
curl -v http://127.0.0.1:9187/api/v1/telemetry/latest
msipsumonitor
```

## The PSU is not found or cannot be opened

| Symptom | Cause and fix |
|---|---|
| `lsusb` shows nothing | the USB cable from the PSU to the motherboard header is missing or loose |
| `PSU_ERR_ACCESS` | udev rule or group: `sudo systemd-sysusers`, `sudo udevadm control --reload-rules`, `sudo udevadm trigger --subsystem-match=usb`, then check `ls -l /dev/bus/usb/BBB/DDD` (group `psud`) |
| `USB interface busy` | another program owns the interface; `pgrep -af psud` should show one process. Virtual machines with USB passthrough count too |
| `PSU unavailable: I/O error` as a service, but it works by hand | systemd sandbox: `systemctl cat psud` must contain `AF_NETLINK` and `DevicePolicy=auto` |
| `Operation not permitted` only as a service | possibly the system call filter; to test, `sudo systemctl edit psud`, add `[Service]` and an empty `SystemCallFilter=`, and restart |
| a different VID:PID | another model, see [PORTING.md](../for-developers/PORTING.md) |

Do not run the service as root as a workaround.

## psud does not start

| Journal message | Fix |
|---|---|
| `configuration rejected` | `psud --config /etc/psud.conf --check-config` shows the line |
| `refusing to listen on …` | `listen` is not a loopback address, see [HTTP_API.md](HTTP_API.md) |
| `refusing to store simulated data` / `hardware data` | give the simulator its own file: `--database /tmp/psud-sim.db` |
| start timeout | long migration of a large database: drop-in `TimeoutStartSec=600s` |
| `Watchdog timeout` | the main loop was blocked for 30 s (disk or USB); the restart is automatic, report it if it repeats |
| address in use | `ss -ltnp \| grep :9187` |

## API

| Symptom | Cause |
|---|---|
| `403 host not allowed` | use `http://127.0.0.1:9187`, not the computer's name |
| `403` on session start | missing `X-PSU-Client` header or `api_read_only = yes` |
| `409` on session start | another session is active: `psuctl session stop` |
| `503 server busy` | more than 32 open connections, usually a client that does not close them |
| `503` on `1m`/`1h` data | database without aggregates: older daemon |
| `/health` = `error` | `reasons` names the cause: database permissions, full disk |
| psuctl exit code 3 | psud is not running or uses another port (`psuctl --port N`) |

## Data

- **Empty history right after start:** samples are written every 60 s.
- **Energy is 0 or low:** it needs two consecutive samples and ignores gaps.
  Check `input_coverage_percent`.
- **`?` in the GUI or a quality flag:** the value was out of the physical range.
  Permanent flags may mean a different frame layout, see
  [PROTOCOL_AI1600T.md](PROTOCOL_AI1600T.md).
- **"Today" starts at the wrong hour:** set `timezone` in `/etc/psud.conf`.
- **"psud is still building aggregates":** background work after an upgrade;
  progress in `psuctl storage`.
- **The database file does not shrink:** see VACUUM in
  [DATA_MANAGEMENT.md](DATA_MANAGEMENT.md).
- **Too many events:** adjust `rules.conf` ([CONFIGURATION.md](CONFIGURATION.md),
  section 2) and check it with `psuctl rules check`.

## GUI

| Symptom | Fix |
|---|---|
| "requires psud ≥ X" | the daemon is older than the GUI: reinstall both |
| fonts too small, large or blurry | Settings → manual scale, or `msipsumonitor --scale 1.5` |
| the new API address is ignored | restart the application; `PSU_API_URL` has priority |
| clicking the widget only highlights the window in the task bar | focus protection of KWin on Wayland |
| a second window is wanted | `msipsumonitor --new-instance` |

## Plasma widget

| Symptom | Fix |
|---|---|
| empty or old version | `./scripts/install-user-widget.sh`, then `systemctl --user restart plasma-plasmashell.service` |
| a click does not open the application | `xdg-mime query default x-scheme-handler/msipsumonitor` must print `io.github.pawel.msipsumonitor.desktop`; run the widget script again |
| no notifications | widget settings, quiet hours, "Do not disturb", System Settings → Notifications; `org.kde.notification unavailable` in the journal means that KNotifications QML is missing |
| every notification twice | two widget instances: disable notifications in one |

## Build

| Error | Fix |
|---|---|
| `undefined reference to curl_*` | install `curl` (or the libcurl development package) and configure CMake again |
| `nlohmann/json.hpp` not found | install `nlohmann-json` |
| `Package libusb-1.0 was not found` | install `libusb` (elsewhere: the `-dev`/`-devel` package) |
