/*
 * Minute and hour aggregates, v3 migration of a 1.2.0 database,
 * backfill in batches (result independent of how it is split),
 * sample writes surviving an aggregation error, and retention (preview ==
 * actually deleted, raw only after aggregation, energy untouched).
 */
#define _POSIX_C_SOURCE 200809L

#include "aggregate.h"
#include "db.h"
#include "db_migrate.h"
#include "db_retention.h"
#include "test_harness.h"

#include <math.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define T0 INT64_C(1700002800) /* full UTC hour */

static const char legacy_schema[] =
    "CREATE TABLE telemetry (id INTEGER PRIMARY KEY,timestamp_utc INTEGER NOT NULL,"
    "total_power_w REAL NOT NULL,efficiency_percent REAL NOT NULL,"
    "temperature_c REAL NOT NULL,voltage_12v REAL NOT NULL,current_12v REAL NOT NULL,"
    "voltage_5v REAL NOT NULL,current_5v REAL NOT NULL,voltage_3v3 REAL NOT NULL,"
    "current_3v3 REAL NOT NULL,fan_rpm REAL NOT NULL);"
    "CREATE INDEX telemetry_timestamp_idx ON telemetry(timestamp_utc);"
    "CREATE TABLE energy_minute (minute_start_utc INTEGER PRIMARY KEY,"
    "reported_energy_wh REAL NOT NULL,estimated_input_energy_wh REAL NOT NULL,"
    "reported_coverage_seconds REAL NOT NULL,input_coverage_seconds REAL NOT NULL,"
    "segment_count INTEGER NOT NULL,updated_at_utc INTEGER NOT NULL);"
    "INSERT INTO energy_minute VALUES(1,0.5,0.6,1,1,1,1);";

static sqlite3 *raw_open(const char *path)
{
    sqlite3 *database = NULL;

    TEST_CHECK(sqlite3_open(path, &database) == SQLITE_OK);
    return database;
}

static double query_double(const char *path, const char *sql)
{
    sqlite3 *database = raw_open(path);
    sqlite3_stmt *statement = NULL;
    double value = NAN;

    TEST_CHECK(sqlite3_prepare_v2(database, sql, -1, &statement, NULL) == SQLITE_OK);
    if (sqlite3_step(statement) == SQLITE_ROW &&
        sqlite3_column_type(statement, 0) != SQLITE_NULL) {
        value = sqlite3_column_double(statement, 0);
    }
    (void)sqlite3_finalize(statement);
    (void)sqlite3_close(database);
    return value;
}

static void exec_sql(const char *path, const char *sql)
{
    sqlite3 *database = raw_open(path);
    char *error = NULL;

    if (sqlite3_exec(database, sql, NULL, NULL, &error) != SQLITE_OK) {
        (void)fprintf(stderr, "SQL error: %s\n", error != NULL ? error : "?");
        exit(EXIT_FAILURE);
    }
    (void)sqlite3_close(database);
}

static void remove_db(const char *path)
{
    char extra[600];

    (void)unlink(path);
    (void)snprintf(extra, sizeof(extra), "%s-wal", path);
    (void)unlink(extra);
    (void)snprintf(extra, sizeof(extra), "%s-shm", path);
    (void)unlink(extra);
}

static psud_sample_t make_sample(int64_t timestamp, double power, uint32_t quality)
{
    psud_sample_t sample;

    memset(&sample, 0, sizeof(sample));
    sample.telemetry.timestamp_utc = timestamp;
    sample.telemetry.total_power_w = power;
    sample.telemetry.efficiency_percent = 90.0;
    sample.telemetry.temperature_c = 40.0 + (double)(timestamp % 7);
    sample.telemetry.voltage_12v = 12.0;
    sample.telemetry.current_12v = power / 12.0;
    sample.telemetry.voltage_5v = 5.0;
    sample.telemetry.current_5v = 1.0;
    sample.telemetry.voltage_3v3 = 3.3;
    sample.telemetry.current_3v3 = 1.0;
    sample.telemetry.fan_rpm = 600.0;
    sample.quality = quality;
    return sample;
}

/*
 * Compares an aggregate table with one GROUP BY query computed
 * directly from telemetry (an independent implementation of the definition).
 */
