// Parsers of /health, /version, /events, /events/summary, /diagnostics
// and /sessions* on responses in the psud 1.7.0/1.8.0 format (HTTP_API.md) and damaged data.
#include "Core/ApiParsers.h"
#include "test_check.h"

#include <cmath>
#include <stdexcept>

using Json = nlohmann::json;

namespace
{
template <typename Function>
bool Throws(Function function)
{
    try
    {
        function();
    }
    catch (const std::exception&)
    {
        return true;
    }
    return false;
}
} // namespace

int main()
{
    const Json health = Json::parse(R"({"status":"degraded","reasons":["stale sample"],"source":"simulated",
        "connected":true,"server_time_utc":1797191375,
        "last_sample":{"timestamp_utc":1797191370,"age_seconds":5,"quality":0,"stale":true},
        "sample_interval_ms":1000,"stale_after_seconds":5,"uptime_seconds":4,
        "database":{"api_connection":"open","flush_seconds":30}})");
    const HealthInfo parsedHealth = ApiParsers::ParseHealth(health);
    CHECK(parsedHealth.available && parsedHealth.status == "degraded");
    CHECK(parsedHealth.reasons.size() == 1U && parsedHealth.source == "simulated");
    CHECK(parsedHealth.hasLastSample && parsedHealth.lastSampleAgeSeconds == 5);
    CHECK(parsedHealth.flushSeconds == 30 && parsedHealth.databaseConnection == "open");
    const HealthInfo noSample = ApiParsers::ParseHealth(
        Json::parse(R"({"status":"disconnected","last_sample":null,"stale_after_seconds":-1})"));
    CHECK(!noSample.hasLastSample && noSample.staleAfterSeconds == 5);
    CHECK(Throws([] { (void)ApiParsers::ParseHealth(Json::parse("[]")); }));
    CHECK(Throws([] { (void)ApiParsers::ParseHealth(Json::parse(R"({"status":1})")); }));

    const VersionInfo version = ApiParsers::ParseVersion(Json::parse(R"({"daemon":"1.7.0","libpsu":"1.7.0",
        "api":{"path":"/api/v1","revision":6},"database":{"schema_version":null,"schema_supported":4},
        "psu_model":{"name":"MSI MEG Ai1600T PCIE5"},"source":"hardware","sqlite":"3.45.1"})"));
    CHECK(version.available && version.apiRevision == 6 && version.schemaVersion == -1);
    CHECK(version.schemaSupported == 4 && version.psuModel == "MSI MEG Ai1600T PCIE5");
    CHECK(Throws([] { (void)ApiParsers::ParseVersion(Json::parse(R"({"error":"not found"})")); }));

    const Json events = Json::parse(R"({"from":1,"to":2,"limit":200,"events":[
        {"id":2,"type":"threshold","rule":"temperature_high","parameter":"temperature_c","level":"critical",
         "start_utc":1700096400,"end_utc":1700097000,"active":false,"duration_seconds":600,"value":87.5,
         "threshold":85,"occurrences":2,"description":"peak 87.5 C"},
        {"id":3,"type":"service","rule":"service_start","parameter":null,"level":"info","start_utc":1700096500,
         "end_utc":null,"active":true,"duration_seconds":10,"value":null,"threshold":null,"description":"x"},
        {"id":"bad","type":"service","level":"info","start_utc":1},
        {"id":4,"level":"info","start_utc":1},
        17],
        "count":5,"truncated":true})");
    const EventList list = ApiParsers::ParseEvents(events);
    CHECK(list.events.size() == 2U && list.skipped == 3U && list.truncated);
    CHECK(list.events[0].level == "critical" && list.events[0].value == 87.5);
    CHECK(list.events[0].threshold == 85.0 && list.events[0].occurrences == 2);
    CHECK(list.events[1].active && list.events[1].endUtc == 0 && std::isnan(list.events[1].value));
    CHECK(list.events[1].parameter.empty());
    CHECK(Throws([] { (void)ApiParsers::ParseEvents(Json::parse(R"({"events":{}})")); }));

    const EventSummary summary = ApiParsers::ParseEventSummary(Json::parse(R"({"total":5,
        "by_level":{"info":0,"warning":4,"critical":1},
        "active":{"count":1,"info":0,"warning":1,"critical":0},
        "rules":{"detection":true,"source":"defaults_after_error","path":"/etc/psud.d/rules.conf",
                 "error":"line 3: unknown key"}})"));
    CHECK(summary.available && summary.total == 5 && summary.levelCritical == 1);
    CHECK(summary.activeCount == 1 && summary.activeWarning == 1);
    CHECK(summary.rulesSource == "defaults_after_error" && summary.rulesError == "line 3: unknown key");
    CHECK(Throws([] { (void)ApiParsers::ParseEventSummary(Json::parse(R"({"total":1})")); }));

    const DiagnosticsReport report = ApiParsers::ParseDiagnostics(Json::parse(R"({"generated_utc":10,
        "overall":"WARNING","health":"ok","source":"hardware","daemon":"1.7.0",
        "checks":[{"id":"usb.device","level":"OK","title":"USB device","detail":"found"},
                  {"id":"","level":"OK"},{"level":"OK"},"x",
                  {"id":"disk.free","level":"WARNING","title":"Free disk space","detail":"812 MiB"}]})"));
    CHECK(report.overall == "WARNING" && report.checks.size() == 2U);
    CHECK(report.checks[1].id == "disk.free" && report.checks[1].level == "WARNING");
    CHECK(Throws([] { (void)ApiParsers::ParseDiagnostics(Json::parse(R"({"overall":"OK"})")); }));

    // Numbers from analytics: null / wrong type / missing -> NaN.
    const Json analytics = Json::parse(R"({"power_w":{"avg":750,"p95":null},"coverage_percent":"x"})");
    CHECK(ApiParsers::Number(analytics, "power_w", "avg") == 750.0);
    CHECK(std::isnan(ApiParsers::Number(analytics, "power_w", "p95")));
    CHECK(std::isnan(ApiParsers::Number(analytics, "coverage_percent")));
    CHECK(std::isnan(ApiParsers::Number(analytics, "missing", "avg")));
    CHECK(std::isnan(ApiParsers::Number(Json::parse("[1]"), "a")));
    // Sessions (psud 1.8.0 responses).
    const SessionCurrent current = ApiParsers::ParseSessionCurrent(Json::parse(R"({"session":{"id":2,
        "profile":"idle","builtin_profile":true,"name":"","note":"","start_utc":1797206610,"stop_utc":null,
        "active":true,"duration_seconds":1,"source":"simulated","start_client":"test","stop_client":null},
        "writable":true,"source":"simulated"})"));
    CHECK(current.active && current.writable && current.session.id == 2 && current.session.stopUtc == 0);
    CHECK(current.session.builtinProfile && current.session.stopClient.empty());
    const SessionCurrent none = ApiParsers::ParseSessionCurrent(Json::parse(
        R"({"session":null,"writable":false,"source":"hardware"})"));
    CHECK(!none.active && !none.writable && none.source == "hardware");
    CHECK(Throws([] { (void)ApiParsers::ParseSessionCurrent(Json::parse(R"({"writable":true})")); }));

    const SessionList sessions = ApiParsers::ParseSessions(Json::parse(R"({"from":0,"to":9,"limit":100,
        "sessions":[{"id":1,"profile":"gaming","builtin_profile":true,"name":"Gra \"X\"","note":"n",
        "start_utc":100,"stop_utc":103,"active":false,"duration_seconds":3,"source":"simulated",
        "start_client":"test","stop_client":"psuctl"},{"profile":"x"},"bad"],"count":1,"truncated":true})"));
    CHECK(sessions.sessions.size() == 1U && sessions.skipped == 2U && sessions.truncated);
    CHECK(sessions.sessions[0].name == "Gra \"X\"" && sessions.sessions[0].stopUtc == 103);
    CHECK(!sessions.sessions[0].active && sessions.sessions[0].durationSeconds == 3.0);
    CHECK(Throws([] { (void)ApiParsers::ParseSessions(Json::parse(R"({"count":0})")); }));

    const SessionProfiles profiles = ApiParsers::ParseSessionProfiles(Json::parse(R"({"default":"custom",
        "builtin":["idle","gaming","high_load","benchmark"],"used":[{"profile":"render","builtin":false,
        "count":3,"last_start_utc":50},{"builtin":true},{"profile":"idle","builtin":true,"count":1}]})"));
    CHECK(profiles.builtin.size() == 4U && profiles.used.size() == 2U);
    CHECK(profiles.used[0].profile == "render" && profiles.used[0].count == 3 && !profiles.used[0].builtin);

    const std::vector<SessionDetail> compared = ApiParsers::ParseSessionCompare(Json::parse(R"({"sessions":[
        {"session":{"id":1,"profile":"gaming","start_utc":100,"stop_utc":200,"active":false,"duration_seconds":100},
         "stats":{"resolution":"raw","from":100,"to":200,"duration_seconds":100,"samples":100,"flagged_samples":2,
         "valid_samples":98,"coverage_percent":100,"energy_wh":12.5,
         "fields":{"total_power_w":{"avg":450,"min":400,"max":500},"fan_rpm":{"avg":null,"min":null,"max":null}},
         "events":{"total":3,"info":1,"warning":1,"critical":1}}},
        {"session":{"id":2,"profile":"idle","start_utc":300,"stop_utc":null,"active":true,"duration_seconds":5},
         "stats":null}]})"));
    CHECK(compared.size() == 2U);
    CHECK(compared[0].stats.available && compared[0].stats.energyWh == 12.5);
    CHECK(compared[0].stats.fields[0].average == 450.0 && compared[0].stats.fields[0].maximum == 500.0);
    CHECK(std::isnan(compared[0].stats.fields[9].average) && std::isnan(compared[0].stats.fields[2].average));
    CHECK(compared[0].stats.eventsAvailable && compared[0].stats.eventsCritical == 1);
    CHECK(!compared[1].stats.available && compared[1].session.active);

    // POST body: empty fields omitted, special characters escaped correctly.
    CHECK(ApiParsers::SessionStartPayload("gaming", "", "") == R"({"profile":"gaming"})");
    const Json start = Json::parse(ApiParsers::SessionStartPayload("custom", "A \"b\"\n", "é"));
    CHECK(start["name"] == "A \"b\"\n" && start["note"] == "é" && start.size() == 3U);
    CHECK(ApiParsers::SessionStopPayload(0, "") == "{}");
    CHECK(ApiParsers::SessionStopPayload(7, "ok") == R"({"id":7,"note":"ok"})");
    return 0;
}
