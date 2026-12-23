#include "TelemetryPanel.h"

#include "Localization/Loc.h"
#include "Theme/Theme.h"
#include "PSU.h"
#include "implot.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace
{

[[nodiscard]] std::int64_t CurrentUnixTime() noexcept
{
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()
    ).count();
}


[[nodiscard]] std::array<char, 32> FormatUtc(std::int64_t timestamp)
{
    std::array<char, 32> output{};

    const std::time_t time =
        static_cast<std::time_t>(timestamp);

    std::tm utc{};

    if (gmtime_r(&time, &utc) != nullptr)
    {
        std::strftime(
            output.data(),
            output.size(),
            "%Y-%m-%d %H:%M:%S UTC",
            &utc
        );
    }

    return output;
}


[[nodiscard]] std::optional<std::chrono::sys_days> ParseLocalDate(
    std::string_view value) noexcept
{
    if (value.size() != 10U || value[4] != '-' || value[7] != '-')
        return std::nullopt;

    for (std::size_t index = 0U; index < value.size(); ++index)
    {
        if (index == 4U || index == 7U)
            continue;
        if (value[index] < '0' || value[index] > '9')
            return std::nullopt;
    }

    const int yearValue =
        (value[0] - '0') * 1000 +
        (value[1] - '0') * 100 +
        (value[2] - '0') * 10 +
        (value[3] - '0');
    const unsigned monthValue = static_cast<unsigned>(
        (value[5] - '0') * 10 + (value[6] - '0'));
    const unsigned dayValue = static_cast<unsigned>(
        (value[8] - '0') * 10 + (value[9] - '0'));

    const std::chrono::year_month_day date{
        std::chrono::year{yearValue},
        std::chrono::month{monthValue},
        std::chrono::day{dayValue}
    };
    if (!date.ok())
        return std::nullopt;
    return std::chrono::sys_days{date};
}


[[nodiscard]] std::string FormatLocalDate(std::chrono::sys_days value)
{
    const std::chrono::year_month_day date{value};
    std::array<char, 16> buffer{};
    const int length = std::snprintf(
        buffer.data(),
        buffer.size(),
        "%04d-%02u-%02u",
        static_cast<int>(date.year()),
        static_cast<unsigned>(date.month()),
        static_cast<unsigned>(date.day())
    );
    if (length <= 0 || static_cast<std::size_t>(length) >= buffer.size())
        return {};
    return buffer.data();
}

} // namespace


TelemetryPanel::TelemetryPanel(PSU& psuReference)
    : psu(psuReference),

      power(
          TR(Telemetry::TextId::Power),
          0.0,
          TR(Telemetry::TextId::UnitW)
      ),

      averagePower(
          TR(Telemetry::TextId::AveragePower),
          0.0,
          TR(Telemetry::TextId::UnitW)
      ),

      efficiency(
          TR(Telemetry::TextId::Efficiency),
          0.0,
          TR(Telemetry::TextId::UnitPercent)
      ),

      averageEfficiency(
          TR(Telemetry::TextId::AverageEfficiency),
          0.0,
          TR(Telemetry::TextId::UnitPercent)
      ),

      todayInputEnergy(
          TR(Telemetry::TextId::EstimatedInputEnergy),
          0.0,
          TR(Telemetry::TextId::UnitKWh),
          3
      ),

      todayReportedEnergy(
          TR(Telemetry::TextId::ReportedEnergy),
          0.0,
          TR(Telemetry::TextId::UnitKWh),
          3
      ),

      totalInputEnergy(
          TR(Telemetry::TextId::TotalRecordedInputEnergy),
          0.0,
          TR(Telemetry::TextId::UnitKWh),
          3
      ),

      temperature(
          TR(Telemetry::TextId::Temperature),
          0.0,
          TR(Telemetry::TextId::UnitCelsius)
      ),

      fanSpeed(
          TR(Telemetry::TextId::Fan),
          0.0,
          TR(Telemetry::TextId::UnitRpm),
          0
      ),

      voltage12V(
          TR(Telemetry::TextId::Voltage),
          0.0,
          TR(Telemetry::TextId::UnitVolt),
          2
      ),

      current12V(
          TR(Telemetry::TextId::Current),
          0.0,
          TR(Telemetry::TextId::UnitAmpere),
          2
      ),

      voltage5V(
          TR(Telemetry::TextId::Voltage),
          0.0,
          TR(Telemetry::TextId::UnitVolt),
          2
      ),

      current5V(
          TR(Telemetry::TextId::Current),
          0.0,
          TR(Telemetry::TextId::UnitAmpere),
          2
      ),

      voltage3V3(
          TR(Telemetry::TextId::Voltage),
          0.0,
          TR(Telemetry::TextId::UnitVolt),
          2
      ),

      current3V3(
          TR(Telemetry::TextId::Current),
          0.0,
          TR(Telemetry::TextId::UnitAmpere),
          2
      )
{
    energyHistory.reserve(30U);
    for (std::size_t index = 0U; index < weekPositions.size(); ++index)
        weekPositions[index] = static_cast<double>(index);
}


