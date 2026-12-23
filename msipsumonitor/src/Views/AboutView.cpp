#include "Views/AboutView.h"

#include "Core/AppContext.h"
#include "Localization/Loc.h"
#include "PSU.h"
#include "Theme/Theme.h"
#include "imgui.h"

#include <GLFW/glfw3.h>
#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <string>

void AboutView::Draw()
{
    const TelemetrySnapshot snapshot = context_.psu.GetSnapshot();
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.5F);
    ImGui::TextUnformatted("MsiPsuMonitor");
    ImGui::PopFont();
    ImGui::TextDisabled("%s", TR(Ui::TextId::AboutDescription));
    ImGui::Spacing();

    if (ImGui::BeginTable("about", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg))
    {
        const auto row = [](const char* name, const std::string& value) {
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", name);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(value.c_str());
        };
        const auto orMissing = [](const std::string& value) { return value.empty() ? std::string("--") : value; };
        row(TR(Ui::TextId::AboutGui), context_.guiVersion);
        row("psud", orMissing(snapshot.version.daemon));
        row("libpsu", orMissing(snapshot.version.libpsu));
        row(TR(Ui::TextId::AboutApi), snapshot.version.available
                                          ? snapshot.version.apiPath + " rev. " + std::to_string(snapshot.version.apiRevision)
                                          : std::string("--"));
        row(TR(Ui::TextId::AboutSchema), snapshot.version.schemaVersion >= 0
                                             ? std::to_string(snapshot.version.schemaVersion)
                                             : std::string("--"));
        row(TR(Ui::TextId::AboutModel), orMissing(snapshot.version.psuModel));
        row(TR(Ui::TextId::DaemonSource), orMissing(snapshot.version.source));
        row(TR(Ui::TextId::SettingApiUrl), context_.effectiveApiUrl);
        row("App ID", "io.github.pawel.msipsumonitor");
        row("Dear ImGui", IMGUI_VERSION);
        row("GLFW", glfwGetVersionString());
        row("libcurl", curl_version_info(CURLVERSION_NOW)->version);
        row("nlohmann/json", std::to_string(NLOHMANN_JSON_VERSION_MAJOR) + '.' +
                                 std::to_string(NLOHMANN_JSON_VERSION_MINOR) + '.' +
                                 std::to_string(NLOHMANN_JSON_VERSION_PATCH));
        ImGui::EndTable();
    }

    // Content of the former "Information" view (1.2.0).
    ImGui::SeparatorText(TR(Information::TextId::Title));
    ImGui::TextWrapped("%s", TR(Information::TextId::Description));
    ImGui::BulletText("%s", TR(Information::TextId::LatestRefresh));
    ImGui::BulletText("%s", TR(Information::TextId::HistoryCapacity));
    ImGui::BulletText("%s", TR(Information::TextId::HistorySynchronization));
    ImGui::BulletText("%s", TR(Information::TextId::ReadOnlyApi));
    ImGui::TextDisabled("%s", TR(Information::TextId::Documentation));

    ImGui::SeparatorText(TR(Ui::TextId::AboutLicenses));
    ImGui::BulletText("MsiPsuMonitor, libpsu, psud – MIT");
    ImGui::BulletText("Dear ImGui – MIT (Omar Cornut)");
    ImGui::BulletText("ImPlot – MIT (Evan Pezent)");
    ImGui::BulletText("Roboto – Apache License 2.0 (Google)");
    ImGui::BulletText("GLFW – zlib/libpng");
    ImGui::BulletText("libcurl – curl license (MIT/X derivative)");
    ImGui::BulletText("nlohmann/json – MIT");
    ImGui::Spacing();
    ImGui::TextDisabled("%s", TR(Ui::TextId::AboutDocs));
}
