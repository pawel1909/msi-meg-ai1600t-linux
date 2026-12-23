/*
 * Migration of a 1.2.0 database (quality column), writing quality
 * flags, excluding samples with a hard flag from energy, the data source
 * marker (hardware/simulation) and the raw_frames table.
 */
#define _POSIX_C_SOURCE 200809L

#include "db.h"
#include "db_migrate.h"
#include "psu_internal.h"
#include "test_harness.h"

#include <math.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define T0 INT64_C(1700000040)

/* The schema exactly as in psud 1.2.0. */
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
    "CREATE TABLE energy_total (singleton INTEGER PRIMARY KEY CHECK(singleton=1),"
    "reported_energy_wh REAL NOT NULL,estimated_input_energy_wh REAL NOT NULL,"
    "reported_coverage_seconds REAL NOT NULL,input_coverage_seconds REAL NOT NULL,"
    "segment_count INTEGER NOT NULL,first_minute_utc INTEGER NOT NULL,"
    "last_minute_utc INTEGER NOT NULL,updated_at_utc INTEGER NOT NULL);"
    "INSERT INTO telemetry VALUES(1,1700000000,100,90,40,12,8,5,1,3.3,1,700);"
    "INSERT INTO telemetry VALUES(2,1700000001,100,90,40,12,8,5,1,3.3,1,700);"
    "INSERT INTO energy_minute VALUES(1699999980,0.0277777,0.0308641,1,1,1,1700000001);"
    "INSERT INTO energy_total VALUES(1,0.0277777,0.0308641,1,1,1,1699999980,1699999980,1700000001);";

static sqlite3 *raw_open(const char *path)
{
    sqlite3 *database = NULL;

    TEST_CHECK(sqlite3_open_v2(path, &database,
                               SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                               NULL) == SQLITE_OK);
    return database;
}

static double query_double(const char *path, const char *sql)
{
    sqlite3 *database = raw_open(path);
    sqlite3_stmt *statement = NULL;
    double value;

    TEST_CHECK(sqlite3_prepare_v2(database, sql, -1, &statement, NULL) == SQLITE_OK);
    TEST_CHECK(sqlite3_step(statement) == SQLITE_ROW);
    value = sqlite3_column_double(statement, 0);
    (void)sqlite3_finalize(statement);
    (void)sqlite3_close(database);
    return value;
}

static void exec_sql(const char *path, const char *sql)
{
    sqlite3 *database = raw_open(path);

    TEST_CHECK(sqlite3_exec(database, sql, NULL, NULL, NULL) == SQLITE_OK);
    (void)sqlite3_close(database);
}

static void remove_db(const char *path)
{
    char extra[256];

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
    sample.telemetry.temperature_c = 40.0;
    sample.telemetry.voltage_12v = 12.0;
    sample.telemetry.voltage_5v = 5.0;
    sample.telemetry.voltage_3v3 = 3.3;
    sample.quality = quality;
    return sample;
}

