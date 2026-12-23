#include "Core/Parsers.h"

#include "Localization/Loc.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace Parsers
{
namespace
{
struct Range
{
    double minimum;
    double maximum;
};

// GUI plausibility limits: the 1.0.0 ranges widened to the physical
// Ai1600T limits from libpsu (power up to 3200 W). A value outside them gets
// the OUT_OF_RANGE flag also with an older psud that does not send quality.
constexpr Range PowerRange{-20.0, 3200.0};
constexpr Range EfficiencyRange{0.0, 110.0};
constexpr Range TemperatureRange{-50.0, 200.0};
constexpr Range VoltageRange{0.0, 20.0};
constexpr Range CurrentRange{-5.0, 300.0};
constexpr Range FanRange{0.0, 20000.0};

[[nodiscard]] double ReadNumber(const Json& object, std::string_view key,
                                Range range, Quality::Field field,
                                std::uint32_t& quality)
{
    const auto iterator = object.find(std::string(key));
    if (iterator == object.end())
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_MissingNumericField)) + std::string(key));
    if (iterator->is_null())
    {
        // psud 1.3.0 writes NaN/infinity as null.
        quality = Quality::MarkInvalid(quality | Quality::NonFinite, field);
        return std::numeric_limits<double>::quiet_NaN();
    }
    if (!iterator->is_number())
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_MissingNumericField)) + std::string(key));

    const double value = iterator->get<double>();
    if (!std::isfinite(value))
        quality = Quality::MarkInvalid(quality | Quality::NonFinite, field);
    else if (value < range.minimum || value > range.maximum)
        quality = Quality::MarkInvalid(quality | Quality::OutOfRange, field);
    return value;
}

[[nodiscard]] std::int64_t RequiredTimestamp(const Json& object)
{
    const auto iterator = object.find("timestamp_utc");
    if (iterator == object.end() || !iterator->is_number_integer())
        throw std::runtime_error(TR(Errors::TextId::PSU_MissingTimestamp));

    const std::int64_t value = iterator->get<std::int64_t>();
    if (value <= 0)
        throw std::runtime_error(TR(Errors::TextId::PSU_InvalidTimestamp));
    return value;
}

[[nodiscard]] std::uint32_t OptionalQuality(const Json& object)
{
    // Field added in psud 1.3.0; older versions do not send it.
    const auto iterator = object.find("quality");
    if (iterator == object.end() || !iterator->is_number_integer())
        return 0U;
    const std::int64_t value = iterator->get<std::int64_t>();
    return value < 0 || value > static_cast<std::int64_t>(std::numeric_limits<std::uint32_t>::max())
               ? 0U
               : static_cast<std::uint32_t>(value);
}

[[nodiscard]] RailTelemetry ParseNestedRail(const Json& rails, std::string_view railName,
                                            Quality::Field voltageField,
                                            Quality::Field currentField,
                                            std::uint32_t& quality)
{
    const auto iterator = rails.find(std::string(railName));
    if (iterator == rails.end() || !iterator->is_object())
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_MissingRail)) + std::string(railName));

    RailTelemetry rail;
    rail.voltageV = ReadNumber(*iterator, "voltage_v", VoltageRange, voltageField, quality);
    rail.currentA = ReadNumber(*iterator, "current_a", CurrentRange, currentField, quality);
    return rail;
}
} // namespace

TelemetrySample ParseNestedSample(const Json& object)
{
    if (!object.is_object())
        throw std::runtime_error(TR(Errors::TextId::PSU_TelemetryNotObject));

    const auto rails = object.find("rails");
    if (rails == object.end() || !rails->is_object())
        throw std::runtime_error(TR(Errors::TextId::PSU_MissingRailsObject));

    TelemetrySample sample;
    std::uint32_t quality = OptionalQuality(object);
    sample.timestampUtc = RequiredTimestamp(object);
    sample.totalPowerW = ReadNumber(object, "total_power_w", PowerRange, Quality::TotalPower, quality);
    sample.efficiencyPercent = ReadNumber(object, "efficiency_percent", EfficiencyRange, Quality::Efficiency, quality);
    sample.temperatureC = ReadNumber(object, "temperature_c", TemperatureRange, Quality::Temperature, quality);
    sample.rail12V = ParseNestedRail(*rails, "12v", Quality::Voltage12V, Quality::Current12V, quality);
    sample.rail5V = ParseNestedRail(*rails, "5v", Quality::Voltage5V, Quality::Current5V, quality);
    sample.rail3V3 = ParseNestedRail(*rails, "3v3", Quality::Voltage3V3, Quality::Current3V3, quality);
    sample.fanRpm = ReadNumber(object, "fan_rpm", FanRange, Quality::Fan, quality);
    sample.quality = quality;
    return sample;
}

