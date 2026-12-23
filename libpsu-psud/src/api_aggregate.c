/*
 * /api/v1/telemetry/aggregate (history of any length as at most 2000
 * min/avg/max points) and /api/v1/storage (database size, aggregate
 * state, retention and its preview). Both endpoints only read the database
 * (the API connection is read-only).
 */
#define _GNU_SOURCE

#include "aggregate.h"
#include "api_internal.h"
#include "db_migrate.h"
#include "db_retention.h"
#include "json_out.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define API_BYTES_TELEMETRY 108
#define API_BYTES_AGG 195
/* Longest ranges for an explicitly chosen fine source (query cost
 * in the API thread): raw 7 days, 1m 400 days. */
#define API_RAW_MAX_SPAN (INT64_C(7) * 86400)
#define API_MINUTE_MAX_SPAN (INT64_C(400) * 86400)

/*
 * Approximate row size on disk (data + indexes), measured with
 * dbstat on a test database (1 Hz, SQLite 3.45). Used only to estimate
 * "how much space retention will free"; the real gain depends on fragmentation.
 */
static const int64_t bytes_per_row[RET_TABLE_COUNT] = {
    API_BYTES_TELEMETRY, API_BYTES_AGG, API_BYTES_AGG, 2200, 220
};

const char *api_source_name(api_source_t source)
{
    switch (source) {
    case API_SOURCE_MINUTE:
        return "1m";
    case API_SOURCE_HOUR:
        return "1h";
    default:
        return "raw";
    }
}

int64_t api_source_seconds(api_source_t source)
{
    switch (source) {
    case API_SOURCE_MINUTE:
        return AGG_MINUTE_SECONDS;
    case API_SOURCE_HOUR:
        return AGG_HOUR_SECONDS;
    default:
        return 1;
    }
}

int api_parse_resolution(const char *query, int default_value, int *out)
{
    char text[16];
    int found = query != NULL ? api_query_text(query, "resolution", text, sizeof(text)) : 0;

    if (found < 0) {
        return -1;
    }
    if (found == 0) {
        *out = default_value;
        return 0;
    }
    if (strcmp(text, "auto") == 0) {
        *out = API_RESOLUTION_AUTO;
    } else if (strcmp(text, "raw") == 0) {
        *out = API_SOURCE_RAW;
    } else if (strcmp(text, "1m") == 0) {
        *out = API_SOURCE_MINUTE;
    } else if (strcmp(text, "1h") == 0) {
        *out = API_SOURCE_HOUR;
    } else {
        return -1;
    }
    return 0;
}

int api_parse_fields(const char *query, int fields[], int capacity)
{
    char text[256];
    const char *position = text;
    int found = query != NULL ? api_query_text(query, "fields", text, sizeof(text)) : 0;
    int count = 0;
    int index;

    if (found < 0 || capacity < AGG_FIELD_COUNT) {
        return -1;
    }
    if (found == 0) {
        for (index = 0; index < AGG_FIELD_COUNT; ++index) {
            fields[index] = index;
        }
        return AGG_FIELD_COUNT;
    }
    while (*position != '\0') {
        const char *end = strchr(position, ',');
        size_t length = end != NULL ? (size_t)(end - position) : strlen(position);
        int field = agg_field_index(position, length);
        int existing;

        if (field < 0) {
            return -1;
        }
        for (existing = 0; existing < count; ++existing) {
            if (fields[existing] == field) {
                return -1; /* field given twice */
            }
        }
        fields[count++] = field;
        if (end == NULL) {
            break;
        }
        position = end + 1;
        if (*position == '\0') {
            return -1;
        }
    }
    return count;
}

int api_has_aggregates(sqlite3 *database)
{
    return database != NULL &&
           sqlite3_exec(database, "SELECT 1 FROM agg_minute LIMIT 0;"
                        "SELECT 1 FROM agg_hour LIMIT 0;", NULL, NULL, NULL) == SQLITE_OK;
}

int api_aggregate_progress(sqlite3 *database, int64_t *upto_id, int64_t *max_id,
                           int *complete)
{
    *upto_id = 0;
    *max_id = 0;
    *complete = 0;
    if (agg_watermark(database, upto_id) != 0 ||
        agg_max_telemetry_id(database, max_id) != 0) {
        return -1;
    }
    *complete = *upto_id >= *max_id;
    return 0;
}