static void check_aggregates_match(const char *path, const char *table, int bucket)
{
    char sql[2048];
    int field;

    (void)snprintf(sql, sizeof(sql),
                   "SELECT COUNT(*) FROM (SELECT timestamp_utc-(timestamp_utc%%%d) b,"
                   "COUNT(*) n,SUM((quality&11)!=0) f,SUM((quality&4)!=0) w "
                   "FROM telemetry GROUP BY b) r LEFT JOIN %s a ON a.bucket_start_utc=r.b "
                   "WHERE a.sample_count IS NOT r.n OR a.flagged_count IS NOT r.f "
                   "OR a.warning_count IS NOT r.w;", bucket, table);
    TEST_CHECK(query_double(path, sql) == 0.0);
    (void)snprintf(sql, sizeof(sql), "SELECT (SELECT COUNT(*) FROM %s)-(SELECT COUNT(DISTINCT "
                   "timestamp_utc-(timestamp_utc%%%d)) FROM telemetry);", table, bucket);
    TEST_CHECK(query_double(path, sql) == 0.0);
    for (field = 0; field < AGG_FIELD_COUNT; ++field) {
        const char *f = agg_field_names[field];

        (void)snprintf(sql, sizeof(sql),
                       "SELECT COUNT(*) FROM (SELECT timestamp_utc-(timestamp_utc%%%d) b,"
                       "MIN(CASE WHEN (quality&11)=0 THEN %s END) mn,"
                       "TOTAL(CASE WHEN (quality&11)=0 THEN %s END) sm,"
                       "MAX(CASE WHEN (quality&11)=0 THEN %s END) mx "
                       "FROM telemetry GROUP BY b) r JOIN %s a ON a.bucket_start_utc=r.b "
                       "WHERE a.%s_min IS NOT r.mn OR a.%s_max IS NOT r.mx "
                       "OR ABS(a.%s_sum-r.sm)>1e-6;",
                       bucket, f, f, f, table, f, f, f);
        TEST_CHECK(query_double(path, sql) == 0.0);
    }
}

/* New database: schema v3, auto_vacuum=INCREMENTAL, aggregation on write. */
static void test_live_aggregation(const char *path)
{
    psud_sample_t samples[200];
    psu_db_t *db = NULL;
    char error[256];
    int64_t upto = 0;
    int64_t max_id = 0;
    size_t index;

    remove_db(path);
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    /* 200 samples every 37 s: they cross minute and hour boundaries. */
    for (index = 0u; index < 200u; ++index) {
        uint32_t quality = PSU_QUALITY_OK;

        if (index % 17u == 3u) {
            quality = PSU_QUALITY_OUT_OF_RANGE | (PSU_FIELD_TOTAL_POWER << PSU_QUALITY_FIELD_SHIFT);
        } else if (index % 23u == 5u) {
            quality = PSU_QUALITY_IMPLAUSIBLE;
        }
        samples[index] = make_sample(T0 + (int64_t)index * 37, 100.0 + (double)index,
                                     quality);
    }
    /* Two writes (like two flushes): the same minute may be in both. */
    TEST_CHECK(db_insert_samples(db, samples, 200u, 0u, 101u) == 0);
    TEST_CHECK(db_insert_samples(db, samples + 101, 99u, 0u, 99u) == 0);
    TEST_CHECK(db_aggregate_status(db, &upto, &max_id) == 0);
    TEST_CHECK(upto == 200 && max_id == 200);
    TEST_CHECK(db_aggregate_error(db) == NULL);
    db_close(db);

    TEST_CHECK(query_double(path, "PRAGMA user_version;") == (double)DB_SCHEMA_VERSION);
    TEST_CHECK(query_double(path, "PRAGMA auto_vacuum;") == 2.0);
    check_aggregates_match(path, "agg_minute", 60);
    check_aggregates_match(path, "agg_hour", 3600);
    /* A sample with a hard flag is counted but does not affect power min/max. */
    TEST_CHECK(query_double(path, "SELECT SUM(flagged_count) FROM agg_hour;") == 12.0);
    TEST_CHECK(query_double(path, "SELECT SUM(warning_count) FROM agg_hour;") == 9.0);
    TEST_CHECK(query_double(path, "SELECT MIN(total_power_w_min) FROM agg_hour;") == 100.0);
}

/*
 * 1.2.0 database: migration v0 -> v3 changes neither data nor energy;
 * aggregates are built in batches, independent of how they are split.
 */
