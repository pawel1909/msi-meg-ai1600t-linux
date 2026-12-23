#include "Views/DiagnosticsView.h"

#include "Core/ApiParsers.h"
#include "Core/AppContext.h"
#include "Core/Format.h"
#include "Localization/Loc.h"
#include "PSU.h"
#include "Theme/Theme.h"
#include "Views/ViewCommon.h"

#include <cstdarg>
#include <cstdio>

namespace
{
constexpr double ResponseOkMs = 500.0;
constexpr double ResponseWarningMs = 2000.0;

std::string Printf(const char* format, ...) IM_FMTARGS(1);
std::string Printf(const char* format, ...)
{
    char buffer[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(buffer, sizeof buffer, format, arguments);
    va_end(arguments);
    return buffer;
}

bool IsLoopbackUrl(const std::string& url)
{
    const std::size_t scheme = url.find("://");
    const std::string host = scheme == std::string::npos ? url : url.substr(scheme + 3);
    return host.rfind("127.", 0) == 0 || host.rfind("localhost", 0) == 0 || host.rfind("[::1]", 0) == 0;
}

void LevelCell(const std::string& level)
{
    const Theme::Visual visual = Theme::ForLevel(level);
    Icons::Text(visual.icon, visual.color, visual.text);
}
} // namespace

DiagnosticsView::DiagnosticsView(AppContext& context)
    : context_(context)
{
}

void DiagnosticsView::Run()
{
    requested_ = true;
    context_.api.Request("diagnostics", "/api/v1/diagnostics", 10000L, 1024U * 1024U);
}

void DiagnosticsView::Refresh()
{
    ApiResponse fetched;
    if (!context_.api.CopyIfChanged("diagnostics", revision_, fetched))
        return;
    response_ = std::move(fetched);
    parseError_.clear();
    if (response_.state != ApiResponse::State::Ok)
    {
        if (response_.state == ApiResponse::State::Error)
            reportValid_ = false;
        return;
    }
    try
    {
        report_ = ApiParsers::ParseDiagnostics(response_.body);
        reportValid_ = true;
    }
    catch (const std::exception& exception)
    {
        parseError_ = exception.what();
        reportValid_ = false;
    }
}

std::vector<Export::GuiCheck> DiagnosticsView::GuiChecks(const TelemetrySnapshot& snapshot) const
{
    std::vector<Export::GuiCheck> checks;
    if (snapshot.apiReachable)
        checks.push_back({"gui.api_reachable", "OK",
                          Printf(TR(Ui::TextId::DiagApiReachable), context_.effectiveApiUrl.c_str(),
                                 snapshot.latestElapsedMs)});
    else
        checks.push_back({"gui.api_reachable", "ERROR",
                          Printf(TR(Ui::TextId::DiagApiUnreachable), context_.effectiveApiUrl.c_str(),
                                 snapshot.error.c_str())});

    if (!snapshot.version.available)
        checks.push_back({"gui.api_revision", snapshot.apiReachable ? "WARNING" : "ERROR",
                          TR(Ui::TextId::DiagRevisionUnknown)});
    else if (snapshot.version.apiRevision >= ApiRevision::Events)
        checks.push_back({"gui.api_revision", "OK",
                          Printf(TR(Ui::TextId::DiagRevisionOk), snapshot.version.daemon.c_str(),
                                 snapshot.version.apiRevision)});
    else
        checks.push_back({"gui.api_revision", "WARNING",
                          Printf(TR(Ui::TextId::DiagRevisionOld), snapshot.version.daemon.c_str(),
                                 snapshot.version.apiRevision)});

    if (snapshot.apiReachable)
    {
        double slowest = snapshot.latestElapsedMs;
        if (response_.state == ApiResponse::State::Ok && response_.elapsedMs > slowest)
            slowest = response_.elapsedMs;
        const char* level = slowest <= ResponseOkMs ? "OK" : slowest <= ResponseWarningMs ? "WARNING" : "ERROR";
        checks.push_back({"gui.response_time", level,
                          Printf(TR(Ui::TextId::DiagResponseTime), snapshot.latestElapsedMs,
                                 response_.state == ApiResponse::State::Ok ? response_.elapsedMs : 0.0,
                                 ResponseOkMs)});
    }

    checks.push_back({"gui.api_address", IsLoopbackUrl(context_.effectiveApiUrl) ? "OK" : "WARNING",
                      IsLoopbackUrl(context_.effectiveApiUrl) ? TR(Ui::TextId::DiagAddressLocal)
                                                              : TR(Ui::TextId::DiagAddressRemote)});

    if (!context_.settingsWarnings.empty())
    {
        std::string detail = TR(Ui::TextId::DiagSettingsWarnings);
        for (const std::string& warning : context_.settingsWarnings)
            detail += " " + warning + ";";
        checks.push_back({"gui.settings", "WARNING", detail});
    }
    else if (!context_.settingsSaveError.empty())
        checks.push_back({"gui.settings", "WARNING", context_.settingsSaveError});
    else
        checks.push_back({"gui.settings", context_.settingsFileFound ? "OK" : "INFO",
                          Printf(context_.settingsFileFound ? TR(Ui::TextId::DiagSettingsLoaded)
                                                            : TR(Ui::TextId::DiagSettingsDefault),
                                 context_.settingsPath.c_str())});

    if (snapshot.health.available && snapshot.health.source == "simulated")
        checks.push_back({"gui.data_source", "INFO", TR(Ui::TextId::DiagSimulated)});
    return checks;
}

void DiagnosticsView::Save(bool html, const std::vector<Export::GuiCheck>& checks)
{
    const std::int64_t now = ViewCommon::NowUtc();
    const std::string path = Export::DefaultExportPath("diagnostics", html ? "html" : "json", now);
    const std::string content =
        html ? Export::DiagnosticsHtml(checks, report_, reportValid_, context_.guiVersion, now)
             : Export::DiagnosticsJson(checks, reportValid_ ? response_.body.dump() : std::string(),
                                       context_.guiVersion, now);
    std::string error;
    exportFailed_ = !Export::WriteTextFile(path, content, error);
    exportMessage_ = exportFailed_ ? error : path;
}

void DiagnosticsView::Draw()
{
    const TelemetrySnapshot snapshot = context_.psu.GetSnapshot();
    if (!requested_ && snapshot.version.apiRevision >= ApiRevision::Health)
        Run();
    Refresh();

    if (ImGui::Button(TR(Ui::TextId::RunAgain)))
        Run();
    const std::vector<Export::GuiCheck> checks = GuiChecks(snapshot);
    ImGui::SameLine();
    if (ImGui::Button(TR(Ui::TextId::ExportJson)))
        Save(false, checks);
    ImGui::SameLine();
    if (ImGui::Button(TR(Ui::TextId::ExportHtml)))
        Save(true, checks);
    if (!exportMessage_.empty())
    {
        ImGui::SameLine();
        if (exportFailed_)
            Icons::Text(Icon::Critical, Theme::ErrorColor(), (std::string(TR(Ui::TextId::ExportFailed)) + exportMessage_).c_str());
        else
            Icons::Text(Icon::Ok, Theme::OkColor(), (std::string(TR(Ui::TextId::ExportSaved)) + exportMessage_).c_str());
    }

    ImGui::SeparatorText(TR(Ui::TextId::GuiChecks));
    if (ImGui::BeginTable("gui-checks", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
    {
        ImGui::TableSetupColumn(TR(Ui::TextId::EventLevel), ImGuiTableColumnFlags_WidthStretch, 0.8F);
        ImGui::TableSetupColumn(TR(Ui::TextId::CheckId), ImGuiTableColumnFlags_WidthStretch, 1.2F);
        ImGui::TableSetupColumn(TR(Ui::TextId::CheckDetail), ImGuiTableColumnFlags_WidthStretch, 5.0F);
        ImGui::TableHeadersRow();
        for (const Export::GuiCheck& check : checks)
        {
            ImGui::TableNextColumn();
            LevelCell(check.level);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(check.id.c_str());
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", check.detail.c_str());
        }
        ImGui::EndTable();
    }

    ImGui::SeparatorText(TR(Ui::TextId::DaemonChecks));
    if (!ViewCommon::RequireApi(snapshot, ApiRevision::Health))
        return;
    if (!parseError_.empty())
    {
        Icons::Text(Icon::Critical, Theme::ErrorColor(), TR(Ui::TextId::RequestFailed));
        ImGui::TextWrapped("%s", parseError_.c_str());
        return;
    }
    if (!reportValid_)
    {
        ViewCommon::ResponseState(response_);
        return;
    }
    const Theme::Visual overall = Theme::ForLevel(report_.overall);
    ImGui::TextUnformatted(TR(Ui::TextId::Overall));
    ImGui::SameLine();
    Icons::Text(overall.icon, overall.color, overall.text);
    ImGui::SameLine();
    ImGui::TextDisabled(TR(Ui::TextId::DiagGenerated), Format::LocalTime(report_.generatedUtc).c_str(),
                        report_.daemon.c_str(), response_.elapsedMs);
    if (ImGui::BeginTable("daemon-checks", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                                  ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(TR(Ui::TextId::EventLevel), ImGuiTableColumnFlags_WidthStretch, 0.8F);
        ImGui::TableSetupColumn(TR(Ui::TextId::CheckId), ImGuiTableColumnFlags_WidthStretch, 1.2F);
        ImGui::TableSetupColumn(TR(Ui::TextId::CheckTitle), ImGuiTableColumnFlags_WidthStretch, 1.4F);
        ImGui::TableSetupColumn(TR(Ui::TextId::CheckDetail), ImGuiTableColumnFlags_WidthStretch, 4.0F);
        ImGui::TableHeadersRow();
        for (const DiagnosticCheck& check : report_.checks)
        {
            ImGui::TableNextColumn();
            LevelCell(check.level);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(check.id.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(check.title.c_str());
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", check.detail.c_str());
        }
        ImGui::EndTable();
    }
}
