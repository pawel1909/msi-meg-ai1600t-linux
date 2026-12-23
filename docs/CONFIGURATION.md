# Configuration

| File | Sets | When missing |
|---|---|---|
| `/etc/psud.conf` | daemon settings, `key = value` | defaults |
| `/etc/psud.d/rules.conf` | event and anomaly rules | built-in rules |
| `~/.config/msipsumonitor/settings.ini` | GUI settings of one user | defaults |

Daemon changes take effect after `sudo systemctl restart psud`.

## 1. The daemon: `/etc/psud.conf`

A commented template is installed as `/usr/share/psud/psud.conf.example`.

### 1.1. Keys

| Key | Command line option | Default | Description |
|---|---|---|---|
| `database` | `--database PATH` | `/var/lib/psud/telemetry.db` | SQLite file |
| `sample_ms` | `--sample-ms N` | 1000 | sampling interval, 100–60000 ms |
| `flush_seconds` | `--flush-seconds N` | 60 | batch write interval, 30–3600 s |
| `listen` | `--listen IPv4` | `127.0.0.1` | API address |
| `port` | `--port N` | 9187 | API port |
| `allow_non_loopback` | `--allow-non-loopback` | `no` | allows `listen` outside 127.0.0.0/8 (the API has no authentication) |
| `api_read_only` | `--api-read-only` | `no` | rejects session start/stop with `403` |
| `capture_raw_frames` | `--capture-raw-frames N` | 0 | keeps and stores the last N raw USB frames (0–3600) |
| `usb_drain`, `usb_retry` | `--usb-drain`, `--usb-retry` | `no` | experimental USB options |
| `retention_raw_days`, `retention_minute_days`, `retention_hour_days`, `retention_debug_days` | `--retention-raw-days N` etc. | 0 (keep forever) | [DATA_MANAGEMENT.md](DATA_MANAGEMENT.md) |
| `rules` | `--rules FILE` | `/etc/psud.d/rules.conf` | event rules file |
| `timezone` | `--timezone NAME` | system time zone | time zone of day boundaries |

Command line only: `--config FILE`, `--check-config`, `--simulate FILE`
(simulator instead of USB), `--log-stderr`, `--version`, `--help`.

Booleans: `yes`/`no`, `true`/`false`, `on`/`off`, `1`/`0`.

### 1.2. Syntax and precedence

```ini
# /etc/psud.conf
sample_ms = 1000
timezone = Europe/London     # comment after a space
api_read_only = yes
```

- Comments start with `#` or `;`. Values with spaces or `#` need quotes.
- A key may appear once. An unknown key is an **error**, so a typo cannot be
  ignored silently.
- Precedence: defaults < keys in the file < `PSUD_OPTIONS="…"` line (old format,
  still supported) < command line.
- With an invalid file psud **does not start** rather than run with settings
  other than those written.

### 1.3. Checking the file

```bash
psud --config /etc/psud.conf --check-config
```

Opens neither USB nor the database and needs no root. Prints warnings, errors
with line numbers and every effective value with its source. Exit code 0 = OK,
1 = errors.

### 1.4. Time zone

| Setting | Result |
|---|---|
| no key | system time zone (`/etc/localtime`) |
| `timezone = Europe/London` | that zone, regardless of the system |
| `timezone = system` | system zone, ignoring `TZ` |

Installations of versions older than 1.9.0 had a fixed zone in the systemd unit;
the installer moves it to this key.

## 2. Event rules: `/etc/psud.d/rules.conf`

Template: `/usr/share/psud/rules.conf.example`. The file **changes** the built-in
rules, it does not replace them.

```ini
[threshold temperature_high]
warning = 65              # the critical level stays at 85

[threshold power_sustained]
parameter = total_power_w
direction = above
warning = 1300
hysteresis = 50
min_duration = 300

[statistical temperature_jump]
min_delta = 12
```

Rule names use `a-z`, `0-9` and `_`, up to 31 characters. `enabled = no`
disables a rule; `[general] enabled = no` disables detection altogether.

| Section | Key | Range | Default |
|---|---|---|---|
| `[general]` | `enabled` | bool | yes |
| `[threshold NAME]` | `enabled` | bool | yes |
| | `parameter` | `total_power_w`, `efficiency_percent`, `temperature_c`, `voltage_12v`, `current_12v`, `voltage_5v`, `current_5v`, `voltage_3v3`, `current_3v3`, `fan_rpm` | required for a new rule |
| | `direction` | `above` / `below` | `above` |
| | `warning` | number | required for a new rule |
| | `critical` | number or `none` | none |
| | `hysteresis` | ≥ 0 and < \|critical − warning\| | 0 |
| | `min_duration` | 0–3600 s | 10 |
| | `cooldown` | 0–86400 s | 300 |
| `[statistical NAME]` | `enabled`, `parameter`, `cooldown` | as above | yes, –, 300 |
| | `window` | 60–3600 s | 300 |
| | `k` | 1–100 | 8 |
| | `min_delta` | ≥ 0 | 0 |
| | `min_samples` | 1–600 | 3 |
| | `level` | `info` / `warning` / `critical` | `info` |
| `[communication]` | `enabled`, `level`, `cooldown` | | yes, warning, 60 |
| `[invalid_reading]` | `enabled`, `level`, `cooldown`, `clear_after` | 1–3600 s | yes, warning, 60, 10 |
| `[no_data]` | `enabled`, `level`, `cooldown`, `gap_factor`, `min_gap` | 2–100, 1–3600 s | yes, warning, 60, 3, 3 |
| `[service]` | `enabled` | | yes |

```bash
psuctl rules check                     # the installed file
psuctl rules check ~/my-rules.conf     # any file, no running daemon needed
```

With an invalid rules file psud starts, ignores the **whole** file, uses the
built-in rules and reports it in the journal, in `/api/v1/events/rules` and as a
WARNING in `psuctl diagnose`.

## 3. The GUI: `settings.ini`

Written by the application (Settings view). You can edit it while the
application is closed; deleting it restores the defaults.

| Key | Values | Default | Meaning |
|---|---|---|---|
| `language` | `en`, `pl` | `en` | interface language |
| `auto_scale` | bool | `true` | scale from the monitor settings |
| `scale` | 0.75–3.0 | 1.00 | manual scale |
| `theme` | `dark`, `light` | `dark` | theme |
| `default_range` | 0–8 (1 min, 5 min, 15 min, 30 min, 1 h, 6 h, 24 h, 7 days, 30 days) | 2 | Overview chart range at start |
| `api_url` | `http(s)://…` | `http://127.0.0.1:9187` | psud address, after a restart |

`PSU_API_URL` overrides `api_url`. `--lang`, `--scale` and `--theme` apply to one
session. Autostart is not a key: the switch in Settings creates or deletes
`~/.config/autostart/io.github.pawel.msipsumonitor.desktop`.

The widget has its own settings, see [PLASMA_WIDGET.md](PLASMA_WIDGET.md).
