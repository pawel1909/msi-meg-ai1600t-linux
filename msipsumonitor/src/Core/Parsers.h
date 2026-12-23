#pragma once

// Parsing telemetry samples from psud API JSON.
// Rule: a structural record error (missing field, wrong type, bad time)
// skips that record and is counted; a number out of range or null does not
// reject the record but marks the field with a quality flag (the GUI shows "?").

#include "TelemetryTypes.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <vector>

namespace Parsers
{
using Json = nlohmann::json;

struct ParsedHistory
{
    std::vector<TelemetrySample> samples;
    std::size_t skipped = 0;
};

// Sample from /telemetry/latest (nested rails). Throws std::runtime_error
// on a structural error.
[[nodiscard]] TelemetrySample ParseNestedSample(const Json& object);

// Record from /telemetry/history (flat). Throws on a structural error.
[[nodiscard]] TelemetrySample ParseFlatSample(const Json& object);

// History array: bad records are skipped and counted, never throws.
[[nodiscard]] ParsedHistory ParseHistoryArray(const Json& array, std::size_t limit);

// /api/v1/telemetry/aggregate response. Throws std::runtime_error on a
// bad header structure; a point with a structural error is skipped.
// A missing field or null gives NaN (a gap in the chart).
[[nodiscard]] AggregateHistory ParseAggregateResponse(const Json& body,
                                                      std::size_t maximumPoints);
} // namespace Parsers
