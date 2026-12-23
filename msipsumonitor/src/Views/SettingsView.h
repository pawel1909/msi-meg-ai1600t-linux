#pragma once

// Settings view - local GUI settings (language, scale, theme, default
// range, API address) and read-only psud settings.

#include "Core/ApiClient.h"

#include <array>
#include <cstdint>
#include <string>

struct AppContext;

class SettingsView
{
public:
    explicit SettingsView(AppContext& context);
    void Draw();

private:
    void DrawDaemonSettings();

    AppContext& context_;
    std::array<char, 257> apiUrl_{};
    bool apiUrlInvalid_ = false;
    float pendingScale_ = 1.0F;
    bool daemonRequested_ = false;
    std::uint64_t storageRevision_ = 0;
    std::uint64_t rulesRevision_ = 0;
    ApiResponse storage_;
    ApiResponse rules_;
    // Autostart (state = presence of the file in ~/.config/autostart).
    std::string autostartPath_;
    bool autostart_ = false;
    std::string autostartError_;
};