void TelemetryPanel::UpdateValues(const TelemetrySnapshot& snapshot)
{
    if (snapshot.todayEnergy.available)
    {
        todayInputEnergy.SetValue(
            snapshot.todayEnergy.estimatedInputEnergyKwh
        );

        todayReportedEnergy.SetValue(
            snapshot.todayEnergy.reportedEnergyKwh
        );
    }

    if (snapshot.totalEnergy.available &&
        snapshot.totalEnergy.inputCoverageSeconds > 0.0)
    {
        totalInputEnergy.SetValue(
            snapshot.totalEnergy.estimatedInputEnergyKwh
        );
    }

    if (!snapshot.hasSample)
        return;

    // A field with a quality flag (hard error) is shown as "?".
    const std::uint32_t quality = snapshot.sample.quality;
    const auto shown = [quality](double value, Quality::Field field) {
        return Quality::IsFieldInvalid(quality, field)
                   ? std::numeric_limits<double>::quiet_NaN()
                   : value;
    };

    power.SetValue(
        shown(snapshot.sample.totalPowerW, Quality::TotalPower)
    );

    efficiency.SetValue(
        shown(snapshot.sample.efficiencyPercent, Quality::Efficiency)
    );

    temperature.SetValue(
        shown(snapshot.sample.temperatureC, Quality::Temperature)
    );

    fanSpeed.SetValue(
        shown(snapshot.sample.fanRpm, Quality::Fan)
    );

    voltage12V.SetValue(
        shown(snapshot.sample.rail12V.voltageV, Quality::Voltage12V)
    );

    current12V.SetValue(
        shown(snapshot.sample.rail12V.currentA, Quality::Current12V)
    );

    voltage5V.SetValue(
        shown(snapshot.sample.rail5V.voltageV, Quality::Voltage5V)
    );

    current5V.SetValue(
        shown(snapshot.sample.rail5V.currentA, Quality::Current5V)
    );

    voltage3V3.SetValue(
        shown(snapshot.sample.rail3V3.voltageV, Quality::Voltage3V3)
    );

    current3V3.SetValue(
        shown(snapshot.sample.rail3V3.currentA, Quality::Current3V3)
    );

    if (snapshot.currentMinuteAverage.valid)
    {
        averagePower.SetValue(
            snapshot.currentMinuteAverage.powerW
        );

        averageEfficiency.SetValue(
            snapshot.currentMinuteAverage.efficiencyPercent
        );
    }
}


void TelemetryPanel::DrawEnergySummary(const TelemetrySnapshot& snapshot)
{
    ImGui::Spacing();
    ImGui::SeparatorText(
        TR(Telemetry::TextId::EnergyToday)
    );

    if (!snapshot.energyApiReachable)
    {
        ImGui::TextDisabled(
            "%s",
            TR(Telemetry::TextId::EnergyUnavailable)
        );

        if (!snapshot.energyError.empty())
        {
            ImGui::TextWrapped(
                "%s",
                snapshot.energyError.c_str()
            );
        }
        return;
    }

    if (!snapshot.todayEnergy.available || !snapshot.todayEnergy.valid)
    {
        ImGui::TextDisabled(
            "%s",
            TR(Telemetry::TextId::NoEnergyToday)
        );
        return;
    }

    if (ImGui::BeginTable(
            "daily-energy-summary",
            2,
            ImGuiTableFlags_SizingStretchSame |
            ImGuiTableFlags_BordersInnerV))
    {
        ImGui::TableNextColumn();
        todayInputEnergy.Draw();

        ImGui::TableNextColumn();
        todayReportedEnergy.Draw();

        ImGui::EndTable();
    }

    if (snapshot.todayEnergy.inputCoverageSeconds <= 0.0)
    {
        ImGui::TextColored(
            Theme::WarningColor(),
            "%s",
            TR(Telemetry::TextId::InputEnergyUnavailable)
        );
    }

    ImGui::TextDisabled(
        TR(Telemetry::TextId::EnergyCoverage),
        snapshot.todayEnergy.inputCoveragePercent,
        snapshot.todayEnergy.reportedCoveragePercent
    );

    ImGui::TextDisabled(
        TR(Telemetry::TextId::EnergyDate),
        snapshot.todayEnergy.dateLocal.c_str(),
        snapshot.todayEnergy.timezone.c_str()
    );
}


