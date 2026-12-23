#include "Theme/Theme.h"

namespace Theme
{
namespace
{
Kind currentKind = Kind::Dark;
float currentScale = 1.0F;
} // namespace

void Apply(Kind kind, float scale)
{
    currentKind = kind;
    currentScale = scale;
    ImGuiStyle& style = ImGui::GetStyle();
    const float fontSizeBase = style.FontSizeBase;
    style = ImGuiStyle();
    style.FontSizeBase = fontSizeBase;
    if (kind == Kind::Light)
    {
        ImGui::StyleColorsLight(&style);
        style.Colors[ImGuiCol_WindowBg] = ImVec4(0.96F, 0.96F, 0.96F, 1.0F);
        style.Colors[ImGuiCol_ChildBg] = ImVec4(0.0F, 0.0F, 0.0F, 0.0F);
    }
    else
    {
        // 1.2.0 used StyleColorsDark - the dark theme looks the same.
        ImGui::StyleColorsDark(&style);
    }
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
}

Kind Current() noexcept { return currentKind; }
float Scale() noexcept { return currentScale; }

ImVec4 OkColor() noexcept
{
    return currentKind == Kind::Dark ? ImVec4(0.35F, 0.90F, 0.45F, 1.0F) : ImVec4(0.08F, 0.48F, 0.18F, 1.0F);
}
ImVec4 WarningColor() noexcept
{
    return currentKind == Kind::Dark ? ImVec4(1.0F, 0.70F, 0.20F, 1.0F) : ImVec4(0.62F, 0.38F, 0.0F, 1.0F);
}
ImVec4 ErrorColor() noexcept
{
    return currentKind == Kind::Dark ? ImVec4(1.0F, 0.35F, 0.30F, 1.0F) : ImVec4(0.75F, 0.08F, 0.08F, 1.0F);
}
ImVec4 InfoColor() noexcept
{
    return currentKind == Kind::Dark ? ImVec4(0.45F, 0.68F, 1.0F, 1.0F) : ImVec4(0.12F, 0.32F, 0.72F, 1.0F);
}
ImVec4 MutedColor() noexcept
{
    return ImGui::GetStyle().Colors[ImGuiCol_TextDisabled];
}
ImVec4 AccentColor() noexcept
{
    return currentKind == Kind::Dark ? ImVec4(0.26F, 0.59F, 0.98F, 1.0F) : ImVec4(0.10F, 0.40F, 0.80F, 1.0F);
}

Visual ForStatus(UiStatus status)
{
    switch (status)
    {
    case UiStatus::Normal: return {Icon::Ok, OkColor(), TR(Ui::TextId::StatusNormal)};
    case UiStatus::Warning: return {Icon::Warning, WarningColor(), TR(Ui::TextId::StatusWarning)};
    case UiStatus::Critical: return {Icon::Critical, ErrorColor(), TR(Ui::TextId::StatusCritical)};
    case UiStatus::Disconnected: return {Icon::Disconnected, ErrorColor(), TR(Ui::TextId::StatusDisconnected)};
    case UiStatus::NoData: return {Icon::NoData, WarningColor(), TR(Ui::TextId::StatusNoData)};
    case UiStatus::Unknown: break;
    }
    return {Icon::Unknown, MutedColor(), TR(Ui::TextId::StatusUnknown)};
}

const char* ReasonText(StatusReason reason)
{
    switch (reason)
    {
    case StatusReason::None: return "";
    case StatusReason::Connecting: return TR(Ui::TextId::ReasonConnecting);
    case StatusReason::ServiceDown: return TR(Ui::TextId::ReasonServiceDown);
    case StatusReason::PsuDisconnected: return TR(Ui::TextId::ReasonPsuDisconnected);
    case StatusReason::NoSample: return TR(Ui::TextId::ReasonNoSample);
    case StatusReason::StaleSample: return TR(Ui::TextId::ReasonStaleSample);
    case StatusReason::CriticalEvent: return TR(Ui::TextId::ReasonCriticalEvent);
    case StatusReason::WarningEvent: return TR(Ui::TextId::ReasonWarningEvent);
    case StatusReason::HealthDegraded: return TR(Ui::TextId::ReasonHealthDegraded);
    case StatusReason::HealthError: return TR(Ui::TextId::ReasonHealthError);
    case StatusReason::FlaggedSample: return TR(Ui::TextId::ReasonFlaggedSample);
    }
    return "";
}

Visual ForLevel(std::string_view level)
{
    if (level == "OK")
        return {Icon::Ok, OkColor(), "OK"};
    if (level == "info" || level == "INFO")
        return {Icon::Info, InfoColor(), level == "info" ? TR(Ui::TextId::LevelInfo) : "INFO"};
    if (level == "warning" || level == "WARNING")
        return {Icon::Warning, WarningColor(), level == "warning" ? TR(Ui::TextId::LevelWarning) : "WARNING"};
    if (level == "critical" || level == "CRITICAL")
        return {Icon::Critical, ErrorColor(), level == "critical" ? TR(Ui::TextId::LevelCritical) : "CRITICAL"};
    if (level == "ERROR")
        return {Icon::Critical, ErrorColor(), "ERROR"};
    return {Icon::Unknown, MutedColor(), TR(Ui::TextId::StatusUnknown)};
}

char Decimal() noexcept
{
    return Loc::Get().GetLanguage() == Language::Polish ? ',' : '.';
}
} // namespace Theme
