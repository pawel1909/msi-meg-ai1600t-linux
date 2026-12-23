#include "GraphPanel.h"

#include "PSU.h"
#include "Localization/Loc.h"
#include "Theme/Theme.h"
#include "implot.h"

#include <algorithm>
#include <cstdint>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <tuple>
#include <utility>

namespace
{
constexpr std::array<double, 9> RangeSeconds{
    60.0,
    300.0,
    900.0,
    1800.0,
    3600.0,
    // Ranges from psud aggregates (/api/v1/telemetry/aggregate).
    6.0 * 3600.0,
    24.0 * 3600.0,
    7.0 * 86400.0,
    30.0 * 86400.0
};

// First range computed from aggregates; shorter ones use the
// samples in GUI memory (1 h).
constexpr std::size_t FirstAggregateRange = 5U;

[[nodiscard]] std::string FormatBucket(std::int64_t seconds)
{
    if (seconds % 3600 == 0)
        return std::to_string(seconds / 3600) + " h";
    if (seconds % 60 == 0)
        return std::to_string(seconds / 60) + " min";
    return std::to_string(seconds) + " s";
}
}

GraphPanel::GraphPanel(PSU& psuReference)
    : psu(psuReference)
{
    constexpr std::size_t expectedCapacity = 3600U;

    history.reserve(expectedCapacity);
    series.Reserve(expectedCapacity);
}

void GraphPanel::RefreshCache()
{
    if (!psu.CopyHistoryIfChanged(historyRevision, history))
        return;

    BuildPlotSeries(history, series);
    const std::array<const std::vector<double>*, SeriesCount> sources{
        &series.power, &series.temperature, &series.efficiency, &series.fanRpm,
        &series.voltage12V, &series.voltage5V, &series.voltage3V3};
    for (std::size_t index = 0; index < sources.size(); ++index)
        DecimateMinMax(series.timestamps, *sources[index], PlotPointLimit, decimated[index]);
}

void GraphPanel::SetVisibleRange(int index) noexcept
{
    if (index >= 0 && index < static_cast<int>(RangeSeconds.size()))
        visibleRangeIndex = index;
}

void GraphPanel::ConfigureTimeAxis()
{
    ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Time);

    if (!autoScroll || series.timestamps.empty())
        return;

    const double end = series.timestamps.back() + 1.0;

    const double start = std::max(
        series.timestamps.front(),
        end - RangeSeconds[static_cast<std::size_t>(visibleRangeIndex)]
    );

    ImPlot::SetupAxisLimits(
        ImAxis_X1,
        start,
        end,
        ImPlotCond_Always
    );
}

void GraphPanel::DrawPlot(
    std::string_view identifier,
    std::string_view seriesLabel,
    std::string_view yLabel,
    const XYSeries& values)
{
    const std::string plotId(identifier);
    const std::string seriesName(seriesLabel);
    const std::string yAxis(yLabel);

    if (ImPlot::BeginPlot(
            plotId.c_str(),
            ImVec2(-1.0F, -1.0F)))
    {
        ImPlot::SetupAxes(
            TR(Graph::TextId::Time),
            yAxis.c_str(),
            ImPlotAxisFlags_None,
            ImPlotAxisFlags_AutoFit
        );

        ConfigureTimeAxis();

        ImPlot::PlotLine(
            seriesName.c_str(),
            values.x.data(),
            values.y.data(),
            static_cast<int>(values.y.size())
        );

        ImPlot::EndPlot();
    }
}

void GraphPanel::DrawRailPlot()
{
    if (ImPlot::BeginPlot(
            "##rail-voltage-history",
            ImVec2(-1.0F, -1.0F)))
    {
        ImPlot::SetupAxes(
            TR(Graph::TextId::Time),
            TR(Graph::TextId::VoltageAxis),
            ImPlotAxisFlags_None,
            ImPlotAxisFlags_AutoFit
        );

        ConfigureTimeAxis();

        const std::array<std::pair<SeriesIndex, Graph::TextId>, 3> rails{{
            {V12, Graph::TextId::Rail12V},
            {V5, Graph::TextId::Rail5V},
            {V3V3, Graph::TextId::Rail3V3}
        }};
        for (const auto& [index, label] : rails)
        {
            const XYSeries& rail = decimated[index];
            ImPlot::PlotLine(
                TR(label),
                rail.x.data(),
                rail.y.data(),
                static_cast<int>(rail.y.size())
            );
        }

        ImPlot::EndPlot();
    }
}

bool GraphPanel::IsAggregateRange() const noexcept
{
    return static_cast<std::size_t>(visibleRangeIndex) >= FirstAggregateRange;
}

