// The one overall GUI state and its priorities.
#include "Core/Status.h"
#include "test_check.h"

namespace
{
StatusInput Healthy()
{
    StatusInput input;
    input.firstAttemptDone = true;
    input.apiReachable = true;
    input.psuConnected = true;
    input.hasSample = true;
    input.sampleAgeSeconds = 1;
    input.staleAfterSeconds = 5;
    input.healthStatus = "ok";
    return input;
}

bool Is(const StatusInput& input, UiStatus status, StatusReason reason)
{
    const StatusResult result = ComputeStatus(input);
    return result.status == status && result.reason == reason;
}
} // namespace

int main()
{
    StatusInput input;
    CHECK(Is(input, UiStatus::Unknown, StatusReason::Connecting));

    input = Healthy();
    CHECK(Is(input, UiStatus::Normal, StatusReason::None));

    input = Healthy();
    input.apiReachable = false;
    input.activeCritical = 3;                    // a disconnect takes precedence
    CHECK(Is(input, UiStatus::Disconnected, StatusReason::ServiceDown));

    input = Healthy();
    input.psuConnected = false;
    CHECK(Is(input, UiStatus::Disconnected, StatusReason::PsuDisconnected));

    input = Healthy();
    input.hasSample = false;
    CHECK(Is(input, UiStatus::NoData, StatusReason::NoSample));

    input = Healthy();
    input.sampleAgeSeconds = 5;                  // at the limit - still fresh
    CHECK(Is(input, UiStatus::Normal, StatusReason::None));
    input.sampleAgeSeconds = 6;
    CHECK(Is(input, UiStatus::NoData, StatusReason::StaleSample));
    input.staleAfterSeconds = 0;                 // bad limit -> default 5 s
    CHECK(Is(input, UiStatus::NoData, StatusReason::StaleSample));

    input = Healthy();
    input.activeWarning = 1;
    input.activeCritical = 1;
    CHECK(Is(input, UiStatus::Critical, StatusReason::CriticalEvent));
    input.activeCritical = 0;
    CHECK(Is(input, UiStatus::Warning, StatusReason::WarningEvent));

    input = Healthy();
    input.healthStatus = "error";
    CHECK(Is(input, UiStatus::Warning, StatusReason::HealthError));
    input = Healthy();
    input.hardFlag = true;
    CHECK(Is(input, UiStatus::Warning, StatusReason::FlaggedSample));
    input = Healthy();
    input.healthStatus = "degraded";
    CHECK(Is(input, UiStatus::Warning, StatusReason::HealthDegraded));
    input = Healthy();
    input.healthStatus.clear();                  // psud < 1.4.0: no /health
    CHECK(Is(input, UiStatus::Normal, StatusReason::None));

    // MakeStatusInput: without /health a 3 s limit as in 1.2.0, events from the summary.
    TelemetrySnapshot snapshot;
    snapshot.firstAttemptDone = true;
    snapshot.apiReachable = true;
    snapshot.psuConnected = true;
    snapshot.hasSample = true;
    snapshot.sample.timestampUtc = 1000;
    StatusInput made = MakeStatusInput(snapshot, 1004);
    CHECK(made.staleAfterSeconds == 3 && made.sampleAgeSeconds == 4);
    CHECK(ComputeStatus(made).status == UiStatus::NoData);
    snapshot.health.available = true;
    snapshot.health.status = "ok";
    snapshot.health.staleAfterSeconds = 5;
    snapshot.events.available = true;
    snapshot.events.activeWarning = 2;
    made = MakeStatusInput(snapshot, 1004);
    CHECK(ComputeStatus(made).status == UiStatus::Warning);
    made = MakeStatusInput(snapshot, 990);       // clock moved back -> age 0
    CHECK(made.sampleAgeSeconds == 0);
    snapshot.sample.quality = Quality::MarkInvalid(Quality::OutOfRange, Quality::TotalPower);
    CHECK(MakeStatusInput(snapshot, 1001).hardFlag);
    return 0;
}
