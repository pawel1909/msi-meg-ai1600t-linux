// The minute average skips samples with a power/efficiency quality flag.
#include "TelemetryTypes.h"
#include "test_check.h"

#include <cmath>
#include <cstdio>
#include <vector>

int main()
{
    std::vector<TelemetrySample> samples(4);
    for (std::size_t index = 0; index < samples.size(); ++index)
    {
        samples[index].timestampUtc = 1705322040 + static_cast<std::int64_t>(index);
        samples[index].totalPowerW = 100.0;
        samples[index].efficiencyPercent = 90.0;
    }
    samples[1].totalPowerW = 5000.0;
    samples[1].quality = Quality::MarkInvalid(Quality::OutOfRange, Quality::TotalPower);
    samples[2].quality = Quality::Implausible | (Quality::Voltage12V << Quality::WarnFieldShift);
    samples[3].timestampUtc = 1705322100;  // the next minute

    const MinuteAverage average = CalculateMinuteAverage(samples, 1705322059);
    CHECK(average.valid);
    CHECK(average.sampleCount == 2U);  // 0 and 2 (a warning does not exclude)
    CHECK(std::fabs(average.powerW - 100.0) < 1e-9);
    CHECK(average.minuteStartUtc == 1705322040);

    // Without flags: behaviour as in 1.0.0.
    samples[1].quality = 0U;
    CHECK(CalculateMinuteAverage(samples, 1705322059).sampleCount == 3U);
    CHECK(!CalculateMinuteAverage(samples, -1).valid);
    std::puts("msipsu_test_minute_average: OK");
    return 0;
}
