#include "Views/SessionsView.h"

#include "Core/ApiParsers.h"
#include "Core/AppContext.h"
#include "Core/Format.h"
#include "Core/Parsers.h"
#include "Localization/Loc.h"
#include "PSU.h"
#include "Theme/Theme.h"
#include "Views/ViewCommon.h"
#include "Widgets/Icons.h"
#include "Widgets/PlotHelpers.h"
#include "implot.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
constexpr int FirstRange = 5;   // 24 h
constexpr int LastRange = 9;    // 1 rok
constexpr std::array<const char*, 4> BuiltinProfiles{"idle", "gaming", "high_load", "benchmark"};
constexpr const char* DefaultProfile = "custom";

const char* ProfileLabel(const std::string& profile)
{
    if (profile == "idle")
        return TR(Ui::TextId::ProfileIdle);
    if (profile == "gaming")
        return TR(Ui::TextId::ProfileGaming);
    if (profile == "high_load")
        return TR(Ui::TextId::ProfileHighLoad);
    if (profile == "benchmark")
        return TR(Ui::TextId::ProfileBenchmark);
    if (profile == "custom")
        return TR(Ui::TextId::ProfileCustom);
    return profile.c_str();
}

bool ProfileValid(const char* profile)
{
    const std::size_t length = std::strlen(profile);
    if (length == 0U || length > 32U)
        return false;
    return std::all_of(profile, profile + length, [](char character) {
        return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') ||
               character == '_' || character == '-';
    });
}

// Profiles to choose from: built-in, used custom ones, "custom"; empty = "Other...".
std::vector<std::string> ProfileChoices(const SessionProfiles& profiles)
{
    std::vector<std::string> choices;
    if (profiles.builtin.empty())
        choices.assign(BuiltinProfiles.begin(), BuiltinProfiles.end());
    else
        choices = profiles.builtin;
    for (const SessionProfileUse& use : profiles.used)
        if (!use.builtin && use.profile != DefaultProfile &&
            std::find(choices.begin(), choices.end(), use.profile) == choices.end())
            choices.push_back(use.profile);
    choices.emplace_back(DefaultProfile);
    choices.emplace_back();
    return choices;
}

std::string SessionTitle(const SessionRecord& session)
{
    std::string title = "#" + std::to_string(session.id) + " " + ProfileLabel(session.profile);
    if (!session.name.empty())
        title += " · " + session.name;
    return title;
}

std::string FieldValue(const SessionStats& stats, std::size_t field, int which, int decimals,
                       const char* unit)
{
    const SessionFieldStats& value = stats.fields[field];
    const double number = which == 0 ? value.minimum : which == 1 ? value.average : value.maximum;
    return Format::Value(number, decimals, unit, Theme::Decimal());
}

std::string RailValue(const SessionStats& stats, std::size_t field)
{
    const char decimal = Theme::Decimal();
    const SessionFieldStats& value = stats.fields[field];
    return Format::Number(value.minimum, 3, decimal) + " / " + Format::Number(value.average, 3, decimal) +
           " / " + Format::Number(value.maximum, 3, decimal) + " V";
}

// Indices of SessionField::ApiNames fields.
constexpr std::size_t FieldPower = 0;
constexpr std::size_t FieldEfficiency = 1;
constexpr std::size_t FieldTemperature = 2;
constexpr std::size_t FieldV12 = 3;
constexpr std::size_t FieldV5 = 5;
constexpr std::size_t FieldV33 = 7;
constexpr std::size_t FieldFan = 9;

struct StatRow
{
    Ui::TextId label;
    std::string (*value)(const SessionDetail&);
};