/* ------------------------------------------------------------------ */
/* /api/v1/telemetry/aggregate                                         */
/* ------------------------------------------------------------------ */

static int append_select(strbuf_t *sql, api_source_t source, const int fields[],
                         int count)
{
    int index;

    if (source == API_SOURCE_RAW) {
        (void)strbuf_appendf(sql,
            "SELECT (timestamp_utc/?3)*?3,COUNT(*),SUM((quality & 11)!=0),"
            "SUM((quality & 4)!=0)");
        for (index = 0; index < count; ++index) {
            const char *f = agg_field_names[fields[index]];

            (void)strbuf_appendf(sql,
                ",MIN(CASE WHEN (quality & 11)=0 THEN %s END)"
                ",TOTAL(CASE WHEN (quality & 11)=0 THEN %s END)"
                ",MAX(CASE WHEN (quality & 11)=0 THEN %s END)", f, f, f);
        }
        (void)strbuf_appendf(sql,
            " FROM telemetry WHERE timestamp_utc BETWEEN ?1 AND ?2 "
            "GROUP BY 1 ORDER BY 1;");
    } else {
        (void)strbuf_appendf(sql,
            "SELECT (bucket_start_utc/?3)*?3,SUM(sample_count),"
            "SUM(flagged_count),SUM(warning_count)");
        for (index = 0; index < count; ++index) {
            const char *f = agg_field_names[fields[index]];

            (void)strbuf_appendf(sql, ",MIN(%s_min),TOTAL(%s_sum),MAX(%s_max)",
                                 f, f, f);
        }
        (void)strbuf_appendf(sql,
            " FROM %s WHERE bucket_start_utc BETWEEN ?1 AND ?2 "
            "GROUP BY 1 ORDER BY 1;",
            source == API_SOURCE_MINUTE ? "agg_minute" : "agg_hour");
    }
    return sql->failed ? -1 : 0;
}

static void append_number(strbuf_t *out, double value, int is_null)
{
    char number[32];

    if (is_null) {
        (void)strbuf_append(out, "null", 4u);
        return;
    }
    (void)json_number(number, sizeof(number), value, 6);
    (void)strbuf_append(out, number, strlen(number));
}

