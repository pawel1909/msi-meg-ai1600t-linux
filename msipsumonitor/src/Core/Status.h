#pragma once

// One overall application state.
// Pure logic without ImGui - tested in CTest.

#include "TelemetryTypes.h"

#include <cstdint>
#include <string>

enum class UiStatus
{
    Unknown,
    Disconnected,
    NoData,
    Critical,
    Warning,
    Normal
};

enum class StatusReason
{
    None,
    Connecting,        // Unknown: the first request is running
    ServiceDown,       // Disconnected: the API does not answer
    PsuDisconnected,   // Disconnected: psud is running, the PSU does not answer
    NoSample,          // NoData: no sample
    StaleSample,       // NoData: sample older than the limit
    CriticalEvent,     // Critical: a critical event is active
    WarningEvent,      // Warning: a warning event is active
    HealthDegraded,    // Warning: /health = degraded
    HealthError,       // Warning: /health = error (database)
    FlaggedSample      // Warning: sample with a hard quality flag
};

struct StatusInput
{
    bool firstAttemptDone = false;
    bool apiReachable = false;
    bool psuConnected = false;
    bool hasSample = false;
    std::int64_t sampleAgeSeconds = 0;
    std::int64_t staleAfterSeconds = 5;
    bool hardFlag = false;
    std::string healthStatus;       // empty: /health unavailable
    std::int64_t activeWarning = 0;
    std::int64_t activeCritical = 0;
};

struct StatusResult
{
    UiStatus status = UiStatus::Unknown;
    StatusReason reason = StatusReason::Connecting;
};

[[nodiscard]] StatusResult ComputeStatus(const StatusInput& input) noexcept;
[[nodiscard]] StatusInput MakeStatusInput(const TelemetrySnapshot& snapshot,
                                          std::int64_t nowUtc);
