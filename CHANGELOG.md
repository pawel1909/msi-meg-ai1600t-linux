# Changelog

Versions before the first public release were developed privately; this is a
summary of the psud/libpsu/psuctl line.

## 1.9.0 – first public release

- Fully English code, messages and documentation; English is the default GUI
  language, Polish remains optional.
- psud reads `/etc/psud.conf` (`key = value`, `--check-config`), configurable
  time zone, `Type=notify` service with a watchdog and system call filter.
- Installer with backups, configuration check and rollback; uninstaller;
  PKGBUILD.
- MsiPsuMonitor 2.2.0: single instance, `msipsumonitor://` URLs, autostart.
- Plasma widget 2.1.0: notifications, active events, session button.

## Earlier

- 1.8.0 – measurement sessions, Sessions view.
- 1.7.0 – events and anomalies, `rules.conf`.
- 1.6.0 – analytics endpoints.
- 1.5.0 – aggregates, streaming export, optional retention.
- 1.4.0 – `/health`, `/diagnostics`, `psuctl`, `Host` header check.
- 1.3.0 – quality flags, simulator, frame capture, non-blocking API.
- 1.2.0 – libpsu, psud, SQLite history, energy, GUI and widget.
