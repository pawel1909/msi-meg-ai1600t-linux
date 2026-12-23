/*
 * /api/v1/events, /events/summary, /events/rules on a real API
 * server (test port): filters, range, limit, response shape,
 * parameter errors, database without an events table (503), rule
 * diagnostics, API revision 6.
 */
#define _POSIX_C_SOURCE 200809L

#include "api.h"
#include "db.h"
#include "test_harness.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define TEST_PORT 19195u
#define TEST_NOW_UTC INT64_C(1700100000)
#define RESPONSE_SIZE (1024u * 1024u)

static char *response;

static void get(const char *target)
{
    struct sockaddr_in address;
    struct timespec retry_delay = {0, 20000000L};
    char text[600];
    int socket_fd = -1;
    int attempt;
    size_t used = 0u;

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(TEST_PORT);
    (void)inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    for (attempt = 0; attempt < 100; ++attempt) {
        socket_fd = socket(AF_INET, SOCK_STREAM, 0);
        if (socket_fd >= 0 &&
            connect(socket_fd, (struct sockaddr *)&address, sizeof(address)) == 0) {
            break;
        }
        if (socket_fd >= 0) {
            (void)close(socket_fd);
            socket_fd = -1;
        }
        (void)nanosleep(&retry_delay, NULL);
    }
    TEST_CHECK(socket_fd >= 0);
    (void)snprintf(text, sizeof(text),
                   "GET %s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n\r\n", target, TEST_PORT);
    TEST_CHECK(send(socket_fd, text, strlen(text), 0) == (ssize_t)strlen(text));
    for (;;) {
        ssize_t received = recv(socket_fd, response + used, RESPONSE_SIZE - used - 1u, 0);

        if (received > 0) {
            used += (size_t)received;
            TEST_CHECK(used + 1u < RESPONSE_SIZE);
        } else if (received == 0 || errno != EINTR) {
            break;
        }
    }
    response[used] = '\0';
    (void)close(socket_fd);
}

static void expect(const char *needle)
{
    if (strstr(response, needle) == NULL) {
        (void)fprintf(stderr, "expected %s in:\n%.3000s\n", needle, response);
        exit(EXIT_FAILURE);
    }
}

static void reject(const char *needle)
{
    if (strstr(response, needle) != NULL) {
        (void)fprintf(stderr, "unexpected %s in:\n%.3000s\n", needle, response);
        exit(EXIT_FAILURE);
    }
}

static event_record_t make_event(int64_t id, event_type_t type, event_level_t level,
                                 const char *rule, int64_t start, int64_t end)
{
    event_record_t record;

    memset(&record, 0, sizeof(record));
    record.id = id;
    record.type = type;
    record.level = level;
    (void)snprintf(record.rule, sizeof(record.rule), "%s", rule);
    record.start_utc = start;
    record.active = end < 0;
    record.end_utc = end < 0 ? 0 : end;
    record.occurrences = 1;
    (void)snprintf(record.description, sizeof(record.description), "desc \"%s\"", rule);
    record.updated_utc = start;
    return record;
}

