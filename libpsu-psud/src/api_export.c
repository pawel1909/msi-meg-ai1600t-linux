/*
 * /api/v1/export?format=csv|json&from&to&resolution=raw|1m|1h&fields=
 *
 * Streaming export: the response is sent in chunks (Transfer-Encoding:
 * chunked) of API_EXPORT_BATCH_ROWS rows. Every chunk is a separate short
 * query from where the previous one ended (key: time + id),
 * so an export of any length holds neither a read transaction nor the whole
 * response in memory. The stream terminator (zero chunk) lets the
 * client tell a complete export from an interrupted one.
 */
#define _GNU_SOURCE

#include "aggregate.h"
#include "api_internal.h"
#include "json_out.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define API_EXPORT_BATCH_ROWS 1000
#define API_EXPORT_DEFAULT_SPAN 86400

typedef struct {
    sqlite3 *database;
    api_source_t source;
    bool csv;
    int fields[AGG_FIELD_COUNT];
    int field_count;
    int64_t from;
    int64_t to;
    int64_t cursor_time;     /* last time sent (raw) or bucket */
    int64_t cursor_id;       /* last id sent (raw) */
    int64_t rows;
    bool has_quality;
    strbuf_t scratch;
} export_state_t;

static void format_local(int64_t timestamp, char *out, size_t size)
{
    time_t value = (time_t)timestamp;
    struct tm local;

    if (localtime_r(&value, &local) == NULL ||
        strftime(out, size, "%Y-%m-%dT%H:%M:%S%z", &local) == 0u) {
        out[0] = '\0';
    }
}

static void put_number(strbuf_t *out, sqlite3_stmt *statement, int column,
                       bool csv)
{
    char number[32];

    if (sqlite3_column_type(statement, column) == SQLITE_NULL) {
        if (!csv) {
            (void)strbuf_append(out, "null", 4u);
        }
        return;
    }
    (void)json_number(number, sizeof(number),
                      sqlite3_column_double(statement, column), 6);
    (void)strbuf_append(out, number, strlen(number));
}

static void put_value(strbuf_t *out, double value, bool is_null, bool csv)
{
    char number[32];

    if (is_null) {
        if (!csv) {
            (void)strbuf_append(out, "null", 4u);
        }
        return;
    }
    (void)json_number(number, sizeof(number), value, 6);
    (void)strbuf_append(out, number, strlen(number));
}

static int build_query(const export_state_t *state, strbuf_t *sql)
{
    int index;

    if (state->source == API_SOURCE_RAW) {
        (void)strbuf_appendf(sql, "SELECT id,timestamp_utc");
        for (index = 0; index < state->field_count; ++index) {
            (void)strbuf_appendf(sql, ",%s", agg_field_names[state->fields[index]]);
        }
        (void)strbuf_appendf(sql,
            ",%s FROM telemetry WHERE timestamp_utc>=?1 AND timestamp_utc<=?2 "
            "AND (timestamp_utc>?1 OR id>?3) ORDER BY timestamp_utc,id LIMIT ?4;",
            state->has_quality ? "quality" : "0");
    } else {
        (void)strbuf_appendf(sql,
            "SELECT bucket_start_utc,sample_count,flagged_count,warning_count");
        for (index = 0; index < state->field_count; ++index) {
            const char *f = agg_field_names[state->fields[index]];

            (void)strbuf_appendf(sql, ",%s_min,%s_sum,%s_max", f, f, f);
        }
        (void)strbuf_appendf(sql,
            " FROM %s WHERE bucket_start_utc>?1 AND bucket_start_utc<=?2 "
            "ORDER BY bucket_start_utc LIMIT ?4;",
            state->source == API_SOURCE_MINUTE ? "agg_minute" : "agg_hour");
    }
    return sql->failed ? -1 : 0;
}

