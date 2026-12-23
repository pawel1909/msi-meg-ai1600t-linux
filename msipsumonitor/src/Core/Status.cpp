#include "Core/Status.h"

StatusResult ComputeStatus(const StatusInput& input) noexcept
{
    if (!input.firstAttemptDone)
        return {UiStatus::Unknown, StatusReason::Connecting};
    if (!input.apiReachable)
        return {UiStatus::Disconnected, StatusReason::ServiceDown};
    if (!input.psuConnected)
        return {UiStatus::Disconnected, StatusReason::PsuDisconnected};
    if (!input.hasSample)
        return {UiStatus::NoData, StatusReason::NoSample};
    const std::int64_t staleAfter = input.staleAfterSeconds > 0 ? input.staleAfterSeconds : 5;
    if (input.sampleAgeSeconds > staleAfter)
        return {UiStatus::NoData, StatusReason::StaleSample};
    if (input.activeCritical > 0)
        return {UiStatus::Critical, StatusReason::CriticalEvent};
    if (input.activeWarning > 0)
        return {UiStatus::Warning, StatusReason::WarningEvent};
    if (input.healthStatus == "error")
        return {UiStatus::Warning, StatusReason::HealthError};
    if (input.hardFlag)
        return {UiStatus::Warning, StatusReason::FlaggedSample};
    if (input.healthStatus == "degraded")
        return {UiStatus::Warning, StatusReason::HealthDegraded};
    return {UiStatus::Normal, StatusReason::None};
}

StatusInput MakeStatusInput(const TelemetrySnapshot& snapshot, std::int64_t nowUtc)
{
    StatusInput input;
    input.firstAttemptDone = snapshot.firstAttemptDone;
    input.apiReachable = snapshot.apiReachable;
    input.psuConnected = snapshot.psuConnected;
    input.hasSample = snapshot.hasSample;
    // Age computed locally (GUI and psud share the computer's clock); a negative
    // one (clock moved back) is treated as fresh.
    const std::int64_t age = snapshot.hasSample ? nowUtc - snapshot.sample.timestampUtc : 0;
    input.sampleAgeSeconds = age > 0 ? age : 0;
    input.staleAfterSeconds = snapshot.health.available ? snapshot.health.staleAfterSeconds : 3;
    input.hardFlag = snapshot.hasSample && (snapshot.sample.quality & Quality::HardMask) != 0U;
    input.healthStatus = snapshot.health.available ? snapshot.health.status : std::string();
    if (snapshot.events.available)
    {
        input.activeWarning = snapshot.events.activeWarning;
        input.activeCritical = snapshot.events.activeCritical;
    }
    return input;
}
