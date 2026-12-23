#include "Views/SettingsView.h"

#include "Core/ApiParsers.h"
#include "Core/AppContext.h"
#include "Core/Autostart.h"
#include "Core/Format.h"
#include "Localization/Loc.h"
#include "PSU.h"
#include "Theme/Theme.h"
#include "Views/ViewCommon.h"

#include <algorithm>
#include <cstring>

SettingsView::SettingsView(AppContext& context)
    : context_(context)
{
    std::strncpy(apiUrl_.data(), context_.settings.apiUrl.c_str(), apiUrl_.size() - 1U);
    pendingScale_ = context_.settings.manualScale;
    autostartPath_ = AutostartPath();
    autostart_ = IsAutostartEnabled(autostartPath_);
}

void SettingsView::Draw()
{
    GuiSettings& settings = context_.settings;
    const float labelWidth = ImGui::GetFontSize() * 12.0F;
    const auto label = [labelWidth](Ui::TextId id) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(TR(id));
        ImGui::SameLine(labelWidth);
    };

    ImGui::SeparatorText(TR(Ui::TextId::GuiSettings));

    label(Ui::TextId::SettingLanguage);
    int language = settings.language == "en" ? 1 : 0;
    const char* languages[] = {"Polski", "English"};
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0F);
    if (ImGui::Combo("##language", &language, languages, 2))
    {
        settings.language = language == 1 ? "en" : "pl";
        context_.settingsChanged = true;
    }

    label(Ui::TextId::SettingScale);
    if (ImGui::RadioButton(TR(Ui::TextId::ScaleAuto), settings.autoScale) && !settings.autoScale)
    {
        settings.autoScale = true;
        context_.settingsChanged = true;
    }
    ImGui::SameLine();
    ImGui::TextDisabled(TR(Ui::TextId::MonitorScale),
                        Format::Number(context_.monitorScale, 2, Theme::Decimal()).c_str());
    ImGui::SetCursorPosX(labelWidth);
    if (ImGui::RadioButton(TR(Ui::TextId::ScaleManual), !settings.autoScale) && settings.autoScale)
    {
        settings.autoScale = false;
        context_.settingsChanged = true;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0F);
    if (settings.autoScale)
        ImGui::BeginDisabled();
    ImGui::SliderFloat("##scale", &pendingScale_, MinimumScale, MaximumScale, "%.2f");
    // The scale is applied when the slider is released (changing it during a drag moves the slider).
    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        settings.manualScale = std::clamp(pendingScale_, MinimumScale, MaximumScale);
        context_.settingsChanged = true;
    }
    if (settings.autoScale)
        ImGui::EndDisabled();

    label(Ui::TextId::SettingTheme);
    int theme = settings.theme == "light" ? 1 : 0;
    const char* themes[] = {TR(Ui::TextId::ThemeDark), TR(Ui::TextId::ThemeLight)};
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0F);
    if (ImGui::Combo("##theme", &theme, themes, 2))
    {
        settings.theme = theme == 1 ? "light" : "dark";
        context_.settingsChanged = true;
    }

    label(Ui::TextId::SettingDefaultRange);
    const char* ranges[] = {
        TR(Graph::TextId::Range1Minute), TR(Graph::TextId::Range5Minutes), TR(Graph::TextId::Range15Minutes),
        TR(Graph::TextId::Range30Minutes), TR(Graph::TextId::Range1Hour), TR(Graph::TextId::Range6Hours),
        TR(Graph::TextId::Range24Hours), TR(Graph::TextId::Range7Days), TR(Graph::TextId::Range30Days)};
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0F);
    if (ImGui::Combo("##range", &settings.defaultRangeIndex, ranges, RangeCount))
        context_.settingsChanged = true;
    ImGui::SameLine();
    ImGui::TextDisabled("%s", TR(Ui::TextId::DefaultRangeHint));

    label(Ui::TextId::SettingApiUrl);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18.0F);
    ImGui::InputText("##api", apiUrl_.data(), apiUrl_.size());
    ImGui::SameLine();
    if (ImGui::Button(TR(Ui::TextId::Apply)))
    {
        apiUrlInvalid_ = !IsValidApiUrl(apiUrl_.data());
        if (!apiUrlInvalid_)
        {
            settings.apiUrl = apiUrl_.data();
            context_.settingsChanged = true;
        }
    }
    ImGui::SetCursorPosX(labelWidth);
    if (apiUrlInvalid_)
        Icons::Text(Icon::Warning, Theme::WarningColor(), TR(Ui::TextId::ApiUrlInvalid));
    else if (context_.apiUrlFromEnvironment)
        ImGui::TextDisabled(TR(Ui::TextId::ApiUrlFromEnvironment), context_.effectiveApiUrl.c_str());
    else if (settings.apiUrl != context_.effectiveApiUrl)
        Icons::Text(Icon::Info, Theme::InfoColor(), TR(Ui::TextId::ApiUrlRestart));
    else
        ImGui::TextDisabled("%s", TR(Ui::TextId::ApiUrlHint));

    label(Ui::TextId::SettingAutostart);
    if (ImGui::Checkbox(TR(Ui::TextId::AutostartLabel), &autostart_))
    {
        autostartError_.clear();
        const bool ok = autostart_ ? EnableAutostart(autostartPath_, autostartError_)
                                   : DisableAutostart(autostartPath_, autostartError_);
        if (!ok)
            autostart_ = IsAutostartEnabled(autostartPath_);
    }
    ImGui::SetCursorPosX(labelWidth);
    if (!autostartError_.empty())
        Icons::Text(Icon::Warning, Theme::WarningColor(), autostartError_.c_str());
    else
        ImGui::TextDisabled(TR(Ui::TextId::AutostartHint), autostartPath_.c_str());

    ImGui::Spacing();
    ImGui::TextDisabled(TR(Ui::TextId::SettingsFile), context_.settingsPath.c_str());
    if (!context_.settingsSaveError.empty())
        Icons::Text(Icon::Warning, Theme::WarningColor(), context_.settingsSaveError.c_str());
    for (const std::string& warning : context_.settingsWarnings)
        Icons::Text(Icon::Warning, Theme::WarningColor(), warning.c_str());

    ImGui::Spacing();
    DrawDaemonSettings();
}