static void test_migration(const char *path)
{
    psu_db_t *db = NULL;
    char error[256];
    psud_sample_t samples[4];
    double coverage_before;

    remove_db(path);
    exec_sql(path, legacy_schema);
    coverage_before = query_double(path, "SELECT reported_coverage_seconds FROM energy_total;");

    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    db_close(db);
    db = NULL;
    /* Latest schema, data unchanged, quality = 0 for old
     * rows. */
    TEST_CHECK(query_double(path, "PRAGMA user_version;") == (double)DB_SCHEMA_VERSION);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM sqlite_master "
                                  "WHERE type='table' AND name='diagnostics';") == 1.0);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM telemetry;") == 2.0);
    TEST_CHECK(query_double(path, "SELECT SUM(quality) FROM telemetry;") == 0.0);
    TEST_CHECK(query_double(path, "SELECT SUM(total_power_w) FROM telemetry;") == 200.0);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM psud_meta "
                                  "WHERE key='data_source' AND value='hardware';") == 1.0);
    TEST_CHECK(query_double(path, "SELECT reported_coverage_seconds FROM energy_total;") ==
               coverage_before);
    /* Ponowne otwarcie: migracja idempotentna. */
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);

    /* A sample with a hard flag is stored but excluded from energy;
     * a warning (IMPLAUSIBLE) does not exclude it from energy. */
    samples[0] = make_sample(T0, 100.0, PSU_QUALITY_OK);
    samples[1] = make_sample(T0 + 1, 5000.0,
                             PSU_QUALITY_OUT_OF_RANGE |
                             ((uint32_t)PSU_FIELD_TOTAL_POWER << PSU_QUALITY_FIELD_SHIFT));
    samples[2] = make_sample(T0 + 2, 100.0, PSU_QUALITY_OK);
    samples[3] = make_sample(T0 + 3, 100.0,
                             PSU_QUALITY_IMPLAUSIBLE |
                             ((uint32_t)PSU_FIELD_VOLTAGE_12V << PSU_QUALITY_WARN_FIELD_SHIFT));
    TEST_CHECK(db_insert_samples(db, samples, 4u, 0u, 4u) == 0);
    db_close(db);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM telemetry;") == 6.0);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM telemetry WHERE quality<>0;") == 2.0);
    /* Coverage: old 1 s + (T0->T0+2) 2 s + (T0+2->T0+3) 1 s. The gap from
     * 1700000001 to T0 (39 s) exceeds the 5 s limit, so it does not count. */
    TEST_CHECK(fabs(query_double(path, "SELECT reported_coverage_seconds FROM energy_total;") -
                    (coverage_before + 3.0)) < 1e-9);
    TEST_CHECK(fabs(query_double(path, "SELECT SUM(reported_energy_wh) FROM energy_minute "
                                       "WHERE minute_start_utc>=1700000040;") -
                    300.0 / 3600.0) < 1e-9);
}

static void test_rebuild_excludes_flagged(const char *path)
{
    psu_db_t *db = NULL;
    char error[256];

    remove_db(path);
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    db_close(db);
    db = NULL;
    /* Empty energy_minute + telemetry rows -> rebuilt on open. */
    exec_sql(path,
             "INSERT INTO telemetry(timestamp_utc,total_power_w,efficiency_percent,"
             "temperature_c,voltage_12v,current_12v,voltage_5v,current_5v,"
             "voltage_3v3,current_3v3,fan_rpm,quality) VALUES"
             "(1700000040,100,90,40,12,1,5,1,3.3,1,700,0),"
             "(1700000041,5000,90,40,12,1,5,1,3.3,1,700,257),"
             "(1700000042,100,90,40,12,1,5,1,3.3,1,700,0);"
             "DELETE FROM energy_total;");
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    db_close(db);
    TEST_CHECK(fabs(query_double(path, "SELECT reported_coverage_seconds FROM energy_total;") -
                    2.0) < 1e-9);
    TEST_CHECK(fabs(query_double(path, "SELECT reported_energy_wh FROM energy_total;") -
                    200.0 / 3600.0) < 1e-9);
}

static void test_data_source(const char *path)
{
    psu_db_t *db = NULL;
    char error[256];

    /* Database with real data: simulation refuses. */
    remove_db(path);
    exec_sql(path, legacy_schema);
    TEST_CHECK(db_open_ex(&db, path, 5u, "simulated", error, sizeof(error)) != 0);
    TEST_CHECK(db == NULL);
    TEST_CHECK(strstr(error, "refusing to store simulated data") != NULL);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM telemetry;") == 2.0);

    /* New simulation database: marked and protected from hardware mode. */
    remove_db(path);
    TEST_CHECK(db_open_ex(&db, path, 5u, "simulated", error, sizeof(error)) == 0);
    db_close(db);
    db = NULL;
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM psud_meta "
                                  "WHERE key='data_source' AND value='simulated';") == 1.0);
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) != 0);
    TEST_CHECK(db_open_ex(&db, path, 5u, "bogus", error, sizeof(error)) != 0);
}

