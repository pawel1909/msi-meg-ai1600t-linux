#pragma once

#include "TelemetryTypes.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>


class PSU
{
public:

    explicit PSU(std::string apiBaseURL = "http://127.0.0.1:9187", std::size_t historyCapacity = 3600);
    ~PSU();

    PSU(const PSU&) = delete;
    PSU& operator = (const PSU&) = delete;
    PSU(PSU&&) = delete;
    PSU& operator=(PSU&&) = delete;

    [[nodiscard]] bool Start();
    void Stop() noexcept;
    void RequestHistoryRefresh() noexcept;
    // Refresh the event summary at the next step of the slow thread.
    void RequestEventsRefresh() noexcept { eventsRefreshRequested_.store(true); }
    // Called from the worker threads after new data (wakes the on-demand
    // render loop). Set before Start().
    void SetWakeCallback(std::function<void()> wake);

    [[nodiscard]] TelemetrySnapshot GetSnapshot() const;
    [[nodiscard]] bool CopyHistoryIfChanged(
        std::uint64_t& knownRevision,
        std::vector<TelemetrySample>& destination) const;
    [[nodiscard]] bool CopyEnergyHistoryIfChanged(
        std::uint64_t& knownRevision,
        std::vector<DailyEnergy>& destination) const;
    [[nodiscard]] const std::string& GetApiBaseUrl() const noexcept;

    // Long history range from psud aggregates (0 = off).
    // The worker thread fetches it right after a change and refreshes every minute.
    void SetAggregateRange(std::int64_t seconds) noexcept;
    [[nodiscard]] bool CopyAggregateIfChanged(std::uint64_t& knownRevision,
                                              AggregateHistory& destination,
                                              std::string& error) const;



private:
    void WorkerLoop(std::stop_token stopToken);       // latest + health
    void SlowWorkerLoop(std::stop_token stopToken);   // history, energy, aggregates, version, events
    void Wake() const;
    void PublishHistoryError(const std::string& message);
    void PublishLatest(bool connected, const TelemetrySample* sample);
    void PublishApiError(const std::string& message);
    void PublishEnergyError(const std::string& message);
    void PublishTotalEnergyError(const std::string& message);
    void PublishTodayEnergy(DailyEnergy energy);
    void PublishTotalEnergy(TotalEnergy energy);
    void MergeHistory(std::vector<TelemetrySample> samples, std::size_t skipped);
    void ReplaceEnergyHistory(std::vector<DailyEnergy> days);
    void RecalculateMinuteAverageLocked(std::int64_t nowUtc);

    std::string apiBaseUrl_;
    std::size_t historyCapacity_;

    mutable std::mutex mutex_;
    TelemetrySnapshot state_;
    std::vector<TelemetrySample> history_;
    std::uint64_t historyRevision_ = 0;
    std::vector<DailyEnergy> energyHistory_;
    std::uint64_t energyHistoryRevision_ = 0;

    AggregateHistory aggregate_;
    std::string aggregateError_;
    std::uint64_t aggregateRevision_ = 0;
    std::atomic<std::int64_t> aggregateRangeSeconds_ = 0;

    std::atomic_bool historyRefreshRequested_ = true;
    std::atomic_bool eventsRefreshRequested_ = false;
    std::function<void()> wake_;
    std::jthread worker_;
    std::jthread slowWorker_;
};
