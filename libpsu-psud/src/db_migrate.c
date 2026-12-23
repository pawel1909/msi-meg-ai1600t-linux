#include "db_migrate.h"

#include "aggregate.h"

#include <stdio.h>
#include <string.h>

static const char *const migration_1_tables =
    "CREATE TABLE IF NOT EXISTS psud_meta ("
    "key TEXT PRIMARY KEY,"
    "value TEXT NOT NULL"
    ");"
    "CREATE TABLE IF NOT EXISTS raw_frames ("
    "id INTEGER PRIMARY KEY,"
    "timestamp_utc INTEGER NOT NULL,"
    "kind TEXT NOT NULL,"
    "result_code INTEGER NOT NULL,"
    "quality INTEGER NOT NULL,"
    "frame_hex TEXT NOT NULL,"
    "decoded_json TEXT"
    ");"
    "CREATE INDEX IF NOT EXISTS raw_frames_timestamp_idx "
    "ON raw_frames(timestamp_utc);";

/* Diagnostic reports (writer: main psud thread). */
static const char *const migration_2_tables =
    "CREATE TABLE IF NOT EXISTS diagnostics ("
    "id INTEGER PRIMARY KEY,"
    "timestamp_utc INTEGER NOT NULL,"
    "overall TEXT NOT NULL,"
    "report_json TEXT NOT NULL"
    ");"
    "CREATE INDEX IF NOT EXISTS diagnostics_timestamp_idx "
    "ON diagnostics(timestamp_utc);";

/* Events and anomalies (writer: main psud thread). end_utc NULL =
 * active event; acknowledged_utc is reserved for a future
 * acknowledgement feature. */
static const char *const migration_4_tables =
    "CREATE TABLE IF NOT EXISTS events ("
    "id INTEGER PRIMARY KEY,"
    "start_utc INTEGER NOT NULL,"
    "end_utc INTEGER,"
    "type TEXT NOT NULL,"
    "rule TEXT NOT NULL,"
    "parameter TEXT,"
    "level TEXT NOT NULL,"
    "value REAL,"
    "threshold REAL,"
    "occurrences INTEGER NOT NULL DEFAULT 1,"
    "acknowledged_utc INTEGER,"
    "description TEXT NOT NULL,"
    "updated_utc INTEGER NOT NULL"
    ");"
    "CREATE INDEX IF NOT EXISTS events_start_idx ON events(start_utc);"
    "CREATE INDEX IF NOT EXISTS events_active_idx ON events(end_utc) "
    "WHERE end_utc IS NULL;";

/* Measurement sessions (writer: API thread over a separate connection, only
 * this table; api_sessions.c). stop_utc NULL = active session; the
 * sessions_one_active index allows at most one active session even with
 * concurrent writes (enforced by SQLite). */
static const char *const migration_5_tables =
    "CREATE TABLE IF NOT EXISTS sessions ("
    "id INTEGER PRIMARY KEY,"
    "profile TEXT NOT NULL,"
    "name TEXT NOT NULL DEFAULT '',"
    "note TEXT NOT NULL DEFAULT '',"
    "start_utc INTEGER NOT NULL,"
    "stop_utc INTEGER,"
    "source TEXT NOT NULL,"
    "start_client TEXT NOT NULL,"
    "stop_client TEXT,"
    "updated_utc INTEGER NOT NULL"
    ");"
    "CREATE INDEX IF NOT EXISTS sessions_start_idx ON sessions(start_utc);"
    "CREATE UNIQUE INDEX IF NOT EXISTS sessions_one_active "
    "ON sessions(ifnull(stop_utc,0)) WHERE stop_utc IS NULL;";

static void set_error(char *buffer, size_t size, const char *message)
{
    if (buffer != NULL && size > 0u) {
        (void)snprintf(buffer, size, "%s", message);
    }
}