const std::array<StatRow, 14> StatRows{{
    {Ui::TextId::ColumnDuration, [](const SessionDetail& d) { return Format::Duration(d.session.durationSeconds); }},
    {Ui::TextId::StatEnergy, [](const SessionDetail& d) {
         return Format::Value(d.stats.energyWh, d.stats.energyWh < 100.0 ? 2 : 1, "Wh", Theme::Decimal());
     }},
    {Ui::TextId::StatPowerAvg, [](const SessionDetail& d) {
         return Format::Power(d.stats.fields[FieldPower].average, Theme::Decimal());
     }},
    {Ui::TextId::StatPowerMin, [](const SessionDetail& d) {
         return Format::Power(d.stats.fields[FieldPower].minimum, Theme::Decimal());
     }},
    {Ui::TextId::StatPowerMax, [](const SessionDetail& d) {
         return Format::Power(d.stats.fields[FieldPower].maximum, Theme::Decimal());
     }},
    {Ui::TextId::StatEfficiencyAvg, [](const SessionDetail& d) { return FieldValue(d.stats, FieldEfficiency, 1, 1, "%"); }},
    {Ui::TextId::StatTemperatureAvg, [](const SessionDetail& d) { return FieldValue(d.stats, FieldTemperature, 1, 1, "°C"); }},
    {Ui::TextId::StatTemperatureMax, [](const SessionDetail& d) { return FieldValue(d.stats, FieldTemperature, 2, 1, "°C"); }},
    {Ui::TextId::StatFanAvg, [](const SessionDetail& d) { return FieldValue(d.stats, FieldFan, 1, 0, "RPM"); }},
    {Ui::TextId::StatFanMax, [](const SessionDetail& d) { return FieldValue(d.stats, FieldFan, 2, 0, "RPM"); }},
    {Ui::TextId::StatV12, [](const SessionDetail& d) { return RailValue(d.stats, FieldV12); }},
    {Ui::TextId::StatV5, [](const SessionDetail& d) { return RailValue(d.stats, FieldV5); }},
    {Ui::TextId::StatV33, [](const SessionDetail& d) { return RailValue(d.stats, FieldV33); }},
    {Ui::TextId::SessionEvents, [](const SessionDetail& d) {
         if (!d.stats.eventsAvailable)
             return std::string(Format::Missing);
         char text[160];
         std::snprintf(text, sizeof(text), TR(Ui::TextId::SessionEventsValue),
                       static_cast<long long>(d.stats.eventsTotal), static_cast<long long>(d.stats.eventsWarning),
                       static_cast<long long>(d.stats.eventsCritical));
         return std::string(text);
     }},
}};

std::int64_t SessionEnd(const SessionRecord& session, std::int64_t now)
{
    return session.stopUtc > 0 ? session.stopUtc : std::max(session.startUtc + 1, now);
}
} // namespace

SessionsView::SessionsView(AppContext& context)
    : context_(context)
{
}

std::string SessionsView::SelectedProfile() const
{
    const std::vector<std::string> choices = ProfileChoices(profiles_);
    const std::size_t index = std::min<std::size_t>(static_cast<std::size_t>(std::max(profileChoice_, 0)),
                                                    choices.size() - 1U);
    return choices[index].empty() ? std::string(customProfile_.data()) : choices[index];
}

void SessionsView::RequestIfNeeded(bool force)
{
    const std::int64_t now = ViewCommon::NowUtc();
    if (force || now - currentRequestedAt_ >= 5)
    {
        currentRequestedAt_ = now;
        context_.api.Request("sessions.current", "/api/v1/sessions/current", 5000L);
    }
    const std::string signature = std::to_string(rangeIndex_);
    if (force || signature != requestedSignature_ || now - listRequestedAt_ >= 15)
    {
        requestedSignature_ = signature;
        listRequestedAt_ = now;
        const std::int64_t range = ViewCommon::Ranges[static_cast<std::size_t>(rangeIndex_)].seconds;
        context_.api.Request("sessions.list", "/api/v1/sessions?from=" +
                                                  std::to_string(std::max<std::int64_t>(0, now - range)) +
                                                  "&to=" + std::to_string(now) + "&limit=500");
        context_.api.Request("sessions.profiles", "/api/v1/sessions/profiles");
    }
    // Active session: statistics and chart refresh every 15 s.
    if (selectedId_ > 0 && detailKnown_ && detail_.session.active && now - detailRequestedAt_ >= 15)
        RequestDetail(selectedId_);
}

void SessionsView::RequestDetail(std::int64_t id)
{
    detailRequestedAt_ = ViewCommon::NowUtc();
    context_.api.Request("sessions.detail", "/api/v1/sessions/" + std::to_string(id));
}

void SessionsView::RequestTrace(const std::string& key, const SessionRecord& session)
{
    const std::int64_t end = SessionEnd(session, ViewCommon::NowUtc());
    context_.api.Request(key, "/api/v1/telemetry/aggregate?from=" + std::to_string(session.startUtc) + "&to=" +
                                  std::to_string(end) + "&fields=total_power_w&max_points=600");
}

