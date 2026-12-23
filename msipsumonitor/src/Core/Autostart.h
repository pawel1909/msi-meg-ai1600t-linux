#pragma once

// Optional MsiPsuMonitor autostart at login (XDG Autostart).
// The switch in Settings creates or deletes the file
//   $XDG_CONFIG_HOME/autostart/io.github.pawel.msipsumonitor.desktop
// (~/.config/autostart/... by default). State = presence of the file; nothing
// is stored in settings.ini. The application starts minimised
// (--minimized); if it is already running, the second instance just exits.

#include <string>

[[nodiscard]] std::string AutostartPath();
[[nodiscard]] std::string AutostartDesktopEntry();
[[nodiscard]] bool IsAutostartEnabled(const std::string& path);
// Atomic write (temporary file + rename), creates the autostart directory.
[[nodiscard]] bool EnableAutostart(const std::string& path, std::string& error);
// Missing file = success.
[[nodiscard]] bool DisableAutostart(const std::string& path, std::string& error);
