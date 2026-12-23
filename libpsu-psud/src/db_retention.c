#include "db_retention.h"

#include "aggregate.h"

#include <stdio.h>
#include <string.h>

const char *const retention_table_names[RET_TABLE_COUNT] = {
    "telemetry", "agg_minute", "agg_hour", "diagnostics", "raw_frames"
};

/* Queries: ?1 time limit, ?2 agg_upto_id (telemetry only), ?3 limit. */
static const char *const delete_sql[RET_TABLE_COUNT] = {
    "DELETE FROM telemetry WHERE id IN (SELECT id FROM telemetry "
    "WHERE timestamp_utc<?1 AND id<=?2 ORDER BY timestamp_utc LIMIT ?3);",
    "DELETE FROM agg_minute WHERE bucket_start_utc IN (SELECT bucket_start_utc "
    "FROM agg_minute WHERE bucket_start_utc<?1 ORDER BY 1 LIMIT ?3);",
    "DELETE FROM agg_hour WHERE bucket_start_utc IN (SELECT bucket_start_utc "
    "FROM agg_hour WHERE bucket_start_utc<?1 ORDER BY 1 LIMIT ?3);",
    "DELETE FROM diagnostics WHERE id IN (SELECT id FROM diagnostics "
    "WHERE timestamp_utc<?1 ORDER BY timestamp_utc LIMIT ?3);",
    "DELETE FROM raw_frames WHERE id IN (SELECT id FROM raw_frames "
    "WHERE timestamp_utc<?1 ORDER BY timestamp_utc LIMIT ?3);"
};

/*
 * Raw samples: an estimate from the id range (id of the last sample before
 * the limit, no further than agg_upto_id, minus the smallest id), because an
 * exact COUNT(*) over tens of millions of rows would block the API for
 * seconds. The result is exact when ids grow with time without holes (that is
 * how psud writes and retention deletes); it deviates only after a clock step back.
 */
static const char *const count_sql[RET_TABLE_COUNT] = {
    "SELECT COALESCE(MAX(0,MIN((SELECT id FROM telemetry WHERE timestamp_utc<?1 "
    "ORDER BY timestamp_utc DESC LIMIT 1),?2)-(SELECT MIN(id) FROM telemetry)+1),0);",
    "SELECT COUNT(*) FROM agg_minute WHERE bucket_start_utc<?1;",
    "SELECT COUNT(*) FROM agg_hour WHERE bucket_start_utc<?1;",
    "SELECT COUNT(*) FROM diagnostics WHERE timestamp_utc<?1;",
    "SELECT COUNT(*) FROM raw_frames WHERE timestamp_utc<?1;"
};

static void set_error(char *buffer, size_t size, const char *message)
{
    if (buffer != NULL && size > 0u) {
        (void)snprintf(buffer, size, "%s", message != NULL ? message :
                       "retention error");
    }
}

bool retention_enabled(const retention_config_t *config)
{
    return config != NULL &&
           (config->raw_days > 0u || config->minute_days > 0u ||
            config->hour_days > 0u || config->debug_days > 0u);
}

int64_t retention_cutoff(const retention_config_t *config, retention_table_t table,
                         int64_t now_utc)
{
    unsigned int days = 0u;
    int64_t bucket = 0;
    int64_t cutoff;

    if (config == NULL) {
        return 0;
    }
    switch (table) {
    case RET_TELEMETRY:
        days = config->raw_days;
        break;
    case RET_AGG_MINUTE:
        days = config->minute_days;
        bucket = AGG_MINUTE_SECONDS;
        break;
    case RET_AGG_HOUR:
        days = config->hour_days;
        bucket = AGG_HOUR_SECONDS;
        break;
    case RET_DIAGNOSTICS:
    case RET_RAW_FRAMES:
        days = config->debug_days;
        break;
    default:
        return 0;
    }
    if (days == 0u) {
        return 0;
    }
    cutoff = now_utc - (int64_t)days * 86400;
    /* An aggregate bucket is deleted only when all of it is older than
     * the limit: start + length <= limit. */
    if (bucket > 0) {
        cutoff = cutoff - bucket + 1;
    }
    return cutoff > 0 ? cutoff : 0;
}

static int bind_common(sqlite3_stmt *statement, int64_t cutoff, int64_t upto,
                       int64_t limit)
{
    int index;

    /* Not every query has all parameters; unused ones are skipped. */
    for (index = 1; index <= sqlite3_bind_parameter_count(statement); ++index) {
        const char *name = sqlite3_bind_parameter_name(statement, index);
        int64_t value = cutoff;

        if (name != NULL && strcmp(name, "?2") == 0) {
            value = upto;
        } else if (name != NULL && strcmp(name, "?3") == 0) {
            value = limit;
        }
        if (sqlite3_bind_int64(statement, index, value) != SQLITE_OK) {
            return -1;
        }
    }
    return 0;
}