void SessionsView::RequestCompare()
{
    std::string ids;
    for (std::int64_t id : compareIds_)
        ids += (ids.empty() ? "" : ",") + std::to_string(id);
    compare_.clear();
    for (PowerTrace& trace : compareTraces_)
        trace = PowerTrace{};
    context_.api.Request("sessions.compare", "/api/v1/sessions/compare?ids=" + ids);
    tabRequest_ = 2;
}

bool SessionsView::ParseTrace(const ApiResponse& response, const SessionRecord& session, bool relative,
                              PowerTrace& trace) const
{
    trace = PowerTrace{};
    if (response.state != ApiResponse::State::Ok)
        return false;
    try
    {
        const AggregateHistory history = Parsers::ParseAggregateResponse(response.body, 2000U);
        const double half = static_cast<double>(std::max<std::int64_t>(history.bucketSeconds, 1)) / 2.0;
        std::int64_t previous = 0;
        for (const AggregatePoint& point : history.points)
        {
            // Data gap (> 1.5 buckets) -> NaN, the line breaks.
            if (previous != 0 && point.bucketStartUtc - previous > history.bucketSeconds * 3 / 2)
            {
                trace.x.push_back(NoValue);
                trace.average.push_back(NoValue);
                trace.minimum.push_back(NoValue);
                trace.maximum.push_back(NoValue);
            }
            previous = point.bucketStartUtc;
            const double middle = static_cast<double>(point.bucketStartUtc) + half;
            trace.x.push_back(relative ? (middle - static_cast<double>(session.startUtc)) / 60.0 : middle);
            const AggregateValue& value = point.values[AggregateField::Power];
            const bool valid = point.samples > point.flagged;
            trace.average.push_back(valid ? value.average : NoValue);
            trace.minimum.push_back(valid ? value.minimum : NoValue);
            trace.maximum.push_back(valid ? value.maximum : NoValue);
        }
        return true;
    }
    catch (const std::exception&)
    {
        trace = PowerTrace{};
        return false;
    }
}