static void write_raw_row(export_state_t *state, sqlite3_stmt *statement,
                          strbuf_t *out)
{
    int64_t timestamp = (int64_t)sqlite3_column_int64(statement, 1);
    int quality_column = 2 + state->field_count;
    int index;

    if (state->csv) {
        char when[40];

        format_local(timestamp, when, sizeof(when));
        (void)strbuf_appendf(out, "%" PRId64 ",%s", timestamp, when);
        for (index = 0; index < state->field_count; ++index) {
            (void)strbuf_append(out, ",", 1u);
            put_number(out, statement, 2 + index, true);
        }
        (void)strbuf_appendf(out, ",%" PRId64 "\n",
                             (int64_t)sqlite3_column_int64(statement, quality_column));
        return;
    }
    (void)strbuf_appendf(out, "%s{\"timestamp_utc\":%" PRId64,
                         state->rows > 0 ? "," : "", timestamp);
    for (index = 0; index < state->field_count; ++index) {
        (void)strbuf_appendf(out, ",\"%s\":", agg_field_names[state->fields[index]]);
        put_number(out, statement, 2 + index, false);
    }
    (void)strbuf_appendf(out, ",\"quality\":%" PRId64 "}",
                         (int64_t)sqlite3_column_int64(statement, quality_column));
}

static void write_aggregate_row(export_state_t *state, sqlite3_stmt *statement,
                                strbuf_t *out)
{
    int64_t bucket = (int64_t)sqlite3_column_int64(statement, 0);
    int64_t samples = (int64_t)sqlite3_column_int64(statement, 1);
    int64_t flagged = (int64_t)sqlite3_column_int64(statement, 2);
    int64_t warnings = (int64_t)sqlite3_column_int64(statement, 3);
    int64_t valid = samples - flagged;
    int index;

    if (state->csv) {
        char when[40];

        format_local(bucket, when, sizeof(when));
        (void)strbuf_appendf(out, "%" PRId64 ",%s,%" PRId64 ",%" PRId64
                             ",%" PRId64 ",%" PRId64,
                             bucket, when, api_source_seconds(state->source),
                             samples, flagged, warnings);
    } else {
        (void)strbuf_appendf(out, "%s{\"bucket_start_utc\":%" PRId64
                             ",\"sample_count\":%" PRId64 ",\"flagged_count\":%" PRId64
                             ",\"warning_count\":%" PRId64,
                             state->rows > 0 ? "," : "", bucket, samples, flagged,
                             warnings);
    }
    for (index = 0; index < state->field_count; ++index) {
        int column = 4 + index * 3;
        bool min_null = sqlite3_column_type(statement, column) == SQLITE_NULL;
        bool max_null = sqlite3_column_type(statement, column + 2) == SQLITE_NULL;
        double average = valid > 0 ?
                         sqlite3_column_double(statement, column + 1) / (double)valid : 0.0;

        if (state->csv) {
            (void)strbuf_append(out, ",", 1u);
            put_value(out, sqlite3_column_double(statement, column), min_null, true);
            (void)strbuf_append(out, ",", 1u);
            put_value(out, average, valid <= 0, true);
            (void)strbuf_append(out, ",", 1u);
            put_value(out, sqlite3_column_double(statement, column + 2), max_null, true);
        } else {
            (void)strbuf_appendf(out, ",\"%s\":{\"min\":",
                                 agg_field_names[state->fields[index]]);
            put_value(out, sqlite3_column_double(statement, column), min_null, false);
            (void)strbuf_append(out, ",\"avg\":", 7u);
            put_value(out, average, valid <= 0, false);
            (void)strbuf_append(out, ",\"max\":", 7u);
            put_value(out, sqlite3_column_double(statement, column + 2), max_null, false);
            (void)strbuf_append(out, "}", 1u);
        }
    }
    (void)strbuf_append(out, state->csv ? "\n" : "}", 1u);
}

/* The next piece of data (without chunked framing) in state->scratch.
 * 1 = there may be more, 0 = end of data, -1 = error. */
