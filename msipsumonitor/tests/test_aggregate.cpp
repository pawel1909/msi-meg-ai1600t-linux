// Parsing /api/v1/telemetry/aggregate and long range series
// (min-max band, mean, gaps for missing buckets).
#include "Core/Parsers.h"
#include "Widgets/PlotHelpers.h"
#include "test_check.h"

#include <cmath>
#include <string>

namespace
{
const char* const Response = R"({
  "from": 1000, "to": 4599, "resolution": "1m", "bucket_seconds": 60,
  "aggregates_complete": false,
  "fields": ["total_power_w","temperature_c"], "values": ["min","avg","max"],
  "points": [
    {"t": 960, "samples": 60, "flagged": 0, "warnings": 0,
     "total_power_w": [100, 150, 200], "temperature_c": [40, 41, 42]},
    {"t": 1020, "samples": 60, "flagged": 2, "warnings": 0,
     "total_power_w": [110, 160, 210], "temperature_c": [40, 41, 42]},
    {"t": 1020, "samples": 1, "flagged": 0, "warnings": 0,
     "total_power_w": [1, 1, 1]},
    "bad point",
    {"t": 1080, "samples": "x", "flagged": 0},
    {"t": 1260, "samples": 60, "flagged": 60, "warnings": 0,
     "total_power_w": [null, null, null], "temperature_c": [40, 41, 42]}
  ],
  "count": 6
})";
} // namespace

int main()
{
    const Parsers::Json body = Parsers::Json::parse(Response);
    const AggregateHistory history = Parsers::ParseAggregateResponse(body, 2000U);

    CHECK(history.fromUtc == 1000);
    CHECK(history.toUtc == 4599);
    CHECK(history.bucketSeconds == 60);
    CHECK(history.resolution == "1m");
    CHECK(!history.aggregatesComplete);
    // A repeated time, a string and a point of a wrong type are skipped.
    CHECK(history.points.size() == 3U);
    CHECK(history.points[0].values[AggregateField::Power].minimum == 100.0);
    CHECK(history.points[0].values[AggregateField::Power].average == 150.0);
    CHECK(history.points[0].values[AggregateField::Power].maximum == 200.0);
    // A field missing from the response (e.g. fan) = NaN.
    CHECK(std::isnan(history.points[0].values[AggregateField::Fan].average));
    // null (all samples flagged) = NaN.
    CHECK(std::isnan(history.points[2].values[AggregateField::Power].average));
    CHECK(history.points[2].values[AggregateField::Temperature].average == 41.0);

    AggregatePlotSeries series;
    BuildAggregateSeries(history, series);
    // 3 points + 1 gap (buckets 1140 and 1200 missing).
    CHECK(series.timestamps.size() == 4U);
    CHECK(series.gapCount == 1U);
    CHECK(series.timestamps[0] == 990.0);   // middle of the bucket
    CHECK(std::isnan(series.fields[AggregateField::Power].average[2]));
    CHECK(series.flaggedSamples == 62U);

    const auto segments = FiniteSegments(series.fields[AggregateField::Power].minimum,
                                         series.fields[AggregateField::Power].maximum);
    CHECK(segments.size() == 1U);
    CHECK(segments[0].first == 0U && segments[0].second == 2U);

    // Too many points or a bad header: exception (the GUI shows an error).
    bool thrown = false;
    try
    {
        (void)Parsers::ParseAggregateResponse(body, 2U);
    }
    catch (const std::exception&)
    {
        thrown = true;
    }
    CHECK(thrown);
    thrown = false;
    try
    {
        (void)Parsers::ParseAggregateResponse(Parsers::Json::parse(R"({"from":1})"), 10U);
    }
    catch (const std::exception&)
    {
        thrown = true;
    }
    CHECK(thrown);

    std::puts("test_aggregate: OK");
    return 0;
}
