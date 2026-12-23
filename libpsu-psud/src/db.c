#include "db.h"
#include "aggregate.h"
#include "db_migrate.h"
#include "db_retention.h"
#include "energy.h"
#include "json_out.h"

#include <sqlite3.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DB_ERROR_LENGTH 256

struct psu_db {
    sqlite3 *connection;
    sqlite3_stmt *insert_statement;
    sqlite3_stmt *energy_statement;
    sqlite3_stmt *energy_total_statement;
    sqlite3_stmt *raw_frame_statement;
    psu_telemetry_t previous_record;
    int previous_record_valid;
    unsigned int maximum_gap_seconds;
    char last_error[DB_ERROR_LENGTH];
    /* Last aggregation error (empty = OK). An aggregation error does not
     * block writing samples: the marker does not move and the batch comes
     * back in the next tick. */
    char aggregate_error[DB_ERROR_LENGTH];
};

static const char *const schema_sql =
    "CREATE TABLE IF NOT EXISTS telemetry ("
    "id INTEGER PRIMARY KEY,"
    "timestamp_utc INTEGER NOT NULL,"
    "total_power_w REAL NOT NULL,"
    "efficiency_percent REAL NOT NULL,"
    "temperature_c REAL NOT NULL,"
    "voltage_12v REAL NOT NULL,"
    "current_12v REAL NOT NULL,"
    "voltage_5v REAL NOT NULL,"
    "current_5v REAL NOT NULL,"
    "voltage_3v3 REAL NOT NULL,"
    "current_3v3 REAL NOT NULL,"
    "fan_rpm REAL NOT NULL"
    ");"
    "CREATE INDEX IF NOT EXISTS telemetry_timestamp_idx "
    "ON telemetry(timestamp_utc);"
    "CREATE TABLE IF NOT EXISTS energy_minute ("
    "minute_start_utc INTEGER PRIMARY KEY,"
    "reported_energy_wh REAL NOT NULL,"
    "estimated_input_energy_wh REAL NOT NULL,"
    "reported_coverage_seconds REAL NOT NULL,"
    "input_coverage_seconds REAL NOT NULL,"
    "segment_count INTEGER NOT NULL,"
    "updated_at_utc INTEGER NOT NULL"
    ");"
    "CREATE TABLE IF NOT EXISTS energy_total ("
    "singleton INTEGER PRIMARY KEY CHECK(singleton=1),"
    "reported_energy_wh REAL NOT NULL,"
    "estimated_input_energy_wh REAL NOT NULL,"
    "reported_coverage_seconds REAL NOT NULL,"
    "input_coverage_seconds REAL NOT NULL,"
    "segment_count INTEGER NOT NULL,"
    "first_minute_utc INTEGER NOT NULL,"
    "last_minute_utc INTEGER NOT NULL,"
    "updated_at_utc INTEGER NOT NULL"
    ");"
    "INSERT INTO energy_total("
    "singleton,reported_energy_wh,estimated_input_energy_wh,"
    "reported_coverage_seconds,input_coverage_seconds,segment_count,"
    "first_minute_utc,last_minute_utc,updated_at_utc) "
    "SELECT 1,COALESCE(SUM(reported_energy_wh),0.0),"
    "COALESCE(SUM(estimated_input_energy_wh),0.0),"
    "COALESCE(SUM(reported_coverage_seconds),0.0),"
    "COALESCE(SUM(input_coverage_seconds),0.0),"
    "COALESCE(SUM(segment_count),0),"
    "COALESCE(MIN(minute_start_utc),0),"
    "COALESCE(MAX(minute_start_utc),0),"
    "COALESCE(MAX(updated_at_utc),0) FROM energy_minute "
    "HAVING NOT EXISTS(SELECT 1 FROM energy_total WHERE singleton=1);";

static const char *const insert_sql =
    "INSERT INTO telemetry("
    "timestamp_utc,total_power_w,efficiency_percent,temperature_c,"
    "voltage_12v,current_12v,voltage_5v,current_5v,"
    "voltage_3v3,current_3v3,fan_rpm,quality) "
    "VALUES(?,?,?,?,?,?,?,?,?,?,?,?);";

static const char *const raw_frame_sql =
    "INSERT INTO raw_frames(timestamp_utc,kind,result_code,quality,"
    "frame_hex,decoded_json) VALUES(?,?,?,?,?,?);";