static void fill_database(const char *path)
{
    psu_db_t *db = NULL;
    char error[256];
    event_record_t records[6];

    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    /* 10 days ago (outside the default 7-day range). */
    records[0] = make_event(1, EVENT_SERVICE, EVENT_LEVEL_INFO, "service_start",
                            TEST_NOW_UTC - 10 * 86400, TEST_NOW_UTC - 10 * 86400);
    /* Threshold exceeded 1 h ago for 10 min (critical). */
    records[1] = make_event(2, EVENT_THRESHOLD, EVENT_LEVEL_CRITICAL, "temperature_high",
                            TEST_NOW_UTC - 3600, TEST_NOW_UTC - 3000);
    records[1].has_value = true;
    records[1].value = 87.5;
    records[1].has_threshold = true;
    records[1].threshold = 85.0;
    records[1].occurrences = 2;
    (void)snprintf(records[1].parameter, sizeof(records[1].parameter), "temperature_c");
    /* Communication and a gap 30 min ago, 60 s each. */
    records[2] = make_event(3, EVENT_COMMUNICATION, EVENT_LEVEL_WARNING, "communication",
                            TEST_NOW_UTC - 1800, TEST_NOW_UTC - 1740);
    records[3] = make_event(4, EVENT_NO_DATA, EVENT_LEVEL_WARNING, "no_data",
                            TEST_NOW_UTC - 1801, TEST_NOW_UTC - 1740);
    /* Active: 12 V threshold warning for the last 100 s. */
    records[4] = make_event(5, EVENT_THRESHOLD, EVENT_LEVEL_WARNING, "voltage_12v_low",
                            TEST_NOW_UTC - 100, -1);
    /* A second temperature event 2 days ago (warning). */
    records[5] = make_event(6, EVENT_THRESHOLD, EVENT_LEVEL_WARNING, "temperature_high",
                            TEST_NOW_UTC - 2 * 86400, TEST_NOW_UTC - 2 * 86400 + 30);
    TEST_CHECK(db_events_write(db, records, 6u) == 0);
    db_close(db);
}

static void start_server(api_server_t **server, const char *database_path,
                         const rules_config_t *rules, const char *source,
                         const char *rules_error)
{
    api_config_t config;

    memset(&config, 0, sizeof(config));
    config.listen_address = "127.0.0.1";
    config.port = TEST_PORT;
    config.database_path = database_path;
    config.timezone = "UTC";
    config.clock_override_utc = TEST_NOW_UTC;
    config.check_host = true;
    config.sample_ms = 1000u;
    config.flush_seconds = 60u;
    config.rules = rules;
    config.rules_path = "/etc/psud.d/rules.conf";
    config.rules_source = source;
    config.rules_error = rules_error;
    config.events_running = rules != NULL;
    TEST_CHECK(api_start(server, &config) == 0);
}