TelemetrySample ParseFlatSample(const Json& object)
{
    if (!object.is_object())
        throw std::runtime_error(TR(Errors::TextId::PSU_HistoryRecordNotObject));

    TelemetrySample sample;
    std::uint32_t quality = OptionalQuality(object);
    sample.timestampUtc = RequiredTimestamp(object);
    sample.totalPowerW = ReadNumber(object, "total_power_w", PowerRange, Quality::TotalPower, quality);
    sample.efficiencyPercent = ReadNumber(object, "efficiency_percent", EfficiencyRange, Quality::Efficiency, quality);
    sample.temperatureC = ReadNumber(object, "temperature_c", TemperatureRange, Quality::Temperature, quality);
    sample.rail12V.voltageV = ReadNumber(object, "voltage_12v", VoltageRange, Quality::Voltage12V, quality);
    sample.rail12V.currentA = ReadNumber(object, "current_12v", CurrentRange, Quality::Current12V, quality);
    sample.rail5V.voltageV = ReadNumber(object, "voltage_5v", VoltageRange, Quality::Voltage5V, quality);
    sample.rail5V.currentA = ReadNumber(object, "current_5v", CurrentRange, Quality::Current5V, quality);
    sample.rail3V3.voltageV = ReadNumber(object, "voltage_3v3", VoltageRange, Quality::Voltage3V3, quality);
    sample.rail3V3.currentA = ReadNumber(object, "current_3v3", CurrentRange, Quality::Current3V3, quality);
    sample.fanRpm = ReadNumber(object, "fan_rpm", FanRange, Quality::Fan, quality);
    sample.quality = quality;
    return sample;
}

ParsedHistory ParseHistoryArray(const Json& array, std::size_t limit)
{
    ParsedHistory result;
    if (!array.is_array())
        return result;

    result.samples.reserve(std::min<std::size_t>(array.size(), limit));
    for (const Json& row : array)
    {
        if (result.samples.size() == limit)
            break;
        try
        {
            result.samples.push_back(ParseFlatSample(row));
        }
        catch (const std::exception&)
        {
            ++result.skipped;
        }
    }
    return result;
}

namespace
{
[[nodiscard]] double AggregateNumber(const Json& value)
{
    if (!value.is_number())
        return std::numeric_limits<double>::quiet_NaN();
    const double number = value.get<double>();
    return std::isfinite(number) ? number : std::numeric_limits<double>::quiet_NaN();
}

[[nodiscard]] std::int64_t AggregateInteger(const Json& object, const char* key)
{
    const auto iterator = object.find(key);
    if (iterator == object.end() || !iterator->is_number_integer())
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_MissingIntegerField)) + key);
    return iterator->get<std::int64_t>();
}
} // namespace

AggregateHistory ParseAggregateResponse(const Json& body, std::size_t maximumPoints)
{
    AggregateHistory history;
    if (!body.is_object())
        throw std::runtime_error(TR(Errors::TextId::PSU_MissingTelemetryArray));

    history.fromUtc = AggregateInteger(body, "from");
    history.toUtc = AggregateInteger(body, "to");
    history.bucketSeconds = AggregateInteger(body, "bucket_seconds");
    if (history.bucketSeconds <= 0 || history.toUtc < history.fromUtc)
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_ValueOutOfRange)) + "bucket_seconds");

    const auto resolution = body.find("resolution");
    if (resolution != body.end() && resolution->is_string())
        history.resolution = resolution->get<std::string>().substr(0, 8);
    const auto complete = body.find("aggregates_complete");
    history.aggregatesComplete = complete == body.end() || !complete->is_boolean() ||
                                 complete->get<bool>();

    const auto points = body.find("points");
    if (points == body.end() || !points->is_array())
        throw std::runtime_error(TR(Errors::TextId::PSU_MissingTelemetryArray));
    if (points->size() > maximumPoints)
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_ValueOutOfRange)) + "points");

    history.points.reserve(points->size());
    std::int64_t previous = std::numeric_limits<std::int64_t>::min();
    for (const Json& item : *points)
    {
        try
        {
            if (!item.is_object())
                continue;
            AggregatePoint point;
            point.bucketStartUtc = AggregateInteger(item, "t");
            point.samples = AggregateInteger(item, "samples");
            point.flagged = AggregateInteger(item, "flagged");
            // Points must increase in time (ImPlot and gaps require it).
            if (point.bucketStartUtc <= previous || point.samples < 0 || point.flagged < 0)
                continue;
            for (std::size_t field = 0; field < AggregateField::Count; ++field)
            {
                AggregateValue& value = point.values[field];
                value.minimum = value.average = value.maximum =
                    std::numeric_limits<double>::quiet_NaN();
                const auto triple = item.find(AggregateField::ApiNames[field]);
                if (triple == item.end() || !triple->is_array() || triple->size() != 3U)
                    continue;
                value.minimum = AggregateNumber((*triple)[0]);
                value.average = AggregateNumber((*triple)[1]);
                value.maximum = AggregateNumber((*triple)[2]);
            }
            previous = point.bucketStartUtc;
            history.points.push_back(point);
        }
        catch (const std::exception&)
        {
            // Uszkodzony punkt: pomijamy, reszta wykresu zostaje.
        }
    }
    return history;
}
} // namespace Parsers
