#pragma once

// Shared context of the views (API clients, GUI settings, PNG capture
// requests). Created in main.cpp, passed by reference.

#include "Core/Settings.h"
#include "imgui.h"

#include <string>
#include <vector>

class PSU;
class ApiClient;

struct CaptureRequest
{
    bool pending = false;
    ImVec2 minimum;          // rectangle in logical window pixels
    ImVec2 maximum;
    std::string path;
};

struct AppContext
{
    AppContext(PSU& psuReference, ApiClient& apiReference, GuiSettings& settingsReference)
        : psu(psuReference), api(apiReference), settings(settingsReference)
    {
    }

    PSU& psu;
    ApiClient& api;
    GuiSettings& settings;

    std::string settingsPath;
    bool settingsFileFound = false;
    std::vector<std::string> settingsWarnings;
    std::string settingsSaveError;
    bool apiUrlFromEnvironment = false;
    std::string effectiveApiUrl;

    float monitorScale = 1.0F;      // z glfwGetWindowContentScale
    float effectiveScale = 1.0F;
    bool settingsChanged = false;   // main.cpp applies theme, scale and language, and saves

    CaptureRequest capture;
    std::string captureMessage;     // result of the last capture (path or error)
    bool captureFailed = false;

    const char* guiVersion = "";
};
