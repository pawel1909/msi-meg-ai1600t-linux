# Using it in your project

| Way | Use it when | Cost |
|---|---|---|
| [HTTP API](#1-http-api-recommended) | almost always; any language | psud must run |
| [`libpsu`](#2-libpsu-in-c-or-c) | your C/C++ program should be the only reader | psud must be stopped |
| [Raw protocol](#3-raw-protocol) | another language or system, no psud | you maintain the code |
| [Simulator](#4-without-the-hardware) | development without a PSU | – |

The code is under the MIT licence: keep the licence text when you copy parts of
it. A mention of this repository is appreciated.

## 1. HTTP API (recommended)

Shell:

```bash
curl -fsS --max-time 2 http://127.0.0.1:9187/api/v1/telemetry/latest |
  jq -r 'if .connected and .telemetry then .telemetry.total_power_w else "n/a" end'
```

Python, standard library only:

<!-- example: api.py -->
```python
import json
import urllib.request

API = "http://127.0.0.1:9187/api/v1"
HARD_QUALITY_ERROR = 11  # out of range | not finite | protocol error


def read_psu(api=API):
    """Return the latest good sample or None."""
    with urllib.request.urlopen(api + "/telemetry/latest", timeout=2) as response:
        data = json.load(response)
    sample = data.get("telemetry")
    if not data.get("connected") or sample is None:
        return None
    if sample.get("quality", 0) & HARD_QUALITY_ERROR:
        return None
    return sample


if __name__ == "__main__":
    sample = read_psu()
    if sample is None:
        print("no valid reading")
    else:
        print("%.0f W, %.1f C, 12 V rail: %.2f V" % (
            sample["total_power_w"], sample["temperature_c"],
            sample["rails"]["12v"]["voltage_v"]))
```

Useful endpoints for typical projects:

| Goal | Endpoint |
|---|---|
| panel indicator, Grafana/Prometheus exporter, Home Assistant sensor | `/telemetry/latest`, `/health` |
| energy cost | `/energy/today`, `/energy/history?days=31` |
| charts | `/telemetry/aggregate?fields=total_power_w&max_points=500` |
| data analysis | `/export?format=csv&resolution=1m` |
| alerts | `/events?active=1` |
| energy used by a benchmark | `POST /sessions/start`, `/sessions/stop`, then `/sessions/{id}` |

Rules for a well-behaved client: a timeout on every request, at most one `latest`
per second, `null` means missing, and `Host` must be `127.0.0.1` or `localhost`.
Complete reference: [HTTP_API.md](../docs/HTTP_API.md).

A program on another machine or in a container should reach the API through an
SSH tunnel or a local exporter, not by exposing port 9187.

## 2. `libpsu` in C or C++

```bash
sudo systemctl stop psud          # the USB interface has one owner
cc -std=c17 example.c -lpsu -o example
```

A complete example is in [LIBPSU.md](../docs/LIBPSU.md#example). Your program
needs access to the USB node: run it as a user in the group `psud`, or adapt the
udev rule.

To embed the library without installing it, compile these files into your
project (they need only libusb-1.0): `src/psu.c`, `src/psu_model.c`,
`src/psu_validate.c`, `src/transport_usb.c`, `src/transport_replay.c`, with
`-Iinclude -Isrc -lusb-1.0 -lm` and `-D_POSIX_C_SOURCE=200809L` if your compiler flags hide
POSIX functions.

## 3. Raw protocol

Enough to write a reader in any language:

1. Open USB device `0db0:c9eb`, interface 0.
2. Handshake: send 64 bytes `FA 51 00 …`, read 64 bytes. The reply starts with
   `FA 51`.
3. Every second or slower: send `51 E0 00 …`, read 64 bytes. The reply starts
   with `51 E0`.
4. Decode ten little-endian LINEAR11 words from byte 2.

<!-- example: raw.py -->
```python
import struct

FIELDS = ("voltage_12v", "current_12v", "voltage_5v", "current_5v",
          "voltage_3v3", "current_3v3", "total_power_w",
          "efficiency_percent", "temperature_c", "fan_rpm")


def linear11(word, signed=True):
    exponent = word >> 11
    mantissa = word & 0x7FF
    if exponent > 15:
        exponent -= 32
    if signed and mantissa > 1023:
        mantissa -= 2048
    return mantissa * 2.0 ** exponent


def decode(frame):
    if len(frame) != 64 or frame[:2] != b"\x51\xe0":
        raise ValueError("not a telemetry frame")
    words = struct.unpack_from("<10H", frame, 2)
    return {name: linear11(word, signed=name != "fan_rpm")
            for name, word in zip(FIELDS, words)}


def read_once():
    import hid  # package "hidapi"; stop psud first
    device = hid.device()
    device.open(0x0DB0, 0xC9EB)
    try:
        for command in (b"\xfa\x51", b"\x51\xe0"):
            device.write(b"\x00" + command.ljust(64, b"\x00"))
            frame = bytes(device.read(64, 1000))
            if frame[:2] != command:
                raise IOError("unexpected reply")
        return decode(frame)
    finally:
        device.close()
```

`decode` was checked against frames from the project's simulator. `read_once`
has **not** been run on hardware; psud itself uses libusb. The field layout is a
working hypothesis, see [PROTOCOL_AI1600T.md](../docs/PROTOCOL_AI1600T.md).

Send nothing other than these two commands.

## 4. Without the hardware

```bash
make -C libpsu-psud
cd libpsu-psud
LD_LIBRARY_PATH=build build/psud --simulate tests/fixtures/synthetic/load-ramp.txt \
  --database /tmp/psud-sim.db --port 19187 --log-stderr
```

Point your client to port 19187. Other scenarios play disconnects, timeouts and
bad values: [TESTING.md](../docs/TESTING.md).
