// Parsing the history and the current sample, tolerant of bad records.
#include "Core/Parsers.h"
#include "test_check.h"

#include <cmath>
#include <cstdio>
#include <stdexcept>

using Parsers::Json;

namespace
{
Json GoodRow(std::int64_t timestamp)
{
    return Json{{"timestamp_utc", timestamp}, {"total_power_w", 412.5},
                {"efficiency_percent", 92.25}, {"temperature_c", 40.125},
                {"voltage_12v", 12.0469}, {"current_12v", 30.5},
                {"voltage_5v", 5.02344}, {"current_5v", 2.25},
                {"voltage_3v3", 3.30859}, {"current_3v3", 1.5},
                {"fan_rpm", 800}};
}

void TestHistoryTolerance()
{
    // A psud 1.2.0 response (no quality) with a 5000 W row, which made GUI
    // 1.0.0 reject the whole history, and with damaged rows.
    Json rows = Json::array();
    rows.push_back(GoodRow(1705322000));
    Json bigPower = GoodRow(1705322001);
    bigPower["total_power_w"] = 5000;
    rows.push_back(bigPower);
    Json missing = GoodRow(1705322002);
    missing.erase("fan_rpm");
    rows.push_back(missing);
    Json wrongType = GoodRow(1705322003);
    wrongType["voltage_5v"] = "5.0";
    rows.push_back(wrongType);
    Json badTime = GoodRow(0);
    rows.push_back(badTime);
    rows.push_back(Json("not an object"));
    Json nullValue = GoodRow(1705322004);
    nullValue["temperature_c"] = nullptr;
    rows.push_back(nullValue);
    rows.push_back(GoodRow(1705322005));

    const Parsers::ParsedHistory parsed = Parsers::ParseHistoryArray(rows, 3600);
    CHECK(parsed.skipped == 4);
    CHECK(parsed.samples.size() == 4);
    CHECK(parsed.samples[0].quality == 0);
    // 5000 W: kept but marked (outside the GUI range).
    CHECK(parsed.samples[1].totalPowerW == 5000.0);
    CHECK(Quality::IsFieldInvalid(parsed.samples[1].quality, Quality::TotalPower));
    CHECK(!Quality::IsFieldInvalid(parsed.samples[1].quality, Quality::Fan));
    // null (NaN from psud 1.3.0): marked as a missing value.
    CHECK(std::isnan(parsed.samples[2].temperatureC));
    CHECK(Quality::IsFieldInvalid(parsed.samples[2].quality, Quality::Temperature));
    CHECK((parsed.samples[2].quality & Quality::NonFinite) != 0U);
    CHECK(parsed.samples[3].timestampUtc == 1705322005);

    // Record limit and a missing array.
    CHECK(Parsers::ParseHistoryArray(rows, 1).samples.size() == 1);
    CHECK(Parsers::ParseHistoryArray(Json::object(), 10).samples.empty());
}

void TestQualityFromDaemon()
{
    Json row = GoodRow(1705322000);
    row["quality"] = 0x101;  // psud: OUT_OF_RANGE, pole mocy
    const TelemetrySample sample = Parsers::ParseFlatSample(row);
    CHECK(sample.quality == 0x101U);
    CHECK(Quality::IsFieldInvalid(sample.quality, Quality::TotalPower));
    CHECK(!Quality::IsFieldInvalid(sample.quality, Quality::Efficiency));

    // A warning (IMPLAUSIBLE) does not invalidate the value.
    row["quality"] = 0x4 | (0x8 << 20);
    const TelemetrySample warned = Parsers::ParseFlatSample(row);
    CHECK(Quality::HasWarning(warned.quality));
    CHECK(!Quality::IsFieldInvalid(warned.quality, Quality::Voltage12V));

    // A negative or too large quality is ignored (treated as missing).
    row["quality"] = -1;
    CHECK(Parsers::ParseFlatSample(row).quality == 0U);
}

void TestNestedSample()
{
    Json latest = {
        {"timestamp_utc", 1705322095}, {"total_power_w", 412},
        {"efficiency_percent", 92.125}, {"temperature_c", 40},
        {"rails", {{"12v", {{"voltage_v", 12.0469}, {"current_a", 30}}},
                   {"5v", {{"voltage_v", 5.02344}, {"current_a", 2}}},
                   {"3v3", {{"voltage_v", 3.30859}, {"current_a", 1.5}}}}},
        {"fan_rpm", 800}};
    TelemetrySample sample = Parsers::ParseNestedSample(latest);
    CHECK(sample.quality == 0U);
    CHECK(std::fabs(sample.rail12V.voltageV - 12.0469) < 1e-9);

    latest["quality"] = 0x101;
    latest["total_power_w"] = 4000;
    sample = Parsers::ParseNestedSample(latest);
    CHECK(Quality::IsFieldInvalid(sample.quality, Quality::TotalPower));

    // A structural error is still an error (as in 1.0.0).
    latest.erase("rails");
    bool threw = false;
    try
    {
        (void)Parsers::ParseNestedSample(latest);
    }
    catch (const std::runtime_error&)
    {
        threw = true;
    }
    CHECK(threw);
}
} // namespace

int main()
{
    TestHistoryTolerance();
    TestQualityFromDaemon();
    TestNestedSample();
    std::puts("msipsu_test_parsers: OK");
    return 0;
}