void GraphPanel::RefreshAggregateCache()
{
    const std::int64_t range = IsAggregateRange()
        ? static_cast<std::int64_t>(RangeSeconds[static_cast<std::size_t>(visibleRangeIndex)])
        : 0;
    if (range != requestedAggregateRange)
    {
        requestedAggregateRange = range;
        aggregateReady = false;
        psu.SetAggregateRange(range);
    }
    if (range == 0)
        return;

    AggregateHistory fetched;
    std::string error;
    if (!psu.CopyAggregateIfChanged(aggregateRevision, fetched, error))
        return;
    // Response for the previously selected range (changed while fetching).
    if (error.empty() && std::llabs((fetched.toUtc - fetched.fromUtc) - range) > 1)
        return;
    aggregate = std::move(fetched);
    aggregateError = std::move(error);
    BuildAggregateSeries(aggregate, aggregateSeries);
    aggregateReady = true;
}

void GraphPanel::ConfigureAggregateTimeAxis()
{
    ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Time);
    if (!autoScroll || aggregate.toUtc <= aggregate.fromUtc)
        return;
    ImPlot::SetupAxisLimits(ImAxis_X1,
                            static_cast<double>(aggregate.fromUtc),
                            static_cast<double>(aggregate.toUtc),
                            ImPlotCond_Always);
}

void GraphPanel::DrawAggregatePlot(std::string_view identifier,
                                   std::string_view yLabel,
                                   std::size_t field)
{
    const std::string plotId(identifier);
    const std::string yAxis(yLabel);
    const AggregateBandSeries& band = aggregateSeries.fields[field];

    if (ImPlot::BeginPlot(plotId.c_str(), ImVec2(-1.0F, -1.0F)))
    {
        ImPlot::SetupAxes(TR(Graph::TextId::Time), yAxis.c_str(),
                          ImPlotAxisFlags_None, ImPlotAxisFlags_AutoFit);
        ConfigureAggregateTimeAxis();

        // Min-max band drawn in segments: PlotShaded does not break at NaN.
        ImPlotSpec fill;
        fill.FillColor = ImPlot::GetColormapColor(0);
        fill.FillAlpha = 0.25F;
        for (const auto& [begin, end] : FiniteSegments(band.minimum, band.maximum))
        {
            ImPlot::PlotShaded(TR(Graph::TextId::MinMaxBand),
                               aggregateSeries.timestamps.data() + begin,
                               band.minimum.data() + begin,
                               band.maximum.data() + begin,
                               static_cast<int>(end - begin), fill);
        }
        ImPlotSpec line;
        line.LineColor = ImPlot::GetColormapColor(0);
        ImPlot::PlotLine(TR(Graph::TextId::Average),
                         aggregateSeries.timestamps.data(),
                         band.average.data(),
                         static_cast<int>(band.average.size()), line);
        ImPlot::EndPlot();
    }
}

void GraphPanel::DrawAggregateRailPlot()
{
    if (ImPlot::BeginPlot("##rail-voltage-aggregate", ImVec2(-1.0F, -1.0F)))
    {
        ImPlot::SetupAxes(TR(Graph::TextId::Time), TR(Graph::TextId::VoltageAxis),
                          ImPlotAxisFlags_None, ImPlotAxisFlags_AutoFit);
        ConfigureAggregateTimeAxis();

        const std::array<std::pair<std::size_t, Graph::TextId>, 3> rails{{
            {AggregateField::Voltage12V, Graph::TextId::Rail12V},
            {AggregateField::Voltage5V, Graph::TextId::Rail5V},
            {AggregateField::Voltage3V3, Graph::TextId::Rail3V3}
        }};
        int colorIndex = 0;
        for (const auto& [field, label] : rails)
        {
            const AggregateBandSeries& band = aggregateSeries.fields[field];
            const ImVec4 color = ImPlot::GetColormapColor(colorIndex++);
            ImPlotSpec fill;
            fill.FillColor = color;
            fill.FillAlpha = 0.20F;
            for (const auto& [begin, end] : FiniteSegments(band.minimum, band.maximum))
            {
                ImPlot::PlotShaded(TR(label),
                                   aggregateSeries.timestamps.data() + begin,
                                   band.minimum.data() + begin,
                                   band.maximum.data() + begin,
                                   static_cast<int>(end - begin), fill);
            }
            ImPlotSpec line;
            line.LineColor = color;
            ImPlot::PlotLine(TR(label), aggregateSeries.timestamps.data(),
                             band.average.data(),
                             static_cast<int>(band.average.size()), line);
        }
        ImPlot::EndPlot();
    }
}

