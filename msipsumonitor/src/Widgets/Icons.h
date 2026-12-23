#pragma once

// Simple icons drawn with ImDrawList primitives (no additional
// icon library). Size = text line height, so they
// scale with the font (HiDPI).

#include "imgui.h"

enum class Icon
{
    Overview,
    Analytics,
    Events,
    Sessions,
    Diagnostics,
    Settings,
    About,
    Ok,
    Warning,
    Critical,
    Disconnected,
    Unknown,
    NoData,
    Info
};

namespace Icons
{
void Draw(ImDrawList* drawList, Icon icon, ImVec2 topLeft, float size, ImU32 color);
// Icon in the current line (takes a square as high as the text).
void Inline(Icon icon, const ImVec4& color);
// Icon + text in the same colour (a state always has text, not just a colour).
void Text(Icon icon, const ImVec4& color, const char* text);
} // namespace Icons
