# Porting

> Only **Arch Linux** (x86_64, KDE Plasma 6) was tested. Everything below is
> derived from the code and has **not** been tried. If you get it working
> somewhere, please open an issue or pull request with the details.

## How much work is it?

| Target | Expected effort | Main work |
|---|---|---|
| Arch derivatives (EndeavourOS, CachyOS, Manjaro) | none to small | package names are the same |
| Debian/Ubuntu, Fedora, openSUSE | small | package names, library directory, versions of Plasma/GLFW |
| distribution without systemd | small to medium | service file, user and group creation |
| NixOS or other immutable systems | medium | packaging; no writing to `/usr` |
| GNOME, Xfce, Sway, Hyprland… | small | everything but the widget works without Plasma |
| ARM64 Linux | small | plain C/C++; untested |
| FreeBSD | medium | event loop, USB permissions, service |
| Windows, macOS | large | daemon loop, service, desktop integration |
| another MSI PSU | medium | protocol verification on that model |

The portable parts are the protocol, `libpsu` and every HTTP client. The Linux
specific part is mostly `psud`'s main loop and the system integration.

## Recommended order

1. **Build and run the simulator** ([TESTING.md](../docs/TESTING.md)). It needs no
   PSU and no root and shows whether the code itself works on the system.
2. **Run psud by hand with the real PSU** on a temporary database:

   ```bash
   cd libpsu-psud
   LD_LIBRARY_PATH=build build/psud --database /tmp/psud.db --port 19187 --log-stderr
   ```

   If it reports missing permissions, install the udev rule rather than using
   root.
3. **Install the service**, then check with `psuctl diagnose`.
4. **Add the desktop parts.**

## Another Linux distribution

Dependencies by role (the package names other than Arch are a starting point;
check them in your distribution):

| Role | Arch | Debian/Ubuntu | Fedora |
|---|---|---|---|
| compiler, make, pkg-config | `base-devel` | `build-essential pkg-config` | `gcc gcc-c++ make pkgconf-pkg-config` |
| CMake | `cmake` | `cmake` | `cmake` |
| USB | `libusb` | `libusb-1.0-0-dev` | `libusb1-devel` |
| SQLite | `sqlite` | `libsqlite3-dev sqlite3` | `sqlite-devel sqlite` |
| window, OpenGL | `glfw libglvnd` | `libglfw3-dev libgl-dev` | `glfw-devel mesa-libGL-devel` |
| HTTP client | `curl` | `libcurl4-openssl-dev` | `libcurl-devel` |
| JSON | `nlohmann-json` | `nlohmann-json3-dev` | `json-devel` |

Development and automated tests also ran in an Ubuntu 24.04 container on the
simulator. That covers building and logic only: no PSU, no systemd service and no
Plasma session were involved, so it is not a tested platform.

Things to check:

- **Library directory.** The Makefile installs to `$(PREFIX)/lib`. Systems that
  use `/usr/lib64` or multiarch paths need `libpsu.so*` moved (lines after
  `install:` in `libpsu-psud/Makefile`), and the scripts and `psuctl diagnose`
  look for `/usr/lib/libpsu.so.1`.
- **`/usr` versus `/usr/local`.** The unit has a fixed `/usr/bin/psud`.
- **sysusers and udev** paths are the usual systemd ones.
- **SELinux/AppArmor** were never considered.
- **Older systemd** may not know every hardening option in `psud.service`;
  unknown ones are ignored with a warning. If USB access fails only as a service,
  relax them one at a time in a drop-in.
- **Package.** Use [`packaging/arch/PKGBUILD`](../packaging/arch/PKGBUILD) as the
  recipe for a `.deb` or `.rpm`; it lists the build, test and install steps.
- `install-system-components.sh` is not Arch-only by design (pacman is used only
  if present), but was only run on Arch.

### Without systemd

psud works without systemd: `sd_notify` does nothing when `NOTIFY_SOCKET` is not
set. You need to:

- create the user and group `psud` and the directory `/var/lib/psud` (owner
  `psud`, mode 750);