void SessionsView::Refresh()
{
    ApiResponse fetched;
    if (context_.api.CopyIfChanged("sessions.current", currentRevision_, fetched) &&
        fetched.state != ApiResponse::State::Loading)
    {
        currentResponse_ = std::move(fetched);
        if (currentResponse_.state == ApiResponse::State::Ok)
        {
            try
            {
                current_ = ApiParsers::ParseSessionCurrent(currentResponse_.body);
                currentKnown_ = true;
            }
            catch (const std::exception& exception)
            {
                currentKnown_ = false;
                currentResponse_.state = ApiResponse::State::Error;
                currentResponse_.error = exception.what();
            }
        }
    }
    if (context_.api.CopyIfChanged("sessions.list", listRevision_, fetched) &&
        fetched.state != ApiResponse::State::Loading)
    {
        listResponse_ = std::move(fetched);
        parseError_.clear();
        list_ = SessionList{};
        if (listResponse_.state == ApiResponse::State::Ok)
        {
            try
            {
                list_ = ApiParsers::ParseSessions(listResponse_.body);
            }
            catch (const std::exception& exception)
            {
                parseError_ = exception.what();
            }
            if (selectNewest_ && !list_.sessions.empty())
            {
                selectNewest_ = false;
                selectedId_ = list_.sessions.front().id;
                RequestDetail(selectedId_);
                if (list_.sessions.size() >= 2U)
                {
                    compareIds_ = {list_.sessions[0].id, list_.sessions[1].id};
                    RequestCompare();
                }
                tabRequest_ = compareOnLoad_ && list_.sessions.size() >= 2U ? 2 : 1;
            }
        }
    }
    else if (listResponse_.state == ApiResponse::State::Idle && fetched.state == ApiResponse::State::Loading)
    {
        listResponse_.state = ApiResponse::State::Loading;
    }
    if (context_.api.CopyIfChanged("sessions.profiles", profilesRevision_, fetched) &&
        fetched.state == ApiResponse::State::Ok)
    {
        try
        {
            const std::string chosen = SelectedProfile();
            profiles_ = ApiParsers::ParseSessionProfiles(fetched.body);
            // The same profile after the selection list is refreshed.
            const std::vector<std::string> choices = ProfileChoices(profiles_);
            const auto iterator = std::find(choices.begin(), choices.end(), chosen);
            if (iterator != choices.end())
                profileChoice_ = static_cast<int>(iterator - choices.begin());
        }
        catch (const std::exception&)
        {
            profiles_ = SessionProfiles{};
        }
    }
    if (context_.api.CopyIfChanged("sessions.write", writeRevision_, fetched) &&
        fetched.state != ApiResponse::State::Loading)
    {
        writePending_ = false;
        writeFailed_ = fetched.state != ApiResponse::State::Ok;
        if (writeFailed_)
        {
            writeMessage_ = std::string(TR(Ui::TextId::SessionWriteFailed)) + ": " + fetched.error;
        }
        else
        {
            try
            {
                const SessionRecord session = ApiParsers::ParseSession(fetched.body.at("session"));
                char text[128];
                std::snprintf(text, sizeof(text),
                              TR(session.active ? Ui::TextId::SessionStarted : Ui::TextId::SessionStopped),
                              static_cast<long long>(session.id));
                writeMessage_ = text;
                selectedId_ = session.id;
                RequestDetail(session.id);
                if (session.active)
                {
                    name_.fill('\0');
                    note_.fill('\0');
                }
                else
                {
                    stopNote_.fill('\0');
                }
            }
            catch (const std::exception& exception)
            {
                writeFailed_ = true;
                writeMessage_ = std::string(TR(Ui::TextId::SessionWriteFailed)) + ": " + exception.what();
            }
        }
        RequestIfNeeded(true);
    }
    if (context_.api.CopyIfChanged("sessions.detail", detailRevision_, fetched) &&
        fetched.state != ApiResponse::State::Loading)
    {
        detailResponse_ = std::move(fetched);
        if (detailResponse_.state == ApiResponse::State::Ok)
        {
            try
            {
                detail_ = ApiParsers::ParseSessionDetail(detailResponse_.body);
                detailKnown_ = detail_.session.id == selectedId_;
                if (detailKnown_)
                    RequestTrace("sessions.detail.trace", detail_.session);
            }
            catch (const std::exception& exception)
            {
                detailKnown_ = false;
                detailResponse_.state = ApiResponse::State::Error;
                detailResponse_.error = exception.what();
            }
        }
        else
        {
            detailKnown_ = false;
        }
    }
    if (context_.api.CopyIfChanged("sessions.detail.trace", detailTraceRevision_, fetched) &&
        fetched.state != ApiResponse::State::Loading)
    {
        detailTraceResponse_ = std::move(fetched);
        if (!ParseTrace(detailTraceResponse_, detail_.session, false, detailTrace_) &&
            detailTraceResponse_.state == ApiResponse::State::Ok)
        {
            detailTraceResponse_.state = ApiResponse::State::Error;
            detailTraceResponse_.error = "aggregate";
        }
    }
    if (context_.api.CopyIfChanged("sessions.compare", compareRevision_, fetched) &&
        fetched.state != ApiResponse::State::Loading)
    {
        compareResponse_ = std::move(fetched);
        compare_.clear();
        if (compareResponse_.state == ApiResponse::State::Ok)
        {
            try
            {
                compare_ = ApiParsers::ParseSessionCompare(compareResponse_.body);
                for (std::size_t index = 0; index < compare_.size(); ++index)
                    RequestTrace("sessions.compare.trace" + std::to_string(index), compare_[index].session);
            }
            catch (const std::exception& exception)
            {
                compareResponse_.state = ApiResponse::State::Error;
                compareResponse_.error = exception.what();
            }
        }
    }
    for (std::size_t index = 0; index < compare_.size(); ++index)
    {
        if (context_.api.CopyIfChanged("sessions.compare.trace" + std::to_string(index),
                                       compareTraceRevisions_[index], fetched) &&
            fetched.state != ApiResponse::State::Loading)
            (void)ParseTrace(fetched, compare_[index].session, true, compareTraces_[index]);
    }
}

