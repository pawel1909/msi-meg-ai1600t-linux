/*
 * Event storage. Description: db_events.h.
 */
#include "db_events.h"

#include <stdio.h>
#include <string.h>

static void set_error(char *buffer, size_t size, const char *message)
{
    if (buffer != NULL && size > 0u) {
        (void)snprintf(buffer, size, "%s", message);
    }
}

static int query_i64(sqlite3 *connection, const char *sql, int64_t *out,
                     bool *found)
{
    sqlite3_stmt *statement = NULL;
    int result;

    *found = false;
    if (sqlite3_prepare_v2(connection, sql, -1, &statement, NULL) != SQLITE_OK) {
        return -1;
    }
    result = sqlite3_step(statement);
    if (result == SQLITE_ROW && sqlite3_column_type(statement, 0) != SQLITE_NULL) {
        *out = sqlite3_column_int64(statement, 0);
        *found = true;
    }
    (void)sqlite3_finalize(statement);
    return result == SQLITE_ROW || result == SQLITE_DONE ? 0 : -1;
}

int events_db_prepare(sqlite3 *connection, int64_t now_utc, events_startup_t *out,
                      char *error, size_t error_size)
{
    sqlite3_stmt *statement = NULL;
    int64_t value = 0;
    bool found = false;
    int result;

    memset(out, 0, sizeof(*out));
    out->next_id = 1;
    if (sqlite3_exec(connection, "BEGIN IMMEDIATE;", NULL, NULL, NULL) != SQLITE_OK) {
        set_error(error, error_size, sqlite3_errmsg(connection));
        return -1;
    }
    if (query_i64(connection, "SELECT MAX(id) FROM events;", &value, &found) != 0) {
        goto failure;
    }
    if (found) {
        out->next_id = value + 1;
    }
    if (query_i64(connection, "SELECT MAX(timestamp_utc) FROM telemetry;", &value,
                  &found) != 0) {
        goto failure;
    }
    out->has_last_sample = found;
    out->last_sample_utc = found ? value : 0;
    /* Previous run: the last service event (start/stop). */
    if (sqlite3_prepare_v2(connection,
                           "SELECT rule FROM events WHERE type='service' AND rule IN "
                           "('service_start','service_stop') ORDER BY id DESC LIMIT 1;",
                           -1, &statement, NULL) != SQLITE_OK) {
        goto failure;
    }
    result = sqlite3_step(statement);
    if (result == SQLITE_ROW) {
        const unsigned char *rule = sqlite3_column_text(statement, 0);

        out->previous_unclean = rule != NULL &&
                                strcmp((const char *)rule, "service_start") == 0;
    } else if (result != SQLITE_DONE) {
        goto failure;
    }
    (void)sqlite3_finalize(statement);
    statement = NULL;

    if (sqlite3_prepare_v2(connection,
                           "UPDATE events SET end_utc=MAX(start_utc,?1),updated_utc=?2,"
                           "description=description||' [ended: psud was not running]' "
                           "WHERE end_utc IS NULL;", -1, &statement, NULL) != SQLITE_OK) {
        goto failure;
    }
    (void)sqlite3_bind_int64(statement, 1, out->has_last_sample ? out->last_sample_utc :
                             now_utc);
    (void)sqlite3_bind_int64(statement, 2, now_utc);
    if (sqlite3_step(statement) != SQLITE_DONE) {
        goto failure;
    }
    out->stale_closed = sqlite3_changes(connection);
    (void)sqlite3_finalize(statement);
    statement = NULL;
    if (sqlite3_exec(connection, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK) {
        goto failure;
    }
    return 0;

failure:
    set_error(error, error_size, sqlite3_errmsg(connection));
    if (statement != NULL) {
        (void)sqlite3_finalize(statement);
    }
    (void)sqlite3_exec(connection, "ROLLBACK;", NULL, NULL, NULL);
    return -1;
}

static const char upsert_sql[] =
    "INSERT INTO events(id,start_utc,end_utc,type,rule,parameter,level,value,"
    "threshold,occurrences,description,updated_utc) "
    "VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12) "
    "ON CONFLICT(id) DO UPDATE SET start_utc=excluded.start_utc,"
    "end_utc=excluded.end_utc,level=excluded.level,value=excluded.value,"
    "threshold=excluded.threshold,occurrences=excluded.occurrences,"
    "description=excluded.description,updated_utc=excluded.updated_utc;";

int events_db_write(sqlite3 *connection, const event_record_t *records,
                    size_t count, char *error, size_t error_size)
{
    sqlite3_stmt *statement = NULL;
    size_t index;

    if (count == 0u) {
        return 0;
    }
    if (sqlite3_exec(connection, "BEGIN IMMEDIATE;", NULL, NULL, NULL) != SQLITE_OK) {
        set_error(error, error_size, sqlite3_errmsg(connection));
        return -1;
    }
    if (sqlite3_prepare_v2(connection, upsert_sql, -1, &statement, NULL) != SQLITE_OK) {
        goto failure;
    }
    for (index = 0u; index < count; ++index) {
        const event_record_t *record = &records[index];
        int result = SQLITE_OK;

        (void)sqlite3_reset(statement);
        (void)sqlite3_clear_bindings(statement);
        result |= sqlite3_bind_int64(statement, 1, record->id);
        result |= sqlite3_bind_int64(statement, 2, record->start_utc);
        result |= record->active ? sqlite3_bind_null(statement, 3) :
                  sqlite3_bind_int64(statement, 3, record->end_utc);
        result |= sqlite3_bind_text(statement, 4, event_type_name(record->type), -1,
                                    SQLITE_STATIC);
        result |= sqlite3_bind_text(statement, 5, record->rule, -1, SQLITE_STATIC);
        result |= record->parameter[0] != '\0' ?
                  sqlite3_bind_text(statement, 6, record->parameter, -1, SQLITE_STATIC) :
                  sqlite3_bind_null(statement, 6);
        result |= sqlite3_bind_text(statement, 7, event_level_name(record->level), -1,
                                    SQLITE_STATIC);
        result |= record->has_value ? sqlite3_bind_double(statement, 8, record->value) :
                  sqlite3_bind_null(statement, 8);
        result |= record->has_threshold ?
                  sqlite3_bind_double(statement, 9, record->threshold) :
                  sqlite3_bind_null(statement, 9);
        result |= sqlite3_bind_int64(statement, 10, record->occurrences);
        result |= sqlite3_bind_text(statement, 11, record->description, -1,
                                    SQLITE_STATIC);
        result |= sqlite3_bind_int64(statement, 12, record->updated_utc);
        if (result != SQLITE_OK || sqlite3_step(statement) != SQLITE_DONE) {
            goto failure;
        }
    }
    (void)sqlite3_finalize(statement);
    statement = NULL;
    if (sqlite3_exec(connection, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK) {
        goto failure;
    }
    return 0;

failure:
    set_error(error, error_size, sqlite3_errmsg(connection));
    if (statement != NULL) {
        (void)sqlite3_finalize(statement);
    }
    (void)sqlite3_exec(connection, "ROLLBACK;", NULL, NULL, NULL);
    return -1;
}
