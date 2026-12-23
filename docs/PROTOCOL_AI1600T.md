# MSI MEG Ai1600T protocol: what is known and how sure we are

> **The meaning of each telemetry field is a working hypothesis.** The decoder
> gives plausible values on a real MEG Ai1600T in daily use, but the values have
> not been compared field by field with an independent measurement. There is no
> public documentation from MSI.

Only two commands are ever sent: `FA 51` (handshake) and `51 E0` (telemetry
read). Nothing is written to the PSU settings.

## Transport (high confidence)

| Item | Value |
|---|---|
| VID:PID | `0db0:c9eb` |
| interface | `0`, interrupt transfers, OUT endpoint `0x02`, IN endpoint `0x81` |
| report length | 64 bytes in both directions |
| timeout | 1000 ms default in `libpsu`, 750 ms in `psud` |
| echo | bytes 0–1 of a response repeat the command and register |
| value encoding | PMBus LINEAR11, little-endian |

LINEAR11: the upper 5 bits are a signed exponent, the lower 11 bits the mantissa
(signed unless noted); value = mantissa × 2^exponent.

## Handshake `FA 51`

The response starts with `FA 51` followed by a NUL-terminated ASCII string (the
device identifier). `psu_get_handshake_frame` returns the raw frame.

## Telemetry `51 E0`

### Hypothesis A — used by the decoder (medium confidence)

16-bit LINEAR11 words starting at byte 2:

| Bytes | Field | Mantissa |
|---|---|---|
| 2–3 | 12 V voltage | signed |
| 4–5 | 12 V current | signed |
| 6–7 | 5 V voltage | signed |
| 8–9 | 5 V current | signed |
| 10–11 | 3.3 V voltage | signed |
| 12–13 | 3.3 V current | signed |
| 14–15 | total power | signed |
| 16–17 | efficiency [%] | signed |
| 18–19 | temperature [°C] | signed |
| 20–21 | fan [rpm] | unsigned |

It is also not known whether "total power" is output or input power. The
analytics and energy code assume output power.

### Hypothesis B — layout of an older model (low confidence for Ai1600T)

A kernel hwmon patch for the Ai1300P describes six (voltage, current) pairs of
the 12 V rail in bytes 2–25, then 5 V (26–29), 3.3 V (30–33), power (34–35),
efficiency (36–37, maybe ×100), temperature (38–39) and fan (40–41). If bytes
22–41 are always zero in your frames, hypothesis B is practically ruled out. If
you port this project to an older MSI PSU, start from this layout.

### NAK

A refusal is recognised only when **all** of these hold: echo `51 E0`, byte 2 =
`0xFE` and bytes 3–21 are zero. Byte 2 alone is not enough: 11.97 V encodes as
`0xD2FE`, i.e. bytes `FE D2`, so a simpler rule would reject valid frames. It is
not known whether the Ai1600T ever sends this. A NAK only skips the sample.

## Verifying the layout with your own PSU

1. `sudo sh scripts/db-backup.sh`
2. `sudo psuctl capture on 1200` (sets `capture_raw_frames` in `/etc/psud.conf`
   and restarts the service).
3. Leave the machine idle for 10 minutes, then load it for 10 minutes. Write
   down a few readings with the time from MSI Center or a wall power meter.
4. `psuctl capture dump --output frames.json`
5. `python3 libpsu-psud/tools/analyze-capture.py frames.json`
6. `sudo psuctl capture off` (capturing takes about 35 MB per day).

`analyze-capture.py` scores each hypothesis: 12 V in [11.4; 12.6], 5 V in
[4.75; 5.25], 3.3 V in [3.135; 3.465], temperature in [10; 90] °C, fan in
[0; 3000] rpm, power in [0; 2000] W and, above 100 W, efficiency in [50; 100] %
and Σ V·I ≈ P (±25 %). It names a winner only when that hypothesis passes ≥ 80 %
of checks and leads by ≥ 20 percentage points.

Results from real hardware are very welcome as an issue in this repository.
Remove the handshake string first if you do not want to share the device
identifier.

## What the project deliberately does not do

- It sends no other commands (no probing of single PMBus registers).
- It does not control the fan or change any setting.
- Drain and retry are off by default and send nothing new.