void api_handle_aggregate(api_server_t *server, sqlite3 *database, strbuf_t *out,
                          const char *query)
{
    int fields[AGG_FIELD_COUNT];
    int field_count;
    int resolution = API_RESOLUTION_AUTO;
    int64_t to = (int64_t)api_current_time(server);
    int64_t from;
    int64_t max_points = API_AGGREGATE_MAX_POINTS;
    int64_t span;
    int64_t step;
    int64_t base;
    int64_t upto = 0;
    int64_t max_id = 0;
    int complete = 0;
    api_source_t source;
    strbuf_t sql;
    strbuf_t body;
    sqlite3_stmt *statement = NULL;
    int result;
    int index;
    bool first = true;
    int64_t points = 0;

    from = to - 3600;
    if (database == NULL) {
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"history database unavailable\"}\n");
        return;
    }
    if (query != NULL &&
        (api_query_i64(query, "from", &from) < 0 ||
         api_query_i64(query, "to", &to) < 0 ||
         api_query_i64(query, "max_points", &max_points) < 0)) {
        api_send_text_response(out, 400, "Bad Request",
                               "{\"error\":\"invalid query parameter\"}\n");
        return;
    }
    field_count = api_parse_fields(query, fields, AGG_FIELD_COUNT);
    if (field_count <= 0 ||
        api_parse_resolution(query, API_RESOLUTION_AUTO, &resolution) != 0) {
        api_send_text_response(out, 400, "Bad Request",
                               "{\"error\":\"invalid fields or resolution\"}\n");
        return;
    }
    if (from < 0 || to < from || max_points < 1 ||
        max_points > API_AGGREGATE_MAX_POINTS) {
        api_send_text_response(out, 400, "Bad Request",
                               "{\"error\":\"expected from>=0, to>=from, max_points=1..2000\"}\n");
        return;
    }

    /*
     * Source selection (auto): the step needed to fit in max_points,
     * compared with half of the source bucket. An aggregate is chosen when
     * it gives at least max_points/2 points, so the chart keeps its
     * detail and the query reads few rows (e.g. 24 h -> 1m,
     * 1441 points instead of grouping 86,400 raw samples).
     */
    span = to - from + 1;
    step = (span + max_points - 1) / max_points;
    if (resolution == API_RESOLUTION_AUTO) {
        source = step * 2 >= AGG_HOUR_SECONDS ? API_SOURCE_HOUR :
                 step * 2 >= AGG_MINUTE_SECONDS ? API_SOURCE_MINUTE : API_SOURCE_RAW;
    } else {
        source = (api_source_t)resolution;
    }
    if (source != API_SOURCE_RAW && !api_has_aggregates(database)) {
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"aggregates unavailable (database schema < 3)\"}\n");
        return;
    }
    if ((source == API_SOURCE_RAW && span > API_RAW_MAX_SPAN) ||
        (source == API_SOURCE_MINUTE && span > API_MINUTE_MAX_SPAN)) {
        api_send_text_response(out, 400, "Bad Request",
                               "{\"error\":\"range too long for this resolution "
                               "(raw <= 7 days, 1m <= 400 days); use auto or 1h\"}\n");
        return;
    }
    base = api_source_seconds(source);
    step = ((step + base - 1) / base) * base;
    if (step < base) {
        step = base;
    }
    /* Aligning to the step may add one bucket at the edge. */
    while ((to / step) - (from / step) + 1 > max_points) {
        step += base;
    }
    if (api_has_aggregates(database)) {
        (void)api_aggregate_progress(database, &upto, &max_id, &complete);
    }

    strbuf_init(&sql, 64u * 1024u);
    if (append_select(&sql, source, fields, field_count) != 0 ||
        sqlite3_prepare_v2(database, sql.data, -1, &statement, NULL) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 1, (from / base) * base) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 2, to) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 3, step) != SQLITE_OK) {
        (void)sqlite3_finalize(statement);
        strbuf_free(&sql);
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"database query failed\"}\n");
        return;
    }
    strbuf_free(&sql);

    strbuf_init(&body, 0u);
    (void)strbuf_appendf(&body,
                         "{\"from\":%" PRId64 ",\"to\":%" PRId64
                         ",\"resolution\":\"%s\",\"bucket_seconds\":%" PRId64
                         ",\"aggregates_complete\":%s,\"fields\":[",
                         from, to, api_source_name(source), step,
                         complete ? "true" : "false");
    for (index = 0; index < field_count; ++index) {
        (void)strbuf_appendf(&body, "%s\"%s\"", index == 0 ? "" : ",",
                             agg_field_names[fields[index]]);
    }
    (void)strbuf_appendf(&body, "],\"values\":[\"min\",\"avg\",\"max\"],\"points\":[");
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        int64_t samples = (int64_t)sqlite3_column_int64(statement, 1);
        int64_t flagged = (int64_t)sqlite3_column_int64(statement, 2);
        int64_t valid = samples - flagged;

        (void)strbuf_appendf(&body,
                             "%s{\"t\":%" PRId64 ",\"samples\":%" PRId64
                             ",\"flagged\":%" PRId64 ",\"warnings\":%" PRId64,
                             first ? "" : ",",
                             (int64_t)sqlite3_column_int64(statement, 0),
                             samples, flagged,
                             (int64_t)sqlite3_column_int64(statement, 3));
        for (index = 0; index < field_count; ++index) {
            int column = 4 + index * 3;

            (void)strbuf_appendf(&body, ",\"%s\":[", agg_field_names[fields[index]]);
            append_number(&body, sqlite3_column_double(statement, column),
                          sqlite3_column_type(statement, column) == SQLITE_NULL);
            (void)strbuf_append(&body, ",", 1u);
            append_number(&body, valid > 0 ?
                          sqlite3_column_double(statement, column + 1) / (double)valid : 0.0,
                          valid <= 0);
            (void)strbuf_append(&body, ",", 1u);
            append_number(&body, sqlite3_column_double(statement, column + 2),
                          sqlite3_column_type(statement, column + 2) == SQLITE_NULL);
            (void)strbuf_append(&body, "]", 1u);
        }
        (void)strbuf_append(&body, "}", 1u);
        first = false;
        ++points;
    }
    (void)sqlite3_finalize(statement);
    if (result != SQLITE_DONE) {
        strbuf_free(&body);
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"database query failed\"}\n");
        return;
    }
    (void)strbuf_appendf(&body, "],\"count\":%" PRId64 "}\n", points);
    api_send_json_body(out, &body);
    strbuf_free(&body);
}

