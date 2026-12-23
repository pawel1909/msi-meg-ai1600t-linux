# libpsu, psud and psuctl

- `libpsu.so.1` – USB communication and decoding ([docs](../docs/LIBPSU.md))
- `psud` – daemon: sampling, SQLite, events, HTTP API
  ([docs](../docs/PSUD_AND_DATABASE.md))
- `psuctl` – command line client ([docs](../docs/DIAGNOSTICS.md))

C17; needs libusb-1.0, SQLite 3 and `pkg-config`.

```bash
make            # build/
make test       # unit tests, no PSU needed
make test-integration
sudo make install PREFIX=/usr SYSCONFDIR=/etc    # see ../docs/INSTALLATION_ARCH.md
```

| Directory | Content |
|---|---|
| `include/` | public header `psu.h` |
| `src/` | library and daemon |
| `tools/` | `psuctl`, JSON reader, `analyze-capture.py` |
| `config/` | templates of `psud.conf` and `rules.conf` |
| `packaging/` | systemd unit, sysusers, udev rule |
| `tests/` | unit and integration tests, simulator scenarios |
