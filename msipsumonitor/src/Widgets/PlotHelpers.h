#pragma once

// Preparing series for ImPlot charts.
// Independent of ImGui, so testable in CTest.
//
//  - Data gap: when the distance between consecutive samples exceeds
//    3x the typical interval, a NaN point is inserted; ImPlot then does not
//    draw a line across the gap (PSU disconnected, psud restart).
//  - A field with a quality flag (hard error) is NaN, so it also makes a
//    gap instead of a false jump in the chart.

#include "TelemetryTypes.h"

#include <cstddef>
#include <utility>
#include <vector>

struct PlotSeries
{
    std::vector<double> timestamps;
    std::vector<double> power;
    std::vector<double> temperature;
    std::vector<double> efficiency;
    std::vector<double> fanRpm;
    std::vector<double> voltage12V;
    std::vector<double> voltage5V;
    std::vector<double> voltage3V3;
    std::size_t gapCount = 0;
    std::size_t flaggedCount = 0;

    void Clear();
    void Reserve(std::size_t count);
};

inline constexpr double PlotGapFactor = 3.0;

// Median of the positive gaps between samples [s]; 1 s when there is no data.
[[nodiscard]] double EstimateSampleInterval(const std::vector<TelemetrySample>& history);

void BuildPlotSeries(const std::vector<TelemetrySample>& history, PlotSeries& output);

// Long range series from aggregates (min-max band + mean).
// A missing bucket (distance > 1.5 x bucket length) inserts NaN, so the line
// and band have a gap instead of joining points across a period without data.
struct AggregateBandSeries
{
    std::vector<double> minimum;
    std::vector<double> average;
    std::vector<double> maximum;
};

struct AggregatePlotSeries
{
    std::vector<double> timestamps;  // middle of the bucket
    AggregateBandSeries fields[AggregateField::Count];
    std::size_t gapCount = 0;
    std::size_t flaggedSamples = 0;

    void Clear();
};

void BuildAggregateSeries(const AggregateHistory& history, AggregatePlotSeries& output);

// Continuous segments without NaN in a series (for ImPlot::PlotShaded, which
// does not break the band at NaN): pairs [begin, end).
[[nodiscard]] std::vector<std::pair<std::size_t, std::size_t>> FiniteSegments(
    const std::vector<double>& lower, const std::vector<double>& upper);
