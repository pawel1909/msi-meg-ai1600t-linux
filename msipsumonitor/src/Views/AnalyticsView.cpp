#include "Views/AnalyticsView.h"

#include "Core/ApiParsers.h"
#include "Core/AppContext.h"
#include "Core/Export.h"
#include "Core/Format.h"
#include "Core/Parsers.h"
#include "Localization/Loc.h"
#include "PSU.h"
#include "Theme/Theme.h"
#include "Views/ViewCommon.h"
#include "implot.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
using Json = nlohmann::json;
using ApiParsers::Number;

constexpr std::array<int, 4> BinWidths{25, 50, 100, 200};
constexpr std::array<const char*, 3> PresetNames{"day", "week", "month"};
constexpr std::int64_t DynamicsMaxRange = 7 * 86400;

const char* TabKey(int tab)
{
    static constexpr const char* keys[] = {"analytics.trend", "analytics.load", "analytics.thermal",
                                           "analytics.efficiency", "analytics.rails",
                                           "analytics.dynamics", "analytics.compare"};
    return keys[tab];
}

struct TrendField
{
    std::size_t field;
    Graph::TextId name;
    Graph::TextId axis;
    int decimals;
    const char* unit;
};

constexpr std::array<TrendField, AggregateField::Count> TrendFields{{
    {AggregateField::Power, Graph::TextId::Power, Graph::TextId::PowerAxis, 1, "W"},
    {AggregateField::Temperature, Graph::TextId::Temperature, Graph::TextId::TemperatureAxis, 1, "°C"},
    {AggregateField::Efficiency, Graph::TextId::Efficiency, Graph::TextId::EfficiencyAxis, 1, "%"},
    {AggregateField::Fan, Graph::TextId::Fan, Graph::TextId::FanAxis, 0, "RPM"},
    {AggregateField::Voltage12V, Graph::TextId::Rail12V, Graph::TextId::VoltageAxis, 3, "V"},
    {AggregateField::Voltage5V, Graph::TextId::Rail5V, Graph::TextId::VoltageAxis, 3, "V"},
    {AggregateField::Voltage3V3, Graph::TextId::Rail3V3, Graph::TextId::VoltageAxis, 3, "V"},
}};

std::string Num(double value, int decimals, const char* unit = nullptr)
{
    return Format::Value(value, decimals, unit, Theme::Decimal());
}

std::string BucketText(std::int64_t seconds)
{
    if (seconds <= 0)
        return Format::Missing;
    return Format::Duration(static_cast<double>(seconds));
}

const Json& Field(const Json& object, const char* key)
{
    static const Json empty;
    if (!object.is_object())
        return empty;
    const auto iterator = object.find(key);
    return iterator == object.end() ? empty : *iterator;
}

// "label | value" table in two columns of pairs.
void StatTable(const char* id, const std::vector<std::pair<const char*, std::string>>& rows)
{
    if (!ImGui::BeginTable(id, 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV))
        return;
    for (const auto& [label, value] : rows)
    {
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", label);
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(value.c_str());
    }
    ImGui::EndTable();
}

struct CompareMetric
{
    const char* key;
    Ui::TextId label;
    int decimals;
    const char* unit;
};

constexpr std::array<CompareMetric, 25> CompareMetrics{{
    {"power_w_avg", Ui::TextId::CmpPowerAvg, 1, "W"},
    {"power_w_min", Ui::TextId::CmpPowerMin, 1, "W"},
    {"power_w_max", Ui::TextId::CmpPowerMax, 1, "W"},
    {"power_w_p50", Ui::TextId::CmpPowerP50, 1, "W"},
    {"power_w_p95", Ui::TextId::CmpPowerP95, 1, "W"},
    {"power_w_p99", Ui::TextId::CmpPowerP99, 1, "W"},
    {"energy_wh_from_samples", Ui::TextId::CmpEnergy, 1, "Wh"},
    {"coverage_percent", Ui::TextId::CmpCoverage, 1, "%"},
    {"load_0_10_percent", Ui::TextId::CmpLoad0_10, 1, "%"},
    {"load_10_20_percent", Ui::TextId::CmpLoad10_20, 1, "%"},
    {"load_20_50_percent", Ui::TextId::CmpLoad20_50, 1, "%"},
    {"load_50_80_percent", Ui::TextId::CmpLoad50_80, 1, "%"},
    {"load_80_100_percent", Ui::TextId::CmpLoad80_100, 1, "%"},
    {"load_over_100_percent", Ui::TextId::CmpLoadOver100, 1, "%"},
    {"efficiency_percent_avg", Ui::TextId::CmpEfficiencyAvg, 2, "%"},
    {"input_power_estimated_w_avg", Ui::TextId::CmpInputAvg, 1, "W"},
    {"losses_estimated_w_avg", Ui::TextId::CmpLossesAvg, 1, "W"},
    {"temperature_c_avg", Ui::TextId::CmpTemperatureAvg, 1, "°C"},
    {"temperature_c_max", Ui::TextId::CmpTemperatureMax, 1, "°C"},
    {"fan_rpm_avg", Ui::TextId::CmpFanAvg, 0, "RPM"},
    {"fan_rpm_max", Ui::TextId::CmpFanMax, 0, "RPM"},
    {"voltage_12v_avg", Ui::TextId::CmpV12Avg, 3, "V"},
    {"voltage_12v_min", Ui::TextId::CmpV12Min, 3, "V"},
    {"voltage_5v_avg", Ui::TextId::CmpV5Avg, 3, "V"},
    {"voltage_3v3_avg", Ui::TextId::CmpV33Avg, 3, "V"},
}};
} // namespace