/* Samples with a hard flag are not part of energy integration. */
#define DB_HARD_QUALITY_FILTER "(quality & 11)=0"
_Static_assert(PSU_QUALITY_HARD_MASK == 11u,
               "DB_HARD_QUALITY_FILTER must match PSU_QUALITY_HARD_MASK");

static const char *const energy_sql =
    "INSERT INTO energy_minute("
    "minute_start_utc,reported_energy_wh,estimated_input_energy_wh,"
    "reported_coverage_seconds,input_coverage_seconds,segment_count,"
    "updated_at_utc) VALUES(?,?,?,?,?,?,?) "
    "ON CONFLICT(minute_start_utc) DO UPDATE SET "
    "reported_energy_wh=reported_energy_wh+excluded.reported_energy_wh,"
    "estimated_input_energy_wh=estimated_input_energy_wh+"
    "excluded.estimated_input_energy_wh,"
    "reported_coverage_seconds=reported_coverage_seconds+"
    "excluded.reported_coverage_seconds,"
    "input_coverage_seconds=input_coverage_seconds+"
    "excluded.input_coverage_seconds,"
    "segment_count=segment_count+excluded.segment_count,"
    "updated_at_utc=excluded.updated_at_utc;";

static const char *const energy_total_sql =
    "INSERT INTO energy_total("
    "singleton,reported_energy_wh,estimated_input_energy_wh,"
    "reported_coverage_seconds,input_coverage_seconds,segment_count,"
    "first_minute_utc,last_minute_utc,updated_at_utc) "
    "VALUES(1,?,?,?,?,?,?,?,?) "
    "ON CONFLICT(singleton) DO UPDATE SET "
    "reported_energy_wh=reported_energy_wh+excluded.reported_energy_wh,"
    "estimated_input_energy_wh=estimated_input_energy_wh+"
    "excluded.estimated_input_energy_wh,"
    "reported_coverage_seconds=reported_coverage_seconds+"
    "excluded.reported_coverage_seconds,"
    "input_coverage_seconds=input_coverage_seconds+"
    "excluded.input_coverage_seconds,"
    "segment_count=segment_count+excluded.segment_count,"
    "first_minute_utc=CASE WHEN first_minute_utc=0 "
    "THEN excluded.first_minute_utc "
    "ELSE MIN(first_minute_utc,excluded.first_minute_utc) END,"
    "last_minute_utc=MAX(last_minute_utc,excluded.last_minute_utc),"
    "updated_at_utc=excluded.updated_at_utc;";

static void set_error(psu_db_t *db, const char *message)
{
    if (db == NULL) {
        return;
    }
    (void)snprintf(db->last_error, sizeof(db->last_error), "%s",
                   message != NULL ? message : "unknown SQLite error");
}

static int execute_sql(psu_db_t *db, const char *sql)
{
    char *sqlite_error = NULL;
    int result = sqlite3_exec(db->connection, sql, NULL, NULL, &sqlite_error);

    if (result != SQLITE_OK) {
        set_error(db, sqlite_error != NULL ? sqlite_error :
                  sqlite3_errmsg(db->connection));
        sqlite3_free(sqlite_error);
        return -1;
    }
    return 0;
}

static int fail_open(psu_db_t *db, char *error_buffer,
                     size_t error_buffer_size, const char *fallback)
{
    const char *message = db != NULL && db->last_error[0] != '\0' ?
                          db->last_error : fallback;

    if (error_buffer != NULL && error_buffer_size > 0u) {
        (void)snprintf(error_buffer, error_buffer_size, "%s", message);
    }
    db_close(db);
    return -1;
}

