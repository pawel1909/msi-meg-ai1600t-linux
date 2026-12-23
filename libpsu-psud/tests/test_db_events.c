/*
 * events table (v3 -> v4 migration without changing existing data),
 * event writes (insert and update by id, without touching
 * acknowledged_utc) and preparation after start (next_id, unclean
 * previous run, closing events left active).
 */
#define _POSIX_C_SOURCE 200809L

#include "db.h"
#include "db_migrate.h"
#include "test_harness.h"

#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define T0 INT64_C(1700000000)

static char path[64];

static sqlite3 *raw_open(void)
{
    sqlite3 *database = NULL;

    TEST_CHECK(sqlite3_open_v2(path, &database, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK);
    return database;
}

static double query_double(const char *sql)
{
    sqlite3 *database = raw_open();
    sqlite3_stmt *statement = NULL;
    double value;

    TEST_CHECK(sqlite3_prepare_v2(database, sql, -1, &statement, NULL) == SQLITE_OK);
    TEST_CHECK(sqlite3_step(statement) == SQLITE_ROW);
    value = sqlite3_column_type(statement, 0) == SQLITE_NULL ? -1.0 :
            sqlite3_column_double(statement, 0);
    (void)sqlite3_finalize(statement);
    (void)sqlite3_close(database);
    return value;
}

static void query_text(const char *sql, char *out, size_t size)
{
    sqlite3 *database = raw_open();
    sqlite3_stmt *statement = NULL;

    TEST_CHECK(sqlite3_prepare_v2(database, sql, -1, &statement, NULL) == SQLITE_OK);
    TEST_CHECK(sqlite3_step(statement) == SQLITE_ROW);
    (void)snprintf(out, size, "%s", (const char *)sqlite3_column_text(statement, 0));
    (void)sqlite3_finalize(statement);
    (void)sqlite3_close(database);
}

static void exec_sql(const char *sql)
{
    sqlite3 *database = raw_open();

    TEST_CHECK(sqlite3_exec(database, sql, NULL, NULL, NULL) == SQLITE_OK);
    (void)sqlite3_close(database);
}

static void remove_db(void)
{
    char extra[96];

    (void)unlink(path);
    (void)snprintf(extra, sizeof(extra), "%s-wal", path);
    (void)unlink(extra);
    (void)snprintf(extra, sizeof(extra), "%s-shm", path);
    (void)unlink(extra);
}

static psu_db_t *open_db(void)
{
    psu_db_t *db = NULL;
    char error[256];

    TEST_CHECK(db_open_ex(&db, path, 5u, "simulated", error, sizeof(error)) == 0);
    return db;
}

static void insert_samples(psu_db_t *db, int64_t first, int count)
{
    psud_sample_t samples[16];
    int index;

    TEST_CHECK(count <= 16);
    memset(samples, 0, sizeof(samples));
    for (index = 0; index < count; ++index) {
        samples[index].telemetry.timestamp_utc = first + index;
        samples[index].telemetry.total_power_w = 200.0;
        samples[index].telemetry.efficiency_percent = 90.0;
        samples[index].telemetry.temperature_c = 40.0;
        samples[index].telemetry.voltage_12v = 12.0;
        samples[index].telemetry.voltage_5v = 5.0;
        samples[index].telemetry.voltage_3v3 = 3.3;
    }
    TEST_CHECK(db_insert_samples(db, samples, 16u, 0u, (size_t)count) == 0);
}

static event_record_t make_event(int64_t id, event_type_t type, const char *rule,
                                 int64_t start, bool active)
{
    event_record_t record;

    memset(&record, 0, sizeof(record));
    record.id = id;
    record.type = type;
    record.level = EVENT_LEVEL_WARNING;
    (void)snprintf(record.rule, sizeof(record.rule), "%s", rule);
    record.start_utc = start;
    record.end_utc = active ? 0 : start;
    record.active = active;
    record.occurrences = 1;
    (void)snprintf(record.description, sizeof(record.description), "test %s", rule);
    record.updated_utc = start;
    return record;
}

static void test_migration(void)
{
    psu_db_t *db = open_db();

    insert_samples(db, T0, 10);
    db_close(db);
    TEST_CHECK(query_double("PRAGMA user_version;") == (double)DB_SCHEMA_VERSION);
    TEST_CHECK(DB_SCHEMA_VERSION >= 4);   /* F8: 5 */
    TEST_CHECK(query_double("SELECT COUNT(*) FROM events;") == 0.0);

    /* v3 database (as after psud 1.6.0): no events table. */
    exec_sql("DROP TABLE events; PRAGMA user_version=3;");
    db = open_db();
    db_close(db);
    TEST_CHECK(query_double("PRAGMA user_version;") == (double)DB_SCHEMA_VERSION);
    TEST_CHECK(query_double("SELECT COUNT(*) FROM events;") == 0.0);
    /* Existing data unchanged. */
    TEST_CHECK(query_double("SELECT COUNT(*) FROM telemetry;") == 10.0);
    TEST_CHECK(query_double("SELECT COUNT(*) FROM sqlite_master WHERE "
                            "name IN ('events_start_idx','events_active_idx');") == 2.0);
}

static void test_write_and_prepare(void)
{
    psu_db_t *db = open_db();
    events_startup_t startup;
    event_record_t records[4];
    char text[256];

    /* Empty table: next_id 1, last sample from telemetry. */
    TEST_CHECK(db_events_prepare(db, T0 + 100, &startup) == 0);
    TEST_CHECK(startup.next_id == 1 && startup.has_last_sample &&
               startup.last_sample_utc == T0 + 9);
    TEST_CHECK(!startup.previous_unclean && startup.stale_closed == 0);

    records[0] = make_event(1, EVENT_SERVICE, "service_start", T0 + 20, false);
    records[1] = make_event(2, EVENT_THRESHOLD, "temperature_high", T0 + 30, true);
    records[1].has_value = true;
    records[1].value = 72.5;
    records[1].has_threshold = true;
    records[1].threshold = 70.0;
    (void)snprintf(records[1].parameter, sizeof(records[1].parameter), "temperature_c");
    TEST_CHECK(db_events_write(db, records, 2u) == 0);
    TEST_CHECK(query_double("SELECT COUNT(*) FROM events;") == 2.0);
    TEST_CHECK(query_double("SELECT end_utc FROM events WHERE id=2;") == -1.0);
    TEST_CHECK(query_double("SELECT value FROM events WHERE id=2;") == 72.5);
    query_text("SELECT type||'/'||level||'/'||parameter FROM events WHERE id=2;", text,
               sizeof(text));
    TEST_CHECK(strcmp(text, "threshold/warning/temperature_c") == 0);
    TEST_CHECK(query_double("SELECT parameter IS NULL FROM events WHERE id=1;") == 1.0);

    /* An update by id does not change acknowledged_utc. */
    exec_sql("UPDATE events SET acknowledged_utc=1234 WHERE id=2;");
    records[1].value = 74.0;
    records[1].level = EVENT_LEVEL_CRITICAL;
    TEST_CHECK(db_events_write(db, &records[1], 1u) == 0);
    TEST_CHECK(query_double("SELECT COUNT(*) FROM events;") == 2.0);
    TEST_CHECK(query_double("SELECT value FROM events WHERE id=2;") == 74.0);
    TEST_CHECK(query_double("SELECT acknowledged_utc FROM events WHERE id=2;") == 1234.0);
    query_text("SELECT level FROM events WHERE id=2;", text, sizeof(text));
    TEST_CHECK(strcmp(text, "critical") == 0);

    /* Interrupted run (start without stop, active event): after start the
     * event is closed at the last sample, next_id = 3. */
    insert_samples(db, T0 + 40, 5);   /* last sample T0 + 44 */
    db_close(db);
    db = open_db();
    TEST_CHECK(db_events_prepare(db, T0 + 500, &startup) == 0);
    TEST_CHECK(startup.next_id == 3);
    TEST_CHECK(startup.previous_unclean);
    TEST_CHECK(startup.stale_closed == 1);
    TEST_CHECK(startup.last_sample_utc == T0 + 44);
    TEST_CHECK(query_double("SELECT end_utc FROM events WHERE id=2;") == (double)(T0 + 44));
    query_text("SELECT description FROM events WHERE id=2;", text, sizeof(text));
    TEST_CHECK(strstr(text, "[ended: psud was not running]") != NULL);

    /* Active event that began after the last sample: end = start. */
    records[2] = make_event(3, EVENT_NO_DATA, "no_data", T0 + 600, true);
    records[3] = make_event(4, EVENT_SERVICE, "service_stop", T0 + 700, false);
    TEST_CHECK(db_events_write(db, &records[2], 2u) == 0);
    TEST_CHECK(db_events_prepare(db, T0 + 800, &startup) == 0);
    TEST_CHECK(!startup.previous_unclean && startup.next_id == 5);
    TEST_CHECK(query_double("SELECT end_utc FROM events WHERE id=3;") == (double)(T0 + 600));
    TEST_CHECK(query_double("SELECT COUNT(*) FROM events WHERE end_utc IS NULL;") == 0.0);

    /* Empty list - no transaction. */
    TEST_CHECK(db_events_write(db, NULL, 0u) == 0);
    db_close(db);
}

int main(void)
{
    (void)snprintf(path, sizeof(path), "/tmp/psud-test-events-%ld.db", (long)getpid());
    remove_db();
    test_migration();
    test_write_and_prepare();
    remove_db();
    (void)printf("test_db_events: OK\n");
    return 0;
}
