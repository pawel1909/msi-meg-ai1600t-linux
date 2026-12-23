#pragma once

// Local GUI (not daemon) settings in an INI file:
//   $XDG_CONFIG_HOME/msipsumonitor/settings.ini (default ~/.config/...).
// No file = default values. Unknown keys are
// ignored, bad values replaced by defaults with a warning.
// The PSU_API_URL variable takes precedence over the address in the file.

#include <string>
#include <string_view>
#include <vector>

struct GuiSettings
{
    std::string language = "en";          // pl, en
    bool autoScale = true;                // skala z glfwGetWindowContentScale
    float manualScale = 1.0F;             // 0.75-3.0
    std::string theme = "dark";           // dark, light
    int defaultRangeIndex = 2;            // Overview chart range (0-8), 2 = 15 min
    std::string apiUrl = "http://127.0.0.1:9187";
};

struct SettingsLoadResult
{
    GuiSettings settings;
    bool fileFound = false;
    std::vector<std::string> warnings;    // np. "line 3: invalid scale"
};

inline constexpr float MinimumScale = 0.75F;
inline constexpr float MaximumScale = 3.0F;
inline constexpr int RangeCount = 9;

[[nodiscard]] bool IsValidApiUrl(std::string_view url);
[[nodiscard]] SettingsLoadResult ParseSettings(std::string_view text);
[[nodiscard]] std::string SerializeSettings(const GuiSettings& settings);
[[nodiscard]] std::string DefaultSettingsPath();
[[nodiscard]] SettingsLoadResult LoadSettings(const std::string& path);
// Atomic write (temporary file + rename), creates the directory.
[[nodiscard]] bool SaveSettings(const std::string& path, const GuiSettings& settings,
                                std::string& error);
