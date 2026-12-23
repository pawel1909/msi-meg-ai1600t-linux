#pragma once

namespace Main
{
    enum class TextId
    {
        Title,
        Button1,
        Button2,
        Count
    };
} // namespace Main

namespace Information
{
    enum class TextId
    {
        Title,

        Description,

        LatestRefresh,
        HistoryCapacity,
        HistorySynchronization,
        ReadOnlyApi,

        Documentation,

        Count
    };
} // namespace Information

namespace Telemetry
{
    enum class TextId
    {
        Title,

        Power,
        AveragePower,
        Efficiency,
        AverageEfficiency,
        Temperature,

        EnergyToday,
        EstimatedInputEnergy,
        ReportedEnergy,
        EnergyCoverage,
        EnergyDate,
        EnergyUnavailable,
        NoEnergyToday,
        InputEnergyUnavailable,

        TotalEnergy,
        TotalRecordedInputEnergy,
        TotalEnergyUnavailable,
        TotalEnergyInfo,
        TotalInputUnavailable,

        WeeklyEnergy,
        WeeklyEnergyAxis,
        WeeklyEnergySeries,
        WeeklyEnergyUnavailable,
        WeeklyEnergyCoverage,
        WeekCurrentDay,
        MondayShort,
        TuesdayShort,
        WednesdayShort,
        ThursdayShort,
        FridayShort,
        SaturdayShort,
        SundayShort,

        Fan,

        Voltage,
        Current,

        PowerRails,

        Rail12V,
        Rail5V,
        Rail3V3,

        ApiUnavailable,
        PsuDisconnected,
        StaleData,
        Connected,

        WaitingForSample,
        LastSample,
        SampleFlagged,
        SampleWarning,

        NoCurrentMinuteSamples,
        MinuteAverageInfo,

        UnitW,
        UnitPercent,
        UnitCelsius,
        UnitRpm,
        UnitVolt,
        UnitAmpere,
        UnitKWh,

        Count
    };
} // namespace Telemetry

namespace Control
{
    enum class TextId
    {
        ApiConnection,
        Address,

        DaemonAvailable,
        DaemonUnavailable,

        RefreshHistory,

        Security,
        SecurityDescription,
        SecurityWarning,

        Count
    };
} // namespace Control

namespace Graph
{
    enum class TextId
    {
        Title,
        SamplesInMemory,

        FollowLatest,
        Range,

        Range1Minute,
        Range5Minutes,
        Range15Minutes,
        Range30Minutes,
        Range1Hour,
        // Long ranges from psud aggregates.
        Range6Hours,
        Range24Hours,
        Range7Days,
        Range30Days,
        AggregateInfo,
        AggregateIncomplete,
        AggregateLoading,
        AggregateUnavailable,
        AggregateEmpty,
        MinMaxBand,
        Average,

        EmptyHistory,
        SkippedRecords,
        FlaggedSamples,

        Time,

        Power,
        PowerAxis,

        Temperature,
        TemperatureAxis,

        Efficiency,
        EfficiencyAxis,

        Fan,
        FanAxis,

        Voltages,
        VoltageAxis,

        Rail12V,
        Rail5V,
        Rail3V3,

        Count
    };
} // namespace Graph

namespace Settings
{
    enum class TextId
    {
        Title,
        Language,
        Theme,
        Count
    };
} // namespace Settings

namespace Errors
{
    enum class TextId
    {
        Title,
        GLFW,
        Window,

        PSU_NotJSON,
        PSU_InvalidJSON,
        PSU_HTTPStatus,
        PSU_MissingNumericField,
        PSU_MissingBooleanField,
        PSU_MissingStringField,
        PSU_MissingIntegerField,
        PSU_ValueOutOfRange,
        PSU_MissingTimestamp,
        PSU_InvalidTimestamp,
        PSU_MissingRail,
        PSU_TelemetryNotObject,
        PSU_MissingRailsObject,
        PSU_HistoryRecordNotObject,
        PSU_MissingConnectedField,
        PSU_ConnectedWithoutTelemetry,
        PSU_MissingTelemetryArray,
        PSU_EnergyDayNotObject,
        PSU_MissingEnergyObject,
        PSU_MissingEnergyDaysArray,
        PSU_InvalidApiAddress,
        PSU_CurlInitFailed,
        PSU_HttpClientCreateFailed,
        PSU_HistoryPrefix,
        PSU_LatestTelemetryPrefix,
        PSU_EnergyTodayPrefix,
        PSU_EnergyHistoryPrefix,
        PSU_EnergyTotalPrefix,

        Count
    };
} // namespace Errors

// Texts of the views - the list is in UiStrings.inc (PL and EN together).
namespace Ui
{
    enum class TextId
    {
#define UI_TEXT(id, pl, en) id,
#include "UiStrings.inc"
#undef UI_TEXT
        Count
    };
} // namespace Ui
