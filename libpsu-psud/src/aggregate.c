#include "aggregate.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

const char *const agg_field_names[AGG_FIELD_COUNT] = {
    "total_power_w", "efficiency_percent", "temperature_c",
    "voltage_12v", "current_12v", "voltage_5v", "current_5v",
    "voltage_3v3", "current_3v3", "fan_rpm"
};

#define AGG_COLUMNS(f)                                                     \
    f "_min REAL," f "_sum REAL NOT NULL DEFAULT 0," f "_max REAL,"

#define AGG_TABLE(name)                                                    \
    "CREATE TABLE IF NOT EXISTS " name " ("                                \
    "bucket_start_utc INTEGER PRIMARY KEY,"                                \
    "sample_count INTEGER NOT NULL,"                                       \
    "flagged_count INTEGER NOT NULL,"                                      \
    "warning_count INTEGER NOT NULL,"                                      \
    AGG_COLUMNS("total_power_w") AGG_COLUMNS("efficiency_percent")         \
    AGG_COLUMNS("temperature_c") AGG_COLUMNS("voltage_12v")                \
    AGG_COLUMNS("current_12v") AGG_COLUMNS("voltage_5v")                   \
    AGG_COLUMNS("current_5v") AGG_COLUMNS("voltage_3v3")                   \
    AGG_COLUMNS("current_3v3")                                             \
    "fan_rpm_min REAL,fan_rpm_sum REAL NOT NULL DEFAULT 0,fan_rpm_max REAL"\
    ");"

const char *const agg_schema_sql =
    AGG_TABLE("agg_minute")
    AGG_TABLE("agg_hour");

/* A sample without a hard flag (like DB_HARD_QUALITY_FILTER in db.c). */
#define AGG_VALID "(quality & 11)=0"

int agg_field_index(const char *name, size_t length)
{
    int index;

    for (index = 0; index < AGG_FIELD_COUNT; ++index) {
        if (strlen(agg_field_names[index]) == length &&
            strncmp(agg_field_names[index], name, length) == 0) {
            return index;
        }
    }
    return -1;
}

static void set_error(char *buffer, size_t size, const char *message)
{
    if (buffer != NULL && size > 0u) {
        (void)snprintf(buffer, size, "%s", message != NULL ? message :
                       "aggregate error");
    }
}

static int append(char *buffer, size_t size, size_t *used, const char *format,
                  const char *a, const char *b, const char *c)
{
    int length = snprintf(buffer + *used, size - *used, format, a, b, c);

    if (length < 0 || (size_t)length >= size - *used) {
        return -1;
    }
    *used += (size_t)length;
    return 0;
}

/*
 * INSERT ... SELECT ... GROUP BY bucket ... ON CONFLICT DO UPDATE:
 * merges the batch into an existing bucket row (sums, min, max).
 */
static int build_upsert(char *sql, size_t size, const char *table,
                        int bucket_seconds)
{
    char bucket[16];
    size_t used = 0u;
    int index;

    (void)snprintf(bucket, sizeof(bucket), "%d", bucket_seconds);
    if (append(sql, size, &used,
               "INSERT INTO %s(bucket_start_utc,sample_count,flagged_count,"
               "warning_count", table, "", "") != 0) {
        return -1;
    }
    for (index = 0; index < AGG_FIELD_COUNT; ++index) {
        const char *f = agg_field_names[index];

        if (append(sql, size, &used, ",%s_min,%s_sum,%s_max", f, f, f) != 0) {
            return -1;
        }
    }
    if (append(sql, size, &used,
               ") SELECT timestamp_utc-(timestamp_utc%%%s),COUNT(*),"
               "SUM((quality & 11)!=0),SUM((quality & 4)!=0)",
               bucket, "", "") != 0) {
        return -1;
    }
    for (index = 0; index < AGG_FIELD_COUNT; ++index) {
        const char *f = agg_field_names[index];

        if (append(sql, size, &used,
                   ",MIN(CASE WHEN " AGG_VALID " THEN %s END)"
                   ",TOTAL(CASE WHEN " AGG_VALID " THEN %s END)"
                   ",MAX(CASE WHEN " AGG_VALID " THEN %s END)", f, f, f) != 0) {
            return -1;
        }
    }
    if (append(sql, size, &used,
               " FROM telemetry WHERE id>?1 AND id<=?2 GROUP BY 1 "
               "ON CONFLICT(bucket_start_utc) DO UPDATE SET "
               "sample_count=sample_count+excluded.sample_count,"
               "flagged_count=flagged_count+excluded.flagged_count,"
               "warning_count=warning_count+excluded.warning_count",
               "", "", "") != 0) {
        return -1;
    }
    for (index = 0; index < AGG_FIELD_COUNT; ++index) {
        const char *f = agg_field_names[index];

        if (append(sql, size, &used,
                   ",%s_sum=%s_sum+excluded.%s_sum", f, f, f) != 0 ||
            append(sql, size, &used,
                   ",%s_min=CASE WHEN %s_min IS NULL THEN excluded.%s_min ",
                   f, f, f) != 0 ||
            append(sql, size, &used,
                   "WHEN excluded.%s_min IS NULL THEN %s_min "
                   "ELSE MIN(%s_min,", f, f, f) != 0 ||
            append(sql, size, &used, "excluded.%s_min) END", f, "", "") != 0 ||
            append(sql, size, &used,
                   ",%s_max=CASE WHEN %s_max IS NULL THEN excluded.%s_max ",
                   f, f, f) != 0 ||
            append(sql, size, &used,
                   "WHEN excluded.%s_max IS NULL THEN %s_max "
                   "ELSE MAX(%s_max,", f, f, f) != 0 ||
            append(sql, size, &used, "excluded.%s_max) END", f, "", "") != 0) {
            return -1;
        }
    }
    return append(sql, size, &used, ";", "", "", "");
}

