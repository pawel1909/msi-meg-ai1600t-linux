# Events and anomalies

psud records everything out of the ordinary, separated by cause and without
flooding, in the `events` table. It works without the GUI.

An event is a "threshold exceeded", an "unusual change" or a "reading anomaly",
**never a diagnosed fault**. The default thresholds are conservative and
informational: the official limits of the MEG Ai1600T are not known, and the
mapping of some frame fields is not confirmed
([PROTOCOL_AI1600T.md](PROTOCOL_AI1600T.md)).

## Types

| Type | Cause | Default level | `value` |
|---|---|---|---|
| `threshold` | parameter beyond a warning/critical limit for longer than `min_duration` | warning, critical | peak value |
| `statistical` | deviation from the window median larger than `max(k·MAD, min_delta)` | info | most deviating value |
| `communication` | USB error: timeout, bad frame, NAK, no device, no permission | warning | failed attempts |
| `invalid_reading` | valid frame with a physically impossible value or NaN | warning | rejected samples |
| `no_data` | gap longer than `gap_factor × interval` (at least `min_gap`) | warning | gap in seconds |
| `service` | psud start, stop, unclean stop | info / warning | – |

Unplugging the PSU gives exactly one `communication` and one `no_data` event;
both end with the first good sample. A flagged sample never reaches threshold or
statistical rules.

## Rules

**Thresholds** (for `above`; `below` is symmetric). A value ≥ `warning` starts a
countdown which survives until the value falls below `warning − hysteresis`. The
event opens after `min_duration`, rises to `critical` under the same rules and
closes after the value stays below `warning − hysteresis` for `min_duration`.
The stored level is the highest reached.

**Unusual changes.** For each sample: the median and MAD (× 1.4826) of the last
`window` seconds in RAM. After `min_samples` consecutive outliers an event
opens. A lasting new level becomes the norm after about half a window: this rule
finds changes, not levels. After a restart it needs about 2.5 minutes to warm
up.

**Deduplication.** A rule has at most one open event. If the condition returns
within `cooldown` of the previous end, that event is reopened (`occurrences` + 1)
instead of creating another.

## Defaults

| Rule | Condition | Levels | Hysteresis | Min. time |
|---|---|---|---|---|
| `temperature_high` | `temperature_c` ≥ | 70 °C warning, 85 °C critical | 3 °C | 10 s |
| `voltage_12v_low` / `_high` | ≤ 11.40 V / ≥ 12.60 V | warning | 0.05 V | 5 s |
| `power_high` | `total_power_w` ≥ 1600 W | warning | 50 W | 5 s |
| `voltage_5v_low` / `_high` | ≤ 4.75 V / ≥ 5.25 V | warning | 0.03 V | 5 s, **disabled** |
| `voltage_3v3_low` / `_high` | ≤ 3.135 V / ≥ 3.465 V | warning | 0.02 V | 5 s, **disabled** |
| `temperature_jump` | window 300 s, k 8, `min_delta` 10 °C, 3 samples | info | – | – |
| `voltage_12v_jump` | window 300 s, k 8, `min_delta` 0.25 V, 3 samples | info | – | – |

The 5 V and 3.3 V rules stay disabled until those fields are confirmed on
hardware. Power and fan have no statistical rules because they jump in normal
use. To change anything: [CONFIGURATION.md](CONFIGURATION.md), section 2.

## Life cycle

- Opening, closing and level changes are stored at once; peak values of an open
  event every 10 s.
- Stopping psud closes open events. After an unclean stop the next start records
  `service_unclean_stop` and closes the events at the last stored sample.
- Events are not subject to retention. `acknowledged_utc` is reserved and always
  empty.
- Rules are not reloaded live; restart psud.

## Where to see them

`GET /api/v1/events`, `/events/summary`, `/events/rules`
([HTTP_API.md](HTTP_API.md)); `psuctl events`, `psuctl events summary`,
`psuctl rules check`; the Events view of MsiPsuMonitor; desktop notifications
from the Plasma widget.
