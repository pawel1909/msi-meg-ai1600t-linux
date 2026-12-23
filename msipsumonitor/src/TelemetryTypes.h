#pragma once

#include "Core/ApiTypes.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

// Sample quality flags from psud 1.3.0. Bit layout as in psu.h:
// bits 0..7 flags, 8..17 fields with a hard error, 20..29 fields with a warning.
namespace Quality
{
inline constexpr std::uint32_t OutOfRange = 0x0001U;
inline constexpr std::uint32_t NonFinite = 0x0002U;
inline constexpr std::uint32_t Implausible = 0x0004U;
inline constexpr std::uint32_t ProtocolError = 0x0008U;
inline constexpr std::uint32_t HardMask = OutOfRange | NonFinite | ProtocolError;
inline constexpr unsigned FieldShift = 8U;
inline constexpr unsigned WarnFieldShift = 20U;

enum Field : std::uint32_t
{
    TotalPower = 1U << 0U,
    Efficiency = 1U << 1U,
    Temperature = 1U << 2U,
    Voltage12V = 1U << 3U,
    Current12V = 1U << 4U,
    Voltage5V = 1U << 5U,
    Current5V = 1U << 6U,
    Voltage3V3 = 1U << 7U,
    Current3V3 = 1U << 8U,
    Fan = 1U << 9U
};

[[nodiscard]] constexpr std::uint32_t MarkInvalid(std::uint32_t flag, Field field) noexcept
{
    return flag | (static_cast<std::uint32_t>(field) << FieldShift);
}

// The field value is unreliable (hard error): the GUI shows "?"
// and the chart has a gap there.
[[nodiscard]] constexpr bool IsFieldInvalid(std::uint32_t quality, Field field) noexcept
{
    return (quality & HardMask) != 0U &&
           ((quality >> FieldShift) & static_cast<std::uint32_t>(field)) != 0U;
}

[[nodiscard]] constexpr bool HasWarning(std::uint32_t quality) noexcept
{
    return (quality & Implausible) != 0U;
}
} // namespace Quality

struct RailTelemetry
{
    double voltageV = 0.0;
    double currentA = 0.0;
};

struct TelemetrySample
{
    std::int64_t timestampUtc = 0;
    double totalPowerW = 0.0;
    double efficiencyPercent = 0.0;
    double temperatureC = 0.0;
    RailTelemetry rail12V;
    RailTelemetry rail5V;
    RailTelemetry rail3V3;
    double fanRpm = 0.0;
    std::uint32_t quality = 0;
};

struct MinuteAverage
{
    bool valid = false;
    std::int64_t minuteStartUtc = 0;
    std::size_t sampleCount = 0;
    double powerW = 0.0;
    double efficiencyPercent = 0.0;
};

struct DailyEnergy
{
    bool available = false;
    bool valid = false;
    bool complete = false;
    std::string timezone;
    std::string dateLocal;
    std::int64_t dayStartUtc = 0;
    std::int64_t dayEndUtc = 0;
    double reportedEnergyKwh = 0.0;
    double estimatedInputEnergyKwh = 0.0;
    double reportedCoverageSeconds = 0.0;
    double inputCoverageSeconds = 0.0;
    double expectedSeconds = 0.0;
    double reportedCoveragePercent = 0.0;
    double inputCoveragePercent = 0.0;
    std::int64_t segmentCount = 0;
    std::int64_t lastSampleUtc = 0;
    std::int64_t updatedAtUtc = 0;
};

struct TotalEnergy
{
    bool available = false;
    bool valid = false;
    std::string timezone;
    double reportedEnergyKwh = 0.0;
    double estimatedInputEnergyKwh = 0.0;
    double reportedCoverageSeconds = 0.0;
    double inputCoverageSeconds = 0.0;
    std::int64_t segmentCount = 0;
    std::int64_t firstMinuteUtc = 0;
    std::int64_t lastMinuteUtc = 0;
    std::int64_t updatedAtUtc = 0;
};

// Long history ranges from /api/v1/telemetry/aggregate (psud 1.5.0).
// Every point is a time bucket with min/mean/max of a field; NaN = no
// value (all samples of the bucket have a quality flag).
namespace AggregateField
{
enum Index : std::size_t
{
    Power = 0,
    Temperature,
    Efficiency,
    Fan,
    Voltage12V,
    Voltage5V,
    Voltage3V3,
    Count
};

// API field names in Index order.
inline constexpr const char* ApiNames[Count] = {
    "total_power_w", "temperature_c", "efficiency_percent", "fan_rpm",
    "voltage_12v", "voltage_5v", "voltage_3v3"
};
} // namespace AggregateField

struct AggregateValue
{
    double minimum = 0.0;
    double average = 0.0;
    double maximum = 0.0;
};

struct AggregatePoint
{
    std::int64_t bucketStartUtc = 0;
    std::int64_t samples = 0;
    std::int64_t flagged = 0;
    AggregateValue values[AggregateField::Count];
};

struct AggregateHistory
{
    std::int64_t fromUtc = 0;
    std::int64_t toUtc = 0;
    std::int64_t bucketSeconds = 0;
    std::string resolution;          // "raw", "1m" or "1h"
    bool aggregatesComplete = true;  // false: psud is still backfilling the aggregates
    std::vector<AggregatePoint> points;
};

struct TelemetrySnapshot
{
    bool apiReachable = false;
    bool psuConnected = false;
    bool hasSample = false;
    bool energyApiReachable = false;
    TelemetrySample sample;
    MinuteAverage currentMinuteAverage;
    DailyEnergy todayEnergy;
    TotalEnergy totalEnergy;
    std::string error;
    std::string energyError;
    std::string totalEnergyError;
    // History records skipped in the last fetch (damaged structure).
    std::size_t skippedHistoryRecords = 0;

    // psud state for the status bar and views.
    bool firstAttemptDone = false;    // false: the first request is still running
    double latestElapsedMs = 0.0;     // duration of the last /telemetry/latest
    std::string historyError;
    HealthInfo health;                // available=false: psud < 1.4.0 or no response
    VersionInfo version;
    EventSummary events;              // available=false: psud < 1.7.0 or no response
};

[[nodiscard]] inline MinuteAverage CalculateMinuteAverage(
    std::span<const TelemetrySample> samples,
    std::int64_t currentTimestampUtc) noexcept
{
    MinuteAverage result;
    if (currentTimestampUtc < 0)
        return result;

    const std::int64_t minute = currentTimestampUtc / 60;
    double powerSum = 0.0;
    double efficiencySum = 0.0;

    for (const TelemetrySample& sample : samples)
    {
        if (sample.timestampUtc / 60 != minute)
            continue;
        if (!std::isfinite(sample.totalPowerW) ||
            !std::isfinite(sample.efficiencyPercent))
            continue;
        if (Quality::IsFieldInvalid(sample.quality, Quality::TotalPower) ||
            Quality::IsFieldInvalid(sample.quality, Quality::Efficiency))
            continue;

        powerSum += sample.totalPowerW;
        efficiencySum += sample.efficiencyPercent;
        ++result.sampleCount;
    }

    if (result.sampleCount == 0)
        return result;

    result.valid = true;
    result.minuteStartUtc = minute * 60;
    result.powerW = powerSum / static_cast<double>(result.sampleCount);
    result.efficiencyPercent =
        efficiencySum / static_cast<double>(result.sampleCount);
    return result;
}