/* ------------------------------------------------------------------ */
/* /api/v1/storage                                                     */
/* ------------------------------------------------------------------ */

static int64_t pragma_int(sqlite3 *database, const char *sql)
{
    sqlite3_stmt *statement = NULL;
    int64_t value = -1;

    if (sqlite3_prepare_v2(database, sql, -1, &statement, NULL) == SQLITE_OK &&
        sqlite3_step(statement) == SQLITE_ROW) {
        value = (int64_t)sqlite3_column_int64(statement, 0);
    }
    (void)sqlite3_finalize(statement);
    return value;
}

static int64_t file_size(const char *path, const char *suffix)
{
    char full[API_PATH_SIZE + 8];
    struct stat info;

    (void)snprintf(full, sizeof(full), "%s%s", path, suffix);
    return stat(full, &info) == 0 ? (int64_t)info.st_size : -1;
}

static void append_nullable_i64(strbuf_t *out, int64_t value, bool present)
{
    if (present) {
        (void)strbuf_appendf(out, "%" PRId64, value);
    } else {
        (void)strbuf_append(out, "null", 4u);
    }
}

/* Table statistics: row count, oldest and newest time. */
static void append_table(strbuf_t *out, sqlite3 *database, retention_table_t table,
                         bool first)
{
    static const char *const time_column[RET_TABLE_COUNT] = {
        "timestamp_utc", "bucket_start_utc", "bucket_start_utc",
        "timestamp_utc", "timestamp_utc"
    };
    char sql[256];
    sqlite3_stmt *statement = NULL;
    const char *name = retention_table_names[table];
    int64_t rows = -1;
    int64_t oldest = 0;
    int64_t newest = 0;
    bool have_times = false;
    bool rows_exact = true;

    /*
     * An exact COUNT(*) of a large telemetry table would take seconds (the whole
     * index); an estimate from the id range is enough here, exact for contiguous
     * ids (retention deletes the oldest first). The retention preview is exact.
     */
    if (table == RET_TELEMETRY) {
        /* Separate subqueries: SQLite optimises MIN/MAX only one at a time
         * (a single query with MAX(id)-MIN(id) would scan the whole table). */
        (void)snprintf(sql, sizeof(sql),
                       "SELECT COALESCE((SELECT MAX(id) FROM telemetry)-"
                       "(SELECT MIN(id) FROM telemetry)+1,0);");
        rows_exact = false;
    } else {
        (void)snprintf(sql, sizeof(sql), "SELECT COUNT(*) FROM %s;", name);
    }
    rows = pragma_int(database, sql);
    (void)snprintf(sql, sizeof(sql), "SELECT (SELECT MIN(%s) FROM %s),"
                   "(SELECT MAX(%s) FROM %s);",
                   time_column[table], name, time_column[table], name);
    if (sqlite3_prepare_v2(database, sql, -1, &statement, NULL) == SQLITE_OK &&
        sqlite3_step(statement) == SQLITE_ROW &&
        sqlite3_column_type(statement, 0) != SQLITE_NULL) {
        oldest = (int64_t)sqlite3_column_int64(statement, 0);
        newest = (int64_t)sqlite3_column_int64(statement, 1);
        have_times = true;
    }
    (void)sqlite3_finalize(statement);

    (void)strbuf_appendf(out, "%s\"%s\":{\"rows\":", first ? "" : ",", name);
    append_nullable_i64(out, rows, rows >= 0);
    (void)strbuf_appendf(out, ",\"rows_exact\":%s,\"oldest_utc\":",
                         rows_exact ? "true" : "false");
    append_nullable_i64(out, oldest, have_times);
    (void)strbuf_appendf(out, ",\"newest_utc\":");
    append_nullable_i64(out, newest, have_times);
    (void)strbuf_appendf(out, ",\"estimated_bytes\":");
    append_nullable_i64(out, rows * bytes_per_row[table], rows >= 0);
    (void)strbuf_append(out, "}", 1u);
}

