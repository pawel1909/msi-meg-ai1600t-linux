# Installation on Arch Linux

> **Tested only on Arch Linux** (x86_64) with KDE Plasma 6 and a real MSI MEG
> Ai1600T. It has not been tested on any other distribution. Notes for other
> systems: [`../for-developers/PORTING.md`](../for-developers/PORTING.md).

Run all commands in the project directory. Steps without `sudo` must be run as
your normal user, because the Plasma session and GUI settings belong to it.

## 1. Requirements

```bash
lsusb -d 0db0:c9eb        # must print one line
```

If it prints nothing, check the USB cable between the PSU and the motherboard
header.

```bash
sudo pacman -S --needed git base-devel cmake libusb sqlite glfw curl \
  nlohmann-json plasma-workspace xdg-utils desktop-file-utils jq
```

`plasma-workspace` is needed only for the widget and `jq` only for the examples.
For the full test suite add `qt6-declarative gettext python xorg-server-xvfb`.

## 2. Install (method A: scripts, recommended)

```bash
git clone https://github.com/pawel1909/msi-meg-ai1600t-linux.git
cd msi-meg-ai1600t-linux

./scripts/build-all.sh                          # 1. build and test, no sudo
sudo ./scripts/install-system-components.sh     # 2. daemon, CLI, GUI
./scripts/install-user-widget.sh                # 3. Plasma widget, no sudo
./scripts/verify-installation.sh                # 4. check (psuctl diagnose)
```

Add the widget: right-click the panel → edit mode → **Add widgets** → **MSI PSU
Power**. Start the application with `msipsumonitor` or as **MSI PSU Monitor**
from the menu.

No Plasma? Skip step 3; the daemon, `psuctl` and the GUI do not need it. The
widget check in step 4 is then an expected warning.

What step 2 does:

1. compares the new and the installed version; refuses to work when psud comes
   from a pacman package;
2. backs up every file it will overwrite to `/var/backups/msipsusuite/<time>/`;
3. keeps an existing `/etc/psud.conf` and lets the **new** psud validate it
   before anything is changed;
4. copies the files and creates the `psud` user, udev rule and service;
5. enables and restarts `psud.service` and checks the API.

Options: `--db-backup` (copy the database first), `--no-restart`.

## 3. Install (method B: pacman package)

```bash
cd packaging/arch
makepkg -si
sudo systemctl enable --now psud.service
kpackagetool6 --type Plasma/Applet --install \
  /usr/share/msipsusuite/widget/io.github.pawel.msipsumonitor.power
xdg-mime default io.github.pawel.msipsumonitor.desktop x-scheme-handler/msipsumonitor
psuctl diagnose
```

The PKGBUILD builds from this directory; it is not in the AUR. Use **one**
method: the scripts refuse to overwrite a package, and pacman reports file
conflicts with a script installation. Remove the other one first (data stays).

## 4. Upgrade

```bash
git pull
./scripts/build-all.sh
sudo ./scripts/install-system-components.sh --db-backup
./scripts/install-user-widget.sh
```

Database, configuration, rules and GUI settings are kept. If the panel still
shows the old widget:
`systemctl --user restart plasma-plasmashell.service`.

With the package: `git pull && cd packaging/arch && makepkg -sif`.

## 5. Rolling back an upgrade

```bash
ls /var/backups/msipsusuite/
sudo sh ./scripts/restore-installation.sh /var/backups/msipsusuite/<time>
```

The database is not rolled back; migrations only add tables, and older versions
can read it.

## 6. Uninstall

```bash
# remove the widget from the panel first
sh ./scripts/uninstall-user-widget.sh        # widget, URL handler, autostart
sudo sh ./scripts/uninstall.sh --dry-run     # list only
sudo sh ./scripts/uninstall.sh               # programs; data and configuration stay
```

| Option | Effect |
|---|---|
| `--purge-config` | also removes `/etc/psud.conf` and `/etc/psud.d/` |
| `--purge-data` | also removes the **database** and the `psud` user; asks you to type `DELETE` and makes a last backup unless `--no-final-backup` |
| `--yes-delete-data` | confirms `--purge-data` without asking |

The script is also installed as `/usr/share/msipsusuite/uninstall.sh`. Package:
`sudo pacman -R msipsusuite`.

## 7. Installed files

| Item | Location |
|---|---|
| programs | `/usr/bin/psud`, `/usr/bin/psuctl`, `/usr/bin/msipsumonitor` |
| library, header | `/usr/lib/libpsu.so.1*`, `/usr/include/psu.h` |
| service, user, udev | `/usr/lib/systemd/system/psud.service`, `/usr/lib/sysusers.d/psud.conf`, `/usr/lib/udev/rules.d/99-msi-psu.rules` |
| configuration | `/etc/psud.conf`, `/etc/psud.d/rules.conf` |
| database | `/var/lib/psud/telemetry.db` |
| desktop | `/usr/share/applications/io.github.pawel.msipsumonitor.desktop`, icons |
| per user | `~/.local/share/plasma/plasmoids/io.github.pawel.msipsumonitor.power/`, `~/.config/msipsumonitor/settings.ini` |

## 8. Manual build

```bash
make -C libpsu-psud && make -C libpsu-psud test
cmake -S msipsumonitor -B msipsumonitor/build-release \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build msipsumonitor/build-release -j"$(nproc)"
sudo make -C libpsu-psud install      # keeps an existing /etc/psud.conf
sudo cmake --install msipsumonitor/build-release
sudo systemd-sysusers && sudo ldconfig && sudo udevadm control --reload-rules
sudo udevadm trigger --subsystem-match=usb
sudo systemctl daemon-reload && sudo systemctl enable --now psud
```

To try everything without a PSU and without installing, use the simulator:
[TESTING.md](TESTING.md).