void TelemetryPanel::DrawTotalEnergySummary(
    const TelemetrySnapshot& snapshot)
{
    ImGui::Spacing();
    ImGui::SeparatorText(
        TR(Telemetry::TextId::TotalEnergy)
    );

    if (!snapshot.totalEnergy.available || !snapshot.totalEnergy.valid)
    {
        ImGui::TextDisabled(
            "%s",
            TR(Telemetry::TextId::TotalEnergyUnavailable)
        );
        if (!snapshot.totalEnergyError.empty())
        {
            ImGui::TextWrapped(
                "%s",
                snapshot.totalEnergyError.c_str()
            );
        }
        return;
    }

    if (snapshot.totalEnergy.inputCoverageSeconds <= 0.0)
    {
        ImGui::TextColored(
            Theme::WarningColor(),
            "%s",
            TR(Telemetry::TextId::TotalInputUnavailable)
        );
        return;
    }

    totalInputEnergy.Draw();

    const std::array<char, 32> firstMeasurement =
        FormatUtc(snapshot.totalEnergy.firstMinuteUtc);
    ImGui::TextDisabled(
        TR(Telemetry::TextId::TotalEnergyInfo),
        firstMeasurement.data(),
        snapshot.totalEnergy.inputCoverageSeconds / 3600.0
    );
}


void TelemetryPanel::RefreshWeeklyEnergy()
{
    if (!psu.CopyEnergyHistoryIfChanged(
            energyHistoryRevision,
            energyHistory))
    {
        return;
    }

    weekEnergyKwh.fill(0.0);
    weekCoveragePercent.fill(0.0);
    weekHasData.fill(false);
    weekCurrentDay.fill(false);
    weekDates.fill({});
    weekColors.fill(IM_COL32(95, 100, 110, 150));
    weekAvailable = false;

    if (energyHistory.empty())
        return;

    // PSU keeps the history in ascending order. The last entry is the
    // most recent local day and a stable anchor of the week.
    // We do not pick an arbitrary complete=false entry, because an older,
    // interrupted day may have stayed incomplete after a crash or shutdown.
    const DailyEnergy& currentEnergy = energyHistory.back();

    const std::optional<std::chrono::sys_days> currentDate =
        ParseLocalDate(currentEnergy.dateLocal);
    if (!currentDate.has_value())
        return;

    const unsigned weekday =
        std::chrono::weekday{*currentDate}.iso_encoding();
    const std::chrono::sys_days weekStart =
        *currentDate - std::chrono::days{weekday - 1U};

    for (std::size_t index = 0U; index < weekDates.size(); ++index)
    {
        weekDates[index] = FormatLocalDate(
            weekStart + std::chrono::days{index}
        );
    }

    for (const DailyEnergy& energy : energyHistory)
    {
        const std::optional<std::chrono::sys_days> date =
            ParseLocalDate(energy.dateLocal);
        if (!date.has_value())
            continue;

        const auto offset = (*date - weekStart).count();
        if (offset < 0 || offset >= 7)
            continue;

        const std::size_t index = static_cast<std::size_t>(offset);
        const bool hasInputData =
            energy.valid && energy.inputCoverageSeconds > 0.0;

        weekHasData[index] = hasInputData;
        weekCurrentDay[index] = !energy.complete;
        weekCoveragePercent[index] = energy.inputCoveragePercent;
        weekEnergyKwh[index] =
            hasInputData ? energy.estimatedInputEnergyKwh : 0.0;

        if (!hasInputData)
        {
            weekColors[index] = IM_COL32(95, 100, 110, 150);
        }
        else if (!energy.complete)
        {
            weekColors[index] = IM_COL32(255, 145, 38, 242);
        }
        else
        {
            weekColors[index] = IM_COL32(52, 139, 242, 217);
        }
    }

    weekAvailable = std::any_of(
        weekHasData.begin(),
        weekHasData.end(),
        [](bool hasData) { return hasData; }
    );
}


