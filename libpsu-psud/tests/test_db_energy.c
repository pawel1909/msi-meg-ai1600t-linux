#define _POSIX_C_SOURCE 200809L

#include "db.h"

#include <math.h>
#include <sqlite3.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int near(double left, double right)
{
    return fabs(left - right) < 0.000001;
}

static int read_totals(const char *path, double *reported_wh,
                       double *estimated_input_wh, double *coverage_seconds)
{
    static const char sql[] =
        "SELECT minute.reported,minute.estimated,minute.coverage,"
        "total.reported_energy_wh,total.estimated_input_energy_wh,"
        "total.reported_coverage_seconds "
        "FROM (SELECT COALESCE(SUM(reported_energy_wh),0.0) AS reported,"
        "COALESCE(SUM(estimated_input_energy_wh),0.0) AS estimated,"
        "COALESCE(SUM(reported_coverage_seconds),0.0) AS coverage "
        "FROM energy_minute) AS minute "
        "JOIN energy_total AS total ON total.singleton=1;";
    sqlite3 *database = NULL;
    sqlite3_stmt *statement = NULL;
    int result;

    result = sqlite3_open_v2(path, &database, SQLITE_OPEN_READONLY, NULL);
    if (result != SQLITE_OK) {
        return -1;
    }
    result = sqlite3_prepare_v2(database, sql, -1, &statement, NULL);
    if (result != SQLITE_OK || sqlite3_step(statement) != SQLITE_ROW) {
        if (statement != NULL) {
            (void)sqlite3_finalize(statement);
        }
        (void)sqlite3_close(database);
        return -1;
    }
    *reported_wh = sqlite3_column_double(statement, 0);
    *estimated_input_wh = sqlite3_column_double(statement, 1);
    *coverage_seconds = sqlite3_column_double(statement, 2);
    if (!near(*reported_wh, sqlite3_column_double(statement, 3)) ||
        !near(*estimated_input_wh, sqlite3_column_double(statement, 4)) ||
        !near(*coverage_seconds, sqlite3_column_double(statement, 5))) {
        (void)sqlite3_finalize(statement);
        (void)sqlite3_close(database);
        return -1;
    }
    (void)sqlite3_finalize(statement);
    (void)sqlite3_close(database);
    return 0;
}

static int create_version_1_database(const char *path)
{
    static const char sql[] =
        "CREATE TABLE telemetry("
        "id INTEGER PRIMARY KEY,timestamp_utc INTEGER NOT NULL,"
        "total_power_w REAL NOT NULL,efficiency_percent REAL NOT NULL,"
        "temperature_c REAL NOT NULL,voltage_12v REAL NOT NULL,"
        "current_12v REAL NOT NULL,voltage_5v REAL NOT NULL,"
        "current_5v REAL NOT NULL,voltage_3v3 REAL NOT NULL,"
        "current_3v3 REAL NOT NULL,fan_rpm REAL NOT NULL);"
        "INSERT INTO telemetry VALUES"
        "(NULL,300,900,90,0,0,0,0,0,0,0,0),"
        "(NULL,301,900,90,0,0,0,0,0,0,0,0),"
        "(NULL,302,900,90,0,0,0,0,0,0,0,0);";
    sqlite3 *database = NULL;
    int result = sqlite3_open_v2(path, &database,
                                 SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                                 NULL);

    if (result != SQLITE_OK ||
        sqlite3_exec(database, sql, NULL, NULL, NULL) != SQLITE_OK) {
        if (database != NULL) {
            (void)sqlite3_close(database);
        }
        return -1;
    }
    (void)sqlite3_close(database);
    return 0;
}

static int create_version_1_1_database(const char *path)
{
    static const char sql[] =
        "CREATE TABLE telemetry("
        "id INTEGER PRIMARY KEY,timestamp_utc INTEGER NOT NULL,"
        "total_power_w REAL NOT NULL,efficiency_percent REAL NOT NULL,"
        "temperature_c REAL NOT NULL,voltage_12v REAL NOT NULL,"
        "current_12v REAL NOT NULL,voltage_5v REAL NOT NULL,"
        "current_5v REAL NOT NULL,voltage_3v3 REAL NOT NULL,"
        "current_3v3 REAL NOT NULL,fan_rpm REAL NOT NULL);"
        "CREATE TABLE energy_minute("
        "minute_start_utc INTEGER PRIMARY KEY,"
        "reported_energy_wh REAL NOT NULL,"
        "estimated_input_energy_wh REAL NOT NULL,"
        "reported_coverage_seconds REAL NOT NULL,"
        "input_coverage_seconds REAL NOT NULL,"
        "segment_count INTEGER NOT NULL,"
        "updated_at_utc INTEGER NOT NULL);"
        "INSERT INTO telemetry VALUES"
        "(NULL,540,1000,80,0,0,0,0,0,0,0,0);"
        "INSERT INTO energy_minute VALUES"
        "(480,1000,1250,60,60,60,500);";
    sqlite3 *database = NULL;
    int result = sqlite3_open_v2(path, &database,
                                 SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                                 NULL);

    if (result != SQLITE_OK ||
        sqlite3_exec(database, sql, NULL, NULL, NULL) != SQLITE_OK) {
        if (database != NULL) {
            (void)sqlite3_close(database);
        }
        return -1;
    }
    (void)sqlite3_close(database);
    return 0;
}