static void test_raw_frames(const char *path)
{
    psu_db_t *db = NULL;
    char error[256];
    capture_record_t records[2];
    uint16_t encoded;

    remove_db(path);
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    memset(records, 0, sizeof(records));
    records[0].timestamp_utc = T0;
    records[0].kind = CAPTURE_HANDSHAKE;
    records[0].frame_length = PSU_FRAME_LENGTH;
    records[0].frame[0] = 0xfau;
    records[0].frame[1] = 0x51u;
    records[1].timestamp_utc = T0 + 1;
    records[1].kind = CAPTURE_TELEMETRY;
    records[1].frame_length = PSU_FRAME_LENGTH;
    records[1].frame[0] = 0x51u;
    records[1].frame[1] = 0xe0u;
    TEST_CHECK(psu_encode_linear11(412.0, 1, &encoded) == 0);
    records[1].frame[14] = (uint8_t)(encoded & 0xffu);
    records[1].frame[15] = (uint8_t)(encoded >> 8u);
    TEST_CHECK(db_insert_raw_frames(db, records, 2u) == 0);
    TEST_CHECK(db_insert_raw_frames(db, NULL, 0u) == 0);
    db_close(db);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM raw_frames;") == 2.0);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM raw_frames WHERE kind='handshake' "
                                  "AND decoded_json IS NULL AND frame_hex LIKE 'fa51%';") == 1.0);
    TEST_CHECK(query_double(path, "SELECT json_extract(decoded_json,'$.total_power_w') "
                                  "FROM raw_frames WHERE kind='telemetry';") == 412.0);
    TEST_CHECK(query_double(path, "SELECT length(frame_hex) FROM raw_frames LIMIT 1;") == 128.0);
}

/* A schema 1 database moves to 2 without data changes. */
static void test_migration_v1_to_v2(const char *path)
{
    psu_db_t *db = NULL;
    char error[256];

    remove_db(path);
    exec_sql(path, legacy_schema);
    exec_sql(path,
             "ALTER TABLE telemetry ADD COLUMN quality INTEGER NOT NULL DEFAULT 0;"
             "CREATE TABLE psud_meta(key TEXT PRIMARY KEY, value TEXT NOT NULL);"
             "INSERT INTO psud_meta VALUES('data_source','hardware');"
             "CREATE TABLE raw_frames(id INTEGER PRIMARY KEY, timestamp_utc INTEGER NOT NULL,"
             "kind TEXT NOT NULL, result_code INTEGER NOT NULL, quality INTEGER NOT NULL,"
             "frame_hex TEXT NOT NULL, decoded_json TEXT);"
             "UPDATE telemetry SET quality=3 WHERE id=1;"
             "PRAGMA user_version=1;");
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    TEST_CHECK(query_double(path, "PRAGMA user_version;") == (double)DB_SCHEMA_VERSION);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM telemetry;") == 2.0);
    TEST_CHECK(query_double(path, "SELECT SUM(quality) FROM telemetry;") == 3.0);
    TEST_CHECK(db_insert_diagnostic(db, 1705322096, "WARNING",
                                    "{\"overall\":\"WARNING\"}") == 0);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM diagnostics "
                                  "WHERE overall='WARNING' AND timestamp_utc=1705322096;") == 1.0);
    db_close(db);
    db = NULL;
    /* Reopening duplicates nothing. */
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    TEST_CHECK(query_double(path, "SELECT COUNT(*) FROM diagnostics;") == 1.0);
    db_close(db);
}

int main(void)
{
    char path[] = "/tmp/psud-test-quality-XXXXXX";
    int fd = mkstemp(path);

    TEST_CHECK(fd >= 0);
    (void)close(fd);
    test_migration(path);
    test_rebuild_excludes_flagged(path);
    test_data_source(path);
    test_raw_frames(path);
    test_migration_v1_to_v2(path);
    remove_db(path);
    (void)puts("test_db_quality: OK");
    return 0;
}
