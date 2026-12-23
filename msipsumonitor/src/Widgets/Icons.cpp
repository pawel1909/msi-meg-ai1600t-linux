#include "Widgets/Icons.h"

#include <cmath>

namespace Icons
{
void Draw(ImDrawList* d, Icon icon, ImVec2 p, float s, ImU32 c)
{
    const float t = s * 0.11F > 1.0F ? s * 0.11F : 1.0F;   // line thickness
    const ImVec2 center(p.x + s * 0.5F, p.y + s * 0.5F);
    const float r = s * 0.42F;
    const auto P = [&](float x, float y) { return ImVec2(p.x + x * s, p.y + y * s); };

    switch (icon)
    {
    case Icon::Overview:            // three bars
        d->AddRectFilled(P(0.12F, 0.55F), P(0.32F, 0.90F), c);
        d->AddRectFilled(P(0.40F, 0.30F), P(0.60F, 0.90F), c);
        d->AddRectFilled(P(0.68F, 0.12F), P(0.88F, 0.90F), c);
        break;
    case Icon::Analytics:           // linia wykresu z osiami
    {
        d->AddLine(P(0.10F, 0.10F), P(0.10F, 0.90F), c, t);
        d->AddLine(P(0.10F, 0.90F), P(0.92F, 0.90F), c, t);
        const ImVec2 points[] = {P(0.18F, 0.72F), P(0.38F, 0.45F), P(0.55F, 0.60F), P(0.85F, 0.20F)};
        d->AddPolyline(points, 4, c, ImDrawFlags_None, t * 1.2F);
        break;
    }
    case Icon::Warning:             // triangle with an exclamation mark
    case Icon::Events:
        d->AddTriangle(P(0.50F, 0.08F), P(0.94F, 0.90F), P(0.06F, 0.90F), c, t);
        d->AddLine(P(0.50F, 0.36F), P(0.50F, 0.64F), c, t * 1.2F);
        d->AddCircleFilled(P(0.50F, 0.77F), t * 0.8F, c);
        break;
    case Icon::Sessions:            // zegar
    case Icon::NoData:
        d->AddCircle(center, r, c, 0, t);
        d->AddLine(center, P(0.50F, 0.22F), c, t);
        d->AddLine(center, P(0.72F, 0.58F), c, t);
        break;
    case Icon::Diagnostics:         // cross in a circle
        d->AddCircle(center, r, c, 0, t);
        d->AddRectFilled(P(0.43F, 0.24F), P(0.57F, 0.76F), c);
        d->AddRectFilled(P(0.24F, 0.43F), P(0.76F, 0.57F), c);
        break;
    case Icon::Settings:            // gear
    {
        for (int tooth = 0; tooth < 8; ++tooth)
        {
            const float angle = static_cast<float>(tooth) * 0.785398F;
            const ImVec2 inner(center.x + std::cos(angle) * r * 0.55F, center.y + std::sin(angle) * r * 0.55F);
            const ImVec2 outer(center.x + std::cos(angle) * r * 1.05F, center.y + std::sin(angle) * r * 1.05F);
            d->AddLine(inner, outer, c, t * 2.0F);
        }
        d->AddCircle(center, r * 0.62F, c, 0, t * 1.6F);
        break;
    }
    case Icon::About:               // "i" in a circle
    case Icon::Info:
        d->AddCircle(center, r, c, 0, t);
        d->AddCircleFilled(P(0.50F, 0.30F), t * 0.9F, c);
        d->AddLine(P(0.50F, 0.44F), P(0.50F, 0.76F), c, t * 1.3F);
        break;
    case Icon::Ok:                  // check mark in a circle
        d->AddCircle(center, r, c, 0, t);
        d->AddLine(P(0.28F, 0.52F), P(0.44F, 0.68F), c, t * 1.3F);
        d->AddLine(P(0.44F, 0.68F), P(0.74F, 0.34F), c, t * 1.3F);
        break;
    case Icon::Critical:            // octagon with a cross
        d->AddNgon(center, r * 1.05F, c, 8, t);
        d->AddLine(P(0.33F, 0.33F), P(0.67F, 0.67F), c, t * 1.3F);
        d->AddLine(P(0.67F, 0.33F), P(0.33F, 0.67F), c, t * 1.3F);
        break;
    case Icon::Disconnected:        // broken connector (two halves of a plug)
        d->AddLine(P(0.06F, 0.50F), P(0.30F, 0.50F), c, t);
        d->AddRect(P(0.30F, 0.32F), P(0.44F, 0.68F), c, 0.0F, 0, t);
        d->AddRect(P(0.56F, 0.32F), P(0.70F, 0.68F), c, 0.0F, 0, t);
        d->AddLine(P(0.70F, 0.50F), P(0.94F, 0.50F), c, t);
        d->AddLine(P(0.44F, 0.40F), P(0.50F, 0.40F), c, t * 0.8F);
        d->AddLine(P(0.44F, 0.60F), P(0.50F, 0.60F), c, t * 0.8F);
        break;
    case Icon::Unknown:             // "?" in a circle
        d->AddCircle(center, r, c, 0, t);
        d->PathArcTo(P(0.50F, 0.38F), s * 0.13F, 3.4F, 6.9F);
        d->PathStroke(c, ImDrawFlags_None, t * 1.2F);
        d->AddLine(P(0.50F, 0.50F), P(0.50F, 0.60F), c, t * 1.2F);
        d->AddCircleFilled(P(0.50F, 0.74F), t * 0.8F, c);
        break;
    }
}

void Inline(Icon icon, const ImVec4& color)
{
    const float size = ImGui::GetTextLineHeight();
    const ImVec2 position = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(size, size));
    Draw(ImGui::GetWindowDrawList(), icon, position, size, ImGui::ColorConvertFloat4ToU32(color));
}

void Text(Icon icon, const ImVec4& color, const char* text)
{
    Inline(icon, color);
    ImGui::SameLine(0.0F, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::TextColored(color, "%s", text);
}
} // namespace Icons
