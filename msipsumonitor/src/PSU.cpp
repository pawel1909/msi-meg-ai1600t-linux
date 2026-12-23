#include "PSU.h"

#include "Core/ApiParsers.h"
#include "Core/Http.h"
#include "Core/Parsers.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "Localization/Loc.h"

namespace
{
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;

constexpr std::size_t LatestResponseLimit = 64U * 1024U;
constexpr std::size_t HistoryResponseLimit = 4U * 1024U * 1024U;
constexpr std::size_t EnergyResponseLimit = 256U * 1024U;
constexpr long LatestTimeoutMs = 900L;
constexpr long HistoryTimeoutMs = 4000L;
constexpr auto LatestPollPeriod = std::chrono::seconds(1);
constexpr auto HistoryRefreshPeriod = std::chrono::seconds(60);
constexpr auto EnergyTodayRefreshPeriod = std::chrono::seconds(60);
constexpr auto EnergyTotalRefreshPeriod = std::chrono::seconds(60);
constexpr auto EnergyHistoryRefreshPeriod = std::chrono::minutes(5);
constexpr std::size_t EnergyHistoryDays = 30U;
// /api/v1/telemetry/aggregate (at most 2000 points).
constexpr std::size_t AggregateResponseLimit = 8U * 1024U * 1024U;
constexpr std::size_t AggregateMaxPoints = 2000U;
constexpr long AggregateTimeoutMs = 4000L;
constexpr auto AggregateRefreshPeriod = std::chrono::seconds(60);
// psud state for the status bar and views.
constexpr auto HealthRefreshPeriod = std::chrono::seconds(2);
constexpr auto VersionRefreshPeriod = std::chrono::seconds(60);
constexpr auto EventSummaryRefreshPeriod = std::chrono::seconds(10);
constexpr std::size_t SmallResponseLimit = 256U * 1024U;

[[nodiscard]] double RequiredNumber(const Json& object, std::string_view key, double minimum, double maximum)
{
    const auto iterator = object.find(std::string(key));
    if (iterator == object.end() || !iterator->is_number())
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_MissingNumericField)) + std::string(key));

    const double value = iterator->get<double>();
    if (!std::isfinite(value) || value < minimum || value > maximum)
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_ValueOutOfRange)) + std::string(key));
    return value;
}

[[nodiscard]] bool RequiredBoolean(const Json& object, std::string_view key)
{
    const auto iterator = object.find(std::string(key));
    if (iterator == object.end() || !iterator->is_boolean())
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_MissingBooleanField)) + std::string(key));
    return iterator->get<bool>();
}

[[nodiscard]] std::string RequiredString(const Json& object,
                                         std::string_view key,
                                         std::size_t maximumLength)
{
    const auto iterator = object.find(std::string(key));
    if (iterator == object.end() || !iterator->is_string())
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_MissingStringField)) + std::string(key));

    std::string value = iterator->get<std::string>();
    if (value.empty() || value.size() > maximumLength)
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_ValueOutOfRange)) + std::string(key));
    return value;
}

[[nodiscard]] std::int64_t RequiredNonNegativeInteger(
    const Json& object,
    std::string_view key)
{
    const auto iterator = object.find(std::string(key));
    if (iterator == object.end() || !iterator->is_number_integer())
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_MissingIntegerField)) + std::string(key));

    const std::int64_t value = iterator->get<std::int64_t>();
    if (value < 0)
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_ValueOutOfRange)) + std::string(key));
    return value;
}

[[nodiscard]] bool IsIsoDate(std::string_view value) noexcept
{
    if (value.size() != 10U || value[4] != '-' || value[7] != '-')
        return false;

    for (std::size_t index = 0U; index < value.size(); ++index)
    {
        if (index == 4U || index == 7U)
            continue;
        if (value[index] < '0' || value[index] > '9')
            return false;
    }
    return true;
}