int retention_preview(sqlite3 *connection, const retention_config_t *config,
                      int64_t now_utc, retention_counts_t *out)
{
    int64_t upto = 0;
    int table;

    memset(out, 0, sizeof(*out));
    if (agg_watermark(connection, &upto) != 0) {
        return -1;
    }
    for (table = 0; table < RET_TABLE_COUNT; ++table) {
        int64_t cutoff = retention_cutoff(config, (retention_table_t)table, now_utc);
        sqlite3_stmt *statement = NULL;
        int result;

        if (cutoff <= 0) {
            continue;
        }
        if (sqlite3_prepare_v2(connection, count_sql[table], -1, &statement,
                               NULL) != SQLITE_OK ||
            bind_common(statement, cutoff, upto, 0) != 0) {
            (void)sqlite3_finalize(statement);
            return -1;
        }
        result = sqlite3_step(statement);
        if (result == SQLITE_ROW) {
            out->rows[table] = (int64_t)sqlite3_column_int64(statement, 0);
        }
        (void)sqlite3_finalize(statement);
        if (result != SQLITE_ROW) {
            return -1;
        }
    }
    return 0;
}

int retention_step(sqlite3 *connection, const retention_config_t *config,
                   int64_t now_utc, int64_t max_rows, retention_counts_t *deleted,
                   bool *more, char *error_buffer, size_t error_size)
{
    int64_t upto = 0;
    int64_t budget = max_rows;
    int table;

    memset(deleted, 0, sizeof(*deleted));
    *more = false;
    if (!retention_enabled(config) || max_rows <= 0) {
        return 0;
    }
    if (sqlite3_exec(connection, "BEGIN IMMEDIATE;", NULL, NULL, NULL) != SQLITE_OK) {
        set_error(error_buffer, error_size, sqlite3_errmsg(connection));
        return -1;
    }
    if (agg_watermark(connection, &upto) != 0) {
        goto fail;
    }
    for (table = 0; table < RET_TABLE_COUNT; ++table) {
        int64_t cutoff = retention_cutoff(config, (retention_table_t)table, now_utc);
        sqlite3_stmt *statement = NULL;
        int64_t limit = budget;
        int changes;

        if (cutoff <= 0) {
            continue;
        }
        if (budget <= 0) {
            *more = true;
            break;
        }
        if (sqlite3_prepare_v2(connection, delete_sql[table], -1, &statement,
                               NULL) != SQLITE_OK ||
            bind_common(statement, cutoff, upto, budget) != 0 ||
            sqlite3_step(statement) != SQLITE_DONE) {
            (void)sqlite3_finalize(statement);
            goto fail;
        }
        (void)sqlite3_finalize(statement);
        changes = sqlite3_changes(connection);
        deleted->rows[table] = changes;
        budget -= changes;
        if ((int64_t)changes >= limit) {
            *more = true; /* a full batch: more rows may remain */
        }
    }
    if (sqlite3_exec(connection, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK) {
        goto fail;
    }
    return 0;

fail:
    set_error(error_buffer, error_size, sqlite3_errmsg(connection));
    (void)sqlite3_exec(connection, "ROLLBACK;", NULL, NULL, NULL);
    memset(deleted, 0, sizeof(*deleted));
    return -1;
}

int retention_auto_vacuum_mode(sqlite3 *connection)
{
    sqlite3_stmt *statement = NULL;
    int mode = -1;

    if (sqlite3_prepare_v2(connection, "PRAGMA auto_vacuum;", -1, &statement,
                           NULL) == SQLITE_OK &&
        sqlite3_step(statement) == SQLITE_ROW) {
        mode = sqlite3_column_int(statement, 0);
    }
    (void)sqlite3_finalize(statement);
    return mode;
}

static int freelist_count(sqlite3 *connection, int64_t *count)
{
    sqlite3_stmt *statement = NULL;
    int result = -1;

    if (sqlite3_prepare_v2(connection, "PRAGMA freelist_count;", -1, &statement,
                           NULL) == SQLITE_OK &&
        sqlite3_step(statement) == SQLITE_ROW) {
        *count = (int64_t)sqlite3_column_int64(statement, 0);
        result = 0;
    }
    (void)sqlite3_finalize(statement);
    return result;
}

int retention_vacuum_step(sqlite3 *connection, int pages, bool *more)
{
    char sql[64];
    int64_t remaining = 0;

    *more = false;
    if (retention_auto_vacuum_mode(connection) != 2) {
        return 0;
    }
    (void)snprintf(sql, sizeof(sql), "PRAGMA incremental_vacuum(%d);", pages);
    if (sqlite3_exec(connection, sql, NULL, NULL, NULL) != SQLITE_OK ||
        freelist_count(connection, &remaining) != 0) {
        return -1;
    }
    *more = remaining > 0;
    return 0;
}
