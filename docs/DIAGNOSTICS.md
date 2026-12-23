# Diagnostics: `psuctl`, `/health` and `/diagnostics`

```bash
psuctl status                          # short state and the latest sample
psuctl diagnose                        # full report: daemon + this computer
psuctl diagnose --html ~/report.html   # one offline file, easy to share
psuctl diagnose --json
```

| Exit code | Meaning |
|---:|---|
| 0 | all OK (INFO allowed) |
| 1 | warnings |
| 2 | errors |
| 3 | psud API unreachable |
| 64 | wrong usage |

Levels: OK, INFO (nothing to do), WARNING (works, needs attention), ERROR (a
function does not work), CRITICAL (risk of data loss). No check sends anything to
the PSU.

## Daemon checks (`GET /api/v1/diagnostics`)

| Id | What it checks |
|---|---|
| `usb.device` | device `0db0:c9eb` present in sysfs |
| `usb.permissions` | psud may open `/dev/bus/usb/BBB/DDD` |
| `usb.connection` | connection, last error, time to the next attempt |
| `usb.errors` | counters since start (WARNING at ≥ 1 % of reads) |
| `data.freshness` | age of the latest sample against `max(5 s, 3 × interval)` |
| `data.quality` | quality flags of the latest sample |
| `db.api_connection`, `db.schema`, `db.writes`, `db.size` | database access, version, last write, size |
| `disk.free` | WARNING below 1 GiB or 5 %, CRITICAL below 100 MiB |
| `config.listen`, `config.host_check`, `config.usb_options`, `config.capture`, `config.flush` | configuration worth knowing about |
| `daemon.source` | `hardware` or `simulated` |
| `events.rules`, `events.active` | rules file and open events |
| `sessions` | active session, whether writes are allowed |

`id` and `level` are stable. Reports are stored in the `diagnostics` table at
most once per 60 s or when the overall level changes.

## Client checks (`psuctl diagnose`)

| Id | What it checks |
|---|---|
| `client.api` | the API answers |
| `client.systemd`, `client.systemd_enabled` | service active and enabled |
| `client.udev_rule`, `client.user_group` | udev rule, `psud` user and group |
| `client.files`, `client.stale_libs`, `client.leftovers` | installed files, old libraries, leftovers in `/usr/local` |
| `client.versions`, `client.file_versions` | running and installed versions match |
| `client.config` | `/etc/psud.conf` through `psud --check-config` |
| `client.unit`, `client.unit_override`, `client.unit_dropins` | systemd unit and local overrides |
| `client.permissions` | owner and mode of configuration, data and program |
| `client.gui`, `client.gui_version`, `client.desktop`, `client.url_handler`, `client.autostart` | GUI integration |
| `client.widget` | Plasma widget and its version |

Run it as your normal user, so that the widget and URL handler checks look at
your account. `--no-client-checks` skips this part.

## Other commands

| Command | Description |
|---|---|
| `psuctl health [--json]` | exit 0 `ok`, 1 `degraded`, 2 `disconnected`/`error` |
| `psuctl version [--json]` | versions of daemon, library, API, schema |
| `psuctl export …` | history export ([DATA_MANAGEMENT.md](DATA_MANAGEMENT.md)) |
| `psuctl storage`, `psuctl retention preview` | database state, retention preview |
| `psuctl events …`, `psuctl rules check [FILE]` | events and rules |
| `psuctl session …`, `psuctl sessions …` | measurement sessions |
| `psuctl capture dump [--output FILE] [--replay]` | captured raw frames |
| `sudo psuctl capture on [N]` / `off` | edits `/etc/psud.conf` (with a backup) and restarts psud |

Times (`--from`, `--to`) accept epoch seconds, `YYYY-MM-DD`, `-24h`, `-7d`,
`-30m`.

## Recording and replaying frames

```bash
sudo psuctl capture on 600
# … wait …
psuctl capture dump --output frames.json          # for analyze-capture.py
psuctl capture dump --replay --output frames.txt  # for the simulator
sudo psuctl capture off
psud --simulate frames.txt --database /tmp/replay.db --port 19187 --log-stderr
```

The environment variables `PSUCTL_ROOT`, `PSUCTL_SYSTEMCTL`, `PSUCTL_XDG_MIME`,
`PSUCTL_PSUD` and `PSUCTL_GUI` redirect the checks and exist for tests.