[[nodiscard]] DailyEnergy ParseEnergyDay(const Json& object,
                                         const std::string& timezone)
{
    if (!object.is_object())
        throw std::runtime_error(TR(Errors::TextId::PSU_EnergyDayNotObject));

    DailyEnergy day;
    day.available = true;
    day.timezone = timezone;
    day.dateLocal = RequiredString(object, "date_local", 10U);
    if (!IsIsoDate(day.dateLocal))
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_ValueOutOfRange)) + "date_local");

    day.dayStartUtc = RequiredNonNegativeInteger(object, "day_start_utc");
    day.dayEndUtc = RequiredNonNegativeInteger(object, "day_end_utc");
    if (day.dayStartUtc == 0 || day.dayEndUtc <= day.dayStartUtc)
        throw std::runtime_error(std::string(TR(Errors::TextId::PSU_ValueOutOfRange)) + "day bounds");

    day.valid = RequiredBoolean(object, "valid");
    day.complete = RequiredBoolean(object, "complete");
    day.reportedEnergyKwh = RequiredNumber(object, "reported_energy_kwh", 0.0, 1000000.0);
    day.estimatedInputEnergyKwh = RequiredNumber(object, "estimated_input_energy_kwh", 0.0, 1000000.0);
    day.reportedCoverageSeconds = RequiredNumber(object, "reported_coverage_seconds", 0.0, 172800.0);
    day.inputCoverageSeconds = RequiredNumber(object, "input_coverage_seconds", 0.0, 172800.0);
    day.expectedSeconds = RequiredNumber(object, "expected_seconds", 0.0, 172800.0);
    day.reportedCoveragePercent = RequiredNumber(object, "reported_coverage_percent", 0.0, 100.0);
    day.inputCoveragePercent = RequiredNumber(object, "input_coverage_percent", 0.0, 100.0);
    day.segmentCount = RequiredNonNegativeInteger(object, "segment_count");
    day.lastSampleUtc = RequiredNonNegativeInteger(object, "last_sample_utc");
    day.updatedAtUtc = RequiredNonNegativeInteger(object, "updated_at_utc");
    return day;
}

[[nodiscard]] TotalEnergy ParseTotalEnergy(const Json& object,
                                           const std::string& timezone)
{
    if (!object.is_object())
        throw std::runtime_error(TR(Errors::TextId::PSU_EnergyDayNotObject));

    TotalEnergy energy;
    energy.available = true;
    energy.timezone = timezone;
    energy.valid = RequiredBoolean(object, "valid");
    energy.reportedEnergyKwh = RequiredNumber(
        object, "reported_energy_kwh", 0.0, 1000000000.0);
    energy.estimatedInputEnergyKwh = RequiredNumber(
        object, "estimated_input_energy_kwh", 0.0, 1000000000.0);
    energy.reportedCoverageSeconds = RequiredNumber(
        object, "reported_coverage_seconds", 0.0, 1000000000000.0);
    energy.inputCoverageSeconds = RequiredNumber(
        object, "input_coverage_seconds", 0.0, 1000000000000.0);
    energy.segmentCount = RequiredNonNegativeInteger(object, "segment_count");
    energy.firstMinuteUtc = RequiredNonNegativeInteger(
        object, "first_minute_utc");
    energy.lastMinuteUtc = RequiredNonNegativeInteger(
        object, "last_minute_utc");
    energy.updatedAtUtc = RequiredNonNegativeInteger(object, "updated_at_utc");

    if (energy.valid &&
        (energy.firstMinuteUtc == 0 ||
         energy.lastMinuteUtc < energy.firstMinuteUtc))
    {
        throw std::runtime_error(
            std::string(TR(Errors::TextId::PSU_ValueOutOfRange)) +
            "total energy bounds");
    }
    return energy;
}