static int upsert_energy_delta(const energy_minute_delta_t *delta,
                               void *user_data)
{
    psu_db_t *db = user_data;
    sqlite3_stmt *statement;
    int64_t updated_at;
    int result;

    if (db == NULL || delta == NULL) {
        return -1;
    }
    statement = db->energy_statement;
    updated_at = (int64_t)time(NULL);
    (void)sqlite3_reset(statement);
    (void)sqlite3_clear_bindings(statement);

    if (sqlite3_bind_int64(statement, 1, delta->minute_start_utc) != SQLITE_OK ||
        sqlite3_bind_double(statement, 2,
                            delta->reported_energy_wh) != SQLITE_OK ||
        sqlite3_bind_double(statement, 3,
                            delta->estimated_input_energy_wh) != SQLITE_OK ||
        sqlite3_bind_double(statement, 4,
                            delta->reported_coverage_seconds) != SQLITE_OK ||
        sqlite3_bind_double(statement, 5,
                            delta->input_coverage_seconds) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 6,
                           (sqlite3_int64)delta->segment_count) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 7, updated_at) != SQLITE_OK) {
        set_error(db, sqlite3_errmsg(db->connection));
        return -1;
    }
    result = sqlite3_step(statement);
    if (result != SQLITE_DONE) {
        set_error(db, sqlite3_errmsg(db->connection));
        return -1;
    }

    statement = db->energy_total_statement;
    (void)sqlite3_reset(statement);
    (void)sqlite3_clear_bindings(statement);
    if (sqlite3_bind_double(statement, 1,
                            delta->reported_energy_wh) != SQLITE_OK ||
        sqlite3_bind_double(statement, 2,
                            delta->estimated_input_energy_wh) != SQLITE_OK ||
        sqlite3_bind_double(statement, 3,
                            delta->reported_coverage_seconds) != SQLITE_OK ||
        sqlite3_bind_double(statement, 4,
                            delta->input_coverage_seconds) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 5,
                           (sqlite3_int64)delta->segment_count) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 6,
                           delta->minute_start_utc) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 7,
                           delta->minute_start_utc) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 8, updated_at) != SQLITE_OK) {
        set_error(db, sqlite3_errmsg(db->connection));
        return -1;
    }
    result = sqlite3_step(statement);
    if (result != SQLITE_DONE) {
        set_error(db, sqlite3_errmsg(db->connection));
        return -1;
    }
    return 0;
}

static void read_energy_record(sqlite3_stmt *statement,
                               psu_telemetry_t *record)
{
    memset(record, 0, sizeof(*record));
    record->timestamp_utc = (int64_t)sqlite3_column_int64(statement, 0);
    record->total_power_w = sqlite3_column_double(statement, 1);
    record->efficiency_percent = sqlite3_column_double(statement, 2);
}

static int load_previous_record(psu_db_t *db)
{
    static const char sql[] =
        "SELECT timestamp_utc,total_power_w,efficiency_percent "
        "FROM telemetry WHERE " DB_HARD_QUALITY_FILTER " "
        "ORDER BY timestamp_utc DESC,id DESC LIMIT 1;";
    sqlite3_stmt *statement = NULL;
    int result = sqlite3_prepare_v2(db->connection, sql, -1, &statement, NULL);

    if (result != SQLITE_OK) {
        set_error(db, sqlite3_errmsg(db->connection));
        return -1;
    }
    result = sqlite3_step(statement);
    if (result == SQLITE_ROW) {
        read_energy_record(statement, &db->previous_record);
        db->previous_record_valid = 1;
        result = sqlite3_step(statement);
    }
    if (result != SQLITE_DONE) {
        set_error(db, sqlite3_errmsg(db->connection));
        (void)sqlite3_finalize(statement);
        return -1;
    }
    (void)sqlite3_finalize(statement);
    return 0;
}

static int energy_table_is_empty(psu_db_t *db, int *is_empty)
{
    static const char sql[] = "SELECT 1 FROM energy_minute LIMIT 1;";
    sqlite3_stmt *statement = NULL;
    int result;

    result = sqlite3_prepare_v2(db->connection, sql, -1, &statement, NULL);
    if (result != SQLITE_OK) {
        set_error(db, sqlite3_errmsg(db->connection));
        return -1;
    }
    result = sqlite3_step(statement);
    if (result == SQLITE_ROW) {
        *is_empty = 0;
    } else if (result == SQLITE_DONE) {
        *is_empty = 1;
    } else {
        set_error(db, sqlite3_errmsg(db->connection));
        (void)sqlite3_finalize(statement);
        return -1;
    }
    (void)sqlite3_finalize(statement);
    return 0;
}

