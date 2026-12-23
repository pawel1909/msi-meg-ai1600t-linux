#include "Core/ApiParsers.h"

#include <cmath>
#include <stdexcept>

namespace ApiParsers
{
namespace
{
constexpr std::size_t MaxEvents = 1000U;
constexpr std::size_t MaxChecks = 256U;
constexpr std::size_t MaxSessions = 500U;
constexpr std::size_t MaxProfiles = 256U;

const Json* Find(const Json& object, std::string_view key) noexcept
{
    if (!object.is_object())
        return nullptr;
    const auto iterator = object.find(key);
    return iterator == object.end() ? nullptr : &*iterator;
}

void RequireObject(const Json& body, const char* what)
{
    if (!body.is_object())
        throw std::runtime_error(std::string(what) + ": not a JSON object");
}
} // namespace

double Number(const Json& object, std::string_view key) noexcept
{
    const Json* value = Find(object, key);
    if (value == nullptr || !value->is_number())
        return NoValue;
    const double number = value->get<double>();
    return std::isfinite(number) ? number : NoValue;
}

double Number(const Json& object, std::string_view outer, std::string_view inner) noexcept
{
    const Json* value = Find(object, outer);
    return value == nullptr ? NoValue : Number(*value, inner);
}

std::int64_t Integer(const Json& object, std::string_view key, std::int64_t fallback) noexcept
{
    const Json* value = Find(object, key);
    if (value == nullptr || !value->is_number_integer())
        return fallback;
    return value->get<std::int64_t>();
}

std::string String(const Json& object, std::string_view key, std::size_t maximumLength)
{
    const Json* value = Find(object, key);
    if (value == nullptr || !value->is_string())
        return {};
    std::string text = value->get<std::string>();
    if (text.size() > maximumLength)
        text.resize(maximumLength);
    return text;
}

bool Boolean(const Json& object, std::string_view key, bool fallback) noexcept
{
    const Json* value = Find(object, key);
    if (value == nullptr || !value->is_boolean())
        return fallback;
    return value->get<bool>();
}

HealthInfo ParseHealth(const Json& body)
{
    RequireObject(body, "health");
    HealthInfo health;
    health.status = String(body, "status", 32);
    if (health.status.empty())
        throw std::runtime_error("health: missing status");
    if (const Json* reasons = Find(body, "reasons"); reasons != nullptr && reasons->is_array())
    {
        for (const Json& reason : *reasons)
            if (reason.is_string() && health.reasons.size() < 16U)
                health.reasons.push_back(reason.get<std::string>().substr(0, 200));
    }
    health.available = true;
    health.source = String(body, "source", 32);
    health.connected = Boolean(body, "connected");
    health.serverTimeUtc = Integer(body, "server_time_utc");
    if (const Json* last = Find(body, "last_sample"); last != nullptr && last->is_object())
    {
        health.hasLastSample = true;
        health.lastSampleAgeSeconds = Integer(*last, "age_seconds");
    }
    health.sampleIntervalMs = Integer(body, "sample_interval_ms");
    health.staleAfterSeconds = Integer(body, "stale_after_seconds", 5);
    if (health.staleAfterSeconds <= 0)
        health.staleAfterSeconds = 5;
    health.uptimeSeconds = Integer(body, "uptime_seconds");
    if (const Json* database = Find(body, "database"); database != nullptr)
    {
        health.flushSeconds = Integer(*database, "flush_seconds");
        health.databaseConnection = String(*database, "api_connection", 32);
    }
    return health;
}

VersionInfo ParseVersion(const Json& body)
{
    RequireObject(body, "version");
    VersionInfo version;
    version.daemon = String(body, "daemon", 32);
    if (version.daemon.empty())
        throw std::runtime_error("version: missing daemon");
    version.available = true;
    version.libpsu = String(body, "libpsu", 32);
    if (const Json* api = Find(body, "api"); api != nullptr)
    {
        version.apiPath = String(*api, "path", 64);
        version.apiRevision = static_cast<int>(Integer(*api, "revision"));
    }
    if (const Json* database = Find(body, "database"); database != nullptr)
    {
        version.schemaVersion = static_cast<int>(Integer(*database, "schema_version", -1));
        version.schemaSupported = static_cast<int>(Integer(*database, "schema_supported", -1));
    }
    if (const Json* model = Find(body, "psu_model"); model != nullptr)
        version.psuModel = String(*model, "name", 128);
    version.source = String(body, "source", 32);
    version.sqlite = String(body, "sqlite", 32);
    return version;
}

EventRecord ParseEvent(const Json& object)
{
    if (!object.is_object())
        throw std::runtime_error("event: not an object");
    EventRecord event;
    const Json* id = Find(object, "id");
    const Json* start = Find(object, "start_utc");
    if (id == nullptr || !id->is_number_integer() ||
        start == nullptr || !start->is_number_integer())
        throw std::runtime_error("event: missing id/start_utc");
    event.id = id->get<std::int64_t>();
    event.startUtc = start->get<std::int64_t>();
    event.type = String(object, "type", 32);
    event.level = String(object, "level", 16);
    if (event.type.empty() || event.level.empty())
        throw std::runtime_error("event: missing type/level");
    event.rule = String(object, "rule", 64);
    event.parameter = String(object, "parameter", 64);
    event.endUtc = Integer(object, "end_utc", 0);
    event.active = Boolean(object, "active", event.endUtc == 0);
    event.durationSeconds = Number(object, "duration_seconds");
    if (!std::isfinite(event.durationSeconds))
        event.durationSeconds = 0.0;
    event.value = Number(object, "value");
    event.threshold = Number(object, "threshold");
    event.occurrences = Integer(object, "occurrences", 1);
    event.description = String(object, "description", 1024);
    return event;
}

EventList ParseEvents(const Json& body)
{
    RequireObject(body, "events");
    const Json* events = Find(body, "events");
    if (events == nullptr || !events->is_array())
        throw std::runtime_error("events: missing events array");
    EventList list;
    list.fromUtc = Integer(body, "from");
    list.toUtc = Integer(body, "to");
    list.truncated = Boolean(body, "truncated");
    for (const Json& row : *events)
    {
        if (list.events.size() >= MaxEvents)
        {
            list.truncated = true;
            break;
        }
        try
        {
            list.events.push_back(ParseEvent(row));
        }
        catch (const std::exception&)
        {
            ++list.skipped;
        }
    }
    return list;
}

EventSummary ParseEventSummary(const Json& body)
{
    RequireObject(body, "events/summary");
    const Json* active = Find(body, "active");
    if (active == nullptr || !active->is_object())
        throw std::runtime_error("events/summary: missing active");
    EventSummary summary;
    summary.available = true;
    summary.total = Integer(body, "total");
    if (const Json* level = Find(body, "by_level"); level != nullptr)
    {
        summary.levelInfo = Integer(*level, "info");
        summary.levelWarning = Integer(*level, "warning");
        summary.levelCritical = Integer(*level, "critical");
    }
    summary.activeCount = Integer(*active, "count");
    summary.activeInfo = Integer(*active, "info");
    summary.activeWarning = Integer(*active, "warning");
    summary.activeCritical = Integer(*active, "critical");
    if (const Json* rules = Find(body, "rules"); rules != nullptr)
    {
        summary.detection = Boolean(*rules, "detection", true);
        summary.rulesSource = String(*rules, "source", 32);
        summary.rulesPath = String(*rules, "path", 512);
        summary.rulesError = String(*rules, "error", 512);
    }
    return summary;
}

DiagnosticsReport ParseDiagnostics(const Json& body)
{
    RequireObject(body, "diagnostics");
    const Json* checks = Find(body, "checks");
    if (checks == nullptr || !checks->is_array())
        throw std::runtime_error("diagnostics: missing checks array");
    DiagnosticsReport report;
    report.generatedUtc = Integer(body, "generated_utc");
    report.overall = String(body, "overall", 16);
    report.health = String(body, "health", 32);
    report.source = String(body, "source", 32);
    report.daemon = String(body, "daemon", 32);
    for (const Json& row : *checks)
    {
        if (report.checks.size() >= MaxChecks || !row.is_object())
            continue;
        DiagnosticCheck check;
        check.id = String(row, "id", 64);
        check.level = String(row, "level", 16);
        check.title = String(row, "title", 128);
        check.detail = String(row, "detail", 1024);
        if (check.id.empty() || check.level.empty())
            continue;
        report.checks.push_back(std::move(check));
    }
    return report;
}

SessionRecord ParseSession(const Json& object)
{
    RequireObject(object, "session");
    const Json* id = Find(object, "id");
    if (id == nullptr || !id->is_number_integer())
        throw std::runtime_error("session: missing id");
    SessionRecord session;
    session.id = id->get<std::int64_t>();
    session.profile = String(object, "profile", 64);
    session.builtinProfile = Boolean(object, "builtin_profile");
    session.name = String(object, "name", 256);
    session.note = String(object, "note", 2048);
    session.startUtc = Integer(object, "start_utc");
    session.stopUtc = Integer(object, "stop_utc");
    session.active = Boolean(object, "active", session.stopUtc == 0);
    const double duration = Number(object, "duration_seconds");
    session.durationSeconds = std::isfinite(duration) ? duration : 0.0;
    session.source = String(object, "source", 64);
    session.startClient = String(object, "start_client", 64);
    session.stopClient = String(object, "stop_client", 64);
    return session;
}

SessionStats ParseSessionStats(const Json& object)
{
    SessionStats stats;
    if (!object.is_object())
        return stats;
    stats.available = true;
    stats.resolution = String(object, "resolution", 16);
    stats.fromUtc = Integer(object, "from");
    stats.toUtc = Integer(object, "to");
    const double duration = Number(object, "duration_seconds");
    stats.durationSeconds = std::isfinite(duration) ? duration : 0.0;
    stats.samples = Integer(object, "samples");
    stats.flaggedSamples = Integer(object, "flagged_samples");
    stats.validSamples = Integer(object, "valid_samples");
    stats.coveragePercent = Number(object, "coverage_percent");
    stats.energyWh = Number(object, "energy_wh");
    if (const Json* fields = Find(object, "fields"); fields != nullptr && fields->is_object())
    {
        for (std::size_t index = 0; index < SessionField::Count; ++index)
        {
            const Json* field = Find(*fields, SessionField::ApiNames[index]);
            if (field == nullptr)
                continue;
            stats.fields[index].average = Number(*field, "avg");
            stats.fields[index].minimum = Number(*field, "min");
            stats.fields[index].maximum = Number(*field, "max");
        }
    }
    if (const Json* events = Find(object, "events"); events != nullptr && events->is_object())
    {
        stats.eventsAvailable = true;
        stats.eventsTotal = Integer(*events, "total");
        stats.eventsInfo = Integer(*events, "info");
        stats.eventsWarning = Integer(*events, "warning");
        stats.eventsCritical = Integer(*events, "critical");
    }
    return stats;
}

SessionDetail ParseSessionDetail(const Json& body)
{
    RequireObject(body, "session detail");
    const Json* session = Find(body, "session");
    if (session == nullptr)
        throw std::runtime_error("session detail: missing session");
    SessionDetail detail;
    detail.session = ParseSession(*session);
    if (const Json* stats = Find(body, "stats"); stats != nullptr)
        detail.stats = ParseSessionStats(*stats);
    return detail;
}

SessionList ParseSessions(const Json& body)
{
    RequireObject(body, "sessions");
    const Json* sessions = Find(body, "sessions");
    if (sessions == nullptr || !sessions->is_array())
        throw std::runtime_error("sessions: missing sessions array");
    SessionList list;
    list.truncated = Boolean(body, "truncated");
    for (const Json& row : *sessions)
    {
        if (list.sessions.size() >= MaxSessions)
        {
            list.truncated = true;
            break;
        }
        try
        {
            list.sessions.push_back(ParseSession(row));
        }
        catch (const std::exception&)
        {
            ++list.skipped;
        }
    }
    return list;
}

SessionCurrent ParseSessionCurrent(const Json& body)
{
    RequireObject(body, "sessions/current");
    const Json* session = Find(body, "session");
    if (session == nullptr)
        throw std::runtime_error("sessions/current: missing session");
    SessionCurrent current;
    if (!session->is_null())
    {
        current.session = ParseSession(*session);
        current.active = current.session.active;
    }
    current.writable = Boolean(body, "writable");
    current.source = String(body, "source", 64);
    return current;
}

SessionProfiles ParseSessionProfiles(const Json& body)
{
    RequireObject(body, "sessions/profiles");
    SessionProfiles profiles;
    const std::string fallback = String(body, "default", 64);
    if (!fallback.empty())
        profiles.defaultProfile = fallback;
    if (const Json* builtin = Find(body, "builtin"); builtin != nullptr && builtin->is_array())
        for (const Json& name : *builtin)
            if (name.is_string() && profiles.builtin.size() < MaxProfiles)
                profiles.builtin.push_back(name.get<std::string>().substr(0, 64));
    if (const Json* used = Find(body, "used"); used != nullptr && used->is_array())
    {
        for (const Json& row : *used)
        {
            if (!row.is_object() || profiles.used.size() >= MaxProfiles)
                continue;
            SessionProfileUse use;
            use.profile = String(row, "profile", 64);
            if (use.profile.empty())
                continue;
            use.builtin = Boolean(row, "builtin");
            use.count = Integer(row, "count");
            use.lastStartUtc = Integer(row, "last_start_utc");
            profiles.used.push_back(std::move(use));
        }
    }
    return profiles;
}

std::vector<SessionDetail> ParseSessionCompare(const Json& body)
{
    RequireObject(body, "sessions/compare");
    const Json* sessions = Find(body, "sessions");
    if (sessions == nullptr || !sessions->is_array())
        throw std::runtime_error("sessions/compare: missing sessions array");
    std::vector<SessionDetail> result;
    for (const Json& row : *sessions)
    {
        if (result.size() >= 4U)
            break;
        result.push_back(ParseSessionDetail(row));
    }
    return result;
}

std::string SessionStartPayload(const std::string& profile, const std::string& name,
                                const std::string& note)
{
    Json payload = Json::object();
    if (!profile.empty())
        payload["profile"] = profile;
    if (!name.empty())
        payload["name"] = name;
    if (!note.empty())
        payload["note"] = note;
    // Invalid UTF-8 from a text field: replace it; psud would reject it anyway.
    return payload.dump(-1, ' ', false, Json::error_handler_t::replace);
}

std::string SessionStopPayload(std::int64_t id, const std::string& note)
{
    Json payload = Json::object();
    if (id > 0)
        payload["id"] = id;
    if (!note.empty())
        payload["note"] = note;
    return payload.dump(-1, ' ', false, Json::error_handler_t::replace);
}
} // namespace ApiParsers