void SettingsView::DrawDaemonSettings()
{
    ImGui::SeparatorText(TR(Ui::TextId::DaemonSettings));
    const TelemetrySnapshot snapshot = context_.psu.GetSnapshot();
    if (!ViewCommon::RequireApi(snapshot, ApiRevision::Health))
        return;
    if (!daemonRequested_ || ImGui::Button(TR(Ui::TextId::Refresh)))
    {
        daemonRequested_ = true;
        if (snapshot.version.apiRevision >= ApiRevision::Aggregate)
            context_.api.Request("settings.storage", "/api/v1/storage");
        if (snapshot.version.apiRevision >= ApiRevision::Events)
            context_.api.Request("settings.rules", "/api/v1/events/rules");
    }
    ApiResponse fetched;
    if (context_.api.CopyIfChanged("settings.storage", storageRevision_, fetched))
        storage_ = std::move(fetched);
    if (context_.api.CopyIfChanged("settings.rules", rulesRevision_, fetched))
        rules_ = std::move(fetched);

    if (ImGui::BeginTable("daemon-settings", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg))
    {
        const auto row = [](const char* name, const std::string& value) {
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", name);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(value.c_str());
        };
        row(TR(Ui::TextId::DaemonVersion), snapshot.version.daemon + " (API " +
                                                std::to_string(snapshot.version.apiRevision) + ")");
        if (snapshot.health.available)
        {
            row(TR(Ui::TextId::DaemonSampling), std::to_string(snapshot.health.sampleIntervalMs) + " ms");
            row(TR(Ui::TextId::DaemonFlush), std::to_string(snapshot.health.flushSeconds) + " s");
            row(TR(Ui::TextId::DaemonSource), snapshot.health.source);
        }
        if (storage_.state == ApiResponse::State::Ok)
        {
            const nlohmann::json& retention = storage_.body.contains("retention") ? storage_.body["retention"]
                                                                                   : nlohmann::json();
            const bool enabled = ApiParsers::Boolean(retention, "enabled");
            std::string text = enabled ? TR(Ui::TextId::RetentionEnabled) : TR(Ui::TextId::RetentionDisabled);
            if (enabled)
                text += " (raw " + std::to_string(ApiParsers::Integer(retention, "raw_days")) + " d, 1m " +
                        std::to_string(ApiParsers::Integer(retention, "minute_days")) + " d, 1h " +
                        std::to_string(ApiParsers::Integer(retention, "hour_days")) + " d)";
            row(TR(Ui::TextId::DaemonRetention), text);
            const nlohmann::json& database = storage_.body.contains("database") ? storage_.body["database"]
                                                                                 : nlohmann::json();
            row(TR(Ui::TextId::DaemonDatabase),
                ApiParsers::String(database, "path", 512) + " · " +
                    Format::Value(ApiParsers::Number(database, "size_bytes") / 1048576.0, 1, "MiB", Theme::Decimal()));
        }
        if (rules_.state == ApiResponse::State::Ok)
        {
            const nlohmann::json& state = rules_.body.contains("state") ? rules_.body["state"] : nlohmann::json();
            const std::string source = ApiParsers::String(state, "source", 32);
            row(TR(Ui::TextId::DaemonRules), source + " · " + ApiParsers::String(state, "path", 512));
        }
        ImGui::EndTable();
    }
    if (storage_.state == ApiResponse::State::Error)
        ImGui::TextDisabled("%s", storage_.error.c_str());
    ImGui::Spacing();
    Icons::Text(Icon::Info, Theme::InfoColor(), TR(Ui::TextId::DaemonSettingsWhere));
    ImGui::TextDisabled("%s", TR(Ui::TextId::DaemonSettingsHow));
}
