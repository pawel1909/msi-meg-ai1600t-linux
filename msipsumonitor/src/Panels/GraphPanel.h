#pragma once

#include "Core/Decimate.h"
#include "TelemetryTypes.h"
#include "Widgets/PlotHelpers.h"
#include "imgui.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

class PSU;

class GraphPanel
{
public:
    explicit GraphPanel(PSU& psu);
    void Draw(ImVec2 size);
    // Default range from GUI settings (index 0-8, as in the range list).
    void SetVisibleRange(int index) noexcept;

private:
    void RefreshCache();
    // 6 h-30 day ranges from psud aggregates.
    [[nodiscard]] bool IsAggregateRange() const noexcept;
    void RefreshAggregateCache();
    void DrawAggregatePlot(std::string_view identifier,
                           std::string_view yLabel,
                           std::size_t field);
    void DrawAggregateRailPlot();
    void ConfigureAggregateTimeAxis();
    void DrawAggregateView();
    void DrawPlot(std::string_view identifier,
                  std::string_view seriesLabel,
                  std::string_view yLabel,
                  const XYSeries& values);
    void DrawRailPlot();
    void ConfigureTimeAxis();

    PSU& psu;
    std::uint64_t historyRevision = 0;
    std::vector<TelemetrySample> history;
    // Series with gaps (NaN) where data is missing or has a quality flag.
    PlotSeries series;
    // Series after min/max decimation (<= 2000 points, gaps preserved);
    // computed only when the history revision changes.
    enum SeriesIndex { Power = 0, Temperature, Efficiency, Fan, V12, V5, V3V3, SeriesCount };
    std::array<XYSeries, SeriesCount> decimated;
    bool autoScroll = true;
    int visibleRangeIndex = 2;

    std::uint64_t aggregateRevision = 0;
    AggregateHistory aggregate;
    AggregatePlotSeries aggregateSeries;
    std::string aggregateError;
    std::int64_t requestedAggregateRange = 0;
    bool aggregateReady = false;
};