static int query_int64(sqlite3 *connection, const char *sql, int64_t bind,
                       int64_t *out, int *found)
{
    sqlite3_stmt *statement = NULL;
    int result;

    if (sqlite3_prepare_v2(connection, sql, -1, &statement, NULL) != SQLITE_OK) {
        return -1;
    }
    if (bind >= 0 && sqlite3_bind_int64(statement, 1, bind) != SQLITE_OK) {
        (void)sqlite3_finalize(statement);
        return -1;
    }
    result = sqlite3_step(statement);
    if (result == SQLITE_ROW) {
        if (found != NULL) {
            *found = sqlite3_column_type(statement, 0) != SQLITE_NULL;
        }
        *out = (int64_t)sqlite3_column_int64(statement, 0);
        result = SQLITE_DONE;
    } else if (result == SQLITE_DONE) {
        if (found != NULL) {
            *found = 0;
        }
        *out = 0;
    }
    (void)sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int agg_watermark(sqlite3 *connection, int64_t *upto_id)
{
    sqlite3_stmt *statement = NULL;
    int result;

    *upto_id = 0;
    if (sqlite3_prepare_v2(connection,
                           "SELECT value FROM psud_meta WHERE key='" AGG_META_KEY "';",
                           -1, &statement, NULL) != SQLITE_OK) {
        return -1;
    }
    result = sqlite3_step(statement);
    if (result == SQLITE_ROW) {
        *upto_id = (int64_t)sqlite3_column_int64(statement, 0);
        result = SQLITE_DONE;
    }
    (void)sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int agg_max_telemetry_id(sqlite3 *connection, int64_t *max_id)
{
    return query_int64(connection, "SELECT COALESCE(MAX(id),0) FROM telemetry;",
                       -1, max_id, NULL);
}

static int run_upsert(sqlite3 *connection, const char *table, int bucket_seconds,
                      int64_t from_id, int64_t to_id)
{
    char sql[16384];
    sqlite3_stmt *statement = NULL;
    int result;

    if (build_upsert(sql, sizeof(sql), table, bucket_seconds) != 0) {
        return -1;
    }
    if (sqlite3_prepare_v2(connection, sql, -1, &statement, NULL) != SQLITE_OK) {
        return -1;
    }
    result = sqlite3_bind_int64(statement, 1, from_id);
    if (result == SQLITE_OK) {
        result = sqlite3_bind_int64(statement, 2, to_id);
    }
    if (result == SQLITE_OK) {
        result = sqlite3_step(statement) == SQLITE_DONE ? SQLITE_OK : SQLITE_ERROR;
    }
    (void)sqlite3_finalize(statement);
    return result == SQLITE_OK ? 0 : -1;
}

int agg_catch_up(sqlite3 *connection, int64_t max_rows, int64_t *processed,
                 bool *more, char *error_buffer, size_t error_size)
{
    static const char upper_sql[] =
        "SELECT MAX(id),COUNT(*) FROM (SELECT id FROM telemetry WHERE id>?1 "
        "ORDER BY id LIMIT ?2);";
    sqlite3_stmt *statement = NULL;
    int64_t watermark = 0;
    int64_t upper = 0;
    int64_t count = 0;
    int64_t next = 0;
    int found = 0;
    int result;

    *processed = 0;
    *more = false;
    if (max_rows <= 0) {
        set_error(error_buffer, error_size, "invalid aggregate chunk size");
        return -1;
    }
    if (agg_watermark(connection, &watermark) != 0) {
        set_error(error_buffer, error_size, sqlite3_errmsg(connection));
        return -1;
    }
    if (sqlite3_prepare_v2(connection, upper_sql, -1, &statement, NULL) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 1, watermark) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 2, max_rows) != SQLITE_OK) {
        set_error(error_buffer, error_size, sqlite3_errmsg(connection));
        (void)sqlite3_finalize(statement);
        return -1;
    }
    result = sqlite3_step(statement);
    if (result == SQLITE_ROW) {
        upper = (int64_t)sqlite3_column_int64(statement, 0);
        count = (int64_t)sqlite3_column_int64(statement, 1);
    }
    (void)sqlite3_finalize(statement);
    if (result != SQLITE_ROW) {
        set_error(error_buffer, error_size, sqlite3_errmsg(connection));
        return -1;
    }
    if (count == 0) {
        return 0;
    }
    if (run_upsert(connection, "agg_minute", AGG_MINUTE_SECONDS, watermark, upper) != 0 ||
        run_upsert(connection, "agg_hour", AGG_HOUR_SECONDS, watermark, upper) != 0) {
        set_error(error_buffer, error_size, sqlite3_errmsg(connection));
        return -1;
    }
    statement = NULL;
    if (sqlite3_prepare_v2(connection,
                           "INSERT INTO psud_meta(key,value) VALUES('" AGG_META_KEY "',?1) "
                           "ON CONFLICT(key) DO UPDATE SET value=excluded.value;",
                           -1, &statement, NULL) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 1, upper) != SQLITE_OK ||
        sqlite3_step(statement) != SQLITE_DONE) {
        set_error(error_buffer, error_size, sqlite3_errmsg(connection));
        (void)sqlite3_finalize(statement);
        return -1;
    }
    (void)sqlite3_finalize(statement);
    *processed = count;
    if (query_int64(connection, "SELECT id FROM telemetry WHERE id>?1 LIMIT 1;",
                    upper, &next, &found) != 0) {
        set_error(error_buffer, error_size, sqlite3_errmsg(connection));
        return -1;
    }
    *more = found != 0;
    return 0;
}