static int rebuild_energy_from_telemetry(psu_db_t *db)
{
    static const char sql[] =
        "SELECT timestamp_utc,total_power_w,efficiency_percent "
        "FROM telemetry WHERE " DB_HARD_QUALITY_FILTER " "
        "ORDER BY timestamp_utc ASC,id ASC;";
    sqlite3_stmt *statement = NULL;
    psu_telemetry_t previous;
    psu_telemetry_t current;
    int previous_valid = 0;
    int result;

    result = sqlite3_prepare_v2(db->connection, sql, -1, &statement, NULL);
    if (result != SQLITE_OK) {
        set_error(db, sqlite3_errmsg(db->connection));
        return -1;
    }
    if (execute_sql(db, "BEGIN IMMEDIATE;") != 0) {
        (void)sqlite3_finalize(statement);
        return -1;
    }

    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        int energy_result;

        read_energy_record(statement, &current);
        if (previous_valid == 0) {
            previous = current;
            previous_valid = 1;
            continue;
        }
        if (current.timestamp_utc <= previous.timestamp_utc) {
            continue;
        }
        energy_result = energy_integrate_pair(
            &previous, &current, db->maximum_gap_seconds,
            upsert_energy_delta, db);
        if (energy_result == ENERGY_PAIR_ERROR) {
            (void)sqlite3_finalize(statement);
            (void)execute_sql(db, "ROLLBACK;");
            return -1;
        }
        previous = current;
    }
    (void)sqlite3_finalize(statement);
    if (result != SQLITE_DONE) {
        set_error(db, sqlite3_errmsg(db->connection));
        (void)execute_sql(db, "ROLLBACK;");
        return -1;
    }
    if (execute_sql(db, "COMMIT;") != 0) {
        (void)execute_sql(db, "ROLLBACK;");
        return -1;
    }
    if (previous_valid != 0) {
        db->previous_record = previous;
        db->previous_record_valid = 1;
    }
    return 0;
}

static int initialize_energy_state(psu_db_t *db)
{
    int is_empty = 0;

    if (energy_table_is_empty(db, &is_empty) != 0) {
        return -1;
    }
    if (is_empty != 0) {
        return rebuild_energy_from_telemetry(db);
    }
    return load_previous_record(db);
}

