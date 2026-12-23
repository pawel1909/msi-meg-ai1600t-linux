#include "MainWindow.h"

#include "Core/AppContext.h"
#include "Core/Format.h"
#include "Core/Status.h"
#include "Localization/Loc.h"
#include "PSU.h"
#include "Theme/Theme.h"
#include "Views/AboutView.h"
#include "Views/AnalyticsView.h"
#include "Views/DiagnosticsView.h"
#include "Views/EventsView.h"
#include "Views/SessionsView.h"
#include "Views/OverviewView.h"
#include "Views/SettingsView.h"
#include "Views/ViewCommon.h"
#include "imgui.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <string>

namespace
{
struct NavItem
{
    MainWindow::View view;
    Icon icon;
    Ui::TextId label;
    const char* name;      // do --view
};

constexpr std::array<NavItem, static_cast<std::size_t>(MainWindow::View::Count)> NavItems{{
    {MainWindow::View::Overview, Icon::Overview, Ui::TextId::NavOverview, "overview"},
    {MainWindow::View::Analytics, Icon::Analytics, Ui::TextId::NavAnalytics, "analytics"},
    {MainWindow::View::Events, Icon::Events, Ui::TextId::NavEvents, "events"},
    {MainWindow::View::Sessions, Icon::Sessions, Ui::TextId::NavSessions, "sessions"},
    {MainWindow::View::Diagnostics, Icon::Diagnostics, Ui::TextId::NavDiagnostics, "diagnostics"},
    {MainWindow::View::Settings, Icon::Settings, Ui::TextId::NavSettings, "settings"},
    {MainWindow::View::About, Icon::About, Ui::TextId::NavAbout, "about"},
}};
} // namespace

MainWindow::MainWindow(AppContext& contextReference)
    : context(contextReference)
{
    RebuildViews();
}

MainWindow::~MainWindow() = default;

bool MainWindow::ParseView(const char* name, View& view) noexcept
{
    for (const NavItem& item : NavItems)
    {
        if (std::strcmp(item.name, name) == 0)
        {
            view = item.view;
            return true;
        }
    }
    return false;
}

void MainWindow::RebuildViews()
{
    overview = std::make_unique<OverviewView>(context);
    analytics = std::make_unique<AnalyticsView>(context);
    events = std::make_unique<EventsView>(context);
    sessions = std::make_unique<SessionsView>(context);
    diagnostics = std::make_unique<DiagnosticsView>(context);
    settings = std::make_unique<SettingsView>(context);
    about = std::make_unique<AboutView>(context);
}

bool MainWindow::SelectAnalyticsTab(const char* name)
{
    return analytics->SelectTab(name);
}

void MainWindow::SelectNewestEvent()
{
    events->SelectNewestOnLoad();
}

void MainWindow::SelectNewestSession(bool compareTab)
{
    sessions->SelectNewestOnLoad(compareTab);
}

void MainWindow::HandleShortcuts()
{
    const ImGuiIO& io = ImGui::GetIO();
    if (!io.KeyCtrl || io.WantTextInput)
        return;
    for (int index = 0; index < static_cast<int>(NavItems.size()); ++index)
    {
        if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + index), false))
            currentView = NavItems[static_cast<std::size_t>(index)].view;
    }
}

void MainWindow::DrawSidebar(float width)
{
    const TelemetrySnapshot snapshot = context.psu.GetSnapshot();
    ImGui::BeginChild("Sidebar", ImVec2(width, 0.0F), ImGuiChildFlags_Borders);
    const float rowHeight = ImGui::GetFrameHeight() * 1.35F;
    for (const NavItem& item : NavItems)
    {
        std::string label = TR(item.label);
        if (item.view == View::Events && snapshot.events.available && snapshot.events.activeCount > 0)
            label += " (" + std::to_string(snapshot.events.activeCount) + ")";

        ImGui::PushID(static_cast<int>(item.view));
        const ImVec2 position = ImGui::GetCursorScreenPos();
        if (ImGui::Selectable("##nav", currentView == item.view, ImGuiSelectableFlags_None,
                              ImVec2(0.0F, rowHeight)))
            currentView = item.view;
        const float iconSize = ImGui::GetTextLineHeight();
        const ImVec4 textColor = ImGui::GetStyle().Colors[ImGuiCol_Text];
        ImVec4 iconColor = textColor;
        if (item.view == View::Events && snapshot.events.available)
        {
            if (snapshot.events.activeCritical > 0)
                iconColor = Theme::ErrorColor();
            else if (snapshot.events.activeWarning > 0)
                iconColor = Theme::WarningColor();
        }
        const float padding = ImGui::GetStyle().FramePadding.x;
        const float offsetY = (rowHeight - iconSize) * 0.5F;
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        Icons::Draw(drawList, item.icon, ImVec2(position.x + padding, position.y + offsetY), iconSize,
                    ImGui::ColorConvertFloat4ToU32(iconColor));
        drawList->AddText(ImVec2(position.x + padding * 2.0F + iconSize, position.y + offsetY),
                          ImGui::ColorConvertFloat4ToU32(textColor), label.c_str());
        ImGui::PopID();
    }

    // psud version at the bottom of the sidebar.
    const float footer = ImGui::GetTextLineHeightWithSpacing() * 2.2F;
    if (ImGui::GetContentRegionAvail().y > footer)
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImGui::GetContentRegionAvail().y - footer);
    ImGui::Separator();
    if (snapshot.version.available)
    {
        ImGui::TextDisabled("psud %s", snapshot.version.daemon.c_str());
        ImGui::TextDisabled("API rev. %d", snapshot.version.apiRevision);
    }
    else
    {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::TextWrapped("%s", snapshot.apiReachable ? TR(Ui::TextId::VersionUnknownShort)
                                                       : TR(Ui::TextId::StatusDisconnected));
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
}

