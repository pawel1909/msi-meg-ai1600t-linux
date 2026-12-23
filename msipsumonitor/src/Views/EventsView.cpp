#include "Views/EventsView.h"

#include "Core/ApiParsers.h"
#include "Core/AppContext.h"
#include "Core/Format.h"
#include "Core/Parsers.h"
#include "Localization/Loc.h"
#include "PSU.h"
#include "Theme/Theme.h"
#include "Views/ViewCommon.h"
#include "implot.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
constexpr std::array<const char*, 6> TypeNames{"threshold", "statistical", "communication",
                                               "invalid_reading", "no_data", "service"};
constexpr std::array<Ui::TextId, 6> TypeLabels{Ui::TextId::TypeThreshold, Ui::TextId::TypeStatistical,
                                               Ui::TextId::TypeCommunication, Ui::TextId::TypeInvalidReading,
                                               Ui::TextId::TypeNoData, Ui::TextId::TypeService};
constexpr std::array<const char*, 3> LevelNames{"info", "warning", "critical"};
constexpr int FirstRange = 5;   // 24 h
constexpr int LastRange = 9;    // 1 rok

const char* TypeLabel(const std::string& type)
{
    for (std::size_t index = 0; index < TypeNames.size(); ++index)
        if (type == TypeNames[index])
            return TR(TypeLabels[index]);
    return type.c_str();
}

struct ParameterInfo
{
    const char* unit;
    int decimals;
};

ParameterInfo ParameterFormat(const std::string& parameter)
{
    if (parameter == "temperature_c")
        return {"°C", 1};
    if (parameter == "total_power_w")
        return {"W", 1};
    if (parameter.rfind("voltage_", 0) == 0)
        return {"V", 3};
    if (parameter.rfind("current_", 0) == 0)
        return {"A", 2};
    if (parameter == "fan_rpm")
        return {"RPM", 0};
    if (parameter == "efficiency_percent")
        return {"%", 1};
    return {"", 2};
}

std::string EventValue(const EventRecord& event)
{
    const char decimal = Theme::Decimal();
    if (!std::isfinite(event.value))
        return Format::Missing;
    if (event.type == "communication")
        return Format::Number(event.value, 0, decimal) + ' ' + TR(Ui::TextId::UnitAttempts);
    if (event.type == "invalid_reading")
        return Format::Number(event.value, 0, decimal) + ' ' + TR(Ui::TextId::UnitSamples);
    if (event.type == "no_data")
        return Format::Duration(event.value);
    const ParameterInfo info = ParameterFormat(event.parameter);
    return Format::Value(event.value, info.decimals, info.unit, decimal);
}

std::string EventDuration(const EventRecord& event)
{
    const std::string duration = Format::Duration(event.durationSeconds);
    return event.active ? std::string(TR(Ui::TextId::Ongoing)) + ' ' + duration : duration;
}
} // namespace

EventsView::EventsView(AppContext& context)
    : context_(context)
{
}

std::string EventsView::Signature() const
{
    std::string signature = std::to_string(rangeIndex_) + (activeOnly_ ? "a" : "-");
    for (bool type : types_)
        signature += type ? '1' : '0';
    for (bool level : levels_)
        signature += level ? '1' : '0';
    return signature;
}

std::string EventsView::ListPath(std::int64_t nowUtc) const
{
    const std::int64_t range = ViewCommon::Ranges[static_cast<std::size_t>(rangeIndex_)].seconds;
    std::string path = "/api/v1/events?from=" + std::to_string(std::max<std::int64_t>(0, nowUtc - range)) +
                       "&to=" + std::to_string(nowUtc) + "&limit=1000";
    if (std::count(types_.begin(), types_.end(), true) != static_cast<long>(types_.size()))
    {
        std::string list;
        for (std::size_t index = 0; index < types_.size(); ++index)
            if (types_[index])
                list += (list.empty() ? "" : ",") + std::string(TypeNames[index]);
        path += "&type=" + list;
    }
    if (std::count(levels_.begin(), levels_.end(), true) != static_cast<long>(levels_.size()))
    {
        std::string list;
        for (std::size_t index = 0; index < levels_.size(); ++index)
            if (levels_[index])
                list += (list.empty() ? "" : ",") + std::string(LevelNames[index]);
        path += "&level=" + list;
    }
    if (activeOnly_)
        path += "&active=1";
    return path;
}