static int check_data_source(psu_db_t *db, const char *requested)
{
    static const char select_sql[] =
        "SELECT value FROM psud_meta WHERE key='data_source';";
    static const char insert_sql_meta[] =
        "INSERT INTO psud_meta(key,value) VALUES('data_source',?);";
    sqlite3_stmt *statement = NULL;
    char existing[32] = "";
    int has_rows = 0;
    int result;

    if (sqlite3_prepare_v2(db->connection, select_sql, -1, &statement,
                           NULL) != SQLITE_OK) {
        set_error(db, sqlite3_errmsg(db->connection));
        return -1;
    }
    result = sqlite3_step(statement);
    if (result == SQLITE_ROW) {
        const unsigned char *value = sqlite3_column_text(statement, 0);

        (void)snprintf(existing, sizeof(existing), "%s",
                       value != NULL ? (const char *)value : "");
    }
    (void)sqlite3_finalize(statement);
    if (result != SQLITE_ROW && result != SQLITE_DONE) {
        set_error(db, sqlite3_errmsg(db->connection));
        return -1;
    }

    if (existing[0] == '\0') {
        statement = NULL;
        if (sqlite3_prepare_v2(db->connection,
                               "SELECT 1 FROM telemetry LIMIT 1;", -1,
                               &statement, NULL) != SQLITE_OK) {
            set_error(db, sqlite3_errmsg(db->connection));
            return -1;
        }
        has_rows = sqlite3_step(statement) == SQLITE_ROW;
        (void)sqlite3_finalize(statement);
        /* Existing data without a marker comes from versions <= 1.2.0, i.e.
         * from a real PSU. */
        (void)snprintf(existing, sizeof(existing), "%s",
                       has_rows ? "hardware" : requested);
        statement = NULL;
        if (sqlite3_prepare_v2(db->connection, insert_sql_meta, -1,
                               &statement, NULL) != SQLITE_OK ||
            sqlite3_bind_text(statement, 1, existing, -1,
                              SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_step(statement) != SQLITE_DONE) {
            set_error(db, sqlite3_errmsg(db->connection));
            (void)sqlite3_finalize(statement);
            return -1;
        }
        (void)sqlite3_finalize(statement);
    }
    if (strcmp(existing, requested) != 0) {
        char message[DB_ERROR_LENGTH];

        (void)snprintf(message, sizeof(message),
                       "database contains %s data; refusing to store %s data "
                       "(use a separate --database file)",
                       existing, requested);
        set_error(db, message);
        return -1;
    }
    return 0;
}

int db_open(psu_db_t **out_db, const char *database_path,
            unsigned int maximum_gap_seconds,
            char *error_buffer, size_t error_buffer_size)
{
    return db_open_ex(out_db, database_path, maximum_gap_seconds, "hardware",
                      error_buffer, error_buffer_size);
}

int db_open_ex(psu_db_t **out_db, const char *database_path,
               unsigned int maximum_gap_seconds, const char *data_source,
               char *error_buffer, size_t error_buffer_size)
{
    psu_db_t *db;
    int result;
    char migrate_error[DB_ERROR_LENGTH];

    if (out_db == NULL || database_path == NULL || database_path[0] == '\0' ||
        maximum_gap_seconds == 0u || data_source == NULL ||
        (strcmp(data_source, "hardware") != 0 &&
         strcmp(data_source, "simulated") != 0)) {
        return fail_open(NULL, error_buffer, error_buffer_size,
                         "invalid database path");
    }
    *out_db = NULL;
    db = calloc(1u, sizeof(*db));
    if (db == NULL) {
        return fail_open(NULL, error_buffer, error_buffer_size, "out of memory");
    }
    db->maximum_gap_seconds = maximum_gap_seconds;

    result = sqlite3_open_v2(database_path, &db->connection,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
                             SQLITE_OPEN_FULLMUTEX,
                             NULL);
    if (result != SQLITE_OK) {
        set_error(db, db->connection != NULL ? sqlite3_errmsg(db->connection) :
                  "unable to allocate SQLite connection");
        return fail_open(db, error_buffer, error_buffer_size,
                         "unable to open SQLite database");
    }
    (void)sqlite3_extended_result_codes(db->connection, 1);
    (void)sqlite3_busy_timeout(db->connection, 5000);

    /* A new database gets auto_vacuum=INCREMENTAL (so retention can
     * give space back without VACUUM). On an existing database with tables
     * SQLite ignores the setting, so its file and mode stay unchanged. */
    if (execute_sql(db, "PRAGMA auto_vacuum=INCREMENTAL;") != 0 ||
        execute_sql(db, "PRAGMA journal_mode=WAL;") != 0 ||
        execute_sql(db, "PRAGMA synchronous=NORMAL;") != 0 ||
        execute_sql(db, "PRAGMA cache_size=-1024;") != 0 ||
        execute_sql(db, "PRAGMA temp_store=MEMORY;") != 0 ||
        execute_sql(db, "PRAGMA foreign_keys=ON;") != 0 ||
        execute_sql(db, schema_sql) != 0) {
        return fail_open(db, error_buffer, error_buffer_size,
                         "unable to initialize SQLite schema");
    }
    if (db_migrate(db->connection, migrate_error, sizeof(migrate_error)) != 0) {
        set_error(db, migrate_error);
        return fail_open(db, error_buffer, error_buffer_size,
                         "unable to migrate SQLite schema");
    }
    if (check_data_source(db, data_source) != 0) {
        return fail_open(db, error_buffer, error_buffer_size,
                         "database data source mismatch");
    }

    result = sqlite3_prepare_v2(db->connection, insert_sql, -1,
                                &db->insert_statement, NULL);
    if (result != SQLITE_OK) {
        set_error(db, sqlite3_errmsg(db->connection));
        return fail_open(db, error_buffer, error_buffer_size,
                         "unable to prepare SQLite insert");
    }
    result = sqlite3_prepare_v2(db->connection, energy_sql, -1,
                                &db->energy_statement, NULL);
    if (result != SQLITE_OK) {
        set_error(db, sqlite3_errmsg(db->connection));
        return fail_open(db, error_buffer, error_buffer_size,
                         "unable to prepare energy aggregate insert");
    }
    result = sqlite3_prepare_v2(db->connection, energy_total_sql, -1,
                                &db->energy_total_statement, NULL);
    if (result != SQLITE_OK) {
        set_error(db, sqlite3_errmsg(db->connection));
        return fail_open(db, error_buffer, error_buffer_size,
                         "unable to prepare persistent energy total");
    }
    result = sqlite3_prepare_v2(db->connection, raw_frame_sql, -1,
                                &db->raw_frame_statement, NULL);
    if (result != SQLITE_OK) {
        set_error(db, sqlite3_errmsg(db->connection));
        return fail_open(db, error_buffer, error_buffer_size,
                         "unable to prepare raw frame insert");
    }
    if (initialize_energy_state(db) != 0) {
        return fail_open(db, error_buffer, error_buffer_size,
                         "unable to initialize energy aggregates");
    }
    *out_db = db;
    return 0;
}

/*
 * Aggregation inside the current transaction, within a SAVEPOINT.
 * An error rolls back the aggregation only: samples of the same transaction
 * stay written and the rows return to aggregation in the next batch.
 */
static int aggregate_in_transaction(psu_db_t *db, int64_t max_rows,
                                    int64_t *processed, bool *more)
{
    char error[DB_ERROR_LENGTH];
    int64_t local_processed = 0;
    bool local_more = false;

    if (execute_sql(db, "SAVEPOINT psud_aggregate;") != 0) {
        (void)snprintf(db->aggregate_error, sizeof(db->aggregate_error), "%s",
                       db->last_error);
        return -1;
    }
    if (agg_catch_up(db->connection, max_rows, &local_processed, &local_more,
                     error, sizeof(error)) != 0) {
        (void)execute_sql(db, "ROLLBACK TO psud_aggregate;");
        (void)execute_sql(db, "RELEASE psud_aggregate;");
        (void)snprintf(db->aggregate_error, sizeof(db->aggregate_error), "%s",
                       error);
        return -1;
    }
    if (execute_sql(db, "RELEASE psud_aggregate;") != 0) {
        (void)snprintf(db->aggregate_error, sizeof(db->aggregate_error), "%s",
                       db->last_error);
        return -1;
    }
    db->aggregate_error[0] = '\0';
    if (processed != NULL) {
        *processed = local_processed;
    }
    if (more != NULL) {
        *more = local_more;
    }
    return 0;
}

int db_aggregate_step(psu_db_t *db, int64_t max_rows, int64_t *processed,
                      bool *more)
{
    int result;

    *processed = 0;
    *more = false;
    if (db == NULL) {
        return -1;
    }
    if (execute_sql(db, "BEGIN IMMEDIATE;") != 0) {
        (void)snprintf(db->aggregate_error, sizeof(db->aggregate_error), "%s",
                       db->last_error);
        return -1;
    }
    result = aggregate_in_transaction(db, max_rows, processed, more);
    if (execute_sql(db, "COMMIT;") != 0) {
        (void)execute_sql(db, "ROLLBACK;");
        *processed = 0;
        return -1;
    }
    return result;
}

int db_aggregate_status(psu_db_t *db, int64_t *upto_id, int64_t *max_id)
{
    if (db == NULL || agg_watermark(db->connection, upto_id) != 0 ||
        agg_max_telemetry_id(db->connection, max_id) != 0) {
        return -1;
    }
    return 0;
}

const char *db_aggregate_error(const psu_db_t *db)
{
    return db != NULL && db->aggregate_error[0] != '\0' ?
           db->aggregate_error : NULL;
}

int db_retention_step(psu_db_t *db, const retention_config_t *config,
                      int64_t now_utc, int64_t max_rows,
                      retention_counts_t *deleted, bool *more)
{
    char error[DB_ERROR_LENGTH];

    if (db == NULL) {
        return -1;
    }
    if (retention_step(db->connection, config, now_utc, max_rows, deleted, more,
                       error, sizeof(error)) != 0) {
        set_error(db, error);
        return -1;
    }
    return 0;
}

int db_vacuum_step(psu_db_t *db, bool *more)
{
    if (db == NULL) {
        return -1;
    }
    if (retention_vacuum_step(db->connection, RETENTION_VACUUM_PAGES, more) != 0) {
        set_error(db, sqlite3_errmsg(db->connection));
        return -1;
    }
    return 0;
}

static int bind_record(psu_db_t *db, const psu_telemetry_t *record,
                       uint32_t quality)
{
    sqlite3_stmt *statement = db->insert_statement;

    if (sqlite3_bind_int64(statement, 1, record->timestamp_utc) != SQLITE_OK ||
        sqlite3_bind_double(statement, 2, record->total_power_w) != SQLITE_OK ||
        sqlite3_bind_double(statement, 3, record->efficiency_percent) != SQLITE_OK ||
        sqlite3_bind_double(statement, 4, record->temperature_c) != SQLITE_OK ||
        sqlite3_bind_double(statement, 5, record->voltage_12v) != SQLITE_OK ||
        sqlite3_bind_double(statement, 6, record->current_12v) != SQLITE_OK ||
        sqlite3_bind_double(statement, 7, record->voltage_5v) != SQLITE_OK ||
        sqlite3_bind_double(statement, 8, record->current_5v) != SQLITE_OK ||
        sqlite3_bind_double(statement, 9, record->voltage_3v3) != SQLITE_OK ||
        sqlite3_bind_double(statement, 10, record->current_3v3) != SQLITE_OK ||
        sqlite3_bind_double(statement, 11, record->fan_rpm) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 12, (sqlite3_int64)quality) != SQLITE_OK) {
        set_error(db, sqlite3_errmsg(db->connection));
        return -1;
    }
    return 0;
}