- install the udev rule (or the equivalent for `mdev`/`eudev`);
- write a service that runs `psud --config /etc/psud.conf` as `psud`, in the
  foreground, and restarts it on failure;
- expect systemd related warnings in `psuctl diagnose`.

Logs go to syslog; `--log-stderr` copies them to stderr.

## Another desktop

The daemon, `psuctl` and MsiPsuMonitor do not need KDE. Skip
`install-user-widget.sh`. For a panel indicator elsewhere, poll the API, e.g.
Waybar:

```json
"custom/psu": {
  "exec": "curl -fsS --max-time 2 http://127.0.0.1:9187/api/v1/telemetry/latest | jq -r 'if .connected then \"\\(.telemetry.total_power_w|round) W\" else \"-- W\" end'",
  "interval": 2
}
```

For GNOME or another JavaScript environment, reuse `ApiClient.js` and
`Notifier.js`; they have no Qt dependency.

## Another operating system

Linux-only interfaces to replace:

| Where | Uses | Alternatives |
|---|---|---|
| `src/psud.c` | `epoll`, `timerfd`, `signalfd` | `kqueue`, libuv, or a simple thread with a sleep |
| `src/http.c` | `epoll` | `poll`, `kqueue`, or an HTTP library |
| `src/transport_usb.c` | libusb (portable) | on Windows and macOS the HID driver owns the device: use **hidapi** |
| `src/api_diag.c` | `/sys/bus/usb` | drop the check |
| `src/sd_notify.c` | systemd | drop |
| `Core/SingleInstance.cpp`, `Autostart.cpp` | `flock`, `AF_UNIX`, XDG | native equivalents or `--new-instance` behaviour |

The cleanest route is a new transport next to `transport_usb.c`: implement
`exchange`, `drain` and `close` from `src/psu_transport.h`. Everything above it
stays unchanged. With hidapi remember that `hid_write` expects a report id byte
in front (0 for an unnumbered report), so 65 bytes are sent.

For Windows it may be simpler to write a small native service that serves the
same JSON as `/api/v1/telemetry/latest`; the GUI then only needs an address.

## Another PSU model

**Never experiment with write commands on a power supply.** Only `FA 51` and
`51 E0` are known to be harmless reads on the Ai1600T; even they are an assumption
on other models.

1. Find the device: `lsusb`, then `lsusb -v -d VID:PID`. Compare interface 0, the
   endpoints (`0x02` OUT, `0x81` IN, interrupt) and the 64-byte report size. If
   they differ, stop: it is another protocol.
2. Look for existing knowledge, such as Linux hwmon drivers or patches for the
   MEG Ai series, before sending anything.
3. Add a row to `src/psu_model.c`, change the VID/PID and the udev rule. The full
   list of places: [KEY_FILES.md](KEY_FILES.md#where-is-psu-model-specific-data).
4. Capture frames at idle and under load and run `tools/analyze-capture.py`
   ([procedure](../docs/PROTOCOL_AI1600T.md#verifying-the-layout-with-your-own-psu)).
   Older MSI models may use the longer layout B.
5. Compare with MSI Center or a power meter.
6. Only then change the decoder in `src/psu.c`, keep the Ai1600T layout selectable
   per model, and add a test vector to `tests/test_decode.c`.
7. Adjust the rated power (`AN_RATED_POWER_W`, rule `power_high`) and texts.

For a PSU of another brand, keep `psud` and its clients, and write a new protocol
file that fills `psu_telemetry_t`.

## Checklist before you say "it works on X"

- [ ] `make -C libpsu-psud test` and `ctest` pass
- [ ] `make -C libpsu-psud test-integration` passes
- [ ] `psuctl diagnose` shows no ERROR with the real PSU
- [ ] readings are plausible at idle and under load
- [ ] the service survives unplugging the USB cable, sleep and reboot
- [ ] psud does not run as root and the API listens on `127.0.0.1` only
- [ ] the documentation names the distribution, version and what was not tested