int main(void)
{
    char path[] = "/tmp/psud-db-energy-XXXXXX";
    char error[256];
    psu_telemetry_t samples[61];
    psu_telemetry_t next;
    psu_db_t *database = NULL;
    double reported_wh;
    double estimated_input_wh;
    double coverage_seconds;
    int file_descriptor;
    size_t index;

    file_descriptor = mkstemp(path);
    if (file_descriptor < 0) {
        (void)fprintf(stderr, "mkstemp failed\n");
        return 1;
    }
    (void)close(file_descriptor);
    (void)unlink(path);

    memset(samples, 0, sizeof(samples));
    for (index = 0u; index < sizeof(samples) / sizeof(samples[0]); ++index) {
        samples[index].timestamp_utc = 120 + (int64_t)index;
        samples[index].total_power_w = 1000.0;
        samples[index].efficiency_percent = 80.0;
    }

    if (db_open(&database, path, 5u, error, sizeof(error)) != 0 ||
        db_insert_ring(database, samples,
                       sizeof(samples) / sizeof(samples[0]), 0u,
                       sizeof(samples) / sizeof(samples[0])) != 0) {
        (void)fprintf(stderr, "database insert failed: %s\n",
                      database != NULL ? db_error(database) : error);
        db_close(database);
        (void)unlink(path);
        return 1;
    }
    db_close(database);
    database = NULL;

    if (read_totals(path, &reported_wh, &estimated_input_wh,
                    &coverage_seconds) != 0 ||
        !near(reported_wh, 1000.0 / 60.0) ||
        !near(estimated_input_wh, 1250.0 / 60.0) ||
        !near(coverage_seconds, 60.0)) {
        (void)fprintf(stderr, "unexpected initial energy totals\n");
        (void)unlink(path);
        return 1;
    }

    memset(&next, 0, sizeof(next));
    next.timestamp_utc = 181;
    next.total_power_w = 1000.0;
    next.efficiency_percent = 80.0;
    if (db_open(&database, path, 5u, error, sizeof(error)) != 0 ||
        db_insert_ring(database, &next, 1u, 0u, 1u) != 0) {
        (void)fprintf(stderr, "database reopen failed: %s\n",
                      database != NULL ? db_error(database) : error);
        db_close(database);
        (void)unlink(path);
        return 1;
    }
    db_close(database);
    database = NULL;

    if (read_totals(path, &reported_wh, &estimated_input_wh,
                    &coverage_seconds) != 0 ||
        !near(reported_wh, 1000.0 * 61.0 / 3600.0) ||
        !near(estimated_input_wh, 1250.0 * 61.0 / 3600.0) ||
        !near(coverage_seconds, 61.0)) {
        (void)fprintf(stderr, "unexpected totals after reopen\n");
        (void)unlink(path);
        return 1;
    }

    (void)unlink(path);
    if (create_version_1_database(path) != 0 ||
        db_open(&database, path, 5u, error, sizeof(error)) != 0) {
        (void)fprintf(stderr, "version 1 migration failed: %s\n", error);
        db_close(database);
        (void)unlink(path);
        return 1;
    }
    db_close(database);
    database = NULL;
    if (read_totals(path, &reported_wh, &estimated_input_wh,
                    &coverage_seconds) != 0 ||
        !near(reported_wh, 1800.0 / 3600.0) ||
        !near(estimated_input_wh, 2000.0 / 3600.0) ||
        !near(coverage_seconds, 2.0)) {
        (void)fprintf(stderr, "unexpected migrated energy totals\n");
        (void)unlink(path);
        return 1;
    }

    (void)unlink(path);
    if (create_version_1_1_database(path) != 0 ||
        db_open(&database, path, 5u, error, sizeof(error)) != 0) {
        (void)fprintf(stderr, "version 1.1 migration failed: %s\n", error);
        db_close(database);
        (void)unlink(path);
        return 1;
    }
    db_close(database);
    database = NULL;
    if (read_totals(path, &reported_wh, &estimated_input_wh,
                    &coverage_seconds) != 0 ||
        !near(reported_wh, 1000.0) ||
        !near(estimated_input_wh, 1250.0) ||
        !near(coverage_seconds, 60.0)) {
        (void)fprintf(stderr, "unexpected version 1.1 migrated total\n");
        (void)unlink(path);
        return 1;
    }
    (void)unlink(path);
    (void)printf("database energy tests passed\n");
    return 0;
}