void EventsView::RequestIfNeeded(bool force)
{
    const std::int64_t now = ViewCommon::NowUtc();
    const std::string signature = Signature();
    if (!force && signature == requestedSignature_ && now - requestedAt_ < 10)
        return;
    requestedSignature_ = signature;
    requestedAt_ = now;
    const bool anyType = std::find(types_.begin(), types_.end(), true) != types_.end();
    const bool anyLevel = std::find(levels_.begin(), levels_.end(), true) != levels_.end();
    if (anyType && anyLevel)
        context_.api.Request("events.list", ListPath(now));
    const std::int64_t range = ViewCommon::Ranges[static_cast<std::size_t>(rangeIndex_)].seconds;
    context_.api.Request("events.summary", "/api/v1/events/summary?from=" +
                                               std::to_string(std::max<std::int64_t>(0, now - range)) +
                                               "&to=" + std::to_string(now));
    if (force)
        context_.psu.RequestEventsRefresh();
}

void EventsView::Refresh()
{
    ApiResponse fetched;
    if (context_.api.CopyIfChanged("events.list", listRevision_, fetched) &&
        fetched.state != ApiResponse::State::Loading)
    {
        listResponse_ = std::move(fetched);
        parseError_.clear();
        list_ = EventList{};
        if (listResponse_.state == ApiResponse::State::Ok)
        {
            try
            {
                list_ = ApiParsers::ParseEvents(listResponse_.body);
            }
            catch (const std::exception& exception)
            {
                parseError_ = exception.what();
            }
            if (selectNewest_ && !list_.events.empty())
            {
                selectNewest_ = false;
                selectedId_ = list_.events.front().id;
                RequestDetail(list_.events.front());
            }
            // Refresh the selected event (e.g. an active one gets longer).
            const auto iterator = std::find_if(list_.events.begin(), list_.events.end(),
                                               [this](const EventRecord& event) { return event.id == selectedId_; });
            if (iterator != list_.events.end())
                selected_ = *iterator;
        }
    }
    else if (listResponse_.state == ApiResponse::State::Idle && fetched.state == ApiResponse::State::Loading)
    {
        listResponse_.state = ApiResponse::State::Loading;
    }
    if (context_.api.CopyIfChanged("events.summary", summaryRevision_, fetched) &&
        fetched.state == ApiResponse::State::Ok)
    {
        try
        {
            summary_ = ApiParsers::ParseEventSummary(fetched.body);
        }
        catch (const std::exception&)
        {
            summary_ = EventSummary{};
        }
    }
    if (context_.api.CopyIfChanged("events.detail", detailRevision_, fetched))
    {
        detailResponse_ = fetched;
        detail_ = AggregateHistory{};
        detailSeries_.Clear();
        if (fetched.state == ApiResponse::State::Ok)
        {
            try
            {
                detail_ = Parsers::ParseAggregateResponse(fetched.body, 2000U);
                BuildAggregateSeries(detail_, detailSeries_);
            }
            catch (const std::exception& exception)
            {
                detailResponse_.state = ApiResponse::State::Error;
                detailResponse_.error = exception.what();
            }
        }
    }
}

