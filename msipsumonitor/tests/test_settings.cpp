// GUI settings file - defaults, bad values, write and read.
#include "Core/Settings.h"
#include "test_check.h"

#include <cstdlib>
#include <string>
#include <unistd.h>

int main()
{
    // Empty file = default behaviour.
    SettingsLoadResult result = ParseSettings("");
    CHECK(result.settings.language == "en" && result.settings.autoScale);
    CHECK(result.settings.apiUrl == "http://127.0.0.1:9187");
    CHECK(result.settings.defaultRangeIndex == 2 && result.warnings.empty());

    result = ParseSettings("# komentarz\n[gui]\nlanguage = en\nauto_scale = false\nscale = 1.5\n"
                           "theme = light\ndefault_range = 6\napi_url = http://127.0.0.1:9190\n"
                           "future_key = 1\r\n");
    CHECK(result.warnings.empty());
    CHECK(result.settings.language == "en" && !result.settings.autoScale);
    CHECK(result.settings.manualScale > 1.49F && result.settings.manualScale < 1.51F);
    CHECK(result.settings.theme == "light" && result.settings.defaultRangeIndex == 6);
    CHECK(result.settings.apiUrl == "http://127.0.0.1:9190");

    // Bad values: defaults + a warning with the line number, the rest works.
    result = ParseSettings("language = de\nscale = 9\nscale = abc\ndefault_range = 9\n"
                           "api_url = ftp://x\ntheme = blue\nauto_scale = maybe\nbroken line\n"
                           "theme = light\n");
    CHECK(result.warnings.size() == 8U);
    CHECK(result.warnings[0].rfind("line 1:", 0) == 0);
    CHECK(result.settings.language == "en" && result.settings.manualScale == 1.0F);
    CHECK(result.settings.apiUrl == "http://127.0.0.1:9187" && result.settings.theme == "light");

    CHECK(IsValidApiUrl("http://127.0.0.1:9187"));
    CHECK(IsValidApiUrl("https://psu.example"));
    CHECK(!IsValidApiUrl("http://"));
    CHECK(!IsValidApiUrl("http:///x"));
    CHECK(!IsValidApiUrl("http://a b"));
    CHECK(!IsValidApiUrl("file:///etc/passwd"));

    // Write (creating the directory) and read - the same result.
    char directory[] = "/tmp/msipsu-settings-XXXXXX";
    CHECK(mkdtemp(directory) != nullptr);
    const std::string path = std::string(directory) + "/sub/msipsumonitor/settings.ini";
    GuiSettings settings;
    settings.language = "en";
    settings.autoScale = false;
    settings.manualScale = 2.25F;
    settings.defaultRangeIndex = 4;
    std::string error;
    CHECK(SaveSettings(path, settings, error));
    result = LoadSettings(path);
    CHECK(result.fileFound && result.warnings.empty());
    CHECK(result.settings.language == "en" && !result.settings.autoScale);
    CHECK(result.settings.manualScale == 2.25F && result.settings.defaultRangeIndex == 4);
    CHECK(!LoadSettings(std::string(directory) + "/missing.ini").fileFound);

    setenv("XDG_CONFIG_HOME", "/tmp/xdg", 1);
    CHECK(DefaultSettingsPath() == "/tmp/xdg/msipsumonitor/settings.ini");
    setenv("XDG_CONFIG_HOME", "relative", 1);           // invalid → HOME
    setenv("HOME", "/home/u", 1);
    CHECK(DefaultSettingsPath() == "/home/u/.config/msipsumonitor/settings.ini");
    const std::string command = std::string("rm -rf ") + directory;
    CHECK(std::system(command.c_str()) == 0);
    return 0;
}