AnalyticsView::AnalyticsView(AppContext& context)
    : context_(context)
{
}

std::string AnalyticsView::Signature(Tab tab) const
{
    std::string signature = std::to_string(rangeIndex_);
    if (tab == LoadProfile || tab == Thermal || tab == Efficiency)
        signature += "/bin" + std::to_string(binIndex_);
    if (tab == Compare)
        signature = std::string("preset/") + PresetNames[static_cast<std::size_t>(comparePreset_)];
    return signature;
}

std::string AnalyticsView::PathFor(Tab tab, std::int64_t nowUtc) const
{
    std::int64_t range = ViewCommon::Ranges[static_cast<std::size_t>(rangeIndex_)].seconds;
    if (tab == Dynamics)
        range = std::min(range, DynamicsMaxRange);
    const std::string window = "from=" + std::to_string(std::max<std::int64_t>(0, nowUtc - range)) +
                               "&to=" + std::to_string(nowUtc);
    const std::string bin = "&bin_w=" + std::to_string(BinWidths[static_cast<std::size_t>(binIndex_)]);
    switch (tab)
    {
    case Trend:
    {
        std::string fields;
        for (const char* name : AggregateField::ApiNames)
        {
            if (!fields.empty())
                fields += ',';
            fields += name;
        }
        return "/api/v1/telemetry/aggregate?" + window + "&fields=" + fields + "&max_points=2000";
    }
    case LoadProfile: return "/api/v1/analytics/load-profile?" + window + bin;
    case Thermal: return "/api/v1/analytics/thermal?" + window + bin;
    case Efficiency: return "/api/v1/analytics/efficiency?" + window + bin;
    case Rails: return "/api/v1/analytics/rails?" + window;
    case Dynamics: return "/api/v1/analytics/dynamics?" + window;
    case Compare:
        return std::string("/api/v1/analytics/compare?preset=") +
               PresetNames[static_cast<std::size_t>(comparePreset_)];
    case TabCount: break;
    }
    return {};
}

void AnalyticsView::RequestIfNeeded(Tab tab, bool force)
{
    const std::int64_t now = ViewCommon::NowUtc();
    const std::int64_t range = ViewCommon::Ranges[static_cast<std::size_t>(rangeIndex_)].seconds;
    // Short ranges refresh more often ("live" data), long ones rarely.
    const std::int64_t refreshSeconds = range <= 3600 ? 10 : (range <= 86400 ? 60 : 300);
    const std::string signature = Signature(tab);
    if (!force && signature == requestedSignature_[tab] && now - requestedAt_[tab] < refreshSeconds)
        return;
    requestedSignature_[tab] = signature;
    requestedAt_[tab] = now;
    context_.api.Request(TabKey(tab), PathFor(tab, now), 15000L);
}

void AnalyticsView::Refresh(Tab tab)
{
    ApiResponse fetched;
    if (!context_.api.CopyIfChanged(TabKey(tab), revisions_[tab], fetched))
        return;
    // A background refresh (Loading for the same parameters) keeps the
    // previous result; a result for other parameters is not shown.
    const bool keepPrevious = fetched.state == ApiResponse::State::Loading &&
                              responses_[tab].state == ApiResponse::State::Ok &&
                              requestedSignature_[tab] == lastShownSignature_[tab];
    if (keepPrevious)
        return;
    responses_[tab] = std::move(fetched);
    if (responses_[tab].state == ApiResponse::State::Ok)
        lastShownSignature_[tab] = requestedSignature_[tab];
    if (tab == Trend)
    {
        trendError_.clear();
        trend_ = AggregateHistory{};
        trendSeries_.Clear();
        if (responses_[tab].state == ApiResponse::State::Ok)
        {
            try
            {
                trend_ = Parsers::ParseAggregateResponse(responses_[tab].body, 2000U);
                BuildAggregateSeries(trend_, trendSeries_);
            }
            catch (const std::exception& exception)
            {
                trendError_ = exception.what();
            }
        }
    }
}

void AnalyticsView::DrawSourceLine(const Json& body)
{
    const std::string resolution = ApiParsers::String(body, "resolution", 8);
    const std::string bucket = BucketText(ApiParsers::Integer(body, "bucket_seconds"));
    const std::string coverage = Num(Number(body, "coverage_percent"), 1, "%");
    ImGui::TextDisabled(TR(Ui::TextId::SourceInfo), resolution.c_str(), bucket.c_str(),
                        static_cast<long long>(ApiParsers::Integer(body, "valid_samples")),
                        static_cast<long long>(ApiParsers::Integer(body, "flagged_samples")),
                        coverage.c_str());
    if (ApiParsers::Boolean(body, "cached"))
    {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", TR(Ui::TextId::Cached));
    }
    if (ApiParsers::String(body, "distribution", 16) == "bucket_means")
        ImGui::TextDisabled("%s", TR(Ui::TextId::BucketMeansNote));
    if (!ApiParsers::Boolean(body, "aggregates_complete", true))
        Icons::Text(Icon::Warning, Theme::WarningColor(), TR(Ui::TextId::AggregatesIncomplete));
}

