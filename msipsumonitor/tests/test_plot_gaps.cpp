// Chart gaps and values with a quality flag.
#include "Widgets/PlotHelpers.h"
#include "test_check.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace
{
TelemetrySample Make(std::int64_t timestamp, double power)
{
    TelemetrySample sample;
    sample.timestampUtc = timestamp;
    sample.totalPowerW = power;
    sample.temperatureC = 40.0;
    sample.rail12V.voltageV = 12.0;
    return sample;
}
} // namespace

int main()
{
    std::vector<TelemetrySample> history;
    for (std::int64_t t = 0; t < 10; ++t)
        history.push_back(Make(1000 + t, 100.0));
    // A 30 s gap (e.g. PSU disconnected), then data.
    for (std::int64_t t = 0; t < 5; ++t)
        history.push_back(Make(1040 + t, 200.0));
    // A 3 s distance (= 3x the interval) is not a gap yet.
    history.push_back(Make(1047, 200.0));
    // Sample with a hard power flag.
    TelemetrySample flagged = Make(1048, 5000.0);
    flagged.quality = Quality::MarkInvalid(Quality::OutOfRange, Quality::TotalPower);
    history.push_back(flagged);

    CHECK(EstimateSampleInterval(history) == 1.0);

    PlotSeries series;
    BuildPlotSeries(history, series);
    CHECK(series.gapCount == 1U);
    CHECK(series.flaggedCount == 1U);
    CHECK(series.timestamps.size() == history.size() + 1U);
    // The gap point lies between 1009 and 1040 and is NaN in all series.
    CHECK(series.timestamps[10] > 1009.0 && series.timestamps[10] < 1040.0);
    CHECK(std::isnan(series.power[10]) && std::isnan(series.voltage12V[10]));
    CHECK(series.power[11] == 200.0);
    // Power flag: NaN only in the power series.
    CHECK(std::isnan(series.power.back()));
    CHECK(series.temperature.back() == 40.0);
    CHECK(series.timestamps.back() == 1048.0);

    // 5 s interval (e.g. --sample-ms 5000): a gap only above 15 s.
    std::vector<TelemetrySample> slow{Make(0, 1), Make(5, 1), Make(10, 1), Make(25, 1), Make(41, 1)};
    BuildPlotSeries(slow, series);
    CHECK(series.gapCount == 1U);

    // Empty and one-element histories.
    BuildPlotSeries({}, series);
    CHECK(series.timestamps.empty() && series.gapCount == 0U);
    BuildPlotSeries({Make(5, 1)}, series);
    CHECK(series.timestamps.size() == 1U);
    std::puts("msipsu_test_plot_gaps: OK");
    return 0;
}