void MainWindow::DrawStatusBar()
{
    const TelemetrySnapshot snapshot = context.psu.GetSnapshot();
    const std::int64_t now = ViewCommon::NowUtc();
    const StatusInput input = MakeStatusInput(snapshot, now);
    const StatusResult status = ComputeStatus(input);
    const Theme::Visual visual = Theme::ForStatus(status.status);

    ImGui::BeginChild("StatusBar", ImVec2(0.0F, ImGui::GetFrameHeightWithSpacing() * 1.25F),
                      ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    ImGui::AlignTextToFramePadding();
    Icons::Text(visual.icon, visual.color, visual.text);
    const char* reason = Theme::ReasonText(status.reason);
    if (reason[0] != '\0')
    {
        ImGui::SameLine();
        ImGui::TextDisabled("· %s", reason);
    }
    if (snapshot.hasSample)
    {
        ImGui::SameLine();
        ImGui::TextDisabled(TR(Ui::TextId::SampleAge), Format::Duration(static_cast<double>(input.sampleAgeSeconds)).c_str());
    }
    ImGui::SameLine();
    if (snapshot.events.available)
    {
        if (snapshot.events.activeCount == 0)
            ImGui::TextDisabled("· %s", TR(Ui::TextId::NoActiveEvents));
        else
        {
            ImGui::TextUnformatted("·");
            ImGui::SameLine();
            const Theme::Visual level = Theme::ForLevel(snapshot.events.activeCritical > 0 ? "critical" : "warning");
            char text[128];
            std::snprintf(text, sizeof text, TR(Ui::TextId::ActiveEvents),
                          static_cast<long long>(snapshot.events.activeCount),
                          static_cast<long long>(snapshot.events.activeWarning),
                          static_cast<long long>(snapshot.events.activeCritical));
            if (snapshot.events.activeWarning + snapshot.events.activeCritical > 0)
                Icons::Text(level.icon, level.color, text);
            else
                ImGui::TextUnformatted(text);
        }
    }
    else if (snapshot.apiReachable && snapshot.version.available &&
             snapshot.version.apiRevision < ApiRevision::Events)
    {
        ImGui::TextDisabled("· %s", TR(Ui::TextId::EventsNeedNewerPsud));
    }

    // Simulator marker on the right (data not from a PSU).
    if (snapshot.health.available && snapshot.health.source == "simulated")
    {
        const char* simulated = TR(Ui::TextId::Simulated);
        const float width = ImGui::CalcTextSize(simulated).x + ImGui::GetTextLineHeight() +
                            ImGui::GetStyle().ItemInnerSpacing.x;
        ImGui::SameLine(ImGui::GetWindowWidth() - width - ImGui::GetStyle().WindowPadding.x * 2.0F);
        Icons::Text(Icon::Info, Theme::InfoColor(), simulated);
    }
    ImGui::EndChild();
}

void MainWindow::Draw()
{
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::Begin("MainWindow", nullptr, flags);
    HandleShortcuts();

    float sidebarWidth = ImGui::GetFontSize() * 9.0F;
    for (const NavItem& item : NavItems)
        sidebarWidth = std::max(sidebarWidth, ImGui::CalcTextSize(TR(item.label)).x +
                                                  ImGui::GetTextLineHeight() * 3.2F);
    DrawSidebar(sidebarWidth);
    ImGui::SameLine();

    ImGui::BeginChild("Content", ImVec2(0.0F, 0.0F), ImGuiChildFlags_None);
    DrawStatusBar();
    ImGui::BeginChild("ViewArea", ImVec2(0.0F, 0.0F), ImGuiChildFlags_None);
    switch (currentView)
    {
    case View::Overview: overview->Draw(); break;
    case View::Analytics: analytics->Draw(); break;
    case View::Events: events->Draw(); break;
    case View::Sessions: sessions->Draw(); break;
    case View::Diagnostics: diagnostics->Draw(); break;
    case View::Settings: settings->Draw(); break;
    case View::About: about->Draw(); break;
    case View::Count: break;
    }
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::End();
}
