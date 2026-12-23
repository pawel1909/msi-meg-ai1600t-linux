#pragma once

// Diagnostics view - the /api/v1/diagnostics result and checks on the
// GUI side (API availability and version, response time, address, settings);
// JSON/HTML export.

#include "Core/ApiClient.h"
#include "Core/ApiTypes.h"
#include "Core/Export.h"
#include "TelemetryTypes.h"

#include <cstdint>
#include <string>
#include <vector>

struct AppContext;

class DiagnosticsView
{
public:
    explicit DiagnosticsView(AppContext& context);
    void Draw();

private:
    void Run();
    void Refresh();
    [[nodiscard]] std::vector<Export::GuiCheck> GuiChecks(const TelemetrySnapshot& snapshot) const;
    void Save(bool html, const std::vector<Export::GuiCheck>& checks);

    AppContext& context_;
    bool requested_ = false;
    std::uint64_t revision_ = 0;
    ApiResponse response_;
    DiagnosticsReport report_;
    bool reportValid_ = false;
    std::string parseError_;
    std::string exportMessage_;
    bool exportFailed_ = false;
};