void TelemetryPanel::DrawWeeklyEnergyChart()
{
    RefreshWeeklyEnergy();

    ImGui::Spacing();
    ImGui::SeparatorText(
        TR(Telemetry::TextId::WeeklyEnergy)
    );

    if (!weekAvailable)
    {
        ImGui::TextDisabled(
            "%s",
            TR(Telemetry::TextId::WeeklyEnergyUnavailable)
        );
        return;
    }

    const std::array<const char*, 7> weekdayLabels{
        TR(Telemetry::TextId::MondayShort),
        TR(Telemetry::TextId::TuesdayShort),
        TR(Telemetry::TextId::WednesdayShort),
        TR(Telemetry::TextId::ThursdayShort),
        TR(Telemetry::TextId::FridayShort),
        TR(Telemetry::TextId::SaturdayShort),
        TR(Telemetry::TextId::SundayShort)
    };

    if (ImPlot::BeginPlot(
            "##weekly-energy",
            ImVec2(-1.0F, 220.0F),
            ImPlotFlags_NoTitle))
    {
        ImPlot::SetupAxes(
            nullptr,
            TR(Telemetry::TextId::WeeklyEnergyAxis),
            ImPlotAxisFlags_None,
            ImPlotAxisFlags_AutoFit
        );
        ImPlot::SetupAxisTicks(
            ImAxis_X1,
            weekPositions.data(),
            static_cast<int>(weekPositions.size()),
            weekdayLabels.data(),
            false
        );
        ImPlot::SetupAxisLimits(
            ImAxis_X1,
            -0.5,
            6.5,
            ImPlotCond_Always
        );
        ImPlot::SetupAxisLimitsConstraints(
            ImAxis_Y1,
            0.0,
            std::numeric_limits<double>::infinity()
        );

        ImPlot::PlotBars(
            TR(Telemetry::TextId::WeeklyEnergySeries),
            weekPositions.data(),
            weekEnergyKwh.data(),
            static_cast<int>(weekEnergyKwh.size()),
            0.65,
            {ImPlotProp_FillColors, weekColors.data(),
             ImPlotProp_LineColors, weekColors.data()}
        );

        if (ImPlot::IsPlotHovered())
        {
            const double mouseX = ImPlot::GetPlotMousePos().x;
            const long selected = std::lround(mouseX);
            if (selected >= 0 && selected < 7 &&
                std::abs(mouseX - static_cast<double>(selected)) <= 0.5)
            {
                const std::size_t index =
                    static_cast<std::size_t>(selected);
                ImGui::BeginTooltip();
                ImGui::TextUnformatted(weekDates[index].c_str());

                if (weekCurrentDay[index])
                {
                    ImGui::TextDisabled(
                        "%s",
                        TR(Telemetry::TextId::WeekCurrentDay)
                    );
                }

                if (weekHasData[index])
                {
                    ImGui::Text(
                        "%s: %.3f %s",
                        TR(Telemetry::TextId::WeeklyEnergySeries),
                        weekEnergyKwh[index],
                        TR(Telemetry::TextId::UnitKWh)
                    );
                    ImGui::Text(
                        TR(Telemetry::TextId::WeeklyEnergyCoverage),
                        weekCoveragePercent[index]
                    );
                }
                else
                {
                    ImGui::TextDisabled(
                        "%s",
                        TR(Telemetry::TextId::WeeklyEnergyUnavailable)
                    );
                }
                ImGui::EndTooltip();
            }
        }

        ImPlot::EndPlot();
    }
}


