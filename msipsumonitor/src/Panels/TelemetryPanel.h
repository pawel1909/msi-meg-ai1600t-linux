#pragma once

#include "TelemetryTypes.h"
#include "ValueDisplay.h"
#include "imgui.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

class PSU;

class TelemetryPanel
{
public:
    explicit TelemetryPanel(PSU& psu);
    void Draw(ImVec2 size);

private:
    void UpdateValues(const TelemetrySnapshot& snapshot);
    void DrawEnergySummary(const TelemetrySnapshot& snapshot);
    void DrawTotalEnergySummary(const TelemetrySnapshot& snapshot);
    void RefreshWeeklyEnergy();
    void DrawWeeklyEnergyChart();

    PSU& psu;
    ValueDisplay power;
    ValueDisplay averagePower;
    ValueDisplay efficiency;
    ValueDisplay averageEfficiency;
    ValueDisplay todayInputEnergy;
    ValueDisplay todayReportedEnergy;
    ValueDisplay totalInputEnergy;
    ValueDisplay temperature;
    ValueDisplay fanSpeed;
    ValueDisplay voltage12V;
    ValueDisplay current12V;
    ValueDisplay voltage5V;
    ValueDisplay current5V;
    ValueDisplay voltage3V3;
    ValueDisplay current3V3;

    std::uint64_t energyHistoryRevision = 0;
    std::vector<DailyEnergy> energyHistory;
    std::array<double, 7> weekPositions{};
    std::array<double, 7> weekEnergyKwh{};
    std::array<double, 7> weekCoveragePercent{};
    std::array<bool, 7> weekHasData{};
    std::array<bool, 7> weekCurrentDay{};
    std::array<std::string, 7> weekDates{};
    std::array<ImU32, 7> weekColors{};
    bool weekAvailable = false;
};
