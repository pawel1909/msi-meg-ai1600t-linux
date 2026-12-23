#pragma once

// Overview = the original "Monitor" screen 1:1 (TelemetryPanel,
// ControlPanel, GraphPanel in the same 30 % / 70 % layout).

#include "Panels/ControlPanel.h"
#include "Panels/GraphPanel.h"
#include "Panels/TelemetryPanel.h"

struct AppContext;

class OverviewView
{
public:
    explicit OverviewView(AppContext& context);
    void Draw();

private:
    ControlPanel controlPanel_;
    TelemetryPanel telemetryPanel_;
    GraphPanel graphPanel_;
};