void SessionsView::DrawStartForm()
{
    const std::vector<std::string> choices = ProfileChoices(profiles_);
    profileChoice_ = std::clamp(profileChoice_, 0, static_cast<int>(choices.size()) - 1);
    const float fieldWidth = ImGui::GetFontSize() * 12.0F;

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR(Ui::TextId::SessionProfile));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(fieldWidth);
    const std::string& chosen = choices[static_cast<std::size_t>(profileChoice_)];
    const char* preview = chosen.empty() ? TR(Ui::TextId::ProfileOther) : ProfileLabel(chosen);
    if (ImGui::BeginCombo("##profile", preview))
    {
        for (std::size_t index = 0; index < choices.size(); ++index)
        {
            const char* label = choices[index].empty() ? TR(Ui::TextId::ProfileOther) : ProfileLabel(choices[index]);
            ImGui::PushID(static_cast<int>(index));
            if (ImGui::Selectable(label, static_cast<int>(index) == profileChoice_))
                profileChoice_ = static_cast<int>(index);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    const bool other = chosen.empty();
    if (other)
    {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(fieldWidth);
        ImGui::InputTextWithHint("##profile-id", TR(Ui::TextId::SessionProfileId), customProfile_.data(),
                                 customProfile_.size(), ImGuiInputTextFlags_CharsNoBlank);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", TR(Ui::TextId::SessionProfileHint));
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(fieldWidth * 1.3F);
    ImGui::InputTextWithHint("##name", TR(Ui::TextId::SessionName), name_.data(), name_.size());
    ImGui::SameLine();
    ImGui::SetNextItemWidth(std::max(fieldWidth, ImGui::GetContentRegionAvail().x -
                                                     ImGui::CalcTextSize(TR(Ui::TextId::SessionStart)).x -
                                                     ImGui::GetStyle().FramePadding.x * 4.0F));
    ImGui::InputTextWithHint("##note", TR(Ui::TextId::SessionNote), note_.data(), note_.size());
    ImGui::SameLine();

    const bool profileOk = !other || ProfileValid(customProfile_.data());
    const bool enabled = current_.writable && !writePending_ && profileOk;
    ImGui::BeginDisabled(!enabled);
    if (ImGui::Button(TR(Ui::TextId::SessionStart)))
    {
        writePending_ = true;
        writeMessage_.clear();
        context_.api.Post("sessions.write", "/api/v1/sessions/start",
                          ApiParsers::SessionStartPayload(SelectedProfile(), name_.data(), note_.data()));
    }
    ImGui::EndDisabled();
    if (other && !profileOk && customProfile_[0] != '\0')
        Icons::Text(Icon::Warning, Theme::WarningColor(), TR(Ui::TextId::SessionProfileHint));
}

void SessionsView::DrawControl()
{
    if (!currentKnown_)
    {
        ViewCommon::ResponseState(currentResponse_);
        return;
    }
    if (current_.active)
    {
        const SessionRecord& session = current_.session;
        char title[96];
        std::snprintf(title, sizeof(title), TR(Ui::TextId::SessionActive), static_cast<long long>(session.id));
        Icons::Text(Icon::Sessions, Theme::OkColor(), title);
        ImGui::SameLine();
        ImGui::TextUnformatted((std::string(ProfileLabel(session.profile)) +
                                (session.name.empty() ? "" : " · " + session.name)).c_str());
        const double elapsed = static_cast<double>(std::max<std::int64_t>(0, ViewCommon::NowUtc() - session.startUtc));
        ImGui::TextDisabled(TR(Ui::TextId::SessionStartedAt), Format::LocalTime(session.startUtc).c_str(),
                            Format::Duration(elapsed).c_str());
        if (!session.note.empty())
            ImGui::TextWrapped("%s", session.note.c_str());
        ImGui::SetNextItemWidth(std::max(ImGui::GetFontSize() * 12.0F,
                                         ImGui::GetContentRegionAvail().x -
                                             ImGui::CalcTextSize(TR(Ui::TextId::SessionStop)).x -
                                             ImGui::GetStyle().FramePadding.x * 4.0F));
        ImGui::InputTextWithHint("##stop-note", TR(Ui::TextId::SessionStopNote), stopNote_.data(), stopNote_.size());
        ImGui::SameLine();
        ImGui::BeginDisabled(!current_.writable || writePending_);
        if (ImGui::Button(TR(Ui::TextId::SessionStop)))
        {
            writePending_ = true;
            writeMessage_.clear();
            context_.api.Post("sessions.write", "/api/v1/sessions/stop",
                              ApiParsers::SessionStopPayload(session.id, stopNote_.data()));
        }
        ImGui::EndDisabled();
    }
    else
    {
        ImGui::TextDisabled("%s", TR(Ui::TextId::SessionNoActive));
        DrawStartForm();
    }
    if (!current_.writable)
        Icons::Text(Icon::Info, Theme::InfoColor(), TR(Ui::TextId::SessionReadOnly));
    if (writePending_)
        ImGui::TextDisabled("%s", TR(Ui::TextId::Loading));
    else if (!writeMessage_.empty())
        Icons::Text(writeFailed_ ? Icon::Critical : Icon::Ok, writeFailed_ ? Theme::ErrorColor() : Theme::OkColor(),
                    writeMessage_.c_str());
}

void SessionsView::DrawList(float height)
{
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(TR(Ui::TextId::SessionsList));
    ImGui::SameLine();
    ViewCommon::RangeButtons("sessions-range", rangeIndex_, FirstRange, LastRange);
    ImGui::SameLine();
    bool force = false;
    if (ImGui::Button(TR(Ui::TextId::Refresh)))
        force = true;
    ImGui::SameLine();
    const int selected = static_cast<int>(compareIds_.size());
    ImGui::BeginDisabled(selected < 2);
    char compareLabel[96];
    std::snprintf(compareLabel, sizeof(compareLabel), TR(Ui::TextId::CompareSelected), selected);
    if (ImGui::Button(compareLabel))
        RequestCompare();
    ImGui::EndDisabled();
    if (force)
        RequestIfNeeded(true);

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
    if (list_.truncated)
        Icons::Text(Icon::Info, Theme::InfoColor(), TR(Ui::TextId::SessionsTruncated));
    if (list_.sessions.empty())
    {
        ImGui::TextWrapped("%s", TR(Ui::TextId::SessionsNone));
        return;
    }
    const ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                                  ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable;
    if (!ImGui::BeginTable("sessions", 7, flags, ImVec2(0.0F, height)))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(TR(Ui::TextId::ColumnCompare), ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn(TR(Ui::TextId::ColumnStart), ImGuiTableColumnFlags_WidthStretch, 1.3F);
    ImGui::TableSetupColumn(TR(Ui::TextId::ColumnDuration), ImGuiTableColumnFlags_WidthStretch, 1.0F);
    ImGui::TableSetupColumn(TR(Ui::TextId::SessionProfile), ImGuiTableColumnFlags_WidthStretch, 1.1F);
    ImGui::TableSetupColumn(TR(Ui::TextId::ColumnName), ImGuiTableColumnFlags_WidthStretch, 1.6F);
    ImGui::TableSetupColumn(TR(Ui::TextId::ColumnSource), ImGuiTableColumnFlags_WidthStretch, 0.8F);
    ImGui::TableSetupColumn(TR(Ui::TextId::SessionNote), ImGuiTableColumnFlags_WidthStretch, 2.4F);
    ImGui::TableHeadersRow();
    const std::int64_t now = ViewCommon::NowUtc();
    for (const SessionRecord& session : list_.sessions)
    {
        ImGui::TableNextRow();
        ImGui::PushID(static_cast<int>(session.id));
        ImGui::TableNextColumn();
        const auto chosen = std::find(compareIds_.begin(), compareIds_.end(), session.id);
        bool checked = chosen != compareIds_.end();
        if (ImGui::Checkbox("##cmp", &checked))
        {
            if (!checked)
                compareIds_.erase(chosen);
            else if (compareIds_.size() < 4U)
                compareIds_.push_back(session.id);
        }
        if (!checked && compareIds_.size() >= 4U && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", TR(Ui::TextId::CompareLimit));
        ImGui::TableNextColumn();
        const std::string start = Format::LocalTime(session.startUtc);
        if (ImGui::Selectable(start.c_str(), session.id == selectedId_, ImGuiSelectableFlags_SpanAllColumns |
                                                                            ImGuiSelectableFlags_AllowOverlap))
        {
            if (selectedId_ != session.id)
            {
                selectedId_ = session.id;
                detailKnown_ = false;
                detailTrace_ = PowerTrace{};
                RequestDetail(session.id);
            }
            tabRequest_ = 1;
        }
        ImGui::TableNextColumn();
        const double duration = session.active ? static_cast<double>(std::max<std::int64_t>(0, now - session.startUtc))
                                               : session.durationSeconds;
        if (session.active)
            ImGui::TextColored(Theme::OkColor(), "%s %s", TR(Ui::TextId::Ongoing), Format::Duration(duration).c_str());
        else
            ImGui::TextUnformatted(Format::Duration(duration).c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(ProfileLabel(session.profile));
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(session.name.empty() ? Format::Missing : session.name.c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(session.source == "simulated" ? TR(Ui::TextId::Simulated) : session.source.c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(session.note.c_str());
        if (ImGui::IsItemHovered() && !session.note.empty())
            ImGui::SetTooltip("%s", session.note.c_str());
        ImGui::PopID();
    }
    ImGui::EndTable();
}

void SessionsView::DrawDetails()
{
    if (selectedId_ < 0)
    {
        ImGui::TextDisabled("%s", TR(Ui::TextId::SelectSession));
        return;
    }
    if (!detailKnown_)
    {
        ViewCommon::ResponseState(detailResponse_);
        return;
    }
    const SessionDetail& detail = detail_;
    ImGui::TextUnformatted(SessionTitle(detail.session).c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s – %s", Format::LocalTime(detail.session.startUtc).c_str(),
                        detail.session.active ? TR(Ui::TextId::Ongoing)
                                              : Format::LocalTime(detail.session.stopUtc).c_str());
    if (!detail.session.note.empty())
        ImGui::TextWrapped("%s", detail.session.note.c_str());
    const SessionStats& stats = detail.stats;
    if (!stats.available || stats.samples == 0)
    {
        ImGui::TextDisabled("%s", TR(Ui::TextId::SessionNoStats));
    }
    else
    {
        const std::string coverage = Format::Value(stats.coveragePercent, 1, "%", Theme::Decimal());
        ImGui::TextDisabled(TR(Ui::TextId::SessionResolution),
                            TR(stats.resolution == "raw" ? Ui::TextId::SessionResolutionRaw
                                                         : Ui::TextId::SessionResolution1m),
                            coverage.c_str(), static_cast<long long>(stats.samples),
                            static_cast<long long>(stats.flaggedSamples));
    }
    if (detail.session.active)
        ImGui::TextDisabled("%s", TR(Ui::TextId::SessionFlushNote));

    const float tableWidth = ImGui::GetContentRegionAvail().x * 0.38F;
    if (ImGui::BeginTable("session-stats", 2, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg,
                          ImVec2(tableWidth, 0.0F)))
    {
        for (const StatRow& row : StatRows)
        {
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", TR(row.label));
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.value(detail).c_str());
        }
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", TR(Ui::TextId::SessionClient));
        ImGui::TableNextColumn();
        ImGui::TextUnformatted((detail.session.startClient +
                                (detail.session.stopClient.empty() ? "" : " / " + detail.session.stopClient)).c_str());
        ImGui::EndTable();
    }
    ImGui::SameLine();
    ImGui::BeginChild("session-plot", ImVec2(0.0F, 0.0F));
    if (ViewCommon::ResponseState(detailTraceResponse_))
    {
        if (detailTrace_.x.empty())
        {
            ImGui::TextDisabled("%s", TR(Ui::TextId::NoDataInRange));
        }
        else if (ImPlot::BeginPlot(TR(Ui::TextId::SessionPowerChart), ImVec2(-1.0F, -1.0F), ImPlotFlags_NoLegend))
        {
            ImPlot::SetupAxes(nullptr, "W", ImPlotAxisFlags_None, ImPlotAxisFlags_AutoFit);
            ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Time);
            const double start = static_cast<double>(detail.session.startUtc);
            const double end = static_cast<double>(SessionEnd(detail.session, ViewCommon::NowUtc()));
            ImPlot::SetupAxisLimits(ImAxis_X1, start, end, ImPlotCond_Always);
            ImPlotSpec fill;
            fill.FillColor = ImPlot::GetColormapColor(0);
            fill.FillAlpha = 0.25F;
            for (const auto& [begin, finish] : FiniteSegments(detailTrace_.minimum, detailTrace_.maximum))
                ImPlot::PlotShaded("band", detailTrace_.x.data() + begin, detailTrace_.minimum.data() + begin,
                                   detailTrace_.maximum.data() + begin, static_cast<int>(finish - begin), fill);
            ImPlotSpec line;
            line.LineColor = ImPlot::GetColormapColor(0);
            ImPlot::PlotLine("avg", detailTrace_.x.data(), detailTrace_.average.data(),
                             static_cast<int>(detailTrace_.average.size()), line);
            ImPlot::EndPlot();
        }
    }
    ImGui::EndChild();
}

void SessionsView::DrawCompare()
{
    if (compareResponse_.state == ApiResponse::State::Idle)
    {
        ImGui::TextDisabled("%s", TR(Ui::TextId::CompareHint));
        return;
    }
    if (!ViewCommon::ResponseState(compareResponse_))
        return;
    if (compare_.size() < 2U)
    {
        ImGui::TextDisabled("%s", TR(Ui::TextId::CompareHint));
        return;
    }
    const float tableWidth = ImGui::GetContentRegionAvail().x * 0.55F;
    const int columns = static_cast<int>(compare_.size()) + 1;
    if (ImGui::BeginTable("session-compare", columns,
                          ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp,
                          ImVec2(tableWidth, 0.0F)))
    {
        ImGui::TableSetupColumn(TR(Ui::TextId::Metric), ImGuiTableColumnFlags_WidthStretch, 1.4F);
        std::vector<std::string> titles;
        for (const SessionDetail& detail : compare_)
            titles.push_back(SessionTitle(detail.session));
        for (const std::string& title : titles)
            ImGui::TableSetupColumn(title.c_str(), ImGuiTableColumnFlags_WidthStretch, 1.0F);
        ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
        for (int column = 0; column < columns; ++column)
        {
            ImGui::TableSetColumnIndex(column);
            if (column > 0)
            {
                // Header colour = series colour in the chart.
                ImGui::PushStyleColor(ImGuiCol_Text, ImPlot::GetColormapColor(column - 1));
                ImGui::TableHeader(ImGui::TableGetColumnName(column));
                ImGui::PopStyleColor();
            }
            else
            {
                ImGui::TableHeader(ImGui::TableGetColumnName(column));
            }
        }
        const auto row = [this](const char* label, auto value) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", label);
            for (const SessionDetail& detail : compare_)
            {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(value(detail).c_str());
            }
        };
        row(TR(Ui::TextId::SessionProfile), [](const SessionDetail& d) { return std::string(ProfileLabel(d.session.profile)); });
        row(TR(Ui::TextId::ColumnStart), [](const SessionDetail& d) { return Format::LocalTime(d.session.startUtc); });
        for (const StatRow& stat : StatRows)
            row(TR(stat.label), stat.value);
        row(TR(Ui::TextId::StatCoverage), [](const SessionDetail& d) {
            return Format::Value(d.stats.coveragePercent, 1, "%", Theme::Decimal());
        });
        ImGui::EndTable();
    }
    ImGui::SameLine();
    ImGui::BeginChild("compare-plot", ImVec2(0.0F, 0.0F));
    if (ImPlot::BeginPlot(TR(Ui::TextId::CompareOverlay), ImVec2(-1.0F, -1.0F)))
    {
        ImPlot::SetupAxes("min", "W", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
        ImPlot::SetupLegend(ImPlotLocation_SouthEast);
        for (std::size_t index = 0; index < compare_.size(); ++index)
        {
            const PowerTrace& trace = compareTraces_[index];
            if (trace.x.empty())
                continue;
            ImPlotSpec line;
            line.LineColor = ImPlot::GetColormapColor(static_cast<int>(index));
            const std::string label = "#" + std::to_string(compare_[index].session.id);
            ImPlot::PlotLine(label.c_str(), trace.x.data(), trace.average.data(), static_cast<int>(trace.x.size()),
                             line);
        }
        ImPlot::EndPlot();
    }
    ImGui::EndChild();
}

void SessionsView::Draw()
{
    const TelemetrySnapshot snapshot = context_.psu.GetSnapshot();
    if (!ViewCommon::RequireApi(snapshot, ApiRevision::Sessions))
        return;
    RequestIfNeeded(false);
    Refresh();
    DrawControl();
    ImGui::Separator();
    const float available = ImGui::GetContentRegionAvail().y;
    DrawList(std::max(available * 0.34F, ImGui::GetFontSize() * 6.0F));
    ImGui::Separator();
    if (ImGui::BeginTabBar("session-tabs"))
    {
        const ImGuiTabItemFlags detailFlags = tabRequest_ == 1 ? ImGuiTabItemFlags_SetSelected : 0;
        const ImGuiTabItemFlags compareFlags = tabRequest_ == 2 ? ImGuiTabItemFlags_SetSelected : 0;
        if (ImGui::BeginTabItem(TR(Ui::TextId::TabSessionDetails), nullptr, detailFlags))
        {
            DrawDetails();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(TR(Ui::TextId::TabSessionCompare), nullptr, compareFlags))
        {
            DrawCompare();
            ImGui::EndTabItem();
        }
        tabRequest_ = 0;
        ImGui::EndTabBar();
    }
}