static void append_counts(strbuf_t *out, const retention_counts_t *counts)
{
    int index;

    (void)strbuf_append(out, "{", 1u);
    for (index = 0; index < RET_TABLE_COUNT; ++index) {
        (void)strbuf_appendf(out, "%s\"%s\":%" PRId64, index == 0 ? "" : ",",
                             retention_table_names[index], counts->rows[index]);
    }
    (void)strbuf_append(out, "}", 1u);
}

static void append_retention_config(strbuf_t *out, const retention_config_t *config)
{
    (void)strbuf_appendf(out,
                         "\"enabled\":%s,\"raw_days\":%u,\"minute_days\":%u,"
                         "\"hour_days\":%u,\"debug_days\":%u",
                         retention_enabled(config) ? "true" : "false",
                         config->raw_days, config->minute_days, config->hour_days,
                         config->debug_days);
}

/* Preview parameters: raw_days, minute_days, hour_days, debug_days
 * (missing = value from the current psud configuration). 1 = any given
 * or preview=1; -1 = error. */
static int parse_preview(const char *query, const retention_config_t *current,
                         retention_config_t *out)
{
    static const char *const names[] = {
        "raw_days", "minute_days", "hour_days", "debug_days"
    };
    unsigned int *targets[4];
    int64_t flag = 0;
    int requested = 0;
    int index;

    *out = *current;
    targets[0] = &out->raw_days;
    targets[1] = &out->minute_days;
    targets[2] = &out->hour_days;
    targets[3] = &out->debug_days;
    if (query == NULL) {
        return 0;
    }
    for (index = 0; index < 4; ++index) {
        int64_t value = 0;
        int found = api_query_i64(query, names[index], &value);

        if (found < 0 || (found > 0 && (value < 0 || value > RETENTION_MAX_DAYS))) {
            return -1;
        }
        if (found > 0) {
            *targets[index] = (unsigned int)value;
            requested = 1;
        }
    }
    if (api_query_i64(query, "preview", &flag) < 0) {
        return -1;
    }
    return requested || flag != 0;
}

