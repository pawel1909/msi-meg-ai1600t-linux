#pragma once

// Visual system - theme, scale, colours and icons of states, event and
// diagnostic levels. A state always has an icon + text (not just a colour).

#include "Core/Status.h"
#include "Localization/Loc.h"
#include "Widgets/Icons.h"
#include "imgui.h"

#include <string_view>

namespace Theme
{
enum class Kind
{
    Dark,
    Light
};

// Sets colours and sizes from scratch (ScaleAllSizes does not accumulate).
void Apply(Kind kind, float scale);
[[nodiscard]] Kind Current() noexcept;
[[nodiscard]] float Scale() noexcept;

[[nodiscard]] ImVec4 OkColor() noexcept;
[[nodiscard]] ImVec4 WarningColor() noexcept;
[[nodiscard]] ImVec4 ErrorColor() noexcept;
[[nodiscard]] ImVec4 InfoColor() noexcept;
[[nodiscard]] ImVec4 MutedColor() noexcept;
[[nodiscard]] ImVec4 AccentColor() noexcept;

struct Visual
{
    Icon icon;
    ImVec4 color;
    const char* text;
};

[[nodiscard]] Visual ForStatus(UiStatus status);
[[nodiscard]] const char* ReasonText(StatusReason reason);
// Event levels (info/warning/critical) and diagnostic levels
// (OK/INFO/WARNING/ERROR/CRITICAL); unknown -> Unknown.
[[nodiscard]] Visual ForLevel(std::string_view level);

// Decimal separator of the current language.
[[nodiscard]] char Decimal() noexcept;
} // namespace Theme
