#include "Views/OverviewView.h"

#include "Core/AppContext.h"
#include "imgui.h"

OverviewView::OverviewView(AppContext& context)
    : controlPanel_(context.psu),
      telemetryPanel_(context.psu),
      graphPanel_(context.psu)
{
    graphPanel_.SetVisibleRange(context.settings.defaultRangeIndex);
}

void OverviewView::Draw()
{
    // Layout moved unchanged from MainWindow 1.2.0 (Monitor view).
    const ImVec2 available = ImGui::GetContentRegionAvail();
    const float leftWidth = available.x * 0.30F;

    ImGui::BeginChild("LeftPanel", ImVec2(leftWidth, available.y), false);
    telemetryPanel_.Draw(ImVec2(0, 0));
    ImGui::EndChild();

    ImGui::SameLine();

    ImGui::BeginChild("RightPanel", ImVec2(0, available.y), false);
    const float topHeight = available.y * 0.30F;
    controlPanel_.Draw(ImVec2(0, topHeight));
    ImGui::Separator();
    graphPanel_.Draw(ImVec2(0, 0));
    ImGui::EndChild();
}
