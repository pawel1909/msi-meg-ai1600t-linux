#include "Widgets/PlotHelpers.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

void PlotSeries::Clear()
{
    timestamps.clear();
    power.clear();
    temperature.clear();
    efficiency.clear();
    fanRpm.clear();
    voltage12V.clear();
    voltage5V.clear();
    voltage3V3.clear();
    gapCount = 0;
    flaggedCount = 0;
}

void PlotSeries::Reserve(std::size_t count)
{
    timestamps.reserve(count);
    power.reserve(count);
    temperature.reserve(count);
    efficiency.reserve(count);
    fanRpm.reserve(count);
    voltage12V.reserve(count);
    voltage5V.reserve(count);
    voltage3V3.reserve(count);
}

double EstimateSampleInterval(const std::vector<TelemetrySample>& history)
{
    std::vector<std::int64_t> deltas;
    deltas.reserve(history.size());
    for (std::size_t index = 1; index < history.size(); ++index)
    {
        const std::int64_t delta = history[index].timestampUtc - history[index - 1].timestampUtc;
        if (delta > 0)
            deltas.push_back(delta);
    }
    if (deltas.empty())
        return 1.0;

    // Lower median: for an even number of gaps it picks the smaller.
    const auto middle = deltas.begin() + static_cast<std::ptrdiff_t>((deltas.size() - 1U) / 2U);
    std::nth_element(deltas.begin(), middle, deltas.end());
    return static_cast<double>(*middle);
}

namespace
{
constexpr double Nan = std::numeric_limits<double>::quiet_NaN();

void PushGap(PlotSeries& output, double timestamp)
{
    output.timestamps.push_back(timestamp);
    output.power.push_back(Nan);
    output.temperature.push_back(Nan);
    output.efficiency.push_back(Nan);
    output.fanRpm.push_back(Nan);
    output.voltage12V.push_back(Nan);
    output.voltage5V.push_back(Nan);
    output.voltage3V3.push_back(Nan);
    ++output.gapCount;
}

[[nodiscard]] double Value(double value, std::uint32_t quality, Quality::Field field)
{
    return Quality::IsFieldInvalid(quality, field) ? Nan : value;
}
} // namespace

void BuildPlotSeries(const std::vector<TelemetrySample>& history, PlotSeries& output)
{
    output.Clear();
    output.Reserve(history.size() + 16U);

    const double gapThreshold = PlotGapFactor * EstimateSampleInterval(history);
    for (std::size_t index = 0; index < history.size(); ++index)
    {
        const TelemetrySample& sample = history[index];
        const double timestamp = static_cast<double>(sample.timestampUtc);

        if (index > 0)
        {
            const double previous = static_cast<double>(history[index - 1].timestampUtc);
            if (timestamp - previous > gapThreshold)
                PushGap(output, previous + (timestamp - previous) * 0.5);
        }
        if ((sample.quality & Quality::HardMask) != 0U)
            ++output.flaggedCount;

        const std::uint32_t q = sample.quality;
        output.timestamps.push_back(timestamp);
        output.power.push_back(Value(sample.totalPowerW, q, Quality::TotalPower));
        output.temperature.push_back(Value(sample.temperatureC, q, Quality::Temperature));
        output.efficiency.push_back(Value(sample.efficiencyPercent, q, Quality::Efficiency));
        output.fanRpm.push_back(Value(sample.fanRpm, q, Quality::Fan));
        output.voltage12V.push_back(Value(sample.rail12V.voltageV, q, Quality::Voltage12V));
        output.voltage5V.push_back(Value(sample.rail5V.voltageV, q, Quality::Voltage5V));
        output.voltage3V3.push_back(Value(sample.rail3V3.voltageV, q, Quality::Voltage3V3));
    }
}

void AggregatePlotSeries::Clear()
{
    timestamps.clear();
    for (AggregateBandSeries& field : fields)
    {
        field.minimum.clear();
        field.average.clear();
        field.maximum.clear();
    }
    gapCount = 0;
    flaggedSamples = 0;
}

namespace
{
void PushAggregate(AggregatePlotSeries& output, double timestamp,
                   const AggregatePoint* point)
{
    output.timestamps.push_back(timestamp);
    for (std::size_t field = 0; field < AggregateField::Count; ++field)
    {
        AggregateBandSeries& band = output.fields[field];
        band.minimum.push_back(point != nullptr ? point->values[field].minimum : Nan);
        band.average.push_back(point != nullptr ? point->values[field].average : Nan);
        band.maximum.push_back(point != nullptr ? point->values[field].maximum : Nan);
    }
}
} // namespace

void BuildAggregateSeries(const AggregateHistory& history, AggregatePlotSeries& output)
{
    output.Clear();
    const double bucket = static_cast<double>(history.bucketSeconds > 0 ? history.bucketSeconds : 1);
    for (std::size_t index = 0; index < history.points.size(); ++index)
    {
        const AggregatePoint& point = history.points[index];
        const double timestamp = static_cast<double>(point.bucketStartUtc) + bucket * 0.5;
        if (index > 0)
        {
            const double previous = static_cast<double>(history.points[index - 1].bucketStartUtc) +
                                    bucket * 0.5;
            if (timestamp - previous > bucket * 1.5)
            {
                PushAggregate(output, previous + bucket, nullptr);
                ++output.gapCount;
            }
        }
        output.flaggedSamples += static_cast<std::size_t>(point.flagged);
        PushAggregate(output, timestamp, &point);
    }
}

std::vector<std::pair<std::size_t, std::size_t>> FiniteSegments(
    const std::vector<double>& lower, const std::vector<double>& upper)
{
    std::vector<std::pair<std::size_t, std::size_t>> segments;
    const std::size_t count = std::min(lower.size(), upper.size());
    std::size_t start = 0;
    bool open = false;
    for (std::size_t index = 0; index <= count; ++index)
    {
        const bool finite = index < count && std::isfinite(lower[index]) &&
                            std::isfinite(upper[index]);
        if (finite && !open)
        {
            start = index;
            open = true;
        }
        else if (!finite && open)
        {
            segments.emplace_back(start, index);
            open = false;
        }
    }
    return segments;
}
