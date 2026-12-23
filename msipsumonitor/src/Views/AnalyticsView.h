#pragma once

// Analytics view - trend from aggregates (min-max band, gaps) and
// /api/v1/analytics/* results, period comparison, CSV/PNG export.

#include "Core/ApiClient.h"
#include "TelemetryTypes.h"
#include "Widgets/PlotHelpers.h"
#include "imgui.h"

#include <array>
#include <cstdint>
#include <string>

struct AppContext;

class AnalyticsView
{
public:
    explicit AnalyticsView(AppContext& context);
    void Draw();
    // Tab selection from the command line (--tab, visual tests).
    bool SelectTab(const char* name);

private:
    enum Tab
    {
        Trend = 0,
        LoadProfile,
        Thermal,
        Efficiency,
        Rails,
        Dynamics,
        Compare,
        TabCount
    };

    [[nodiscard]] std::string PathFor(Tab tab, std::int64_t nowUtc) const;
    [[nodiscard]] std::string Signature(Tab tab) const;
    void RequestIfNeeded(Tab tab, bool force);
    void Refresh(Tab tab);
    void DrawSourceLine(const nlohmann::json& body);
    void DrawTrend();
    void DrawLoadProfile(const nlohmann::json& body);
    void DrawThermal(const nlohmann::json& body);
    void DrawEfficiency(const nlohmann::json& body);
    void DrawRails(const nlohmann::json& body);
    void DrawDynamics(const nlohmann::json& body);
    void DrawCompare(const nlohmann::json& body);
    void RememberPlotRect();
    void ExportCsv();
    void ExportPng();
    [[nodiscard]] std::string BuildCsv() const;

    AppContext& context_;
    int rangeIndex_ = 5;           // 24 h
    int binIndex_ = 1;             // 50 W
    int comparePreset_ = 1;        // week
    int trendField_ = 0;           // power
    Tab activeTab_ = Trend;
    int pendingTab_ = -1;

    std::array<ApiResponse, TabCount> responses_{};
    std::array<std::uint64_t, TabCount> revisions_{};
    std::array<std::string, TabCount> requestedSignature_{};
    std::array<std::int64_t, TabCount> requestedAt_{};
    std::array<std::string, TabCount> lastShownSignature_{};

    AggregateHistory trend_;
    AggregatePlotSeries trendSeries_;
    std::string trendError_;

    bool hasPlotRect_ = false;
    ImVec2 plotMin_;
    ImVec2 plotMax_;
    std::string exportMessage_;
    bool exportFailed_ = false;
};