void EventsView::DrawFilters(bool& force)
{
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR(Ui::TextId::Period));
    ImGui::SameLine();
    ViewCommon::RangeButtons("events-range", rangeIndex_, FirstRange, LastRange);
    ImGui::SameLine();
    ImGui::Checkbox(TR(Ui::TextId::ActiveOnly), &activeOnly_);
    ImGui::SameLine();
    if (ImGui::Button(TR(Ui::TextId::Refresh)))
        force = true;

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR(Ui::TextId::EventType));
    for (std::size_t index = 0; index < types_.size(); ++index)
    {
        ImGui::SameLine();
        ImGui::Checkbox(TR(TypeLabels[index]), &types_[index]);
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR(Ui::TextId::EventLevel));
    for (std::size_t index = 0; index < levels_.size(); ++index)
    {
        ImGui::SameLine();
        const Theme::Visual visual = Theme::ForLevel(LevelNames[index]);
        ImGui::PushID(static_cast<int>(index));
        ImGui::Checkbox("##level", &levels_[index]);
        ImGui::PopID();
        ImGui::SameLine(0.0F, ImGui::GetStyle().ItemInnerSpacing.x);
        Icons::Text(visual.icon, visual.color, visual.text);
    }
}

void EventsView::DrawSummary()
{
    if (!summary_.available)
        return;
    ImGui::Text(TR(Ui::TextId::EventsSummary), static_cast<long long>(summary_.total),
                static_cast<long long>(summary_.levelWarning), static_cast<long long>(summary_.levelCritical),
                static_cast<long long>(summary_.activeCount));
    ImGui::SameLine();
    const char* source = summary_.rulesSource == "file" ? TR(Ui::TextId::RulesFile)
                       : summary_.rulesSource == "defaults" ? TR(Ui::TextId::RulesDefaults)
                       : summary_.rulesSource == "defaults_after_error" ? TR(Ui::TextId::RulesDefaultsAfterError)
                       : summary_.rulesSource.c_str();
    ImGui::TextDisabled(TR(Ui::TextId::RulesSource), source);
    if (!summary_.detection)
        Icons::Text(Icon::Warning, Theme::WarningColor(), TR(Ui::TextId::DetectionOff));
    if (!summary_.rulesError.empty())
        Icons::Text(Icon::Warning, Theme::WarningColor(), summary_.rulesError.c_str());
}

