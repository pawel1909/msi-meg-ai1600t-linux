# Testing and the simulator

## Trying it without a PSU

```bash
make -C libpsu-psud
cd libpsu-psud
LD_LIBRARY_PATH=build build/psud \
  --simulate tests/fixtures/synthetic/load-ramp.txt \
  --database /tmp/psud-sim.db --port 19187 --log-stderr
```

In another terminal:

```bash
curl -s http://127.0.0.1:19187/api/v1/telemetry/latest | jq
libpsu-psud/build/psuctl --port 19187 status
PSU_API_URL=http://127.0.0.1:19187 msipsumonitor/build-release/msipsumonitor
```

Everything is marked `simulated` and cannot be mixed with a hardware database.

### Scenario format

One directive per line, `#` starts a comment, playback loops.

| Directive | Effect |
|---|---|
| `handshake HEX` | response to `FA 51` |
| `frame HEX` | raw response to `51 E0` (up to 64 bytes) |
| `values P=… EFF=… T=… V12=… I12=… V5=… I5=… V33=… I33=… FAN=…` | frame encoded with layout A |
| `repeat N` | repeats the previous step |
| `timeout`, `late`, `nak`, `garbage` | communication problems |
| `disconnect MS` | the device disappears for MS milliseconds |

Examples: `libpsu-psud/tests/fixtures/synthetic/`. Frames from a real PSU can be
replayed too ([DIAGNOSTICS.md](DIAGNOSTICS.md)).

## All tests

```bash
sh scripts/test-all.sh           # everything, no installation, no sudo
sh scripts/test-all.sh --quick   # C build and tests, scripts, metadata
```

| Step | Checks |
|---|---|
| 1 | C build with `-Wall -Wextra -Werror -pedantic` and unit tests |
| 2, 3 | the same with `-DNDEBUG` and with ASan + UBSan |
| 4 | GUI build and CTest |
| 5–7 | shell syntax, widget metadata, `.desktop` file |
| 8 | `MANIFEST.sha256` (run `scripts/make-manifest.sh` after changes) |
| 9 | integration tests: a real psud on the simulator |
| 10 | widget: QML/JS tests, translations, stand-ins for Plasma |
| 11 | screenshots of all views under Xvfb (a person judges the look) |
| 12 | install → upgrade → rollback → uninstall in a temporary directory |

Missing optional tools give SKIP. `REF_PSUD`, `REF_PSUD_14`, `REF_PSUD_16` and
`REF_PSUD_17` may point to older psud binaries for backward compatibility tests;
those binaries are not part of this repository.

Simulator tests check the behaviour of the software. They do **not** prove that
the frame layout is right.

## Writing tests

- C: one program per test in `libpsu-psud/tests/` plus a Makefile rule. Use
  `TEST_CHECK`, not `assert()`, which disappears with `-DNDEBUG`.
- No dependence on the current second, the network or a USB device.
- `test_api_compat` compares responses with recordings from version 1.2.0. Do not
  record them again from new code; that would defeat the test.

## Checks on real hardware

The project was used on Arch Linux with a real MEG Ai1600T, where
`psuctl diagnose` reported no warnings or errors. Not verified on hardware: the
meaning of every frame field, `--usb-drain`/`--usb-retry` and
`DevicePolicy=closed`.