void api_handle_storage(api_server_t *server, sqlite3 *database, strbuf_t *out,
                        const char *query)
{
    api_snapshot_t snapshot;
    retention_config_t preview_config;
    strbuf_t body;
    int64_t page_size;
    int64_t page_count;
    int64_t upto = 0;
    int64_t max_id = 0;
    int complete = 0;
    int has_aggregates;
    int preview;
    int vacuum_mode;
    int table;
    int64_t now = (int64_t)api_current_time(server);

    if (database == NULL) {
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"history database unavailable\"}\n");
        return;
    }
    preview = parse_preview(query, &server->retention, &preview_config);
    if (preview < 0) {
        api_send_text_response(out, 400, "Bad Request",
                               "{\"error\":\"expected *_days=0..36500\"}\n");
        return;
    }
    api_snapshot(server, &snapshot);
    has_aggregates = api_has_aggregates(database);
    if (has_aggregates) {
        (void)api_aggregate_progress(database, &upto, &max_id, &complete);
    }
    page_size = pragma_int(database, "PRAGMA page_size;");
    page_count = pragma_int(database, "PRAGMA page_count;");
    vacuum_mode = (int)pragma_int(database, "PRAGMA auto_vacuum;");

    strbuf_init(&body, 0u);
    (void)strbuf_appendf(&body, "{\"database\":{\"path\":");
    (void)json_append_string(&body, server->database_path);
    (void)strbuf_appendf(&body, ",\"size_bytes\":");
    append_nullable_i64(&body, file_size(server->database_path, ""),
                        file_size(server->database_path, "") >= 0);
    (void)strbuf_appendf(&body, ",\"wal_bytes\":");
    append_nullable_i64(&body, file_size(server->database_path, "-wal"),
                        file_size(server->database_path, "-wal") >= 0);
    (void)strbuf_appendf(&body,
                         ",\"page_size\":%" PRId64 ",\"page_count\":%" PRId64
                         ",\"freelist_pages\":%" PRId64 ",\"auto_vacuum\":\"%s\""
                         ",\"schema_version\":%d},\"tables\":{",
                         page_size, page_count,
                         pragma_int(database, "PRAGMA freelist_count;"),
                         vacuum_mode == 2 ? "incremental" :
                         vacuum_mode == 1 ? "full" : "none",
                         api_database_schema_version(server));
    for (table = 0; table < RET_TABLE_COUNT; ++table) {
        if (!has_aggregates &&
            (table == RET_AGG_MINUTE || table == RET_AGG_HOUR)) {
            continue;
        }
        append_table(&body, database, (retention_table_t)table, table == 0);
    }
    (void)strbuf_appendf(&body, "},\"aggregates\":{\"available\":%s,\"complete\":%s,"
                         "\"upto_id\":%" PRId64 ",\"max_id\":%" PRId64
                         ",\"pending_rows_estimate\":%" PRId64 ",\"last_error\":",
                         has_aggregates ? "true" : "false",
                         has_aggregates && complete ? "true" : "false",
                         upto, max_id, max_id > upto ? max_id - upto : 0);
    (void)json_append_string(&body, snapshot.runtime_valid &&
                             snapshot.runtime.agg_error[0] != '\0' ?
                             snapshot.runtime.agg_error : NULL);
    (void)strbuf_appendf(&body, "},\"retention\":{");
    append_retention_config(&body, &server->retention);
    (void)strbuf_appendf(&body, ",\"running\":%s,\"last_run_utc\":",
                         snapshot.runtime_valid && snapshot.runtime.retention_running ?
                         "true" : "false");
    append_nullable_i64(&body, snapshot.runtime.retention_last_run_utc,
                        snapshot.runtime_valid &&
                        snapshot.runtime.retention_last_run_utc > 0);
    (void)strbuf_appendf(&body, ",\"next_run_utc\":");
    append_nullable_i64(&body, snapshot.runtime.retention_next_run_utc,
                        snapshot.runtime_valid &&
                        snapshot.runtime.retention_next_run_utc > 0);
    (void)strbuf_appendf(&body, ",\"last_deleted\":");
    append_counts(&body, &snapshot.runtime.retention_last_deleted);
    (void)strbuf_appendf(&body, ",\"total_deleted\":");
    append_counts(&body, &snapshot.runtime.retention_total_deleted);
    (void)strbuf_appendf(&body, ",\"last_error\":");
    (void)json_append_string(&body, snapshot.runtime_valid &&
                             snapshot.runtime.retention_error[0] != '\0' ?
                             snapshot.runtime.retention_error : NULL);
    (void)strbuf_append(&body, "}", 1u);

    if (preview > 0) {
        retention_counts_t counts;
        int64_t total_bytes = 0;

        if (!has_aggregates || retention_preview(database, &preview_config, now,
                                                 &counts) != 0) {
            strbuf_free(&body);
            api_send_text_response(out, 503, "Service Unavailable",
                                   "{\"error\":\"retention preview failed\"}\n");
            return;
        }
        (void)strbuf_appendf(&body, ",\"preview\":{");
        append_retention_config(&body, &preview_config);
        (void)strbuf_appendf(&body, ",\"now_utc\":%" PRId64 ",\"tables\":{", now);
        for (table = 0; table < RET_TABLE_COUNT; ++table) {
            int64_t cutoff = retention_cutoff(&preview_config,
                                              (retention_table_t)table, now);
            int64_t bytes = counts.rows[table] * bytes_per_row[table];

            total_bytes += bytes;
            (void)strbuf_appendf(&body, "%s\"%s\":{\"cutoff_utc\":",
                                 table == 0 ? "" : ",", retention_table_names[table]);
            append_nullable_i64(&body, cutoff, cutoff > 0);
            (void)strbuf_appendf(&body, ",\"rows\":%" PRId64
                                 ",\"rows_exact\":%s,\"estimated_bytes\":%" PRId64 "}",
                                 counts.rows[table],
                                 table == RET_TELEMETRY ? "false" : "true", bytes);
        }
        (void)strbuf_appendf(&body,
                             "},\"total_estimated_bytes\":%" PRId64
                             ",\"raw_limited_by_aggregates\":%s,\"file_shrinks\":%s}",
                             total_bytes, complete ? "false" : "true",
                             vacuum_mode == 2 ? "true" : "false");
    }
    (void)strbuf_append(&body, "}\n", 2u);
    api_send_json_body(out, &body);
    strbuf_free(&body);
}