int db_insert_samples(psu_db_t *db, const psud_sample_t *records,
                      size_t capacity, size_t head, size_t count)
{
    psu_telemetry_t previous;
    int previous_valid;
    size_t index;

    if (db == NULL || records == NULL || capacity == 0u || head >= capacity ||
        count > capacity) {
        return -1;
    }
    if (count == 0u) {
        return 0;
    }
    if (execute_sql(db, "BEGIN IMMEDIATE;") != 0) {
        return -1;
    }
    previous = db->previous_record;
    previous_valid = db->previous_record_valid;

    for (index = 0u; index < count; ++index) {
        const psud_sample_t *sample = &records[(head + index) % capacity];
        const psu_telemetry_t *record = &sample->telemetry;
        int step_result;

        (void)sqlite3_reset(db->insert_statement);
        (void)sqlite3_clear_bindings(db->insert_statement);
        if (bind_record(db, record, sample->quality) != 0) {
            (void)execute_sql(db, "ROLLBACK;");
            return -1;
        }
        step_result = sqlite3_step(db->insert_statement);
        if (step_result != SQLITE_DONE) {
            set_error(db, sqlite3_errmsg(db->connection));
            (void)execute_sql(db, "ROLLBACK;");
            return -1;
        }
        if ((sample->quality & PSU_QUALITY_HARD_MASK) != 0u) {
            /* Stored with a flag but excluded from energy. */
            continue;
        }
        if (previous_valid == 0) {
            previous = *record;
            previous_valid = 1;
        } else if (record->timestamp_utc > previous.timestamp_utc) {
            int energy_result = energy_integrate_pair(
                &previous, record, db->maximum_gap_seconds,
                upsert_energy_delta, db);

            if (energy_result == ENERGY_PAIR_ERROR) {
                (void)execute_sql(db, "ROLLBACK;");
                return -1;
            }
            previous = *record;
        }
    }
    (void)aggregate_in_transaction(db, AGG_FLUSH_MAX_ROWS, NULL, NULL);
    if (execute_sql(db, "COMMIT;") != 0) {
        (void)execute_sql(db, "ROLLBACK;");
        return -1;
    }
    db->previous_record = previous;
    db->previous_record_valid = previous_valid;
    return 0;
}