static void test_backfill(const char *path)
{
    psu_db_t *db = NULL;
    char error[256];
    int64_t processed = 0;
    int64_t total = 0;
    bool more = true;
    int steps = 0;

    remove_db(path);
    exec_sql(path, legacy_schema);
    exec_sql(path,
             "WITH RECURSIVE s(i) AS (SELECT 0 UNION ALL SELECT i+1 FROM s WHERE i<999) "
             "INSERT INTO telemetry SELECT i+1,1700002800+i*13,100+(i%50)+0.5,90,30+(i%9),"
             "12,1,5,1,3.3,1,500+i FROM s;");
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    /* The migration does not aggregate at once (psud does it in the background). */
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM agg_minute;") == 0.0);
    while (more) {
        TEST_CHECK(db_aggregate_step(db, 7, &processed, &more) == 0);
        TEST_CHECK(processed <= 7);
        total += processed;
        ++steps;
    }
    TEST_CHECK(total == 1000 && steps == 143);
    db_close(db);

    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM telemetry;") == 1000.0);
    TEST_CHECK(query_double(path, "SELECT SUM(quality) FROM telemetry;") == 0.0);
    TEST_CHECK(query_double(path, "SELECT reported_energy_wh FROM energy_minute "
                                  "WHERE minute_start_utc=1;") == 0.5);
    TEST_CHECK(query_double(path, "SELECT CAST(value AS INTEGER) FROM psud_meta "
                                  "WHERE key='agg_upto_id';") == 1000.0);
    check_aggregates_match(path, "agg_minute", 60);
    check_aggregates_match(path, "agg_hour", 3600);

    /* Reopening: nothing to do, nothing duplicated. */
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    TEST_CHECK(db_aggregate_step(db, 10000, &processed, &more) == 0);
    TEST_CHECK(processed == 0 && !more);
    db_close(db);
    check_aggregates_match(path, "agg_minute", 60);

    /* An existing database stays at auto_vacuum=NONE (changing it needs VACUUM). */
    TEST_CHECK(query_double(path, "PRAGMA auto_vacuum;") == 0.0);
}

/*
 * Rows added by an older psud (without aggregation, e.g. after going back to
 * 1.4.0) are included with the next write/batch, and an aggregation error
 * does not block writing samples.
 */
static void test_gap_and_failure(const char *path)
{
    psud_sample_t samples[10];
    psu_db_t *db = NULL;
    char error[256];
    int64_t processed = 0;
    int64_t upto = 0;
    int64_t max_id = 0;
    bool more = false;
    size_t index;

    remove_db(path);
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    for (index = 0u; index < 10u; ++index) {
        samples[index] = make_sample(T0 + (int64_t)index, 200.0, 0u);
    }
    TEST_CHECK(db_insert_samples(db, samples, 10u, 0u, 5u) == 0);
    db_close(db);

    /* The "old psud" appends 3 rows without aggregates. */
    exec_sql(path, "INSERT INTO telemetry(timestamp_utc,total_power_w,efficiency_percent,"
                   "temperature_c,voltage_12v,current_12v,voltage_5v,current_5v,voltage_3v3,"
                   "current_3v3,fan_rpm) VALUES(1700002805,300,90,40,12,1,5,1,3.3,1,600),"
                   "(1700002806,300,90,40,12,1,5,1,3.3,1,600),"
                   "(1700002807,300,90,40,12,1,5,1,3.3,1,600);");
    /* Aggregation error: the agg_hour table is missing. */
    exec_sql(path, "ALTER TABLE agg_hour RENAME TO agg_hour_hidden;");
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    TEST_CHECK(db_insert_samples(db, samples + 5, 5u, 0u, 5u) == 0);
    TEST_CHECK(db_aggregate_error(db) != NULL);
    TEST_CHECK(db_aggregate_status(db, &upto, &max_id) == 0);
    TEST_CHECK(upto == 5 && max_id == 13);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM telemetry;") == 13.0);
    TEST_CHECK(query_double(path, "SELECT sample_count FROM agg_minute;") == 5.0);
    db_close(db);

    exec_sql(path, "ALTER TABLE agg_hour_hidden RENAME TO agg_hour;");
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    TEST_CHECK(db_aggregate_step(db, 10000, &processed, &more) == 0);
    TEST_CHECK(processed == 8 && !more);
    TEST_CHECK(db_aggregate_error(db) == NULL);
    db_close(db);
    check_aggregates_match(path, "agg_minute", 60);
    check_aggregates_match(path, "agg_hour", 3600);
}