[[nodiscard]] bool FetchLatest(CURL* curl,
                               const std::string& baseUrl,
                               bool& connected,
                               TelemetrySample& sample,
                               bool& hasSample,
                               std::string& error)
{
    const Http::Result response = Http::GetJson(
        curl, baseUrl + "/api/v1/telemetry/latest",
        LatestTimeoutMs, LatestResponseLimit);
    if (!response.success)
    {
        error = response.error;
        return false;
    }

    try
    {
        const auto connectedIterator = response.body.find("connected");
        if (connectedIterator == response.body.end() ||
            !connectedIterator->is_boolean())
            throw std::runtime_error(TR(Errors::TextId::PSU_MissingConnectedField));

        connected = connectedIterator->get<bool>();
        const auto telemetryIterator = response.body.find("telemetry");
        if (connected)
        {
            if (telemetryIterator == response.body.end() || telemetryIterator->is_null())
                throw std::runtime_error(TR(Errors::TextId::PSU_ConnectedWithoutTelemetry));
            sample = Parsers::ParseNestedSample(*telemetryIterator);
            hasSample = true;
        }
        else
        {
            hasSample = false;
        }
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

[[nodiscard]] bool FetchHistory(CURL* curl,
                                const std::string& baseUrl,
                                std::size_t limit,
                                std::vector<TelemetrySample>& samples,
                                std::size_t& skipped,
                                std::string& error)
{
    const Http::Result response = Http::GetJson(
        curl,
        baseUrl + "/api/v1/telemetry/history?limit=" + std::to_string(limit),
        HistoryTimeoutMs,
        HistoryResponseLimit);
    if (!response.success)
    {
        error = response.error;
        return false;
    }

    const auto telemetryIterator = response.body.find("telemetry");
    if (telemetryIterator == response.body.end() || !telemetryIterator->is_array())
    {
        error = TR(Errors::TextId::PSU_MissingTelemetryArray);
        return false;
    }

    // A damaged record is skipped and counted instead of rejecting the
    // whole history (previously one bad row hid all data).
    Parsers::ParsedHistory parsed = Parsers::ParseHistoryArray(*telemetryIterator, limit);
    samples = std::move(parsed.samples);
    skipped = parsed.skipped;
    return true;
}

[[nodiscard]] bool FetchTodayEnergy(CURL* curl,
                                    const std::string& baseUrl,
                                    DailyEnergy& energy,
                                    std::string& error)
{
    const Http::Result response = Http::GetJson(
        curl,
        baseUrl + "/api/v1/energy/today",
        LatestTimeoutMs,
        EnergyResponseLimit);
    if (!response.success)
    {
        error = response.error;
        return false;
    }

    try
    {
        const std::string timezone = RequiredString(response.body, "timezone", 63U);
        const auto energyIterator = response.body.find("energy");
        if (energyIterator == response.body.end() || !energyIterator->is_object())
            throw std::runtime_error(TR(Errors::TextId::PSU_MissingEnergyObject));
        energy = ParseEnergyDay(*energyIterator, timezone);
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

[[nodiscard]] bool FetchTotalEnergy(CURL* curl,
                                    const std::string& baseUrl,
                                    TotalEnergy& energy,
                                    std::string& error)
{
    const Http::Result response = Http::GetJson(
        curl,
        baseUrl + "/api/v1/energy/total",
        LatestTimeoutMs,
        EnergyResponseLimit);
    if (!response.success)
    {
        error = response.error;
        return false;
    }

    try
    {
        const std::string timezone = RequiredString(
            response.body, "timezone", 63U);
        const auto energyIterator = response.body.find("energy");
        if (energyIterator == response.body.end() ||
            !energyIterator->is_object())
        {
            throw std::runtime_error(
                TR(Errors::TextId::PSU_MissingEnergyObject));
        }
        energy = ParseTotalEnergy(*energyIterator, timezone);
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}

[[nodiscard]] bool FetchEnergyHistory(CURL* curl,
                                      const std::string& baseUrl,
                                      std::vector<DailyEnergy>& days,
                                      std::string& error)
{
    const Http::Result response = Http::GetJson(
        curl,
        baseUrl + "/api/v1/energy/history?days=" + std::to_string(EnergyHistoryDays),
        HistoryTimeoutMs,
        EnergyResponseLimit);
    if (!response.success)
    {
        error = response.error;
        return false;
    }

    try
    {
        const std::string timezone = RequiredString(response.body, "timezone", 63U);
        const auto daysIterator = response.body.find("days");
        if (daysIterator == response.body.end() || !daysIterator->is_array())
            throw std::runtime_error(TR(Errors::TextId::PSU_MissingEnergyDaysArray));
        if (daysIterator->size() > EnergyHistoryDays)
            throw std::runtime_error(std::string(TR(Errors::TextId::PSU_ValueOutOfRange)) + "days");

        days.clear();
        days.reserve(daysIterator->size());
        for (const Json& row : *daysIterator)
            days.push_back(ParseEnergyDay(row, timezone));
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}
[[nodiscard]] bool FetchAggregate(CURL* curl,
                                  const std::string& baseUrl,
                                  std::int64_t rangeSeconds,
                                  AggregateHistory& history,
                                  std::string& error)
{
    const std::int64_t nowUtc = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::string fields;
    for (const char* name : AggregateField::ApiNames)
    {
        if (!fields.empty())
            fields += ',';
        fields += name;
    }
    const Http::Result response = Http::GetJson(
        curl,
        baseUrl + "/api/v1/telemetry/aggregate?from=" +
            std::to_string(std::max<std::int64_t>(0, nowUtc - rangeSeconds)) +
            "&to=" + std::to_string(nowUtc) + "&fields=" + fields,
        AggregateTimeoutMs,
        AggregateResponseLimit);
    if (!response.success)
    {
        error = response.error;
        return false;
    }
    try
    {
        history = Parsers::ParseAggregateResponse(response.body, AggregateMaxPoints);
        return true;
    }
    catch (const std::exception& exception)
    {
        error = exception.what();
        return false;
    }
}
} // namespace

PSU::PSU(std::string apiBaseUrl, std::size_t historyCapacity)
    : apiBaseUrl_(std::move(apiBaseUrl)),
      historyCapacity_(std::max<std::size_t>(historyCapacity, 60U))
{
    while (!apiBaseUrl_.empty() && apiBaseUrl_.back() == '/')
        apiBaseUrl_.pop_back();

    history_.reserve(historyCapacity_);
    energyHistory_.reserve(EnergyHistoryDays);
    if ((apiBaseUrl_.rfind("http://", 0U) != 0U &&
         apiBaseUrl_.rfind("https://", 0U) != 0U) ||
        apiBaseUrl_.find_first_of("\r\n") != std::string::npos)
    {
        state_.error = TR(Errors::TextId::PSU_InvalidApiAddress);
    }
}

PSU::~PSU()
{
    Stop();
}

bool PSU::Start()
{
    if (worker_.joinable())
        return true;
    if (!state_.error.empty())
        return false;
    if (!Http::GlobalInit())
    {
        std::scoped_lock lock(mutex_);
        state_.error = TR(Errors::TextId::PSU_CurlInitFailed);
        return false;
    }

    historyRefreshRequested_.store(true, std::memory_order_relaxed);
    // Two threads. The fast one (latest + health) never waits for slow
    // history, energy and aggregate requests (separate thread and curl handle).
    worker_ = std::jthread([this](std::stop_token stopToken) {
        WorkerLoop(stopToken);
    });
    slowWorker_ = std::jthread([this](std::stop_token stopToken) {
        SlowWorkerLoop(stopToken);
    });
    return true;
}

void PSU::Stop() noexcept
{
    if (worker_.joinable())
    {
        worker_.request_stop();
        worker_.join();
    }
    if (slowWorker_.joinable())
    {
        slowWorker_.request_stop();
        slowWorker_.join();
    }
}

void PSU::SetWakeCallback(std::function<void()> wake)
{
    wake_ = std::move(wake);
}

void PSU::Wake() const
{
    if (wake_)
        wake_();
}

void PSU::RequestHistoryRefresh() noexcept
{
    historyRefreshRequested_.store(true, std::memory_order_relaxed);
}

TelemetrySnapshot PSU::GetSnapshot() const
{
    std::scoped_lock lock(mutex_);
    return state_;
}

bool PSU::CopyHistoryIfChanged(std::uint64_t& knownRevision,
                               std::vector<TelemetrySample>& destination) const
{
    std::scoped_lock lock(mutex_);
    if (knownRevision == historyRevision_)
        return false;

    destination = history_;
    knownRevision = historyRevision_;
    return true;
}

bool PSU::CopyEnergyHistoryIfChanged(
    std::uint64_t& knownRevision,
    std::vector<DailyEnergy>& destination) const
{
    std::scoped_lock lock(mutex_);
    if (knownRevision == energyHistoryRevision_)
        return false;

    destination = energyHistory_;
    knownRevision = energyHistoryRevision_;
    return true;
}

const std::string& PSU::GetApiBaseUrl() const noexcept
{
    return apiBaseUrl_;
}

void PSU::SetAggregateRange(std::int64_t seconds) noexcept
{
    aggregateRangeSeconds_.store(std::max<std::int64_t>(0, seconds),
                                 std::memory_order_relaxed);
}

bool PSU::CopyAggregateIfChanged(std::uint64_t& knownRevision,
                                 AggregateHistory& destination,
                                 std::string& error) const
{
    std::scoped_lock lock(mutex_);
    if (knownRevision == aggregateRevision_)
        return false;

    destination = aggregate_;
    error = aggregateError_;
    knownRevision = aggregateRevision_;
    return true;
}

namespace
{
void SleepUntil(const std::stop_token& stopToken, Clock::time_point wakeAt)
{
    while (!stopToken.stop_requested() && Clock::now() < wakeAt)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
}
} // namespace

void PSU::WorkerLoop(std::stop_token stopToken)
{
    CURL* const curl = curl_easy_init();
    if (curl == nullptr)
    {
        PublishApiError(TR(Errors::TextId::PSU_HttpClientCreateFailed));
        return;
    }

    auto nextHealthRefresh = Clock::now();
    while (!stopToken.stop_requested())
    {
        const auto iterationStart = Clock::now();

        bool connected = false;
        bool hasSample = false;
        TelemetrySample sample;
        std::string error;
        const auto latestStart = Clock::now();
        const bool latestOk = FetchLatest(curl, apiBaseUrl_, connected, sample, hasSample, error);
        const double latestMs = std::chrono::duration<double, std::milli>(
            Clock::now() - latestStart).count();
        if (latestOk)
            PublishLatest(connected, hasSample ? &sample : nullptr);
        else
            PublishApiError(std::string(TR(Errors::TextId::PSU_LatestTelemetryPrefix)) + error);

        // /health (psud >= 1.4.0) - state and the stale sample limit.
        // An older psud answers 404; the GUI then computes the state as in 1.2.0.
        HealthInfo health;
        bool healthFetched = false;
        if (latestOk && iterationStart >= nextHealthRefresh)
        {
            const Http::Result response = Http::GetJson(
                curl, apiBaseUrl_ + "/api/v1/health", LatestTimeoutMs, SmallResponseLimit);
            healthFetched = true;
            if (response.success)
            {
                try
                {
                    health = ApiParsers::ParseHealth(response.body);
                }
                catch (const std::exception&)
                {
                    health = HealthInfo{};
                }
            }
            nextHealthRefresh = iterationStart + HealthRefreshPeriod;
        }

        {
            std::scoped_lock lock(mutex_);
            state_.firstAttemptDone = true;
            state_.latestElapsedMs = latestMs;
            if (healthFetched)
                state_.health = std::move(health);
            else if (!latestOk)
                state_.health = HealthInfo{};
        }
        Wake();

        SleepUntil(stopToken, iterationStart + LatestPollPeriod);
    }

    curl_easy_cleanup(curl);
}

void PSU::SlowWorkerLoop(std::stop_token stopToken)
{
    CURL* const curl = curl_easy_init();
    if (curl == nullptr)
        return;

    auto nextHistoryRefresh = Clock::now();
    auto nextEnergyTodayRefresh = Clock::now();
    auto nextEnergyTotalRefresh = Clock::now();
    auto nextEnergyHistoryRefresh = Clock::now();
    auto nextAggregateRefresh = Clock::now();
    auto nextVersionRefresh = Clock::now();
    auto nextEventSummaryRefresh = Clock::now();
    std::int64_t fetchedAggregateRange = 0;
    bool previousApiReachable = false;
    while (!stopToken.stop_requested())
    {
        const auto iterationStart = Clock::now();
        const bool refreshRequested =
            historyRefreshRequested_.exchange(false, std::memory_order_relaxed);
        bool apiReachable = false;
        {
            std::scoped_lock lock(mutex_);
            apiReachable = state_.apiReachable;
        }
        // After the connection returns (e.g. psud restart) refresh the version at once.
        const bool reconnected = apiReachable && !previousApiReachable;
        previousApiReachable = apiReachable;
        bool published = false;

        if (refreshRequested || reconnected || iterationStart >= nextVersionRefresh)
        {
            VersionInfo version;
            const Http::Result response = Http::GetJson(
                curl, apiBaseUrl_ + "/api/v1/version", LatestTimeoutMs, SmallResponseLimit);
            if (response.success)
            {
                try
                {
                    version = ApiParsers::ParseVersion(response.body);
                }
                catch (const std::exception&)
                {
                    version = VersionInfo{};
                }
            }
            {
                std::scoped_lock lock(mutex_);
                // 404 from psud < 1.4.0: version unknown, newer features disabled.
                if (response.success || response.status != 0)
                    state_.version = std::move(version);
            }
            nextVersionRefresh = iterationStart +
                (response.success ? VersionRefreshPeriod : std::chrono::seconds(5));
            published = true;
        }

        if (refreshRequested || iterationStart >= nextHistoryRefresh)
        {
            std::vector<TelemetrySample> samples;
            std::size_t skipped = 0;
            std::string error;
            if (FetchHistory(curl, apiBaseUrl_, historyCapacity_, samples, skipped, error))
                MergeHistory(std::move(samples), skipped);
            else
                PublishHistoryError(std::string(TR(Errors::TextId::PSU_HistoryPrefix)) + error);
            nextHistoryRefresh = iterationStart + HistoryRefreshPeriod;
            published = true;
        }

        if (refreshRequested || iterationStart >= nextEnergyHistoryRefresh)
        {
            std::vector<DailyEnergy> days;
            std::string error;
            if (FetchEnergyHistory(curl, apiBaseUrl_, days, error))
                ReplaceEnergyHistory(std::move(days));
            else
                PublishEnergyError(std::string(TR(Errors::TextId::PSU_EnergyHistoryPrefix)) + error);
            nextEnergyHistoryRefresh = iterationStart + EnergyHistoryRefreshPeriod;
            published = true;
        }

        if (refreshRequested || iterationStart >= nextEnergyTodayRefresh)
        {
            DailyEnergy energy;
            std::string error;
            if (FetchTodayEnergy(curl, apiBaseUrl_, energy, error))
                PublishTodayEnergy(std::move(energy));
            else
                PublishEnergyError(std::string(TR(Errors::TextId::PSU_EnergyTodayPrefix)) + error);
            nextEnergyTodayRefresh = iterationStart + EnergyTodayRefreshPeriod;
            published = true;
        }

        if (refreshRequested || iterationStart >= nextEnergyTotalRefresh)
        {
            TotalEnergy energy;
            std::string error;
            if (FetchTotalEnergy(curl, apiBaseUrl_, energy, error))
                PublishTotalEnergy(std::move(energy));
            else
                PublishTotalEnergyError(
                    std::string(TR(Errors::TextId::PSU_EnergyTotalPrefix)) +
                    error);
            nextEnergyTotalRefresh = iterationStart + EnergyTotalRefreshPeriod;
            published = true;
        }

        // Number of active events for the status bar (psud >= 1.7.0).
        int apiRevision = 0;
        {
            std::scoped_lock lock(mutex_);
            apiRevision = state_.version.apiRevision;
        }
        if (apiRevision >= ApiRevision::Events &&
            (refreshRequested || eventsRefreshRequested_.exchange(false, std::memory_order_relaxed) ||
             iterationStart >= nextEventSummaryRefresh))
        {
            EventSummary summary;
            const Http::Result response = Http::GetJson(
                curl, apiBaseUrl_ + "/api/v1/events/summary", HistoryTimeoutMs, SmallResponseLimit);
            if (response.success)
            {
                try
                {
                    summary = ApiParsers::ParseEventSummary(response.body);
                }
                catch (const std::exception&)
                {
                    summary = EventSummary{};
                }
            }
            {
                std::scoped_lock lock(mutex_);
                state_.events = std::move(summary);
            }
            nextEventSummaryRefresh = iterationStart + EventSummaryRefreshPeriod;
            published = true;
        }

        // Long range only when the chart shows it.
        const std::int64_t aggregateRange =
            aggregateRangeSeconds_.load(std::memory_order_relaxed);
        if (aggregateRange > 0 &&
            (aggregateRange != fetchedAggregateRange || refreshRequested ||
             iterationStart >= nextAggregateRefresh))
        {
            AggregateHistory aggregate;
            std::string aggregateError;
            const bool ok = FetchAggregate(curl, apiBaseUrl_, aggregateRange,
                                           aggregate, aggregateError);
            {
                std::scoped_lock lock(mutex_);
                if (ok)
                {
                    aggregate_ = std::move(aggregate);
                    aggregateError_.clear();
                }
                else
                {
                    aggregate_ = AggregateHistory{};
                    aggregateError_ = std::move(aggregateError);
                }
                ++aggregateRevision_;
            }
            fetchedAggregateRange = aggregateRange;
            nextAggregateRefresh = iterationStart + AggregateRefreshPeriod;
            published = true;
        }
        else if (aggregateRange == 0)
        {
            fetchedAggregateRange = 0;
        }

        if (published)
            Wake();

        // Short step: reacts to a range change and "Refresh" within <= 0.2 s.
        const auto wakeAt = iterationStart + std::chrono::milliseconds(200);
        while (!stopToken.stop_requested() && Clock::now() < wakeAt &&
               !historyRefreshRequested_.load(std::memory_order_relaxed) &&
               aggregateRangeSeconds_.load(std::memory_order_relaxed) == fetchedAggregateRange)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    curl_easy_cleanup(curl);
}

void PSU::PublishLatest(bool connected, const TelemetrySample* sample)
{
    const std::int64_t nowUtc = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    std::scoped_lock lock(mutex_);
    state_.apiReachable = true;
    state_.psuConnected = connected;
    state_.error.clear();

    if (sample != nullptr)
    {
        state_.hasSample = true;
        state_.sample = *sample;

        const auto position = std::lower_bound(
            history_.begin(), history_.end(), sample->timestampUtc,
            [](const TelemetrySample& existing, std::int64_t timestamp) {
                return existing.timestampUtc < timestamp;
            });
        if (position != history_.end() && position->timestampUtc == sample->timestampUtc)
            *position = *sample;
        else
            history_.insert(position, *sample);

        if (history_.size() > historyCapacity_)
        {
            const std::size_t excess = history_.size() - historyCapacity_;
            history_.erase(history_.begin(), history_.begin() +
                           static_cast<std::ptrdiff_t>(excess));
        }
        ++historyRevision_;
    }

    RecalculateMinuteAverageLocked(nowUtc);
}

void PSU::PublishApiError(const std::string& message)
{
    const std::int64_t nowUtc = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    std::scoped_lock lock(mutex_);
    state_.apiReachable = false;
    state_.psuConnected = false;
    state_.error = message;
    RecalculateMinuteAverageLocked(nowUtc);
}

void PSU::PublishHistoryError(const std::string& message)
{
    // A history error (slow thread) does not change the connection state -
    // only /telemetry/latest decides that. The error is shown when the API
    // has no other, more recent error.
    std::scoped_lock lock(mutex_);
    state_.historyError = message;
}

void PSU::PublishEnergyError(const std::string& message)
{
    std::scoped_lock lock(mutex_);
    state_.energyApiReachable = false;
    state_.energyError = message;
}

void PSU::PublishTotalEnergyError(const std::string& message)
{
    std::scoped_lock lock(mutex_);
    state_.totalEnergyError = message;
}

void PSU::PublishTodayEnergy(DailyEnergy energy)
{
    std::scoped_lock lock(mutex_);
    state_.energyApiReachable = true;
    state_.todayEnergy = energy;
    state_.energyError.clear();

    const auto position = std::lower_bound(
        energyHistory_.begin(), energyHistory_.end(), energy.dayStartUtc,
        [](const DailyEnergy& existing, std::int64_t timestamp) {
            return existing.dayStartUtc < timestamp;
        });
    if (position != energyHistory_.end() &&
        position->dayStartUtc == energy.dayStartUtc)
    {
        *position = std::move(energy);
    }
    else
    {
        energyHistory_.insert(position, std::move(energy));
        if (energyHistory_.size() > EnergyHistoryDays)
            energyHistory_.erase(energyHistory_.begin());
    }
    ++energyHistoryRevision_;
}

void PSU::PublishTotalEnergy(TotalEnergy energy)
{
    std::scoped_lock lock(mutex_);
    state_.totalEnergy = std::move(energy);
    state_.totalEnergyError.clear();
}

void PSU::MergeHistory(std::vector<TelemetrySample> samples, std::size_t skipped)
{
    const std::int64_t nowUtc = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    std::scoped_lock lock(mutex_);
    state_.historyError.clear();
    state_.skippedHistoryRecords = skipped;
    samples.insert(samples.begin(), history_.begin(), history_.end());
    std::stable_sort(samples.begin(), samples.end(),
                     [](const TelemetrySample& left, const TelemetrySample& right) {
                         return left.timestampUtc < right.timestampUtc;
                     });
    samples.erase(std::unique(samples.begin(), samples.end(),
                              [](const TelemetrySample& left,
                                 const TelemetrySample& right) {
                                  return left.timestampUtc == right.timestampUtc;
                              }),
                  samples.end());

    if (samples.size() > historyCapacity_)
    {
        const std::size_t first = samples.size() - historyCapacity_;
        history_.assign(samples.begin() + static_cast<std::ptrdiff_t>(first),
                        samples.end());
    }
    else
    {
        history_ = std::move(samples);
    }
    ++historyRevision_;
    RecalculateMinuteAverageLocked(nowUtc);
}

void PSU::ReplaceEnergyHistory(std::vector<DailyEnergy> days)
{
    std::sort(days.begin(), days.end(),
              [](const DailyEnergy& left, const DailyEnergy& right) {
                  return left.dayStartUtc < right.dayStartUtc;
              });
    days.erase(std::unique(days.begin(), days.end(),
                           [](const DailyEnergy& left,
                              const DailyEnergy& right) {
                               return left.dayStartUtc == right.dayStartUtc;
                           }),
               days.end());
    if (days.size() > EnergyHistoryDays)
    {
        const std::size_t first = days.size() - EnergyHistoryDays;
        days.erase(days.begin(),
                   days.begin() + static_cast<std::ptrdiff_t>(first));
    }

    std::scoped_lock lock(mutex_);
    energyHistory_ = std::move(days);
    state_.energyApiReachable = true;
    state_.energyError.clear();
    ++energyHistoryRevision_;
}

void PSU::RecalculateMinuteAverageLocked(std::int64_t nowUtc)
{
    state_.currentMinuteAverage = CalculateMinuteAverage(history_, nowUtc);
}