void EventsView::DrawTable(float height)
{
    if (list_.truncated)
        Icons::Text(Icon::Info, Theme::InfoColor(), TR(Ui::TextId::EventsTruncated));
    if (list_.skipped > 0U)
        ImGui::TextDisabled(TR(Ui::TextId::EventsSkipped), list_.skipped);
    if (list_.events.empty())
    {
        ImGui::TextWrapped("%s", TR(Ui::TextId::NoEvents));
        return;
    }
    const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable;
    if (!ImGui::BeginTable("events", 7, flags, ImVec2(0.0F, height)))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(TR(Ui::TextId::ColumnStart), ImGuiTableColumnFlags_WidthStretch, 1.3F);
    ImGui::TableSetupColumn(TR(Ui::TextId::ColumnDuration), ImGuiTableColumnFlags_WidthStretch, 1.0F);
    ImGui::TableSetupColumn(TR(Ui::TextId::EventLevel), ImGuiTableColumnFlags_WidthStretch, 0.9F);
    ImGui::TableSetupColumn(TR(Ui::TextId::EventType), ImGuiTableColumnFlags_WidthStretch, 1.0F);
    ImGui::TableSetupColumn(TR(Ui::TextId::ColumnRule), ImGuiTableColumnFlags_WidthStretch, 1.2F);
    ImGui::TableSetupColumn(TR(Ui::TextId::ColumnValue), ImGuiTableColumnFlags_WidthStretch, 0.9F);
    ImGui::TableSetupColumn(TR(Ui::TextId::ColumnDescription), ImGuiTableColumnFlags_WidthStretch, 3.0F);
    ImGui::TableHeadersRow();
    for (const EventRecord& event : list_.events)
    {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(event.id));
        const std::string start = Format::LocalTime(event.startUtc);
        if (ImGui::Selectable(start.c_str(), event.id == selectedId_, ImGuiSelectableFlags_SpanAllColumns))
        {
            if (selectedId_ != event.id)
            {
                selectedId_ = event.id;
                selected_ = event;
                RequestDetail(event);
            }
        }
        ImGui::PopID();
        ImGui::TableNextColumn();
        if (event.active)
            ImGui::TextColored(Theme::WarningColor(), "%s", EventDuration(event).c_str());
        else
            ImGui::TextUnformatted(EventDuration(event).c_str());
        ImGui::TableNextColumn();
        const Theme::Visual visual = Theme::ForLevel(event.level);
        Icons::Text(visual.icon, visual.color, visual.text);
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(TypeLabel(event.type));
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(event.rule.c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(EventValue(event).c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(event.description.c_str());
        if (ImGui::IsItemHovered() && !event.description.empty())
            ImGui::SetTooltip("%s", event.description.c_str());
    }
    ImGui::EndTable();
}

void EventsView::RequestDetail(const EventRecord& event)
{
    const std::int64_t now = ViewCommon::NowUtc();
    const std::int64_t end = event.endUtc > 0 ? event.endUtc : now;
    const std::int64_t length = std::max<std::int64_t>(1, end - event.startUtc);
    const std::int64_t margin = std::max<std::int64_t>(300, length);
    detailFrom_ = std::max<std::int64_t>(0, event.startUtc - margin);
    detailTo_ = std::min(now, end + margin);
    detailFieldKnown_ = false;
    detailField_ = AggregateField::Power;
    for (std::size_t field = 0; field < AggregateField::Count; ++field)
    {
        if (event.parameter == AggregateField::ApiNames[field])
        {
            detailField_ = field;
            detailFieldKnown_ = true;
        }
    }
    context_.api.Request("events.detail",
                         "/api/v1/telemetry/aggregate?from=" + std::to_string(detailFrom_) + "&to=" +
                             std::to_string(detailTo_) + "&fields=" + AggregateField::ApiNames[detailField_] +
                             "&max_points=600");
}

void EventsView::DrawDetails()
{
    if (selectedId_ < 0)
    {
        ImGui::TextDisabled("%s", TR(Ui::TextId::SelectEvent));
        return;
    }
    const EventRecord& event = selected_;
    const Theme::Visual visual = Theme::ForLevel(event.level);
    Icons::Text(visual.icon, visual.color, visual.text);
    ImGui::SameLine();
    ImGui::Text("#%lld · %s · %s", static_cast<long long>(event.id), TypeLabel(event.type), event.rule.c_str());
    ImGui::TextWrapped("%s", event.description.c_str());

    const float detailsWidth = ImGui::GetContentRegionAvail().x * 0.36F;
    if (ImGui::BeginTable("event-fields", 2, ImGuiTableFlags_SizingFixedFit, ImVec2(detailsWidth, 0.0F)))
    {
        const auto row = [](const char* label, const std::string& value) {
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", label);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(value.c_str());
        };
        const ParameterInfo info = ParameterFormat(event.parameter);
        row(TR(Ui::TextId::ColumnStart), Format::LocalTime(event.startUtc));
        row(TR(Ui::TextId::ColumnEnd), event.active ? std::string(TR(Ui::TextId::Ongoing)) : Format::LocalTime(event.endUtc));
        row(TR(Ui::TextId::ColumnDuration), Format::Duration(event.durationSeconds));
        row(TR(Ui::TextId::Parameter), event.parameter.empty() ? std::string(Format::Missing) : event.parameter);
        row(TR(Ui::TextId::ColumnValue), EventValue(event));
        row(TR(Ui::TextId::ColumnThreshold), event.type == "threshold" || event.type == "statistical"
                                                 ? Format::Value(event.threshold, info.decimals, info.unit, Theme::Decimal())
                                                 : std::string(Format::Missing));
        row(TR(Ui::TextId::Occurrences), std::to_string(event.occurrences));
        ImGui::EndTable();
    }
    ImGui::SameLine();
    ImGui::BeginChild("event-plot", ImVec2(0.0F, 0.0F));
    if (!detailFieldKnown_)
        ImGui::TextDisabled("%s", TR(Ui::TextId::DetailPowerFallback));
    if (ViewCommon::ResponseState(detailResponse_))
    {
        const AggregateBandSeries& band = detailSeries_.fields[detailField_];
        if (detail_.points.empty())
        {
            ImGui::TextDisabled("%s", TR(Ui::TextId::NoDataInRange));
        }
        else if (ImPlot::BeginPlot("##event-detail", ImVec2(-1.0F, -1.0F), ImPlotFlags_NoLegend))
        {
            ImPlot::SetupAxes(nullptr, nullptr, ImPlotAxisFlags_None, ImPlotAxisFlags_AutoFit);
            ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Time);
            ImPlot::SetupAxisLimits(ImAxis_X1, static_cast<double>(detailFrom_), static_cast<double>(detailTo_),
                                    ImPlotCond_Always);
            ImPlotSpec fill;
            fill.FillColor = ImPlot::GetColormapColor(0);
            fill.FillAlpha = 0.25F;
            for (const auto& [begin, end] : FiniteSegments(band.minimum, band.maximum))
                ImPlot::PlotShaded("band", detailSeries_.timestamps.data() + begin, band.minimum.data() + begin,
                                   band.maximum.data() + begin, static_cast<int>(end - begin), fill);
            ImPlotSpec line;
            line.LineColor = ImPlot::GetColormapColor(0);
            ImPlot::PlotLine("avg", detailSeries_.timestamps.data(), band.average.data(),
                             static_cast<int>(band.average.size()), line);
            // Event duration as a shaded band, threshold as a line.
            const ImPlotRect limits = ImPlot::GetPlotLimits();
            const double eventEnd = event.endUtc > 0 ? static_cast<double>(event.endUtc)
                                                     : static_cast<double>(ViewCommon::NowUtc());
            ImVec4 eventColor = visual.color;
            eventColor.w = 0.18F;
            ImPlot::PushPlotClipRect();
            ImPlot::GetPlotDrawList()->AddRectFilled(
                ImPlot::PlotToPixels(static_cast<double>(event.startUtc), limits.Y.Max),
                ImPlot::PlotToPixels(std::max(eventEnd, static_cast<double>(event.startUtc) + 1.0), limits.Y.Min),
                ImGui::ColorConvertFloat4ToU32(eventColor));
            ImPlot::PopPlotClipRect();
            if (detailFieldKnown_ && std::isfinite(event.threshold) &&
                (event.type == "threshold" || event.type == "statistical"))
            {
                ImPlotSpec thresholdLine;
                thresholdLine.LineColor = visual.color;
                thresholdLine.Flags = ImPlotInfLinesFlags_Horizontal;
                ImPlot::PlotInfLines("threshold", &event.threshold, 1, thresholdLine);
            }
            ImPlot::EndPlot();
        }
    }
    ImGui::EndChild();
}

void EventsView::Draw()
{
    const TelemetrySnapshot snapshot = context_.psu.GetSnapshot();
    if (!ViewCommon::RequireApi(snapshot, ApiRevision::Events))
        return;
    bool force = false;
    DrawFilters(force);
    RequestIfNeeded(force);
    Refresh();
    ImGui::Separator();
    DrawSummary();
    if (!parseError_.empty())
    {
        Icons::Text(Icon::Critical, Theme::ErrorColor(), TR(Ui::TextId::RequestFailed));
        ImGui::TextWrapped("%s", parseError_.c_str());
        return;
    }
    if (listResponse_.state != ApiResponse::State::Ok)
    {
        ViewCommon::ResponseState(listResponse_);
        return;
    }
    const float available = ImGui::GetContentRegionAvail().y;
    DrawTable(std::max(available * 0.55F, ImGui::GetFontSize() * 8.0F));
    ImGui::Separator();
    DrawDetails();
}