static int fetch_batch(export_state_t *state)
{
    strbuf_t sql;
    sqlite3_stmt *statement = NULL;
    int64_t count = 0;
    int result;

    strbuf_init(&sql, 16u * 1024u);
    if (build_query(state, &sql) != 0 ||
        sqlite3_prepare_v2(state->database, sql.data, -1, &statement, NULL) != SQLITE_OK) {
        strbuf_free(&sql);
        (void)sqlite3_finalize(statement);
        return -1;
    }
    strbuf_free(&sql);
    if (sqlite3_bind_int64(statement, 1, state->cursor_time) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 2, state->to) != SQLITE_OK ||
        (state->source == API_SOURCE_RAW &&
         sqlite3_bind_int64(statement, 3, state->cursor_id) != SQLITE_OK) ||
        sqlite3_bind_int64(statement, 4, API_EXPORT_BATCH_ROWS) != SQLITE_OK) {
        (void)sqlite3_finalize(statement);
        return -1;
    }
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        if (state->source == API_SOURCE_RAW) {
            write_raw_row(state, statement, &state->scratch);
            state->cursor_id = (int64_t)sqlite3_column_int64(statement, 0);
            state->cursor_time = (int64_t)sqlite3_column_int64(statement, 1);
        } else {
            write_aggregate_row(state, statement, &state->scratch);
            state->cursor_time = (int64_t)sqlite3_column_int64(statement, 0);
        }
        ++state->rows;
        ++count;
    }
    (void)sqlite3_finalize(statement);
    if (result != SQLITE_DONE || state->scratch.failed) {
        return -1;
    }
    return count >= API_EXPORT_BATCH_ROWS ? 1 : 0;
}

static int append_chunk(strbuf_t *out, const strbuf_t *data)
{
    if (data->length == 0u) {
        return 0;
    }
    if (strbuf_appendf(out, "%zx\r\n", data->length) != 0 ||
        strbuf_append(out, data->data, data->length) != 0 ||
        strbuf_append(out, "\r\n", 2u) != 0) {
        return -1;
    }
    return 0;
}

static int export_next(void *opaque, strbuf_t *out)
{
    export_state_t *state = opaque;
    int more;

    strbuf_reset(&state->scratch);
    more = fetch_batch(state);
    if (more < 0) {
        return -1;
    }
    if (more == 0 && !state->csv) {
        (void)strbuf_appendf(&state->scratch, "],\"count\":%" PRId64 "}\n",
                             state->rows);
    }
    if (state->scratch.failed || append_chunk(out, &state->scratch) != 0) {
        return -1;
    }
    if (more == 0) {
        /* Zero chunk: proper end of the stream. */
        return strbuf_append(out, "0\r\n\r\n", 5u) != 0 ? -1 : 0;
    }
    return 1;
}

static void export_release(void *opaque)
{
    export_state_t *state = opaque;

    if (state != NULL) {
        strbuf_free(&state->scratch);
        free(state);
    }
}

static void write_preamble(api_server_t *server, export_state_t *state,
                           strbuf_t *out)
{
    int index;

    if (state->csv) {
        if (state->source == API_SOURCE_RAW) {
            (void)strbuf_appendf(out, "timestamp_utc,time_local");
            for (index = 0; index < state->field_count; ++index) {
                (void)strbuf_appendf(out, ",%s", agg_field_names[state->fields[index]]);
            }
            (void)strbuf_appendf(out, ",quality\n");
        } else {
            (void)strbuf_appendf(out, "bucket_start_utc,time_local,bucket_seconds,"
                                 "sample_count,flagged_count,warning_count");
            for (index = 0; index < state->field_count; ++index) {
                const char *f = agg_field_names[state->fields[index]];

                (void)strbuf_appendf(out, ",%s_min,%s_avg,%s_max", f, f, f);
            }
            (void)strbuf_append(out, "\n", 1u);
        }
        return;
    }
    (void)strbuf_appendf(out,
                         "{\"exported_utc\":%" PRId64 ",\"from\":%" PRId64
                         ",\"to\":%" PRId64 ",\"resolution\":\"%s\""
                         ",\"bucket_seconds\":%" PRId64 ",\"timezone\":\"%s\",\"fields\":[",
                         (int64_t)api_current_time(server), state->from, state->to,
                         api_source_name(state->source),
                         api_source_seconds(state->source), server->timezone);
    for (index = 0; index < state->field_count; ++index) {
        (void)strbuf_appendf(out, "%s\"%s\"", index == 0 ? "" : ",",
                             agg_field_names[state->fields[index]]);
    }
    (void)strbuf_appendf(out, "],\"%s\":[",
                         state->source == API_SOURCE_RAW ? "telemetry" : "aggregates");
}

