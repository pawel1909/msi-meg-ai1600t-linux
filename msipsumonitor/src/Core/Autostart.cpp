#include "Core/Autostart.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>

#include <unistd.h>

std::string AutostartPath()
{
    const char* configHome = std::getenv("XDG_CONFIG_HOME");
    std::string base;
    if (configHome != nullptr && configHome[0] == '/')
        base = configHome;
    else
    {
        const char* home = std::getenv("HOME");
        base = std::string(home != nullptr ? home : "") + "/.config";
    }
    return base + "/autostart/io.github.pawel.msipsumonitor.desktop";
}

std::string AutostartDesktopEntry()
{
    return "[Desktop Entry]\n"
           "Type=Application\n"
           "Name=MSI PSU Monitor\n"
           "Name[pl]=Monitor zasilacza MSI\n"
           "Comment=Start MSI PSU Monitor minimized after login\n"
           "Comment[pl]=Uruchamia Monitor zasilacza MSI zminimalizowany po zalogowaniu\n"
           "Exec=msipsumonitor --minimized\n"
           "TryExec=msipsumonitor\n"
           "Icon=io.github.pawel.msipsumonitor\n"
           "Terminal=false\n"
           "X-GNOME-Autostart-enabled=true\n"
           "X-MsiPsuMonitor-Autostart=true\n";
}

bool IsAutostartEnabled(const std::string& path)
{
    std::error_code code;
    return std::filesystem::is_regular_file(path, code);
}

bool EnableAutostart(const std::string& path, std::string& error)
{
    std::error_code code;
    const std::filesystem::path target(path);
    std::filesystem::create_directories(target.parent_path(), code);
    if (code)
    {
        error = target.parent_path().string() + ": " + code.message();
        return false;
    }
    const std::string temporary = path + ".tmp" + std::to_string(::getpid());
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << AutostartDesktopEntry();
        out.flush();
        if (!out)
        {
            error = temporary + ": write failed";
            std::filesystem::remove(temporary, code);
            return false;
        }
    }
    if (std::rename(temporary.c_str(), path.c_str()) != 0)
    {
        error = path + ": " + std::strerror(errno);
        std::filesystem::remove(temporary, code);
        return false;
    }
    return true;
}

bool DisableAutostart(const std::string& path, std::string& error)
{
    std::error_code code;
    std::filesystem::remove(path, code);
    if (code)
    {
        error = path + ": " + code.message();
        return false;
    }
    return true;
}
