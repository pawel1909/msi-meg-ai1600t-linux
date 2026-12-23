#pragma once

// Launch arguments from the .desktop file and the Plasma widget.
//
// io.github.pawel.msipsumonitor.desktop has "Exec=msipsumonitor %u",
// so a click on the widget (msipsumonitor://launch) passes the URL as an argument.
// Supported:
//   msipsumonitor://launch          show the window
//   msipsumonitor://view/<view>     show the window with a view, e.g. view/events
//   msipsumonitor:// , msipsumonitor:  same as launch
// Any other or damaged URL does not block the start: a warning + launch.
// Autostart and .desktop files - Core/Autostart.h.

#include <string>
#include <string_view>

struct LaunchRequest
{
    bool isUrl = false;       // the argument was a msipsumonitor: URL
    std::string view;         // empty = do not change the view
    std::string warning;      // niepusty = URL nierozpoznany (start i tak)
};

// true when the argument looks like a msipsumonitor scheme URL (the scheme is
// case-insensitive).
[[nodiscard]] bool IsLaunchUrl(std::string_view argument);
[[nodiscard]] LaunchRequest ParseLaunchUrl(std::string_view url);

// Command for the running instance (SingleInstance): "show" or
// "view <view>".
[[nodiscard]] std::string LaunchMessage(const std::string& view);
