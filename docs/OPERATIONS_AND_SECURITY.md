# Operations and security

## Permissions

The daemon runs as the system user `psud`. The udev rule gives the group `psud`
read/write access to the device `0db0:c9eb` only. The GUI and the widget need no
hardware permissions. **Never run psud as root** to work around a permission
problem.

## systemd unit

| Setting | Purpose |
|---|---|
| `Type=notify` | ready only after the database is open and migrated and the API runs; `systemctl status` shows the PSU state |
| `WatchdogSec=30s` | a stuck main loop is killed and restarted; an unplugged PSU does not trigger it |
| `SystemCallFilter=@system-service` | other system calls fail with `EPERM` |
| `NoNewPrivileges`, `ProtectSystem=strict`, `ProtectHome`, `ProtectProc=invisible`, `RestrictNamespaces`, `MemoryDenyWriteExecute`, empty capability set | hardening |
| `StateDirectory=psud` | writable `/var/lib/psud` |
| `RestrictAddressFamilies` with `AF_NETLINK` | libusb needs netlink for udev |
| `IPAddressAllow=localhost`, `IPAddressDeny=any` | no traffic from other computers |
| `DevicePolicy=auto` | with `closed` the service got `PSU unavailable: I/O error` on the tested Arch system although the device node was accessible |

Make local changes in a drop-in (`sudo systemctl edit psud.service`), never in a
full copy of the unit: a copy would hide future updates.

## Network

The API has no login, authentication or TLS. Binding to `127.0.0.1` is part of
the security model:

```bash
ss -ltnp | grep ':9187'       # must show 127.0.0.1:9187
```

Further layers: psud refuses a non-loopback `listen` without
`allow_non_loopback`, foreign `Host` headers get `403` (DNS rebinding), and
session writes have CSRF protection ([SESSIONS.md](SESSIONS.md)). Do not forward
port 9187 on a router. For remote access use an SSH tunnel.

Any local user can read the telemetry, which shows when the computer was in use.
On a shared machine take that into account.

## Logs and monitoring

```bash
systemctl status psud.service --no-pager -l
journalctl -u psud.service -b --no-pager
psuctl health                 # exit code 0/1/2, usable in scripts
psuctl diagnose
```

Repeated failures are logged at most once per 5 minutes, so silence during a long
disconnect does not mean that psud stopped trying.

## Database

Back up with `sudo sh scripts/db-backup.sh`. Tools that read SQLite directly
should open it read-only with a `busy_timeout`; applications should use the API.
Do not delete the `-wal` file. Retention, restore and `VACUUM`:
[DATA_MANAGEMENT.md](DATA_MANAGEMENT.md).

## Recovery

- PSU unplugged: do nothing, psud reconnects by itself.
- psud does not start after a configuration change:
  `psud --config /etc/psud.conf --check-config`.
- Failed upgrade: [INSTALLATION_ARCH.md](INSTALLATION_ARCH.md), section 5.
- More cases: [TROUBLESHOOTING.md](TROUBLESHOOTING.md).