void AnalyticsView::RememberPlotRect()
{
    hasPlotRect_ = true;
    plotMin_ = ImGui::GetItemRectMin();
    plotMax_ = ImGui::GetItemRectMax();
}

void AnalyticsView::DrawTrend()
{
    if (!trendError_.empty())
    {
        Icons::Text(Icon::Critical, Theme::ErrorColor(), TR(Ui::TextId::RequestFailed));
        ImGui::TextWrapped("%s", trendError_.c_str());
        return;
    }
    const std::string bucket = BucketText(trend_.bucketSeconds);
    ImGui::TextDisabled(TR(Ui::TextId::TrendInfo), trend_.resolution.c_str(), bucket.c_str(),
                        trend_.points.size(), trendSeries_.gapCount);
    if (!trend_.aggregatesComplete)
        Icons::Text(Icon::Warning, Theme::WarningColor(), TR(Ui::TextId::AggregatesIncomplete));

    const std::array<const char*, TrendFields.size()> names{
        TR(TrendFields[0].name), TR(TrendFields[1].name), TR(TrendFields[2].name),
        TR(TrendFields[3].name), TR(TrendFields[4].name), TR(TrendFields[5].name),
        TR(TrendFields[6].name)};
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 10.0F);
    ImGui::Combo(TR(Ui::TextId::Parameter), &trendField_, names.data(), static_cast<int>(names.size()));

    if (trend_.points.empty())
    {
        ImGui::TextWrapped("%s", TR(Ui::TextId::NoDataInRange));
        hasPlotRect_ = false;
        return;
    }

    const TrendField& field = TrendFields[static_cast<std::size_t>(trendField_)];
    const AggregateBandSeries& band = trendSeries_.fields[field.field];
    if (ImPlot::BeginPlot("##analytics-trend", ImVec2(-1.0F, -1.0F)))
    {
        ImPlot::SetupAxes(TR(Graph::TextId::Time), TR(field.axis), ImPlotAxisFlags_None,
                          ImPlotAxisFlags_AutoFit);
        ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Time);
        ImPlot::SetupAxisLimits(ImAxis_X1, static_cast<double>(trend_.fromUtc),
                                static_cast<double>(trend_.toUtc), ImPlotCond_Always);
        ImPlotSpec fill;
        fill.FillColor = ImPlot::GetColormapColor(0);
        fill.FillAlpha = 0.25F;
        for (const auto& [begin, end] : FiniteSegments(band.minimum, band.maximum))
        {
            ImPlot::PlotShaded(TR(Graph::TextId::MinMaxBand), trendSeries_.timestamps.data() + begin,
                               band.minimum.data() + begin, band.maximum.data() + begin,
                               static_cast<int>(end - begin), fill);
        }
        ImPlotSpec line;
        line.LineColor = ImPlot::GetColormapColor(0);
        ImPlot::PlotLine(TR(Graph::TextId::Average), trendSeries_.timestamps.data(),
                         band.average.data(), static_cast<int>(band.average.size()), line);
        ImPlot::EndPlot();
        RememberPlotRect();
    }
}

void AnalyticsView::DrawLoadProfile(const Json& body)
{
    DrawSourceLine(body);
    const Json& power = Field(body, "power_w");
    StatTable("load-stats", {
        {TR(Ui::TextId::StatAverage), Num(Number(power, "avg"), 1, "W")},
        {TR(Ui::TextId::StatMinimum), Num(Number(power, "min"), 1, "W")},
        {TR(Ui::TextId::StatMaximum), Num(Number(power, "max"), 1, "W")},
        {TR(Ui::TextId::StatStdDev), Num(Number(power, "stddev"), 1, "W")},
        {"P50", Num(Number(power, "p50"), 1, "W")},
        {"P95", Num(Number(power, "p95"), 1, "W")},
        {"P99", Num(Number(power, "p99"), 1, "W")},
        {TR(Ui::TextId::LoadAverage), Num(Number(body, "load_avg_percent"), 1, "%")},
        {TR(Ui::TextId::LoadMaximum), Num(Number(body, "load_max_percent"), 1, "%")},
    });

    const Json& histogram = Field(body, "histogram");
    if (!histogram.is_array() || histogram.empty())
    {
        ImGui::TextWrapped("%s", TR(Ui::TextId::NoDataInRange));
        hasPlotRect_ = false;
        return;
    }
    std::vector<double> centers;
    std::vector<double> percent;
    double width = 50.0;
    for (const Json& bin : histogram)
    {
        const double from = Number(bin, "from_w");
        const double to = Number(bin, "to_w");
        if (!std::isfinite(from) || !std::isfinite(to))
            continue;
        width = to - from;
        centers.push_back((from + to) / 2.0);
        const double value = Number(bin, "percent");
        percent.push_back(std::isfinite(value) ? value : 0.0);
    }

    const float tableHeight = ImGui::GetTextLineHeightWithSpacing() * 8.5F;
    const float plotHeight = std::max(ImGui::GetContentRegionAvail().y - tableHeight, ImGui::GetFontSize() * 10.0F);
    if (ImPlot::BeginPlot("##load-histogram", ImVec2(-1.0F, plotHeight)))
    {
        ImPlot::SetupAxes(TR(Graph::TextId::PowerAxis), TR(Ui::TextId::ShareOfTimeAxis),
                          ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
        ImPlot::PlotBars(TR(Ui::TextId::ShareOfTime), centers.data(), percent.data(),
                         static_cast<int>(centers.size()), width * 0.9);
        ImPlot::EndPlot();
        RememberPlotRect();
    }

    if (ImGui::BeginTable("load-ranges", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg))
    {
        ImGui::TableSetupColumn(TR(Ui::TextId::LoadRange));
        ImGui::TableSetupColumn(TR(Ui::TextId::PowerRange));
        ImGui::TableSetupColumn(TR(Ui::TextId::Samples));
        ImGui::TableSetupColumn(TR(Ui::TextId::ShareOfTime));
        ImGui::TableHeadersRow();
        for (const Json& row : Field(body, "load_ranges"))
        {
            const double fromPercent = Number(row, "from_percent");
            const double toPercent = Number(row, "to_percent");
            const double fromW = Number(row, "from_w");
            const double toW = Number(row, "to_w");
            ImGui::TableNextColumn();
            if (std::isfinite(toPercent))
                ImGui::Text("%.0f–%.0f %%", fromPercent, toPercent);
            else
                ImGui::Text("> %.0f %%", fromPercent);
            ImGui::TableNextColumn();
            if (std::isfinite(toW))
                ImGui::Text("%.0f–%.0f W", fromW, toW);
            else
                ImGui::Text("> %.0f W", fromW);
            ImGui::TableNextColumn();
            ImGui::Text("%lld", static_cast<long long>(ApiParsers::Integer(row, "samples")));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Num(Number(row, "percent"), 1, "%").c_str());
        }
        ImGui::EndTable();
    }
}