int db_schema_version(sqlite3 *connection, int *out_version)
{
    sqlite3_stmt *statement = NULL;
    int result = sqlite3_prepare_v2(connection, "PRAGMA user_version;", -1,
                                    &statement, NULL);

    if (result != SQLITE_OK) {
        return -1;
    }
    result = sqlite3_step(statement);
    if (result != SQLITE_ROW) {
        (void)sqlite3_finalize(statement);
        return -1;
    }
    *out_version = sqlite3_column_int(statement, 0);
    (void)sqlite3_finalize(statement);
    return 0;
}

int db_column_exists(sqlite3 *connection, const char *table,
                     const char *column)
{
    char sql[128];
    sqlite3_stmt *statement = NULL;
    int found = 0;
    int result;

    if (snprintf(sql, sizeof(sql), "PRAGMA table_info(%s);", table) >=
        (int)sizeof(sql)) {
        return -1;
    }
    if (sqlite3_prepare_v2(connection, sql, -1, &statement, NULL) != SQLITE_OK) {
        return -1;
    }
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        const unsigned char *name = sqlite3_column_text(statement, 1);

        if (name != NULL && strcmp((const char *)name, column) == 0) {
            found = 1;
        }
    }
    (void)sqlite3_finalize(statement);
    return result == SQLITE_DONE ? found : -1;
}

static int execute(sqlite3 *connection, const char *sql, char *error_buffer,
                   size_t error_size)
{
    char *message = NULL;

    if (sqlite3_exec(connection, sql, NULL, NULL, &message) != SQLITE_OK) {
        set_error(error_buffer, error_size,
                  message != NULL ? message : sqlite3_errmsg(connection));
        sqlite3_free(message);
        return -1;
    }
    return 0;
}

static int migrate_to_1(sqlite3 *connection, char *error_buffer,
                        size_t error_size)
{
    int has_quality = db_column_exists(connection, "telemetry", "quality");

    if (has_quality < 0) {
        set_error(error_buffer, error_size, "unable to inspect telemetry table");
        return -1;
    }
    if (has_quality == 0 &&
        execute(connection,
                "ALTER TABLE telemetry ADD COLUMN quality INTEGER NOT NULL DEFAULT 0;",
                error_buffer, error_size) != 0) {
        return -1;
    }
    return execute(connection, migration_1_tables, error_buffer, error_size);
}

int db_migrate(sqlite3 *connection, char *error_buffer, size_t error_size)
{
    int version = 0;
    char pragma[40];

    if (db_schema_version(connection, &version) != 0) {
        set_error(error_buffer, error_size, "unable to read schema version");
        return -1;
    }
    if (version >= DB_SCHEMA_VERSION) {
        /* A newer database (future version) is accepted too: migrations are
         * additive, so this psud version ignores unknown tables. */
        return 0;
    }
    if (execute(connection, "BEGIN IMMEDIATE;", error_buffer, error_size) != 0) {
        return -1;
    }
    /* All missing steps in one transaction: the database is either at the
     * latest version or unchanged. */
    (void)snprintf(pragma, sizeof(pragma), "PRAGMA user_version=%d;",
                   DB_SCHEMA_VERSION);
    if ((version < 1 && migrate_to_1(connection, error_buffer, error_size) != 0) ||
        (version < 2 &&
         execute(connection, migration_2_tables, error_buffer, error_size) != 0) ||
        (version < 3 &&
         execute(connection, agg_schema_sql, error_buffer, error_size) != 0) ||
        (version < 4 &&
         execute(connection, migration_4_tables, error_buffer, error_size) != 0) ||
        (version < 5 &&
         execute(connection, migration_5_tables, error_buffer, error_size) != 0) ||
        execute(connection, pragma, error_buffer, error_size) != 0 ||
        execute(connection, "COMMIT;", error_buffer, error_size) != 0) {
        (void)sqlite3_exec(connection, "ROLLBACK;", NULL, NULL, NULL);
        return -1;
    }
    return 0;
}