/* Retention: preview == deleted; nothing disappears without configuration. */
static void test_retention(const char *path)
{
    const int64_t now = T0 + 40 * 86400;
    psu_db_t *db = NULL;
    sqlite3 *raw = NULL;
    char error[256];
    retention_config_t none;
    retention_config_t config;
    retention_counts_t preview;
    retention_counts_t deleted;
    retention_counts_t total;
    bool more = true;
    int64_t processed = 0;
    int day;
    int table;

    remove_db(path);
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    /* 40 days, 100 samples every 60 s per day. */
    for (day = 0; day < 40; ++day) {
        psud_sample_t batch[100];
        size_t index;

        for (index = 0u; index < 100u; ++index) {
            batch[index] = make_sample(T0 + (int64_t)day * 86400 + (int64_t)index * 60,
                                       150.0, 0u);
        }
        TEST_CHECK(db_insert_samples(db, batch, 100u, 0u, 100u) == 0);
    }
    TEST_CHECK(db_insert_diagnostic(db, T0, "OK", "{}") == 0);
    TEST_CHECK(db_insert_diagnostic(db, now - 3600, "OK", "{}") == 0);

    /* By default (zeros) retention does nothing. */
    memset(&none, 0, sizeof(none));
    TEST_CHECK(!retention_enabled(&none));
    TEST_CHECK(db_retention_step(db, &none, now, 10000, &deleted, &more) == 0);
    TEST_CHECK(!more);
    for (table = 0; table < RET_TABLE_COUNT; ++table) {
        TEST_CHECK(deleted.rows[table] == 0);
    }
    db_close(db);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM telemetry;") == 4000.0);

    memset(&config, 0, sizeof(config));
    config.raw_days = 30u;
    config.minute_days = 35u;
    config.hour_days = 38u;
    config.debug_days = 1u;
    TEST_CHECK(sqlite3_open(path, &raw) == SQLITE_OK);
    TEST_CHECK(retention_preview(raw, &config, now, &preview) == 0);
    (void)sqlite3_close(raw);
    /* Days 0..9 older than 30 days: 10 x 100 samples. */
    TEST_CHECK(preview.rows[RET_TELEMETRY] == 1000);
    TEST_CHECK(preview.rows[RET_AGG_MINUTE] == 500);
    TEST_CHECK(preview.rows[RET_AGG_HOUR] == 2 * 2);
    TEST_CHECK(preview.rows[RET_DIAGNOSTICS] == 1);
    TEST_CHECK(preview.rows[RET_RAW_FRAMES] == 0);

    /* An energy row with a very old minute: retention does not touch it. */
    exec_sql(path, "INSERT INTO energy_minute VALUES(60,1.5,1.6,60,60,1,60);");
    memset(&total, 0, sizeof(total));
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    more = true;
    while (more) {
        TEST_CHECK(db_retention_step(db, &config, now, 333, &deleted, &more) == 0);
        for (table = 0; table < RET_TABLE_COUNT; ++table) {
            total.rows[table] += deleted.rows[table];
        }
    }
    for (table = 0; table < RET_TABLE_COUNT; ++table) {
        TEST_CHECK(total.rows[table] == preview.rows[table]);
    }
    /* A new database has auto_vacuum=INCREMENTAL: free pages go back to the system. */
    more = true;
    while (more) {
        TEST_CHECK(db_vacuum_step(db, &more) == 0);
    }
    db_close(db);
    TEST_CHECK(query_double(path, "PRAGMA freelist_count;") == 0.0);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM telemetry;") == 3000.0);
    TEST_CHECK(query_double(path, "SELECT MIN(timestamp_utc) FROM telemetry;") ==
               (double)(T0 + 10 * 86400));
    /* Energy is not subject to retention. */
    TEST_CHECK(query_double(path, "SELECT reported_energy_wh FROM energy_minute "
                                  "WHERE minute_start_utc=60;") == 1.5);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM energy_total;") == 1.0);

    /* Raw samples without aggregates are not deleted, even when old. */
    exec_sql(path, "UPDATE psud_meta SET value='2500' WHERE key='agg_upto_id';");
    config.raw_days = 1u;
    TEST_CHECK(sqlite3_open(path, &raw) == SQLITE_OK);
    TEST_CHECK(retention_preview(raw, &config, now, &preview) == 0);
    (void)sqlite3_close(raw);
    TEST_CHECK(preview.rows[RET_TELEMETRY] == 1500); /* id 1001..2500 */
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    more = true;
    while (more) {
        TEST_CHECK(db_retention_step(db, &config, now, 10000, &deleted, &more) == 0);
    }
    TEST_CHECK(query_double(path, "SELECT MIN(id) FROM telemetry;") == 2501.0);
    /* The next aggregation batch returns to rows 2501..4000 without duplicates
     * (the marker was moved back artificially, so these rows count twice
     * only in this test; here we just check that step works). */
    TEST_CHECK(db_aggregate_step(db, 10000, &processed, &more) == 0);
    TEST_CHECK(processed == 1500);
    db_close(db);
}

int main(void)
{
    char path[] = "/tmp/psud-aggregate-XXXXXX";
    char database[600];

    TEST_CHECK(mkdtemp(path) != NULL);
    (void)snprintf(database, sizeof(database), "%s/telemetry.db", path);
    test_live_aggregation(database);
    test_backfill(database);
    test_gap_and_failure(database);
    test_retention(database);
    remove_db(database);
    (void)rmdir(path);
    (void)puts("test_aggregate: OK");
    return 0;
}
