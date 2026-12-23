#include "ControlPanel.h"

#include "PSU.h"
#include "Localization/Loc.h"
#include "Theme/Theme.h"


ControlPanel::ControlPanel(PSU& psuReference)
    : psu(psuReference)
{
}


void ControlPanel::Draw(ImVec2 size)
{
    const TelemetrySnapshot snapshot = psu.GetSnapshot();

    ImGui::BeginChild("ControlPanel", size, true);
    ImGui::TextUnformatted(TR(Control::TextId::ApiConnection));
    ImGui::Separator();
    ImGui::TextWrapped("%s: %s", TR(Control::TextId::Address), psu.GetApiBaseUrl().c_str());

    if (snapshot.apiReachable)
    {
        ImGui::TextColored(Theme::OkColor(), "%s", TR(Control::TextId::DaemonAvailable));
    }
    else
    {
        ImGui::TextColored(Theme::ErrorColor(), "%s", TR(Control::TextId::DaemonUnavailable));
    }

    if (ImGui::Button(TR(Control::TextId::RefreshHistory)))
        psu.RequestHistoryRefresh();

    ImGui::Spacing();
    ImGui::SeparatorText(TR(Control::TextId::Security));
    ImGui::TextWrapped("%s", TR(Control::TextId::SecurityDescription));
    ImGui::TextDisabled("%s", TR(Control::TextId::SecurityWarning));
    ImGui::EndChild();
}