int db_insert_ring(psu_db_t *db, const psu_telemetry_t *records,
                   size_t capacity, size_t head, size_t count)
{
    psud_sample_t *samples;
    size_t index;
    int result;

    if (db == NULL || records == NULL || capacity == 0u || head >= capacity ||
        count > capacity) {
        return -1;
    }
    if (count == 0u) {
        return 0;
    }
    samples = calloc(count, sizeof(*samples));
    if (samples == NULL) {
        set_error(db, "out of memory");
        return -1;
    }
    for (index = 0u; index < count; ++index) {
        samples[index].telemetry = records[(head + index) % capacity];
        samples[index].quality = PSU_QUALITY_OK;
    }
    result = db_insert_samples(db, samples, count, 0u, count);
    free(samples);
    return result;
}

int db_insert_raw_frames(psu_db_t *db, const capture_record_t *records,
                         size_t count)
{
    sqlite3_stmt *statement;
    strbuf_t decoded;
    size_t index;

    if (db == NULL || (records == NULL && count > 0u)) {
        return -1;
    }
    if (count == 0u) {
        return 0;
    }
    if (execute_sql(db, "BEGIN IMMEDIATE;") != 0) {
        return -1;
    }
    statement = db->raw_frame_statement;
    strbuf_init(&decoded, 4096u);
    for (index = 0u; index < count; ++index) {
        char hex[PSU_FRAME_LENGTH * 2u + 1u];

        capture_frame_hex(&records[index], hex, sizeof(hex));
        strbuf_reset(&decoded);
        if (capture_decoded_json(&records[index], &decoded) != 0) {
            set_error(db, "unable to format decoded frame");
            goto fail;
        }
        (void)sqlite3_reset(statement);
        (void)sqlite3_clear_bindings(statement);
        if (sqlite3_bind_int64(statement, 1, records[index].timestamp_utc) != SQLITE_OK ||
            sqlite3_bind_text(statement, 2,
                              records[index].kind == CAPTURE_HANDSHAKE ?
                              "handshake" : "telemetry", -1, SQLITE_STATIC) != SQLITE_OK ||
            sqlite3_bind_int(statement, 3, records[index].result) != SQLITE_OK ||
            sqlite3_bind_int64(statement, 4,
                               (sqlite3_int64)records[index].quality) != SQLITE_OK ||
            sqlite3_bind_text(statement, 5, hex, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
            (strcmp(decoded.data, "null") == 0 ?
             sqlite3_bind_null(statement, 6) :
             sqlite3_bind_text(statement, 6, decoded.data, (int)decoded.length,
                               SQLITE_TRANSIENT)) != SQLITE_OK ||
            sqlite3_step(statement) != SQLITE_DONE) {
            set_error(db, sqlite3_errmsg(db->connection));
            goto fail;
        }
    }
    strbuf_free(&decoded);
    if (execute_sql(db, "COMMIT;") != 0) {
        (void)execute_sql(db, "ROLLBACK;");
        return -1;
    }
    return 0;

fail:
    strbuf_free(&decoded);
    (void)execute_sql(db, "ROLLBACK;");
    return -1;
}

int db_insert_diagnostic(psu_db_t *db, int64_t timestamp_utc,
                         const char *overall, const char *report_json)
{
    sqlite3_stmt *statement = NULL;
    int result;

    if (db == NULL || overall == NULL || report_json == NULL) {
        return -1;
    }
    if (sqlite3_prepare_v2(db->connection,
                           "INSERT INTO diagnostics(timestamp_utc,overall,report_json) "
                           "VALUES(?,?,?);", -1, &statement, NULL) != SQLITE_OK) {
        set_error(db, sqlite3_errmsg(db->connection));
        return -1;
    }
    result = sqlite3_bind_int64(statement, 1, timestamp_utc);
    if (result == SQLITE_OK) {
        result = sqlite3_bind_text(statement, 2, overall, -1, SQLITE_STATIC);
    }
    if (result == SQLITE_OK) {
        result = sqlite3_bind_text(statement, 3, report_json, -1, SQLITE_STATIC);
    }
    if (result == SQLITE_OK) {
        result = sqlite3_step(statement) == SQLITE_DONE ? SQLITE_OK : SQLITE_ERROR;
    }
    if (result != SQLITE_OK) {
        set_error(db, sqlite3_errmsg(db->connection));
    }
    (void)sqlite3_finalize(statement);
    return result == SQLITE_OK ? 0 : -1;
}

int db_events_prepare(psu_db_t *db, int64_t now_utc, events_startup_t *out)
{
    char error[DB_ERROR_LENGTH];

    if (db == NULL || out == NULL) {
        return -1;
    }
    if (events_db_prepare(db->connection, now_utc, out, error, sizeof(error)) != 0) {
        set_error(db, error);
        return -1;
    }
    return 0;
}

int db_events_write(psu_db_t *db, const event_record_t *records, size_t count)
{
    char error[DB_ERROR_LENGTH];

    if (db == NULL || (records == NULL && count > 0u)) {
        return -1;
    }
    if (events_db_write(db->connection, records, count, error, sizeof(error)) != 0) {
        set_error(db, error);
        return -1;
    }
    return 0;
}

const char *db_error(const psu_db_t *db)
{
    if (db == NULL || db->last_error[0] == '\0') {
        return "unknown database error";
    }
    return db->last_error;
}

void db_close(psu_db_t *db)
{
    if (db == NULL) {
        return;
    }
    if (db->insert_statement != NULL) {
        (void)sqlite3_finalize(db->insert_statement);
    }
    if (db->energy_statement != NULL) {
        (void)sqlite3_finalize(db->energy_statement);
    }
    if (db->energy_total_statement != NULL) {
        (void)sqlite3_finalize(db->energy_total_statement);
    }
    if (db->raw_frame_statement != NULL) {
        (void)sqlite3_finalize(db->raw_frame_statement);
    }
    if (db->connection != NULL) {
        (void)sqlite3_close(db->connection);
    }
    free(db);
}