void GraphPanel::DrawAggregateView()
{
    if (!aggregateReady)
    {
        ImGui::TextDisabled("%s", TR(Graph::TextId::AggregateLoading));
        return;
    }
    if (!aggregateError.empty())
    {
        ImGui::TextWrapped(TR(Graph::TextId::AggregateUnavailable), aggregateError.c_str());
        return;
    }
    const std::string bucket = FormatBucket(aggregate.bucketSeconds);
    ImGui::TextDisabled(TR(Graph::TextId::AggregateInfo), aggregate.resolution.c_str(),
                        bucket.c_str(), aggregate.points.size());
    if (!aggregate.aggregatesComplete)
    {
        ImGui::SameLine();
        ImGui::TextColored(Theme::WarningColor(), "%s",
                           TR(Graph::TextId::AggregateIncomplete));
    }
    if (aggregate.points.empty())
    {
        ImGui::TextWrapped("%s", TR(Graph::TextId::AggregateEmpty));
        return;
    }

    if (ImGui::BeginTabBar("telemetry-aggregate-tabs"))
    {
        const std::array<std::tuple<Graph::TextId, Graph::TextId, std::size_t, const char*>, 4> tabs{{
            {Graph::TextId::Power, Graph::TextId::PowerAxis, AggregateField::Power, "##power-aggregate"},
            {Graph::TextId::Temperature, Graph::TextId::TemperatureAxis, AggregateField::Temperature, "##temperature-aggregate"},
            {Graph::TextId::Efficiency, Graph::TextId::EfficiencyAxis, AggregateField::Efficiency, "##efficiency-aggregate"},
            {Graph::TextId::Fan, Graph::TextId::FanAxis, AggregateField::Fan, "##fan-aggregate"}
        }};
        for (const auto& [title, axis, field, id] : tabs)
        {
            if (ImGui::BeginTabItem(TR(title)))
            {
                DrawAggregatePlot(id, TR(axis), field);
                ImGui::EndTabItem();
            }
        }
        if (ImGui::BeginTabItem(TR(Graph::TextId::Voltages)))
        {
            DrawAggregateRailPlot();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
}

void GraphPanel::Draw(ImVec2 size)
{
    RefreshCache();
    RefreshAggregateCache();

    const std::array<const char*, 9> rangeLabels{
        TR(Graph::TextId::Range1Minute),
        TR(Graph::TextId::Range5Minutes),
        TR(Graph::TextId::Range15Minutes),
        TR(Graph::TextId::Range30Minutes),
        TR(Graph::TextId::Range1Hour),
        TR(Graph::TextId::Range6Hours),
        TR(Graph::TextId::Range24Hours),
        TR(Graph::TextId::Range7Days),
        TR(Graph::TextId::Range30Days)
    };

    ImGui::BeginChild("GraphPanel", size, true);

    ImGui::TextUnformatted(TR(Graph::TextId::Title));

    ImGui::SameLine();

    ImGui::TextDisabled(TR(Graph::TextId::SamplesInMemory), history.size());

    const std::size_t skipped = psu.GetSnapshot().skippedHistoryRecords;
    if (skipped > 0U)
    {
        ImGui::SameLine();
        ImGui::TextColored(Theme::WarningColor(),
                           TR(Graph::TextId::SkippedRecords), skipped);
    }
    if (series.flaggedCount > 0U)
    {
        ImGui::SameLine();
        ImGui::TextDisabled(TR(Graph::TextId::FlaggedSamples), series.flaggedCount);
    }

    ImGui::Separator();

    ImGui::Checkbox(TR(Graph::TextId::FollowLatest), &autoScroll);

    ImGui::SameLine();

    ImGui::SetNextItemWidth(110.0F);

    ImGui::Combo(
        TR(Graph::TextId::Range),
        &visibleRangeIndex,
        rangeLabels.data(),
        static_cast<int>(rangeLabels.size())
    );

    if (IsAggregateRange())
    {
        DrawAggregateView();
        ImGui::EndChild();
        return;
    }

    if (series.timestamps.empty())
    {
        ImGui::TextWrapped("%s", TR(Graph::TextId::EmptyHistory));

        ImGui::EndChild();
        return;
    }

    if (ImGui::BeginTabBar("telemetry-history-tabs"))
    {
        if (ImGui::BeginTabItem(TR(Graph::TextId::Power)))
        {
            DrawPlot(
                "##power-history",
                TR(Graph::TextId::Power),
                TR(Graph::TextId::PowerAxis),
                decimated[Power]
            );

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem(TR(Graph::TextId::Temperature)))
        {
            DrawPlot(
                "##temperature-history",
                TR(Graph::TextId::Temperature),
                TR(Graph::TextId::TemperatureAxis),
                decimated[Temperature]
            );

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem(TR(Graph::TextId::Efficiency)))
        {
            DrawPlot(
                "##efficiency-history",
                TR(Graph::TextId::Efficiency),
                TR(Graph::TextId::EfficiencyAxis),
                decimated[Efficiency]
            );

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem(TR(Graph::TextId::Fan)))
        {
            DrawPlot(
                "##fan-history",
                TR(Graph::TextId::Fan),
                TR(Graph::TextId::FanAxis),
                decimated[Fan]
            );

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem(TR(Graph::TextId::Voltages)))
        {
            DrawRailPlot();
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    ImGui::EndChild();
}