void api_handle_export(api_server_t *server, sqlite3 *database, strbuf_t *out,
                       const char *query, http_stream_t *stream)
{
    export_state_t *state;
    char format[8] = "csv";
    int resolution = API_SOURCE_RAW;
    int64_t to = (int64_t)api_current_time(server);
    int64_t from = to - API_EXPORT_DEFAULT_SPAN;
    int found;
    int more;

    if (database == NULL) {
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"history database unavailable\"}\n");
        return;
    }
    found = query != NULL ? api_query_text(query, "format", format, sizeof(format)) : 0;
    if (found < 0 || (strcmp(format, "csv") != 0 && strcmp(format, "json") != 0) ||
        (query != NULL &&
         (api_query_i64(query, "from", &from) < 0 ||
          api_query_i64(query, "to", &to) < 0)) ||
        api_parse_resolution(query, API_SOURCE_RAW, &resolution) != 0 ||
        resolution == API_RESOLUTION_AUTO) {
        api_send_text_response(out, 400, "Bad Request",
                               "{\"error\":\"expected format=csv|json, "
                               "resolution=raw|1m|1h, from/to in seconds\"}\n");
        return;
    }
    if (from < 0 || to < from) {
        api_send_text_response(out, 400, "Bad Request",
                               "{\"error\":\"expected from>=0, to>=from\"}\n");
        return;
    }
    if (resolution != API_SOURCE_RAW && !api_has_aggregates(database)) {
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"aggregates unavailable (database schema < 3)\"}\n");
        return;
    }
    state = calloc(1u, sizeof(*state));
    if (state == NULL) {
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"out of memory\"}\n");
        return;
    }
    state->field_count = api_parse_fields(query, state->fields, AGG_FIELD_COUNT);
    if (state->field_count <= 0) {
        free(state);
        api_send_text_response(out, 400, "Bad Request",
                               "{\"error\":\"invalid fields\"}\n");
        return;
    }
    state->database = database;
    state->source = (api_source_t)resolution;
    state->csv = strcmp(format, "csv") == 0;
    state->from = from;
    state->to = to;
    state->has_quality = server->history_has_quality;
    state->cursor_id = -1;
    if (state->source == API_SOURCE_RAW) {
        state->cursor_time = from;
    } else {
        int64_t base = api_source_seconds(state->source);

        /* The bucket containing `from`; the query condition is > cursor. */
        state->cursor_time = (from / base) * base - 1;
    }
    strbuf_init(&state->scratch, 4u * 1024u * 1024u);

    (void)strbuf_appendf(out,
                         "HTTP/1.1 200 OK\r\n"
                         "Content-Type: %s\r\n"
                         "Content-Disposition: attachment; filename=\"psu-%s-%" PRId64
                         "-%" PRId64 ".%s\"\r\n"
                         "Cache-Control: no-store\r\n"
                         "Connection: close\r\n"
                         "Transfer-Encoding: chunked\r\n\r\n",
                         state->csv ? "text/csv; charset=utf-8" : "application/json",
                         api_source_name(state->source), from, to,
                         state->csv ? "csv" : "json");
    write_preamble(server, state, &state->scratch);
    if (append_chunk(out, &state->scratch) != 0) {
        export_release(state);
        strbuf_reset(out);
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"response overflow\"}\n");
        return;
    }
    more = export_next(state, out);
    if (more < 0) {
        /* Nothing has been sent yet: an ordinary error response. */
        export_release(state);
        strbuf_reset(out);
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"database query failed\"}\n");
        return;
    }
    if (more == 0) {
        export_release(state);
        return;
    }
    stream->next = export_next;
    stream->release = export_release;
    stream->state = state;
}
