/*
 * Measurement sessions without an HTTP server - v4 -> v5 migration (existing
 * data unchanged), validation of fields and JSON bodies, start/stop (one
 * active session, also with two connections), statistics from raw samples
 * and minute aggregates with a known result, counting events in a session.
 */
#define _POSIX_C_SOURCE 200809L

#include "db.h"
#include "db_migrate.h"
#include "sessions.h"
#include "test_harness.h"

#include <math.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define T0 INT64_C(1700000000)

static char path[64];

static void remove_db(void)
{
    char extra[96];

    (void)unlink(path);
    (void)snprintf(extra, sizeof(extra), "%s-wal", path);
    (void)unlink(extra);
    (void)snprintf(extra, sizeof(extra), "%s-shm", path);
    (void)unlink(extra);
}

static sqlite3 *raw_open(void)
{
    sqlite3 *database = NULL;

    TEST_CHECK(sqlite3_open_v2(path, &database, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK);
    (void)sqlite3_busy_timeout(database, 2000);
    return database;
}

static double query_double(sqlite3 *database, const char *sql)
{
    sqlite3_stmt *statement = NULL;
    double value;

    TEST_CHECK(sqlite3_prepare_v2(database, sql, -1, &statement, NULL) == SQLITE_OK);
    TEST_CHECK(sqlite3_step(statement) == SQLITE_ROW);
    value = sqlite3_column_type(statement, 0) == SQLITE_NULL ? -1.0 :
            sqlite3_column_double(statement, 0);
    (void)sqlite3_finalize(statement);
    return value;
}

static psu_db_t *open_db(void)
{
    psu_db_t *db = NULL;
    char error[256];

    TEST_CHECK(db_open_ex(&db, path, 5u, "simulated", error, sizeof(error)) == 0);
    return db;
}

/* count samples every 1 s from first: power = base + i (W), temperature 40 + i/100. */
static void insert_samples(psu_db_t *db, int64_t first, int count, double base)
{
    psud_sample_t samples[256];
    int done = 0;

    while (done < count) {
        int chunk = count - done > 256 ? 256 : count - done;
        int index;

        memset(samples, 0, sizeof(samples));
        for (index = 0; index < chunk; ++index) {
            psu_telemetry_t *t = &samples[index].telemetry;
            int n = done + index;

            t->timestamp_utc = first + n;
            t->total_power_w = base + (double)n;
            t->efficiency_percent = 90.0;
            t->temperature_c = 40.0 + (double)n / 100.0;
            t->voltage_12v = 12.0;
            t->current_12v = t->total_power_w / 12.0;
            t->voltage_5v = 5.0;
            t->voltage_3v3 = 3.3;
            t->fan_rpm = 600.0;
        }
        TEST_CHECK(db_insert_samples(db, samples, 256u, 0u, (size_t)chunk) == 0);
        done += chunk;
    }
}

static void test_validation(void)
{
    TEST_CHECK(session_profile_valid("gaming"));
    TEST_CHECK(session_profile_valid("my_render-2"));
    TEST_CHECK(!session_profile_valid(""));
    TEST_CHECK(!session_profile_valid("Gaming"));
    TEST_CHECK(!session_profile_valid("a b"));
    TEST_CHECK(!session_profile_valid("abcdefghijklmnopqrstuvwxyz0123456"));   /* 33 */
    TEST_CHECK(session_profile_valid("abcdefghijklmnopqrstuvwxyz012345"));     /* 32 */
    TEST_CHECK(session_is_builtin_profile("high_load"));
    TEST_CHECK(!session_is_builtin_profile("custom"));

    TEST_CHECK(session_client_valid("msipsumonitor-2.1"));
    TEST_CHECK(!session_client_valid(""));
    TEST_CHECK(!session_client_valid("a b"));
    TEST_CHECK(!session_client_valid("<script>"));

    TEST_CHECK(session_text_valid("Soirée de jeu – Ünïcødé 🎮", 80u, false));
    TEST_CHECK(session_text_valid("", 80u, false));
    TEST_CHECK(!session_text_valid("a\nb", 80u, false));
    TEST_CHECK(session_text_valid("a\nb\tc", 80u, true));
    TEST_CHECK(!session_text_valid("a\rb", 80u, true));
    TEST_CHECK(!session_text_valid("\x7f", 80u, true));
    TEST_CHECK(!session_text_valid("\xc3", 80u, false));              /* urwany */
    TEST_CHECK(!session_text_valid("\xc0\xaf", 80u, false));          /* overlong encoding */
    TEST_CHECK(!session_text_valid("\xed\xa0\x80", 80u, false));      /* surogat */
    TEST_CHECK(!session_text_valid("\xf4\x90\x80\x80", 80u, false));  /* > U+10FFFF */
    TEST_CHECK(!session_text_valid("\xc2\x85", 80u, true));           /* C1 NEL */
    TEST_CHECK(!session_text_valid("123456789", 8u, false));
}

static void test_parse(void)
{
    session_request_t request;
    char error[192];
    char big[SESSION_BODY_MAX + 16u];

    TEST_CHECK(session_parse_start("", strlen(""), &request, error, sizeof(error)) == 0);
    TEST_CHECK(strcmp(request.profile, "custom") == 0 && request.name[0] == '\0');
    TEST_CHECK(session_parse_start(" \r\n", strlen(" \r\n"), &request, error, sizeof(error)) == 0);
    TEST_CHECK(session_parse_start("{\"profile\":\"benchmark\",\"name\":\"3DMark\","
                                   "\"note\":\"GPU \\u017c\\n2\"}", strlen("{\"profile\":\"benchmark\",\"name\":\"3DMark\","
                                   "\"note\":\"GPU \\u017c\\n2\"}"), &request, error,
                                   sizeof(error)) == 0);
    TEST_CHECK(strcmp(request.profile, "benchmark") == 0);
    TEST_CHECK(strcmp(request.name, "3DMark") == 0);
    TEST_CHECK(strcmp(request.note, "GPU \xc5\xbc\n2") == 0 && request.has_note);
#define BAD_START(text)                                                               \
    TEST_CHECK(session_parse_start(text, strlen(text), &request, error, sizeof(error)) != 0)
    BAD_START("[]");
    BAD_START("{");
    BAD_START("{\"profile\":1}");
    BAD_START("{\"profile\":\"Gry\"}");
    BAD_START("{\"name\":\"a\\nb\"}");
    BAD_START("{\"name\":\"\\u0000\"}");
    BAD_START("{\"id\":1}");             /* id only in stop */
    BAD_START("{\"other\":true}");
    BAD_START("{\"note\":null}");
#undef BAD_START
    TEST_CHECK(session_parse_start("{\"other\":1}", strlen("{\"other\":1}"), &request, error, sizeof(error)) != 0);
    TEST_CHECK(strstr(error, "unknown field: other") != NULL);
    memset(big, ' ', sizeof(big));
    big[0] = '{';
    big[sizeof(big) - 2u] = '}';
    big[sizeof(big) - 1u] = '\0';
    TEST_CHECK(session_parse_start(big, strlen(big), &request, error, sizeof(error)) != 0);

    TEST_CHECK(session_parse_stop("{\"id\":7,\"note\":\"ok\"}", strlen("{\"id\":7,\"note\":\"ok\"}"), &request, error,
                                  sizeof(error)) == 0);
    TEST_CHECK(request.id == 7 && request.has_note && strcmp(request.note, "ok") == 0);
    TEST_CHECK(session_parse_stop("{}", strlen("{}"), &request, error, sizeof(error)) == 0);
    TEST_CHECK(request.id == 0 && !request.has_note);
    TEST_CHECK(session_parse_stop("{\"id\":0}", strlen("{\"id\":0}"), &request, error, sizeof(error)) != 0);
    TEST_CHECK(session_parse_stop("{\"id\":1.5}", strlen("{\"id\":1.5}"), &request, error, sizeof(error)) != 0);
    TEST_CHECK(session_parse_stop("{\"id\":\"1\"}", strlen("{\"id\":\"1\"}"), &request, error, sizeof(error)) != 0);
    TEST_CHECK(session_parse_stop("{\"profile\":\"x\"}", strlen("{\"profile\":\"x\"}"), &request, error,
                                  sizeof(error)) != 0);
}

static void test_migration(void)
{
    psu_db_t *db = open_db();
    sqlite3 *database;

    insert_samples(db, T0, 10, 100.0);
    db_close(db);
    database = raw_open();
    TEST_CHECK(query_double(database, "PRAGMA user_version;") == (double)DB_SCHEMA_VERSION);
    TEST_CHECK(DB_SCHEMA_VERSION == 5);
    TEST_CHECK(query_double(database, "SELECT COUNT(*) FROM sessions;") == 0.0);
    /* v4 database (as after psud 1.7.0): no sessions table. */
    TEST_CHECK(sqlite3_exec(database, "DROP TABLE sessions; PRAGMA user_version=4;", NULL,
                            NULL, NULL) == SQLITE_OK);
    (void)sqlite3_close(database);
    db = open_db();
    db_close(db);
    database = raw_open();
    TEST_CHECK(query_double(database, "PRAGMA user_version;") == 5.0);
    TEST_CHECK(query_double(database, "SELECT COUNT(*) FROM sessions;") == 0.0);
    TEST_CHECK(query_double(database, "SELECT COUNT(*) FROM telemetry;") == 10.0);
    TEST_CHECK(query_double(database, "SELECT COUNT(*) FROM sqlite_master WHERE name IN "
                            "('sessions_start_idx','sessions_one_active');") == 2.0);
    (void)sqlite3_close(database);
}

static void test_start_stop(void)
{
    sqlite3 *first = raw_open();
    sqlite3 *second = raw_open();
    session_request_t request;
    session_t session;
    session_t other;
    char error[192];

    TEST_CHECK(session_table_exists(first));
    TEST_CHECK(session_get_active(first, &session) == 0);
    memset(&request, 0, sizeof(request));
    TEST_CHECK(session_stop(first, &request, T0, "test", &session, error,
                            sizeof(error)) == SESSION_ERR_NONE_ACTIVE);

    TEST_CHECK(session_parse_start("{\"profile\":\"gaming\",\"name\":\"Soirée\"}", strlen("{\"profile\":\"gaming\",\"name\":\"Soirée\"}"),
                                   &request, error, sizeof(error)) == 0);
    TEST_CHECK(session_start(first, &request, T0 + 100, "simulated", "gui", &session,
                             error, sizeof(error)) == SESSION_OK);
    TEST_CHECK(session.id == 1 && session.active && session.start_utc == T0 + 100);
    TEST_CHECK(strcmp(session.start_client, "gui") == 0 && session.stop_client[0] == '\0');
    TEST_CHECK(strcmp(session.source, "simulated") == 0);
    /* A second active session - also from another connection - is rejected. */
    TEST_CHECK(session_start(second, &request, T0 + 101, "simulated", "widget", &other,
                             error, sizeof(error)) == SESSION_ERR_ACTIVE);
    TEST_CHECK(other.id == 1);
    /* The unique index enforces this even when the module is bypassed. */
    TEST_CHECK(sqlite3_exec(second, "INSERT INTO sessions(profile,start_utc,source,"
                            "start_client,updated_utc) VALUES('x',1,'s','c',1);", NULL,
                            NULL, NULL) != SQLITE_OK);

    /* Stop with a note; clock moved back -> end = start. */
    TEST_CHECK(session_parse_stop("{\"note\":\"po\"}", strlen("{\"note\":\"po\"}"), &request, error,
                                  sizeof(error)) == 0);
    TEST_CHECK(session_stop(second, &request, T0 + 50, "psuctl", &session, error,
                            sizeof(error)) == SESSION_OK);
    TEST_CHECK(!session.active && session.stop_utc == T0 + 100);
    TEST_CHECK(strcmp(session.note, "po") == 0 && strcmp(session.stop_client, "psuctl") == 0);
    request.id = 1;
    TEST_CHECK(session_stop(first, &request, T0 + 200, "gui", &other, error,
                            sizeof(error)) == SESSION_ERR_NOT_ACTIVE);
    request.id = 99;
    TEST_CHECK(session_stop(first, &request, T0 + 200, "gui", &other, error,
                            sizeof(error)) == SESSION_ERR_NOT_FOUND);

    /* The next session; a stop without a note does not change the note. */
    TEST_CHECK(session_parse_start("{\"note\":\"n1\"}", strlen("{\"note\":\"n1\"}"), &request, error,
                                   sizeof(error)) == 0);
    TEST_CHECK(session_start(first, &request, T0 + 300, "simulated", "gui", &session,
                             error, sizeof(error)) == SESSION_OK);
    TEST_CHECK(session.id == 2 && strcmp(session.profile, "custom") == 0);
    memset(&request, 0, sizeof(request));
    request.id = 2;
    TEST_CHECK(session_stop(first, &request, T0 + 400, "gui", &session, error,
                            sizeof(error)) == SESSION_OK);
    TEST_CHECK(strcmp(session.note, "n1") == 0 && session.stop_utc == T0 + 400);
    TEST_CHECK(session_get(first, 2, &session) == 1);
    TEST_CHECK(session_get(first, 3, &session) == 0);
    (void)sqlite3_close(first);
    (void)sqlite3_close(second);
}

static void check_close(double actual, double expected, double tolerance)
{
    if (!(fabs(actual - expected) <= tolerance)) {
        (void)fprintf(stderr, "expected %.9g, got %.9g\n", expected, actual);
        TEST_CHECK(0);
    }
}

static void test_stats(void)
{
    psu_db_t *db;
    sqlite3 *database;
    session_t session;
    session_stats_t stats;
    event_record_t events[3];
    char error[192];
    int64_t base = T0 + 100000;   /* aligned to a minute: T0 % 60 = 20 */
    bool more = false;
    int64_t processed = 0;

    base = (base / 60) * 60;
    remove_db();
    db = open_db();
    /* 600 s of data: power 100...699 W. */
    insert_samples(db, base, 600, 100.0);
    while (db_aggregate_step(db, 10000, &processed, &more) == 0 && more) {
    }
    memset(events, 0, sizeof(events));
    events[0].id = 1;
    events[0].type = EVENT_THRESHOLD;
    events[0].level = EVENT_LEVEL_WARNING;
    (void)snprintf(events[0].rule, sizeof(events[0].rule), "temperature_high");
    events[0].start_utc = base + 50;
    events[0].end_utc = base + 70;
    events[0].occurrences = 1;
    events[0].updated_utc = base + 70;
    events[1] = events[0];
    events[1].id = 2;
    events[1].level = EVENT_LEVEL_CRITICAL;
    events[1].start_utc = base - 10;      /* overlaps the start of the session */
    events[1].end_utc = base + 1;
    events[2] = events[0];
    events[2].id = 3;
    events[2].start_utc = base + 1000;    /* outside the session */
    events[2].end_utc = base + 1001;
    TEST_CHECK(db_events_write(db, events, 3u) == 0);
    db_close(db);

    database = raw_open();
    memset(&session, 0, sizeof(session));
    session.start_utc = base;
    session.stop_utc = base + 599;
    /* Raw: 600 samples, mean (100+699)/2 = 399.5 W, energy = sum P / 3600. */
    TEST_CHECK(session_compute_stats(database, &session, base + 5000, true, 1.0, &stats,
                                     error, sizeof(error)) == 0);
    TEST_CHECK(stats.source == AN_SOURCE_RAW);
    TEST_CHECK(stats.counts.samples == 600 && stats.counts.flagged == 0);
    check_close(stats.fields[AN_POWER].mean, 399.5, 1e-9);
    check_close(stats.fields[AN_POWER].min, 100.0, 1e-9);
    check_close(stats.fields[AN_POWER].max, 699.0, 1e-9);
    check_close(stats.fields[AN_TEMPERATURE].max, 45.99, 1e-9);
    check_close(stats.energy_wh, 399.5 * 600.0 / 3600.0, 1e-6);
    check_close(stats.coverage_percent, 100.0, 1e-9);   /* 600 s / 599 s → 100 */
    TEST_CHECK(stats.events_available && stats.events_total == 2);
    TEST_CHECK(stats.events_by_level[1] == 1 && stats.events_by_level[2] == 1);

    /* Active session: end = "now"; half of the period has no data. */
    session.active = true;
    session.stop_utc = 0;
    TEST_CHECK(session_compute_stats(database, &session, base + 1199, true, 1.0, &stats,
                                     error, sizeof(error)) == 0);
    TEST_CHECK(stats.duration_seconds == 1199 && stats.counts.samples == 600);
    check_close(stats.coverage_percent, 600.0 * 100.0 / 1199.0, 1e-9);

    /* Long session (> 6 h): minute aggregates give the same means and extremes. */
    session.active = false;
    session.stop_utc = base + 7 * 3600;
    TEST_CHECK(session_compute_stats(database, &session, base + 9 * 3600, true, 1.0,
                                     &stats, error, sizeof(error)) == 0);
    TEST_CHECK(stats.source == AN_SOURCE_MINUTE);
    TEST_CHECK(stats.counts.samples == 600);
    check_close(stats.fields[AN_POWER].mean, 399.5, 1e-6);
    check_close(stats.fields[AN_POWER].min, 100.0, 1e-9);
    check_close(stats.fields[AN_POWER].max, 699.0, 1e-9);
    check_close(stats.energy_wh, 399.5 * 600.0 / 3600.0, 1e-6);

    /* Sampling period 2 s: energy and coverage are computed with the period. */
    session.stop_utc = base + 1199;
    TEST_CHECK(session_compute_stats(database, &session, 0, true, 2.0, &stats, error,
                                     sizeof(error)) == 0);
    check_close(stats.energy_wh, 399.5 * 600.0 * 2.0 / 3600.0, 1e-6);
    check_close(stats.coverage_percent, 100.0, 1e-9);

    /* Session without data: no means (NaN), coverage 0. */
    session.start_utc = base + 100000;
    session.stop_utc = base + 100060;
    TEST_CHECK(session_compute_stats(database, &session, 0, true, 1.0, &stats, error,
                                     sizeof(error)) == 0);
    TEST_CHECK(stats.counts.samples == 0 && stats.fields[AN_POWER].weight == 0.0);
    check_close(stats.coverage_percent, 0.0, 0.0);
    (void)sqlite3_close(database);
}

int main(void)
{
    (void)snprintf(path, sizeof(path), "/tmp/psud-test-sessions-%ld.db", (long)getpid());
    remove_db();
    test_validation();
    test_parse();
    test_migration();
    test_start_stop();
    test_stats();
    remove_db();
    (void)printf("test_sessions: OK\n");
    return 0;
}