int main(void)
{
    char directory[] = "/tmp/psud-api-events-XXXXXX";
    char database_path[512];
    char target[512];
    api_server_t *server = NULL;
    rules_config_t rules;
    sqlite3 *database = NULL;

    response = malloc(RESPONSE_SIZE);
    TEST_CHECK(response != NULL);
    TEST_CHECK(mkdtemp(directory) != NULL);
    (void)snprintf(database_path, sizeof(database_path), "%s/telemetry.db", directory);
    fill_database(database_path);
    rules_defaults(&rules);
    rules.threshold[0].warning = 65.0;
    start_server(&server, database_path, &rules, "file", NULL);

    get("/api/v1/version");
    expect("\"revision\":");   /* F5: 6, F8: 7 */

    /* 7 days by default, newest first; the active one has end_utc null. */
    get("/api/v1/events");
    expect("HTTP/1.1 200 OK");
    expect("{\"from\":1699495200,\"to\":1700100000,\"limit\":200,\"events\":[");
    expect("{\"id\":5,\"type\":\"threshold\",\"rule\":\"voltage_12v_low\",\"parameter\":null,"
           "\"level\":\"warning\",\"start_utc\":1700099900,\"end_utc\":null,\"active\":true,"
           "\"duration_seconds\":100,\"value\":null,\"threshold\":null,\"occurrences\":1,"
           "\"acknowledged\":false,\"acknowledged_utc\":null,"
           "\"description\":\"desc \\\"voltage_12v_low\\\"\",\"updated_utc\":1700099900}");
    expect("{\"id\":2,\"type\":\"threshold\",\"rule\":\"temperature_high\","
           "\"parameter\":\"temperature_c\",\"level\":\"critical\",\"start_utc\":1700096400,"
           "\"end_utc\":1700097000,\"active\":false,\"duration_seconds\":600,\"value\":87.5,"
           "\"threshold\":85,\"occurrences\":2,");
    expect("],\"count\":5,\"truncated\":false}");
    reject("\"id\":1,");
    TEST_CHECK(strstr(response, "\"id\":5") < strstr(response, "\"id\":3") &&
               strstr(response, "\"id\":3") < strstr(response, "\"id\":4") &&
               strstr(response, "\"id\":4") < strstr(response, "\"id\":2"));

    /* Filtry. */
    get("/api/v1/events?type=communication,no_data");
    expect("\"count\":2,");
    reject("\"type\":\"threshold\"");
    get("/api/v1/events?level=critical");
    expect("\"count\":1,");
    expect("\"id\":2,");
    get("/api/v1/events?active=1");
    expect("\"count\":1,");
    expect("\"id\":5,");
    get("/api/v1/events?active=false&type=threshold");
    expect("\"count\":2,");
    (void)snprintf(target, sizeof(target), "/api/v1/events?from=0&to=%lld",
                   (long long)TEST_NOW_UTC);
    get(target);
    expect("\"count\":6,");
    get("/api/v1/events?from=0&limit=2");
    expect("\"count\":2,\"truncated\":true}");
    /* Overlapping range: event 2 (...-3600..-3000) in the window -3100..-2000. */
    (void)snprintf(target, sizeof(target), "/api/v1/events?from=%lld&to=%lld",
                   (long long)(TEST_NOW_UTC - 3100), (long long)(TEST_NOW_UTC - 2000));
    get(target);
    expect("\"count\":1,");
    expect("\"id\":2,");

    /* Parameter errors. */
    get("/api/v1/events?type=failure");
    expect("HTTP/1.1 400 Bad Request");
    expect("invalid type");
    get("/api/v1/events?level=alarm");
    expect("HTTP/1.1 400");
    get("/api/v1/events?active=yes");
    expect("HTTP/1.1 400");
    get("/api/v1/events?limit=0");
    expect("expected limit=1..1000");
    get("/api/v1/events?limit=1001");
    expect("HTTP/1.1 400");
    get("/api/v1/events?from=10&to=5");
    expect("expected from>=0 and to>=from");
    get("/api/v1/events?type=threshold,");
    expect("HTTP/1.1 400");
    get("/api/v1/events?from=abc");
    expect("HTTP/1.1 400");

    /* Summary (7 days). */
    get("/api/v1/events/summary");
    expect("HTTP/1.1 200 OK");
    expect("{\"from\":1699495200,\"to\":1700100000,\"total\":5,\"by_type\":{\"threshold\":3,"
           "\"statistical\":0,\"communication\":1,\"invalid_reading\":0,\"no_data\":1,"
           "\"service\":0},\"by_level\":{\"info\":0,\"warning\":4,\"critical\":1},");
    expect("{\"rule\":\"temperature_high\",\"type\":\"threshold\",\"count\":2,"
           "\"occurrences\":3,\"duration_seconds\":630,\"max_level\":\"critical\"}");
    expect("{\"rule\":\"voltage_12v_low\",\"type\":\"threshold\",\"count\":1,"
           "\"occurrences\":1,\"duration_seconds\":100,\"max_level\":\"warning\"}");
    expect("\"active\":{\"count\":1,\"info\":0,\"warning\":1,\"critical\":0}");
    expect("\"latest\":{\"id\":5,");
    expect("\"rules\":{\"detection\":true,\"source\":\"file\","
           "\"path\":\"/etc/psud.d/rules.conf\",\"error\":null,\"threshold_rules\":4,"
           "\"statistical_rules\":2}}");
    /* Time in the range is clipped to the range. */
    (void)snprintf(target, sizeof(target), "/api/v1/events/summary?from=%lld&to=%lld",
                   (long long)(TEST_NOW_UTC - 3300), (long long)(TEST_NOW_UTC - 3200));
    get(target);
    expect("\"total\":1,");
    expect("\"duration_seconds\":100,\"max_level\":\"critical\"");
    get("/api/v1/events/summary?from=0&to=1");
    expect("\"total\":0,");
    expect("\"by_rule\":[]");
    expect("\"latest\":null");
    get("/api/v1/events/summary?to=-1");
    expect("HTTP/1.1 400");

    /* Rules. */
    get("/api/v1/events/rules");
    expect("HTTP/1.1 200 OK");
    expect("\"enabled\":true,\"threshold\":[{\"name\":\"temperature_high\",\"enabled\":true,"
           "\"builtin\":true,\"parameter\":\"temperature_c\",\"unit\":\"C\","
           "\"direction\":\"above\",\"warning\":65,\"critical\":85,\"hysteresis\":3,"
           "\"min_duration_s\":10,\"cooldown_s\":300}");
    expect("{\"name\":\"voltage_5v_low\",\"enabled\":false,");
    expect("\"statistical\":[{\"name\":\"temperature_jump\",\"enabled\":true,\"builtin\":true,"
           "\"parameter\":\"temperature_c\",\"unit\":\"C\",\"window_s\":300,\"k\":8,"
           "\"min_delta\":10,\"min_samples\":3,\"level\":\"info\",\"cooldown_s\":300}");
    expect("\"no_data\":{\"enabled\":true,\"level\":\"warning\",\"cooldown_s\":60,"
           "\"gap_factor\":3,\"min_gap_s\":3,\"gap_threshold_ms\":3000}");
    expect("\"service\":{\"enabled\":true}}");

    /* Diagnostics: rules from a file, active warning (INFO). */
    get("/api/v1/diagnostics");
    expect("{\"id\":\"events.rules\",\"level\":\"OK\",\"title\":\"Event rules\","
           "\"detail\":\"rules from /etc/psud.d/rules.conf\"}");
    expect("{\"id\":\"events.active\",\"level\":\"INFO\"");
    api_stop(server);
    server = NULL;

    /* Rules file with an error: a warning in the diagnostics and in rules. */
    start_server(&server, database_path, &rules, "defaults_after_error",
                 "line 3: unknown key 'x'");
    get("/api/v1/events/rules");
    expect("\"source\":\"defaults_after_error\"");
    expect("\"error\":\"line 3: unknown key 'x'\"");
    get("/api/v1/diagnostics");
    expect("{\"id\":\"events.rules\",\"level\":\"WARNING\"");
    expect("psuctl rules check /etc/psud.d/rules.conf");
    api_stop(server);
    server = NULL;

    /* Active critical event: WARNING in the diagnostics. Without rules
     * the endpoints work and there are no events.* checks. */
    TEST_CHECK(sqlite3_open(database_path, &database) == SQLITE_OK);
    TEST_CHECK(sqlite3_exec(database, "UPDATE events SET end_utc=NULL WHERE id=2;",
                            NULL, NULL, NULL) == SQLITE_OK);
    (void)sqlite3_close(database);
    start_server(&server, database_path, &rules, "defaults", NULL);
    get("/api/v1/diagnostics");
    expect("{\"id\":\"events.active\",\"level\":\"WARNING\"");
    expect("1 active critical");
    api_stop(server);
    server = NULL;
    start_server(&server, database_path, NULL, NULL, NULL);
    get("/api/v1/events/summary");
    expect("\"rules\":{\"detection\":false,\"source\":\"none\"");
    expect("\"active\":{\"count\":2,\"info\":0,\"warning\":1,\"critical\":1}");
    get("/api/v1/diagnostics");
    reject("events.rules");
    api_stop(server);
    server = NULL;

    /* Database from before schema 4 (e.g. opened only by the API): 503. */
    TEST_CHECK(sqlite3_open(database_path, &database) == SQLITE_OK);
    TEST_CHECK(sqlite3_exec(database, "DROP TABLE events; PRAGMA user_version=3;",
                            NULL, NULL, NULL) == SQLITE_OK);
    (void)sqlite3_close(database);
    start_server(&server, database_path, &rules, "defaults", NULL);
    get("/api/v1/events");
    expect("HTTP/1.1 503 Service Unavailable");
    expect("schema < 4");
    get("/api/v1/events/summary");
    expect("HTTP/1.1 503");
    get("/api/v1/events/rules");
    expect("HTTP/1.1 200 OK");
    api_stop(server);

    (void)snprintf(target, sizeof(target), "rm -rf '%s'", directory);
    TEST_CHECK(system(target) == 0);
    free(response);
    (void)printf("test_api_events: OK\n");
    return 0;
}
