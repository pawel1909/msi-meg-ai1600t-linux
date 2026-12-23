#include "Views/ViewCommon.h"

#include "Theme/Theme.h"
#include "imgui.h"

#include <chrono>

namespace ViewCommon
{
std::int64_t NowUtc() noexcept
{
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

const char* PsudForRevision(int revision) noexcept
{
    switch (revision)
    {
    case 3: return "1.4.0";
    case 4: return "1.5.0";
    case 5: return "1.6.0";
    case 6: return "1.7.0";
    case 7: return "1.8.0";
    default: return "?";
    }
}

bool RequireApi(const TelemetrySnapshot& snapshot, int revision)
{
    if (!snapshot.apiReachable)
    {
        Icons::Text(Icon::Disconnected, Theme::ErrorColor(), TR(Ui::TextId::ReasonServiceDown));
        if (!snapshot.error.empty())
            ImGui::TextWrapped("%s", snapshot.error.c_str());
        return false;
    }
    if (!snapshot.version.available)
    {
        Icons::Text(Icon::Unknown, Theme::MutedColor(), TR(Ui::TextId::VersionUnknown));
        ImGui::TextDisabled(TR(Ui::TextId::RequiresPsud), PsudForRevision(revision));
        return false;
    }
    if (snapshot.version.apiRevision < revision)
    {
        Icons::Text(Icon::Info, Theme::InfoColor(), TR(Ui::TextId::FeatureUnavailable));
        ImGui::TextDisabled(TR(Ui::TextId::RequiresPsud), PsudForRevision(revision));
        ImGui::TextDisabled(TR(Ui::TextId::RunningPsud), snapshot.version.daemon.c_str(),
                            snapshot.version.apiRevision);
        return false;
    }
    return true;
}

bool RangeButtons(const char* id, int& index, int first, int last)
{
    bool changed = false;
    ImGui::PushID(id);
    for (int option = first; option <= last; ++option)
    {
        if (option != first)
            ImGui::SameLine(0.0F, ImGui::GetStyle().ItemSpacing.x * 0.5F);
        const bool selected = option == index;
        if (selected)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyle().Colors[ImGuiCol_ButtonActive]);
        if (ImGui::Button(TR(Ranges[static_cast<std::size_t>(option)].label)) && !selected)
        {
            index = option;
            changed = true;
        }
        if (selected)
            ImGui::PopStyleColor();
    }
    ImGui::PopID();
    return changed;
}

bool ResponseState(const ApiResponse& response)
{
    switch (response.state)
    {
    case ApiResponse::State::Idle:
    case ApiResponse::State::Loading:
        ImGui::TextDisabled("%s", TR(Ui::TextId::Loading));
        return false;
    case ApiResponse::State::Error:
        Icons::Text(Icon::Critical, Theme::ErrorColor(), TR(Ui::TextId::RequestFailed));
        ImGui::TextWrapped("%s", response.error.c_str());
        return false;
    case ApiResponse::State::Ok:
        return true;
    }
    return false;
}

void Hint(const char* text)
{
    ImGui::TextDisabled("%s", text);
}
} // namespace ViewCommon
