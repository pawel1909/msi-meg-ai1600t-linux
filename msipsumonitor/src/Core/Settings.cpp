#include "Core/Settings.h"

#include "Core/Export.h"

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

namespace
{
std::string_view Trim(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
        text.remove_suffix(1);
    return text;
}

bool ParseBool(std::string_view value, bool& output)
{
    if (value == "true" || value == "yes" || value == "1" || value == "on")
        output = true;
    else if (value == "false" || value == "no" || value == "0" || value == "off")
        output = false;
    else
        return false;
    return true;
}

void MakeDirectories(const std::string& path)
{
    for (std::size_t position = 1; position < path.size(); ++position)
    {
        if (path[position] != '/')
            continue;
        const std::string prefix = path.substr(0, position);
        ::mkdir(prefix.c_str(), 0700);
    }
}
} // namespace

bool IsValidApiUrl(std::string_view url)
{
    if (url.size() > 256 || url.find_first_of("\r\n\t ") != std::string_view::npos)
        return false;
    std::string_view rest;
    if (url.rfind("http://", 0) == 0)
        rest = url.substr(7);
    else if (url.rfind("https://", 0) == 0)
        rest = url.substr(8);
    else
        return false;
    return !rest.empty() && rest.front() != '/';
}

SettingsLoadResult ParseSettings(std::string_view text)
{
    SettingsLoadResult result;
    GuiSettings& settings = result.settings;
    std::size_t lineNumber = 0;
    while (!text.empty())
    {
        const std::size_t end = text.find('\n');
        std::string_view line = Trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        ++lineNumber;
        if (line.empty() || line.front() == '#' || line.front() == ';' || line.front() == '[')
            continue;
        const std::size_t equals = line.find('=');
        const std::string prefix = "line " + std::to_string(lineNumber) + ": ";
        if (equals == std::string_view::npos)
        {
            result.warnings.push_back(prefix + "expected key = value");
            continue;
        }
        const std::string_view key = Trim(line.substr(0, equals));
        const std::string_view value = Trim(line.substr(equals + 1));
        if (key == "language")
        {
            if (value == "pl" || value == "en")
                settings.language = std::string(value);
            else
                result.warnings.push_back(prefix + "language must be pl or en");
        }
        else if (key == "auto_scale")
        {
            if (!ParseBool(value, settings.autoScale))
                result.warnings.push_back(prefix + "auto_scale must be true or false");
        }
        else if (key == "scale")
        {
            const std::string copy(value);
            char* parsedEnd = nullptr;
            errno = 0;
            const double scale = std::strtod(copy.c_str(), &parsedEnd);
            if (copy.empty() || parsedEnd == nullptr || *parsedEnd != '\0' || errno != 0 ||
                !std::isfinite(scale) || scale < MinimumScale || scale > MaximumScale)
                result.warnings.push_back(prefix + "scale must be 0.75-3.0");
            else
                settings.manualScale = static_cast<float>(scale);
        }
        else if (key == "theme")
        {
            if (value == "dark" || value == "light")
                settings.theme = std::string(value);
            else
                result.warnings.push_back(prefix + "theme must be dark or light");
        }
        else if (key == "default_range")
        {
            int index = -1;
            const auto [pointer, error] = std::from_chars(value.data(), value.data() + value.size(), index);
            if (error != std::errc() || pointer != value.data() + value.size() ||
                index < 0 || index >= RangeCount)
                result.warnings.push_back(prefix + "default_range must be 0-8");
            else
                settings.defaultRangeIndex = index;
        }
        else if (key == "api_url")
        {
            if (IsValidApiUrl(value))
                settings.apiUrl = std::string(value);
            else
                result.warnings.push_back(prefix + "api_url must start with http:// or https://");
        }
        // Unknown keys: ignored (compatibility with future versions).
    }
    return result;
}

std::string SerializeSettings(const GuiSettings& settings)
{
    char scale[32];
    std::snprintf(scale, sizeof scale, "%.2f", static_cast<double>(settings.manualScale));
    std::ostringstream output;
    output << "# MsiPsuMonitor - GUI settings (written by the application)\n"
           << "# psud daemon settings are in /etc/psud.conf, not here.\n"
           << "language = " << settings.language << '\n'
           << "auto_scale = " << (settings.autoScale ? "true" : "false") << '\n'
           << "scale = " << scale << '\n'
           << "theme = " << settings.theme << '\n'
           << "default_range = " << settings.defaultRangeIndex << '\n'
           << "api_url = " << settings.apiUrl << '\n';
    return output.str();
}

std::string DefaultSettingsPath()
{
    const char* configHome = std::getenv("XDG_CONFIG_HOME");
    std::string base;
    if (configHome != nullptr && configHome[0] == '/')
        base = configHome;
    else
    {
        const char* home = std::getenv("HOME");
        base = std::string(home != nullptr && home[0] != '\0' ? home : "/tmp") + "/.config";
    }
    return base + "/msipsumonitor/settings.ini";
}

SettingsLoadResult LoadSettings(const std::string& path)
{
    std::ifstream input(path);
    if (!input)
        return SettingsLoadResult{};
    std::ostringstream content;
    content << input.rdbuf();
    std::string text = content.str();
    if (text.size() > 64U * 1024U)
        text.resize(64U * 1024U);
    SettingsLoadResult result = ParseSettings(text);
    result.fileFound = true;
    return result;
}

bool SaveSettings(const std::string& path, const GuiSettings& settings, std::string& error)
{
    MakeDirectories(path);
    return Export::WriteTextFile(path, SerializeSettings(settings), error);
}