void AnalyticsView::DrawThermal(const Json& body)
{
    DrawSourceLine(body);
    const Json& temperature = Field(body, "temperature_c");
    const Json& fan = Field(body, "fan_rpm");
    const Json& correlation = Field(body, "correlation");
    StatTable("thermal-stats", {
        {TR(Ui::TextId::TemperatureAverage), Num(Number(temperature, "avg"), 1, "°C")},
        {TR(Ui::TextId::TemperatureMaximum), Num(Number(temperature, "max"), 1, "°C")},
        {TR(Ui::TextId::FanAverage), Num(Number(fan, "avg"), 0, "RPM")},
        {TR(Ui::TextId::FanMaximum), Num(Number(fan, "max"), 0, "RPM")},
        {TR(Ui::TextId::CorrelationPowerTemperature), Num(Number(correlation, "power_temperature"), 3)},
        {TR(Ui::TextId::CorrelationPowerFan), Num(Number(correlation, "power_fan"), 3)},
    });
    const Json& bins = Field(body, "bins");
    if (!bins.is_array() || bins.empty())
    {
        ImGui::TextWrapped("%s", TR(Ui::TextId::NoDataInRange));
        hasPlotRect_ = false;
        return;
    }
    std::vector<double> centers, temperatureAvg, temperatureMin, temperatureMax, fanAvg;
    for (const Json& bin : bins)
    {
        centers.push_back((Number(bin, "from_w") + Number(bin, "to_w")) / 2.0);
        temperatureAvg.push_back(Number(bin, "temperature_c", "avg"));
        temperatureMin.push_back(Number(bin, "temperature_c", "min"));
        temperatureMax.push_back(Number(bin, "temperature_c", "max"));
        fanAvg.push_back(Number(bin, "fan_rpm", "avg"));
    }
    if (ImPlot::BeginPlot("##thermal", ImVec2(-1.0F, -1.0F)))
    {
        ImPlot::SetupAxes(TR(Graph::TextId::PowerAxis), TR(Graph::TextId::TemperatureAxis),
                          ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
        ImPlot::SetupAxis(ImAxis_Y2, TR(Graph::TextId::FanAxis), ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_Opposite);
        ImPlotSpec fill;
        fill.FillColor = ImPlot::GetColormapColor(0);
        fill.FillAlpha = 0.25F;
        for (const auto& [begin, end] : FiniteSegments(temperatureMin, temperatureMax))
            ImPlot::PlotShaded(TR(Graph::TextId::MinMaxBand), centers.data() + begin, temperatureMin.data() + begin,
                               temperatureMax.data() + begin, static_cast<int>(end - begin), fill);
        ImPlotSpec temperatureLine;
        temperatureLine.LineColor = ImPlot::GetColormapColor(0);
        temperatureLine.Marker = ImPlotMarker_Circle;
        ImPlot::PlotLine(TR(Ui::TextId::TemperatureAverage), centers.data(), temperatureAvg.data(),
                         static_cast<int>(centers.size()), temperatureLine);
        ImPlot::SetAxes(ImAxis_X1, ImAxis_Y2);
        ImPlotSpec fanLine;
        fanLine.LineColor = ImPlot::GetColormapColor(1);
        fanLine.Marker = ImPlotMarker_Square;
        ImPlot::PlotLine(TR(Ui::TextId::FanAverage), centers.data(), fanAvg.data(),
                         static_cast<int>(centers.size()), fanLine);
        ImPlot::EndPlot();
        RememberPlotRect();
    }
}

void AnalyticsView::DrawEfficiency(const Json& body)
{
    DrawSourceLine(body);
    Icons::Text(Icon::Info, Theme::InfoColor(), TR(Ui::TextId::EfficiencyNote));
    const Json& efficiency = Field(body, "efficiency_percent");
    StatTable("efficiency-stats", {
        {TR(Ui::TextId::StatAverage), Num(Number(efficiency, "avg"), 2, "%")},
        {TR(Ui::TextId::StatMinimum), Num(Number(efficiency, "min"), 2, "%")},
        {TR(Ui::TextId::StatMaximum), Num(Number(efficiency, "max"), 2, "%")},
        {TR(Ui::TextId::StatStdDev), Num(Number(efficiency, "stddev"), 2, "%")},
        {TR(Ui::TextId::InputEstimated), Num(Number(body, "input_power_estimated_w_avg"), 1, "W")},
        {TR(Ui::TextId::LossesEstimated), Num(Number(body, "losses_estimated_w_avg"), 1, "W")},
    });
    const Json& bins = Field(body, "bins");
    if (!bins.is_array() || bins.empty())
    {
        ImGui::TextWrapped("%s", TR(Ui::TextId::NoDataInRange));
        hasPlotRect_ = false;
        return;
    }
    std::vector<double> load, average, minimum, maximum;
    for (const Json& bin : bins)
    {
        load.push_back(Number(bin, "load_percent_mid"));
        average.push_back(Number(bin, "efficiency_percent", "avg"));
        minimum.push_back(Number(bin, "efficiency_percent", "min"));
        maximum.push_back(Number(bin, "efficiency_percent", "max"));
    }
    if (ImPlot::BeginPlot("##efficiency", ImVec2(-1.0F, -1.0F)))
    {
        ImPlot::SetupAxes(TR(Ui::TextId::LoadAxis), TR(Graph::TextId::EfficiencyAxis),
                          ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
        ImPlotSpec fill;
        fill.FillColor = ImPlot::GetColormapColor(0);
        fill.FillAlpha = 0.25F;
        for (const auto& [begin, end] : FiniteSegments(minimum, maximum))
            ImPlot::PlotShaded(TR(Graph::TextId::MinMaxBand), load.data() + begin, minimum.data() + begin,
                               maximum.data() + begin, static_cast<int>(end - begin), fill);
        ImPlotSpec line;
        line.LineColor = ImPlot::GetColormapColor(0);
        line.Marker = ImPlotMarker_Circle;
        ImPlot::PlotLine(TR(Ui::TextId::ReportedEfficiency), load.data(), average.data(),
                         static_cast<int>(load.size()), line);
        ImPlot::EndPlot();
        RememberPlotRect();
    }
}

void AnalyticsView::DrawRails(const Json& body)
{
    DrawSourceLine(body);
    hasPlotRect_ = false;
    const Json& rails = Field(body, "rails");
    if (!rails.is_array() || rails.empty())
    {
        ImGui::TextWrapped("%s", TR(Ui::TextId::NoDataInRange));
        return;
    }
    if (ImGui::BeginTable("rails", 9, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
    {
        for (Ui::TextId header : {Ui::TextId::Rail, Ui::TextId::Nominal, Ui::TextId::StatAverage,
                                  Ui::TextId::StatMinimum, Ui::TextId::StatMaximum, Ui::TextId::StatStdDev,
                                  Ui::TextId::DeviationRange, Ui::TextId::OutsideAtxBand,
                                  Ui::TextId::CurrentAverage})
            ImGui::TableSetupColumn(TR(header));
        ImGui::TableHeadersRow();
        for (const Json& rail : rails)
        {
            const Json& voltage = Field(rail, "voltage_v");
            const Json& deviation = Field(rail, "deviation_percent");
            ImGui::TableNextColumn();
            const std::string name = ApiParsers::String(rail, "name", 8);
            ImGui::TextUnformatted(name == "12v" ? "12 V" : name == "5v" ? "5 V" : name == "3v3" ? "3,3 V" : name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Num(Number(rail, "nominal_v"), 2, "V").c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Num(Number(voltage, "avg"), 3, "V").c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Num(Number(voltage, "min"), 3, "V").c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Num(Number(voltage, "max"), 3, "V").c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Num(Number(voltage, "stddev"), 4, "V").c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%s … %s", Format::Signed(Number(deviation, "min"), 2, "%", Theme::Decimal()).c_str(),
                        Format::Signed(Number(deviation, "max"), 2, "%", Theme::Decimal()).c_str());
            ImGui::TableNextColumn();
            const double outside = Number(rail, "outside_band_percent");
            if (std::isfinite(outside) && outside > 0.0)
                Icons::Text(Icon::Warning, Theme::WarningColor(), Num(outside, 2, "%").c_str());
            else
                ImGui::TextUnformatted(Num(outside, 2, "%").c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Num(Number(rail, "current_a", "avg"), 2, "A").c_str());
        }
        ImGui::EndTable();
    }
    ImGui::TextDisabled("%s", TR(Ui::TextId::RailsNote));
}

void AnalyticsView::DrawDynamics(const Json& body)
{
    DrawSourceLine(body);
    hasPlotRect_ = false;
    if (ViewCommon::Ranges[static_cast<std::size_t>(rangeIndex_)].seconds > DynamicsMaxRange)
        Icons::Text(Icon::Info, Theme::InfoColor(), TR(Ui::TextId::DynamicsClamped));
    const Json& windows = Field(body, "windows");
    if (!windows.is_array() || windows.empty())
    {
        ImGui::TextWrapped("%s", TR(Ui::TextId::NoDataInRange));
        return;
    }
    if (ImGui::BeginTable("dynamics", 7, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
    {
        for (Ui::TextId header : {Ui::TextId::Window, Ui::TextId::Pairs, Ui::TextId::MaxRise,
                                  Ui::TextId::When, Ui::TextId::MaxFall, Ui::TextId::When,
                                  Ui::TextId::ChangeP95})
            ImGui::TableSetupColumn(TR(header));
        ImGui::TableHeadersRow();
        for (const Json& window : windows)
        {
            ImGui::TableNextColumn();
            ImGui::Text("%lld s", static_cast<long long>(ApiParsers::Integer(window, "window_s")));
            ImGui::TableNextColumn();
            ImGui::Text("%lld", static_cast<long long>(ApiParsers::Integer(window, "pairs")));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Format::Signed(Number(window, "max_rise_w"), 1, "W", Theme::Decimal()).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Format::LocalTime(ApiParsers::Integer(window, "max_rise_at")).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Format::Signed(-std::fabs(Number(window, "max_fall_w")), 1, "W", Theme::Decimal()).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Format::LocalTime(ApiParsers::Integer(window, "max_fall_at")).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Num(Number(window, "abs_change_w", "p95"), 1, "W").c_str());
        }
        ImGui::EndTable();
    }
}

void AnalyticsView::DrawCompare(const Json& body)
{
    hasPlotRect_ = false;
    const Json& a = Field(body, "a");
    const Json& b = Field(body, "b");
    ImGui::TextDisabled(TR(Ui::TextId::ComparePeriods),
                        Format::LocalTime(ApiParsers::Integer(a, "from")).c_str(),
                        Format::LocalTime(ApiParsers::Integer(a, "to")).c_str(),
                        Format::LocalTime(ApiParsers::Integer(b, "from")).c_str(),
                        Format::LocalTime(ApiParsers::Integer(b, "to")).c_str());
    if (ApiParsers::String(body, "distribution", 16) == "bucket_means")
        ImGui::TextDisabled("%s", TR(Ui::TextId::BucketMeansNote));
    const Json& metricsA = Field(a, "metrics");
    const Json& metricsB = Field(b, "metrics");
    const Json& delta = Field(body, "delta");
    const Json& deltaPercent = Field(body, "delta_percent");
    if (ImGui::BeginTable("compare", 5, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
                                            ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        for (Ui::TextId header : {Ui::TextId::Metric, Ui::TextId::PeriodA, Ui::TextId::PeriodB,
                                  Ui::TextId::Delta, Ui::TextId::DeltaPercent})
            ImGui::TableSetupColumn(TR(header));
        ImGui::TableHeadersRow();
        for (const CompareMetric& metric : CompareMetrics)
        {
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(TR(metric.label));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Num(Number(metricsA, metric.key), metric.decimals, metric.unit).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Num(Number(metricsB, metric.key), metric.decimals, metric.unit).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Format::Signed(Number(delta, metric.key), metric.decimals, metric.unit,
                                                  Theme::Decimal()).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Format::Signed(Number(deltaPercent, metric.key), 1, "%",
                                                  Theme::Decimal()).c_str());
        }
        ImGui::EndTable();
    }
}

std::string AnalyticsView::BuildCsv() const
{
    using Export::CsvNumber;
    const ApiResponse& response = responses_[activeTab_];
    const Json& body = response.body;
    std::string csv;
    switch (activeTab_)
    {
    case Trend:
        csv = "bucket_start_utc,time_local,samples,flagged";
        for (const char* name : AggregateField::ApiNames)
            csv += std::string(",") + name + "_min," + name + "_avg," + name + "_max";
        csv += '\n';
        for (const AggregatePoint& point : trend_.points)
        {
            csv += std::to_string(point.bucketStartUtc) + ',' + Format::LocalTime(point.bucketStartUtc) + ',' +
                   std::to_string(point.samples) + ',' + std::to_string(point.flagged);
            for (const AggregateValue& value : point.values)
                csv += ',' + CsvNumber(value.minimum) + ',' + CsvNumber(value.average) + ',' + CsvNumber(value.maximum);
            csv += '\n';
        }
        break;
    case LoadProfile:
        csv = "from_w,to_w,samples,percent\n";
        for (const Json& bin : Field(body, "histogram"))
            csv += CsvNumber(Number(bin, "from_w")) + ',' + CsvNumber(Number(bin, "to_w")) + ',' +
                   std::to_string(ApiParsers::Integer(bin, "samples")) + ',' + CsvNumber(Number(bin, "percent")) + '\n';
        csv += "\nfrom_percent,to_percent,from_w,to_w,samples,percent\n";
        for (const Json& row : Field(body, "load_ranges"))
            csv += CsvNumber(Number(row, "from_percent")) + ',' + CsvNumber(Number(row, "to_percent")) + ',' +
                   CsvNumber(Number(row, "from_w")) + ',' + CsvNumber(Number(row, "to_w")) + ',' +
                   std::to_string(ApiParsers::Integer(row, "samples")) + ',' + CsvNumber(Number(row, "percent")) + '\n';
        break;
    case Thermal:
        csv = "from_w,to_w,samples,temperature_c_avg,temperature_c_min,temperature_c_max,fan_rpm_avg,fan_rpm_min,fan_rpm_max\n";
        for (const Json& bin : Field(body, "bins"))
            csv += CsvNumber(Number(bin, "from_w")) + ',' + CsvNumber(Number(bin, "to_w")) + ',' +
                   std::to_string(ApiParsers::Integer(bin, "samples")) + ',' +
                   CsvNumber(Number(bin, "temperature_c", "avg")) + ',' + CsvNumber(Number(bin, "temperature_c", "min")) + ',' +
                   CsvNumber(Number(bin, "temperature_c", "max")) + ',' + CsvNumber(Number(bin, "fan_rpm", "avg")) + ',' +
                   CsvNumber(Number(bin, "fan_rpm", "min")) + ',' + CsvNumber(Number(bin, "fan_rpm", "max")) + '\n';
        break;
    case Efficiency:
        csv = "from_w,to_w,load_percent_mid,samples,efficiency_percent_avg,efficiency_percent_min,efficiency_percent_max,"
              "input_power_estimated_w_avg,losses_estimated_w_avg\n";
        for (const Json& bin : Field(body, "bins"))
            csv += CsvNumber(Number(bin, "from_w")) + ',' + CsvNumber(Number(bin, "to_w")) + ',' +
                   CsvNumber(Number(bin, "load_percent_mid")) + ',' + std::to_string(ApiParsers::Integer(bin, "samples")) + ',' +
                   CsvNumber(Number(bin, "efficiency_percent", "avg")) + ',' + CsvNumber(Number(bin, "efficiency_percent", "min")) + ',' +
                   CsvNumber(Number(bin, "efficiency_percent", "max")) + ',' + CsvNumber(Number(bin, "input_power_estimated_w_avg")) + ',' +
                   CsvNumber(Number(bin, "losses_estimated_w_avg")) + '\n';
        break;
    case Rails:
        csv = "rail,nominal_v,voltage_avg,voltage_min,voltage_max,voltage_stddev,deviation_min_percent,"
              "deviation_max_percent,outside_band_percent,current_avg_a\n";
        for (const Json& rail : Field(body, "rails"))
            csv += Export::CsvField(ApiParsers::String(rail, "name", 8)) + ',' + CsvNumber(Number(rail, "nominal_v")) + ',' +
                   CsvNumber(Number(rail, "voltage_v", "avg")) + ',' + CsvNumber(Number(rail, "voltage_v", "min")) + ',' +
                   CsvNumber(Number(rail, "voltage_v", "max")) + ',' + CsvNumber(Number(rail, "voltage_v", "stddev")) + ',' +
                   CsvNumber(Number(rail, "deviation_percent", "min")) + ',' + CsvNumber(Number(rail, "deviation_percent", "max")) + ',' +
                   CsvNumber(Number(rail, "outside_band_percent")) + ',' + CsvNumber(Number(rail, "current_a", "avg")) + '\n';
        break;
    case Dynamics:
        csv = "window_s,pairs,max_rise_w,max_rise_at_utc,max_fall_w,max_fall_at_utc,abs_change_p95_w\n";
        for (const Json& window : Field(body, "windows"))
            csv += std::to_string(ApiParsers::Integer(window, "window_s")) + ',' +
                   std::to_string(ApiParsers::Integer(window, "pairs")) + ',' + CsvNumber(Number(window, "max_rise_w")) + ',' +
                   std::to_string(ApiParsers::Integer(window, "max_rise_at")) + ',' + CsvNumber(Number(window, "max_fall_w")) + ',' +
                   std::to_string(ApiParsers::Integer(window, "max_fall_at")) + ',' +
                   CsvNumber(Number(window, "abs_change_w", "p95")) + '\n';
        break;
    case Compare:
        csv = "metric,period_a,period_b,delta,delta_percent\n";
        for (const CompareMetric& metric : CompareMetrics)
            csv += std::string(metric.key) + ',' + CsvNumber(Number(Field(Field(body, "a"), "metrics"), metric.key)) + ',' +
                   CsvNumber(Number(Field(Field(body, "b"), "metrics"), metric.key)) + ',' +
                   CsvNumber(Number(Field(body, "delta"), metric.key)) + ',' +
                   CsvNumber(Number(Field(body, "delta_percent"), metric.key)) + '\n';
        break;
    case TabCount: break;
    }
    return csv;
}

void AnalyticsView::ExportCsv()
{
    static constexpr const char* names[] = {"trend", "load-profile", "thermal", "efficiency",
                                            "rails", "dynamics", "compare"};
    const std::string path = Export::DefaultExportPath(std::string("analytics-") + names[activeTab_], "csv",
                                                       ViewCommon::NowUtc());
    std::string error;
    exportFailed_ = !Export::WriteTextFile(path, BuildCsv(), error);
    exportMessage_ = exportFailed_ ? error : path;
}

void AnalyticsView::ExportPng()
{
    static constexpr const char* names[] = {"trend", "load-profile", "thermal", "efficiency",
                                            "rails", "dynamics", "compare"};
    context_.capture.pending = true;
    context_.capture.minimum = plotMin_;
    context_.capture.maximum = plotMax_;
    context_.capture.path = Export::DefaultExportPath(std::string("analytics-") + names[activeTab_], "png",
                                                      ViewCommon::NowUtc());
    context_.captureMessage.clear();
    exportMessage_.clear();
}

bool AnalyticsView::SelectTab(const char* name)
{
    static constexpr const char* names[] = {"trend", "load-profile", "thermal", "efficiency",
                                            "rails", "dynamics", "compare"};
    for (int tab = 0; tab < TabCount; ++tab)
    {
        if (std::string_view(name) == names[tab])
        {
            pendingTab_ = tab;
            return true;
        }
    }
    return false;
}

void AnalyticsView::Draw()
{
    const TelemetrySnapshot snapshot = context_.psu.GetSnapshot();
    if (!ViewCommon::RequireApi(snapshot, ApiRevision::Aggregate))
        return;
    const bool analyticsAvailable = snapshot.version.apiRevision >= ApiRevision::Analytics;

    bool force = false;
    if (activeTab_ == Compare)
    {
        static constexpr Ui::TextId presets[] = {Ui::TextId::PresetDay, Ui::TextId::PresetWeek,
                                                 Ui::TextId::PresetMonth};
        ImGui::TextUnformatted(TR(Ui::TextId::CompareWith));
        for (int preset = 0; preset < 3; ++preset)
        {
            ImGui::SameLine();
            if (ImGui::RadioButton(TR(presets[preset]), comparePreset_ == preset))
                comparePreset_ = preset;
        }
    }
    else
    {
        ViewCommon::RangeButtons("analytics-range", rangeIndex_);
    }
    if (activeTab_ == LoadProfile || activeTab_ == Thermal || activeTab_ == Efficiency)
    {
        static constexpr const char* bins[] = {"25 W", "50 W", "100 W", "200 W"};
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0F);
        ImGui::Combo(TR(Ui::TextId::BinWidth), &binIndex_, bins, 4);
        ImGui::SameLine();
    }
    if (ImGui::Button(TR(Ui::TextId::Refresh)))
        force = true;
    ImGui::SameLine();
    const bool hasResult = responses_[activeTab_].state == ApiResponse::State::Ok;
    if (!hasResult)
        ImGui::BeginDisabled();
    if (ImGui::Button(TR(Ui::TextId::ExportCsv)))
        ExportCsv();
    if (!hasResult)
        ImGui::EndDisabled();
    ImGui::SameLine();
    const bool canPng = hasResult && hasPlotRect_;
    if (!canPng)
        ImGui::BeginDisabled();
    if (ImGui::Button(TR(Ui::TextId::ExportPng)))
        ExportPng();
    if (!canPng)
        ImGui::EndDisabled();
    if (!exportMessage_.empty() || !context_.captureMessage.empty())
    {
        const bool failed = exportMessage_.empty() ? context_.captureFailed : exportFailed_;
        const std::string& message = exportMessage_.empty() ? context_.captureMessage : exportMessage_;
        ImGui::SameLine();
        if (failed)
            Icons::Text(Icon::Critical, Theme::ErrorColor(), (std::string(TR(Ui::TextId::ExportFailed)) + message).c_str());
        else
            Icons::Text(Icon::Ok, Theme::OkColor(), (std::string(TR(Ui::TextId::ExportSaved)) + message).c_str());
    }

    static constexpr Ui::TextId tabNames[TabCount] = {
        Ui::TextId::TabTrend, Ui::TextId::TabLoadProfile, Ui::TextId::TabThermal, Ui::TextId::TabEfficiency,
        Ui::TextId::TabRails, Ui::TextId::TabDynamics, Ui::TextId::TabCompare};
    if (!ImGui::BeginTabBar("analytics-tabs"))
        return;
    for (int tab = 0; tab < TabCount; ++tab)
    {
        const bool needsAnalytics = tab != Trend;
        if (needsAnalytics && !analyticsAvailable)
            ImGui::BeginDisabled();
        const ImGuiTabItemFlags tabFlags = pendingTab_ == tab ? ImGuiTabItemFlags_SetSelected : 0;
        const bool open = ImGui::BeginTabItem(TR(tabNames[tab]), nullptr, tabFlags);
        if (pendingTab_ == tab)
            pendingTab_ = -1;
        if (needsAnalytics && !analyticsAvailable)
        {
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(TR(Ui::TextId::RequiresPsud), ViewCommon::PsudForRevision(ApiRevision::Analytics));
        }
        if (!open)
            continue;
        if (activeTab_ != tab)
        {
            activeTab_ = static_cast<Tab>(tab);
            exportMessage_.clear();
            context_.captureMessage.clear();
            hasPlotRect_ = false;
        }
        RequestIfNeeded(activeTab_, force);
        Refresh(activeTab_);
        const ApiResponse& response = responses_[activeTab_];
        if (ViewCommon::ResponseState(response))
        {
            switch (activeTab_)
            {
            case Trend: DrawTrend(); break;
            case LoadProfile: DrawLoadProfile(response.body); break;
            case Thermal: DrawThermal(response.body); break;
            case Efficiency: DrawEfficiency(response.body); break;
            case Rails: DrawRails(response.body); break;
            case Dynamics: DrawDynamics(response.body); break;
            case Compare: DrawCompare(response.body); break;
            case TabCount: break;
            }
        }
        else
        {
            hasPlotRect_ = false;
        }
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}