void TelemetryPanel::Draw(ImVec2 size)
{
    const TelemetrySnapshot snapshot =
        psu.GetSnapshot();

    UpdateValues(snapshot);

    /*
     * Constant ImGui identifier.
     * The translated title is not used here,
     * because the ID should not change with the language.
     */
    ImGui::BeginChild(
        "TelemetryPanel",
        size,
        true
    );

    ImGui::TextUnformatted(
        TR(Telemetry::TextId::Title)
    );

    ImGui::Separator();

    const std::int64_t ageSeconds =
        snapshot.hasSample
            ? CurrentUnixTime() - snapshot.sample.timestampUtc
            : 0;

    const bool fresh =
        snapshot.hasSample &&
        ageSeconds >= 0 &&
        ageSeconds <= 3;


    if (!snapshot.apiReachable)
    {
        ImGui::TextColored(
            Theme::ErrorColor(),
            "%s",
            TR(Telemetry::TextId::ApiUnavailable)
        );

        if (!snapshot.error.empty())
        {
            ImGui::TextWrapped(
                "%s",
                snapshot.error.c_str()
            );
        }
    }
    else if (!snapshot.psuConnected)
    {
        ImGui::TextColored(
            Theme::WarningColor(),
            "%s",
            TR(Telemetry::TextId::PsuDisconnected)
        );
    }
    else if (!fresh)
    {
        ImGui::TextColored(
            Theme::WarningColor(),
            TR(Telemetry::TextId::StaleData),
            static_cast<long long>(ageSeconds)
        );
    }
    else
    {
        ImGui::TextColored(
            Theme::OkColor(),
            TR(Telemetry::TextId::Connected),
            static_cast<long long>(ageSeconds)
        );
    }

    DrawEnergySummary(snapshot);


    if (!snapshot.hasSample)
    {
        ImGui::Spacing();

        ImGui::TextWrapped(
            "%s",
            TR(Telemetry::TextId::WaitingForSample)
        );

        DrawTotalEnergySummary(snapshot);
        DrawWeeklyEnergyChart();

        ImGui::EndChild();
        return;
    }


    const std::array<char, 32> timestamp =
        FormatUtc(snapshot.sample.timestampUtc);

    ImGui::TextDisabled(
        TR(Telemetry::TextId::LastSample),
        timestamp.data()
    );

    if ((snapshot.sample.quality & Quality::HardMask) != 0U)
    {
        ImGui::TextColored(
            Theme::WarningColor(),
            "%s",
            TR(Telemetry::TextId::SampleFlagged)
        );
    }
    else if (Quality::HasWarning(snapshot.sample.quality))
    {
        ImGui::TextDisabled(
            "%s",
            TR(Telemetry::TextId::SampleWarning)
        );
    }

    ImGui::Spacing();


    if (ImGui::BeginTable(
            "telemetry-summary",
            3,
            ImGuiTableFlags_SizingStretchSame |
            ImGuiTableFlags_BordersInnerV))
    {
        // --- POWER ---
        ImGui::TableNextColumn();

        power.Draw();

        if (snapshot.currentMinuteAverage.valid)
        {
            averagePower.Draw();
        }
        else
        {
            ImGui::TextDisabled(
                "%s",
                TR(Telemetry::TextId::NoCurrentMinuteSamples)
            );
        }


        // --- EFFICIENCY ---
        ImGui::TableNextColumn();

        efficiency.Draw();

        if (snapshot.currentMinuteAverage.valid)
        {
            averageEfficiency.Draw();
        }


        // --- TEMPERATURE / FAN ---
        ImGui::TableNextColumn();

        temperature.Draw();
        fanSpeed.Draw();


        ImGui::EndTable();
    }


    if (snapshot.currentMinuteAverage.valid)
    {
        ImGui::TextDisabled(
            TR(Telemetry::TextId::MinuteAverageInfo),
            snapshot.currentMinuteAverage.sampleCount
        );
    }


    ImGui::Spacing();

    ImGui::SeparatorText(
        TR(Telemetry::TextId::PowerRails)
    );


    if (ImGui::BeginTable(
            "rail-metrics",
            3,
            ImGuiTableFlags_Borders |
            ImGuiTableFlags_RowBg |
            ImGuiTableFlags_SizingStretchSame))
    {
        ImGui::TableSetupColumn(
            TR(Telemetry::TextId::Rail12V)
        );

        ImGui::TableSetupColumn(
            TR(Telemetry::TextId::Rail5V)
        );

        ImGui::TableSetupColumn(
            TR(Telemetry::TextId::Rail3V3)
        );

        ImGui::TableHeadersRow();


        ImGui::TableNextColumn();

        voltage12V.Draw();
        current12V.Draw();


        ImGui::TableNextColumn();

        voltage5V.Draw();
        current5V.Draw();


        ImGui::TableNextColumn();

        voltage3V3.Draw();
        current3V3.Draw();


        ImGui::EndTable();
    }

    DrawTotalEnergySummary(snapshot);
    DrawWeeklyEnergyChart();

    ImGui::EndChild();
}
