#define _GNU_SOURCE

#include "api.h"
#include "api_internal.h"
#include "capture.h"
#include "db_migrate.h"
#include "http.h"
#include "json_out.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sqlite3.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define API_REQUEST_SIZE 4096
#define API_RESPONSE_SIZE 2048
#define API_HISTORY_DEFAULT_LIMIT 300
#define API_HISTORY_MAX_LIMIT 10000
#define API_ENERGY_DEFAULT_DAYS 7
#define API_ENERGY_MAX_DAYS 366

typedef struct {
    double reported_energy_kwh;
    double estimated_input_energy_kwh;
    double reported_coverage_seconds;
    double input_coverage_seconds;
    int64_t segment_count;
    int64_t last_sample_utc;
    int64_t updated_at_utc;
} energy_summary_t;

typedef struct {
    double reported_energy_kwh;
    double estimated_input_energy_kwh;
    double reported_coverage_seconds;
    double input_coverage_seconds;
    int64_t segment_count;
    int64_t first_minute_utc;
    int64_t last_minute_utc;
    int64_t updated_at_utc;
} energy_total_summary_t;

time_t api_current_time(const api_server_t *server)
{
    if (server->clock_override_utc > 0) {
        return (time_t)server->clock_override_utc;
    }
    return time(NULL);
}

static int send_all(strbuf_t *out, const char *buffer, size_t length)
{
    return strbuf_append(out, buffer, length);
}

void api_send_text_response(strbuf_t *out, int status, const char *reason,
                            const char *body)
{
    char response[API_RESPONSE_SIZE];
    int length = snprintf(response, sizeof(response),
                          "HTTP/1.1 %d %s\r\n"
                          "Content-Type: application/json\r\n"
                          "Cache-Control: no-store\r\n"
                          "Connection: close\r\n"
                          "Content-Length: %zu\r\n\r\n%s",
                          status, reason, strlen(body), body);

    if (length > 0 && (size_t)length < sizeof(response)) {
        (void)send_all(out, response, (size_t)length);
    }
}

void api_send_json_body(strbuf_t *out, const strbuf_t *body)
{
    if (body->failed || body->data == NULL) {
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"response overflow\"}\n");
        return;
    }
    if (strbuf_appendf(out,
                       "HTTP/1.1 200 OK\r\n"
                       "Content-Type: application/json\r\n"
                       "Cache-Control: no-store\r\n"
                       "Connection: close\r\n"
                       "Content-Length: %zu\r\n\r\n", body->length) != 0 ||
        strbuf_append(out, body->data, body->length) != 0) {
        strbuf_reset(out);
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"response overflow\"}\n");
    }
}

int64_t api_monotonic_ms(void)
{
    struct timespec current;

    if (clock_gettime(CLOCK_MONOTONIC, &current) != 0) {
        return 0;
    }
    return (int64_t)current.tv_sec * 1000 + current.tv_nsec / 1000000;
}

void api_snapshot(api_server_t *server, api_snapshot_t *out)
{
    (void)pthread_mutex_lock(&server->latest_mutex);
    out->latest = server->latest;
    out->latest_quality = server->latest_quality;
    out->latest_valid = server->latest_valid;
    out->connected = server->connected;
    out->runtime = server->runtime;
    out->runtime_valid = server->runtime_valid;
    (void)pthread_mutex_unlock(&server->latest_mutex);
}

/* Sample age in seconds (non-negative) or "null" when there is no sample. */
static const char *format_age(const api_server_t *server, bool valid,
                              int64_t timestamp_utc, char *buffer,
                              size_t capacity)
{
    int64_t age;

    if (!valid) {
        (void)snprintf(buffer, capacity, "null");
        return buffer;
    }
    age = (int64_t)api_current_time(server) - timestamp_utc;
    if (age < 0) {
        age = 0;
    }
    (void)snprintf(buffer, capacity, "%" PRId64, age);
    return buffer;
}

static void handle_latest(api_server_t *server, strbuf_t *out)
{
    char age[32];
    char body[API_RESPONSE_SIZE];
    char n[10][32];
    psu_telemetry_t telemetry;
    uint32_t quality;
    bool valid;
    bool connected;
    int length;

    (void)pthread_mutex_lock(&server->latest_mutex);
    telemetry = server->latest;
    quality = server->latest_quality;
    valid = server->latest_valid;
    connected = server->connected;
    (void)pthread_mutex_unlock(&server->latest_mutex);

    /* The fields "quality", "source" (1.3.0) and "age_seconds" (1.4.0) always
     * come last in objects, so a response without them is byte-identical
     * z 1.2.0. */
    (void)format_age(server, valid, telemetry.timestamp_utc, age, sizeof(age));
    if (!valid) {
        length = snprintf(body, sizeof(body),
                          "{\"connected\":%s,\"telemetry\":null,"
                          "\"source\":\"%s\",\"age_seconds\":%s}\n",
                          connected ? "true" : "false", server->source, age);
    } else {
        length = snprintf(
            body, sizeof(body),
            "{\"connected\":%s,\"telemetry\":{"
            "\"timestamp_utc\":%" PRId64 ","
            "\"total_power_w\":%s,\"efficiency_percent\":%s,"
            "\"temperature_c\":%s,"
            "\"rails\":{"
            "\"12v\":{\"voltage_v\":%s,\"current_a\":%s},"
            "\"5v\":{\"voltage_v\":%s,\"current_a\":%s},"
            "\"3v3\":{\"voltage_v\":%s,\"current_a\":%s}},"
            "\"fan_rpm\":%s,\"quality\":%" PRIu32 "},"
            "\"source\":\"%s\",\"age_seconds\":%s}\n",
            connected ? "true" : "false", telemetry.timestamp_utc,
            json_number(n[0], sizeof(n[0]), telemetry.total_power_w, 6),
            json_number(n[1], sizeof(n[1]), telemetry.efficiency_percent, 6),
            json_number(n[2], sizeof(n[2]), telemetry.temperature_c, 6),
            json_number(n[3], sizeof(n[3]), telemetry.voltage_12v, 6),
            json_number(n[4], sizeof(n[4]), telemetry.current_12v, 6),
            json_number(n[5], sizeof(n[5]), telemetry.voltage_5v, 6),
            json_number(n[6], sizeof(n[6]), telemetry.current_5v, 6),
            json_number(n[7], sizeof(n[7]), telemetry.voltage_3v3, 6),
            json_number(n[8], sizeof(n[8]), telemetry.current_3v3, 6),
            json_number(n[9], sizeof(n[9]), telemetry.fan_rpm, 6),
            quality, server->source, age);
    }
    if (length <= 0 || (size_t)length >= sizeof(body)) {
        api_send_text_response(out, 500, "Internal Server Error",
                           "{\"error\":\"response overflow\"}\n");
        return;
    }
    api_send_text_response(out, 200, "OK", body);
}

int api_query_i64(const char *query, const char *name, int64_t *value)
{
    const char *position = query;
    size_t name_length = strlen(name);

    while (position != NULL && *position != '\0') {
        const char *end;
        char number[32];
        size_t length;
        char *parse_end = NULL;
        long long parsed;

        if (strncmp(position, name, name_length) == 0 &&
            position[name_length] == '=') {
            position += name_length + 1u;
            end = strchr(position, '&');
            length = end != NULL ? (size_t)(end - position) : strlen(position);
            if (length == 0u || length >= sizeof(number)) {
                return -1;
            }
            memcpy(number, position, length);
            number[length] = '\0';
            errno = 0;
            parsed = strtoll(number, &parse_end, 10);
            if (errno != 0 || parse_end == number || *parse_end != '\0') {
                return -1;
            }
            *value = (int64_t)parsed;
            return 1;
        }
        position = strchr(position, '&');
        if (position != NULL) {
            ++position;
        }
    }
    return 0;
}

int api_query_text(const char *query, const char *name, char *value,
                   size_t capacity)
{
    const char *position = query;
    size_t name_length = strlen(name);

    while (position != NULL && *position != '\0') {
        if (strncmp(position, name, name_length) == 0 &&
            position[name_length] == '=') {
            const char *end;
            size_t length;
            size_t index;

            position += name_length + 1u;
            end = strchr(position, '&');
            length = end != NULL ? (size_t)(end - position) : strlen(position);
            if (length == 0u || length >= capacity) {
                return -1;
            }
            for (index = 0u; index < length; ++index) {
                char c = position[index];

                /* Only the characters needed in API values (no % decoding). */
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '_' || c == ',' || c == '-')) {
                    return -1;
                }
            }
            memcpy(value, position, length);
            value[length] = '\0';
            return 1;
        }
        position = strchr(position, '&');
        if (position != NULL) {
            ++position;
        }
    }
    return 0;
}

static int timezone_is_safe(const char *timezone)
{
    const unsigned char *position = (const unsigned char *)timezone;

    if (timezone == NULL || timezone[0] == '\0') {
        return 0;
    }
    while (*position != '\0') {
        if (!( (*position >= (unsigned char)'A' &&
                *position <= (unsigned char)'Z') ||
               (*position >= (unsigned char)'a' &&
                *position <= (unsigned char)'z') ||
               (*position >= (unsigned char)'0' &&
                *position <= (unsigned char)'9') ||
               *position == (unsigned char)'/' ||
               *position == (unsigned char)'_' ||
               *position == (unsigned char)'-' ||
               *position == (unsigned char)'+')) {
            return 0;
        }
        ++position;
    }
    return 1;
}

static int local_day_bounds(time_t now, int day_offset,
                            int64_t *start_utc, int64_t *end_utc,
                            char *date, size_t date_size)
{
    struct tm local_day;
    struct tm next_day;
    time_t start;
    time_t end;

    if (localtime_r(&now, &local_day) == NULL) {
        return -1;
    }
    local_day.tm_hour = 0;
    local_day.tm_min = 0;
    local_day.tm_sec = 0;
    local_day.tm_mday += day_offset;
    local_day.tm_isdst = -1;
    start = mktime(&local_day);
    if (start == (time_t)-1) {
        return -1;
    }
    if (strftime(date, date_size, "%Y-%m-%d", &local_day) == 0u) {
        return -1;
    }

    next_day = local_day;
    next_day.tm_mday += 1;
    next_day.tm_isdst = -1;
    end = mktime(&next_day);
    if (end == (time_t)-1 || end <= start) {
        return -1;
    }
    *start_utc = (int64_t)start;
    *end_utc = (int64_t)end;
    return 0;
}

static int query_energy_summary(sqlite3 *database,
                                int64_t start_utc, int64_t end_utc,
                                energy_summary_t *summary)
{
    static const char sql[] =
        "SELECT "
        "COALESCE(SUM(reported_energy_wh),0.0),"
        "COALESCE(SUM(estimated_input_energy_wh),0.0),"
        "COALESCE(SUM(reported_coverage_seconds),0.0),"
        "COALESCE(SUM(input_coverage_seconds),0.0),"
        "COALESCE(SUM(segment_count),0),"
        "COALESCE((SELECT MAX(timestamp_utc) FROM telemetry "
        "WHERE timestamp_utc>=?1 AND timestamp_utc<?2),0),"
        "COALESCE(MAX(updated_at_utc),0) "
        "FROM energy_minute WHERE minute_start_utc>=?1 "
        "AND minute_start_utc<?2;";
    sqlite3_stmt *statement = NULL;
    int result;

    memset(summary, 0, sizeof(*summary));
    result = sqlite3_prepare_v2(database, sql, -1, &statement, NULL);
    if (result != SQLITE_OK ||
        sqlite3_bind_int64(statement, 1, start_utc) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 2, end_utc) != SQLITE_OK) {
        if (statement != NULL) {
            (void)sqlite3_finalize(statement);
        }
        return -1;
    }
    result = sqlite3_step(statement);
    if (result != SQLITE_ROW) {
        (void)sqlite3_finalize(statement);
        return -1;
    }
    summary->reported_energy_kwh = sqlite3_column_double(statement, 0) / 1000.0;
    summary->estimated_input_energy_kwh =
        sqlite3_column_double(statement, 1) / 1000.0;
    summary->reported_coverage_seconds = sqlite3_column_double(statement, 2);
    summary->input_coverage_seconds = sqlite3_column_double(statement, 3);
    summary->segment_count = (int64_t)sqlite3_column_int64(statement, 4);
    summary->last_sample_utc = (int64_t)sqlite3_column_int64(statement, 5);
    summary->updated_at_utc = (int64_t)sqlite3_column_int64(statement, 6);
    result = sqlite3_step(statement);
    (void)sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

static int query_energy_total(sqlite3 *database,
                              energy_total_summary_t *summary)
{
    static const char sql[] =
        "SELECT reported_energy_wh,estimated_input_energy_wh,"
        "reported_coverage_seconds,input_coverage_seconds,segment_count,"
        "first_minute_utc,last_minute_utc,updated_at_utc "
        "FROM energy_total WHERE singleton=1;";
    sqlite3_stmt *statement = NULL;
    int result;

    memset(summary, 0, sizeof(*summary));
    result = sqlite3_prepare_v2(database, sql, -1, &statement, NULL);
    if (result != SQLITE_OK) {
        return -1;
    }
    result = sqlite3_step(statement);
    if (result != SQLITE_ROW) {
        (void)sqlite3_finalize(statement);
        return -1;
    }
    summary->reported_energy_kwh = sqlite3_column_double(statement, 0) / 1000.0;
    summary->estimated_input_energy_kwh =
        sqlite3_column_double(statement, 1) / 1000.0;
    summary->reported_coverage_seconds = sqlite3_column_double(statement, 2);
    summary->input_coverage_seconds = sqlite3_column_double(statement, 3);
    summary->segment_count = (int64_t)sqlite3_column_int64(statement, 4);
    summary->first_minute_utc = (int64_t)sqlite3_column_int64(statement, 5);
    summary->last_minute_utc = (int64_t)sqlite3_column_int64(statement, 6);
    summary->updated_at_utc = (int64_t)sqlite3_column_int64(statement, 7);
    result = sqlite3_step(statement);
    (void)sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

static double coverage_percent(double covered, double expected)
{
    double percent;

    if (!isfinite(covered) || expected <= 0.0) {
        return 0.0;
    }
    percent = covered * 100.0 / expected;
    if (percent < 0.0) {
        return 0.0;
    }
    return percent > 100.0 ? 100.0 : percent;
}

static int format_energy_day(char *buffer, size_t capacity,
                             const char *prefix, const char *date,
                             int64_t start_utc, int64_t end_utc,
                             int64_t effective_end_utc,
                             const energy_summary_t *summary,
                             bool complete)
{
    double expected_seconds = (double)(effective_end_utc - start_utc);
    double reported_percent = coverage_percent(
        summary->reported_coverage_seconds, expected_seconds);
    double input_percent = coverage_percent(
        summary->input_coverage_seconds, expected_seconds);
    bool valid = summary->reported_coverage_seconds > 0.0;

    return snprintf(
        buffer, capacity,
        "%s{\"date_local\":\"%s\","
        "\"day_start_utc\":%" PRId64 ",\"day_end_utc\":%" PRId64 ","
        "\"valid\":%s,\"complete\":%s,"
        "\"reported_energy_kwh\":%.9g,"
        "\"estimated_input_energy_kwh\":%.9g,"
        "\"reported_coverage_seconds\":%.9g,"
        "\"input_coverage_seconds\":%.9g,"
        "\"expected_seconds\":%.9g,"
        "\"reported_coverage_percent\":%.6g,"
        "\"input_coverage_percent\":%.6g,"
        "\"segment_count\":%" PRId64 ","
        "\"last_sample_utc\":%" PRId64 ","
        "\"updated_at_utc\":%" PRId64 "}",
        prefix, date, start_utc, end_utc,
        valid ? "true" : "false", complete ? "true" : "false",
        summary->reported_energy_kwh,
        summary->estimated_input_energy_kwh,
        summary->reported_coverage_seconds,
        summary->input_coverage_seconds,
        expected_seconds, reported_percent, input_percent,
        summary->segment_count, summary->last_sample_utc,
        summary->updated_at_utc);
}

static void handle_energy_today(api_server_t *server, sqlite3 *database,
                                strbuf_t *out)
{
    char date[16];
    char day[API_RESPONSE_SIZE];
    char body[API_RESPONSE_SIZE];
    energy_summary_t summary;
    time_t now = api_current_time(server);
    int64_t start_utc;
    int64_t end_utc;
    int day_length;
    int length;

    if (database == NULL) {
        api_send_text_response(out, 503, "Service Unavailable",
                           "{\"error\":\"energy database unavailable\"}\n");
        return;
    }
    if (now == (time_t)-1 ||
        local_day_bounds(now, 0, &start_utc, &end_utc,
                         date, sizeof(date)) != 0 ||
        query_energy_summary(database, start_utc, (int64_t)now,
                             &summary) != 0) {
        api_send_text_response(out, 503, "Service Unavailable",
                           "{\"error\":\"energy query failed\"}\n");
        return;
    }
    day_length = format_energy_day(day, sizeof(day), "", date,
                                   start_utc, end_utc, (int64_t)now,
                                   &summary, false);
    if (day_length <= 0 || (size_t)day_length >= sizeof(day)) {
        api_send_text_response(out, 500, "Internal Server Error",
                           "{\"error\":\"response overflow\"}\n");
        return;
    }
    length = snprintf(body, sizeof(body),
                      "{\"timezone\":\"%s\",\"energy\":%s}\n",
                      server->timezone, day);
    if (length <= 0 || (size_t)length >= sizeof(body)) {
        api_send_text_response(out, 500, "Internal Server Error",
                           "{\"error\":\"response overflow\"}\n");
        return;
    }
    api_send_text_response(out, 200, "OK", body);
}

static void handle_energy_total(api_server_t *server, sqlite3 *database,
                                strbuf_t *out)
{
    char body[API_RESPONSE_SIZE];
    energy_total_summary_t summary;
    bool valid;
    int length;

    if (database == NULL) {
        api_send_text_response(out, 503, "Service Unavailable",
                           "{\"error\":\"energy database unavailable\"}\n");
        return;
    }
    if (query_energy_total(database, &summary) != 0) {
        api_send_text_response(out, 503, "Service Unavailable",
                           "{\"error\":\"energy total query failed\"}\n");
        return;
    }

    valid = summary.reported_coverage_seconds > 0.0;
    length = snprintf(
        body, sizeof(body),
        "{\"timezone\":\"%s\",\"energy\":{"
        "\"valid\":%s,"
        "\"reported_energy_kwh\":%.9g,"
        "\"estimated_input_energy_kwh\":%.9g,"
        "\"reported_coverage_seconds\":%.9g,"
        "\"input_coverage_seconds\":%.9g,"
        "\"segment_count\":%" PRId64 ","
        "\"first_minute_utc\":%" PRId64 ","
        "\"last_minute_utc\":%" PRId64 ","
        "\"updated_at_utc\":%" PRId64 "}}\n",
        server->timezone, valid ? "true" : "false",
        summary.reported_energy_kwh,
        summary.estimated_input_energy_kwh,
        summary.reported_coverage_seconds,
        summary.input_coverage_seconds,
        summary.segment_count,
        summary.first_minute_utc,
        summary.last_minute_utc,
        summary.updated_at_utc);
    if (length <= 0 || (size_t)length >= sizeof(body)) {
        api_send_text_response(out, 500, "Internal Server Error",
                           "{\"error\":\"response overflow\"}\n");
        return;
    }
    api_send_text_response(out, 200, "OK", body);
}

static void handle_energy_history(api_server_t *server, sqlite3 *database,
                                  strbuf_t *out, const char *query)
{
    static const char response_start[] =
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n";
    char header[256];
    char row[API_RESPONSE_SIZE];
    int64_t requested_days = API_ENERGY_DEFAULT_DAYS;
    time_t now = api_current_time(server);
    int index;
    int length;

    if (database == NULL) {
        api_send_text_response(out, 503, "Service Unavailable",
                           "{\"error\":\"energy database unavailable\"}\n");
        return;
    }
    if (query != NULL &&
        api_query_i64(query, "days", &requested_days) < 0) {
        api_send_text_response(out, 400, "Bad Request",
                           "{\"error\":\"invalid days parameter\"}\n");
        return;
    }
    if (requested_days < 1 || requested_days > API_ENERGY_MAX_DAYS ||
        now == (time_t)-1) {
        api_send_text_response(out, 400, "Bad Request",
                           "{\"error\":\"expected days=1..366\"}\n");
        return;
    }

    length = snprintf(header, sizeof(header),
                      "{\"timezone\":\"%s\",\"days\":[",
                      server->timezone);
    if (length <= 0 || (size_t)length >= sizeof(header) ||
        send_all(out, response_start,
                 sizeof(response_start) - 1u) != 0 ||
        send_all(out, header, (size_t)length) != 0) {
        return;
    }

    for (index = 0; index < (int)requested_days; ++index) {
        char date[16];
        energy_summary_t summary;
        int64_t start_utc;
        int64_t end_utc;
        int64_t effective_end;
        int offset = index - ((int)requested_days - 1);
        bool complete = offset < 0;

        if (local_day_bounds(now, offset, &start_utc, &end_utc,
                             date, sizeof(date)) != 0) {
            return;
        }
        effective_end = complete ? end_utc : (int64_t)now;
        if (query_energy_summary(database, start_utc, effective_end,
                                 &summary) != 0) {
            return;
        }
        length = format_energy_day(row, sizeof(row), index == 0 ? "" : ",",
                                   date, start_utc, end_utc, effective_end,
                                   &summary, complete);
        if (length <= 0 || (size_t)length >= sizeof(row) ||
            send_all(out, row, (size_t)length) != 0) {
            return;
        }
    }
    (void)send_all(out, "]}\n", 3u);
}

static int write_history_row(strbuf_t *out, sqlite3_stmt *statement, bool first,
                             bool has_quality)
{
    char row[API_RESPONSE_SIZE];
    char n[10][32];
    int column;
    int length;

    for (column = 0; column < 10; ++column) {
        (void)json_number(n[column], sizeof(n[column]),
                          sqlite3_column_double(statement, column + 1), 6);
    }
    length = snprintf(
        row, sizeof(row),
        "%s{\"timestamp_utc\":%" PRId64 ","
        "\"total_power_w\":%s,\"efficiency_percent\":%s,"
        "\"temperature_c\":%s,"
        "\"voltage_12v\":%s,\"current_12v\":%s,"
        "\"voltage_5v\":%s,\"current_5v\":%s,"
        "\"voltage_3v3\":%s,\"current_3v3\":%s,"
        "\"fan_rpm\":%s,\"quality\":%" PRId64 "}",
        first ? "" : ",", (int64_t)sqlite3_column_int64(statement, 0),
        n[0], n[1], n[2], n[3], n[4], n[5], n[6], n[7], n[8], n[9],
        has_quality ? (int64_t)sqlite3_column_int64(statement, 11) : INT64_C(0));

    if (length <= 0 || (size_t)length >= sizeof(row)) {
        return -1;
    }
    return send_all(out, row, (size_t)length);
}

static void handle_history(api_server_t *server, sqlite3 *database,
                           strbuf_t *out, const char *query)
{
    static const char header[] =
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n"
        "{\"telemetry\":[";
    static const char footer[] = "]}\n";
    static const char sql_quality[] =
        "SELECT timestamp_utc,total_power_w,efficiency_percent,temperature_c,"
        "voltage_12v,current_12v,voltage_5v,current_5v,"
        "voltage_3v3,current_3v3,fan_rpm,quality FROM ("
        "SELECT timestamp_utc,total_power_w,efficiency_percent,temperature_c,"
        "voltage_12v,current_12v,voltage_5v,current_5v,"
        "voltage_3v3,current_3v3,fan_rpm,quality FROM telemetry "
        "WHERE timestamp_utc BETWEEN ?1 AND ?2 "
        "ORDER BY timestamp_utc DESC LIMIT ?3) ORDER BY timestamp_utc ASC;";
    /* Database from before the migration (no quality column): the 1.2.0 query. */
    static const char sql_legacy[] =
        "SELECT timestamp_utc,total_power_w,efficiency_percent,temperature_c,"
        "voltage_12v,current_12v,voltage_5v,current_5v,"
        "voltage_3v3,current_3v3,fan_rpm FROM ("
        "SELECT timestamp_utc,total_power_w,efficiency_percent,temperature_c,"
        "voltage_12v,current_12v,voltage_5v,current_5v,"
        "voltage_3v3,current_3v3,fan_rpm FROM telemetry "
        "WHERE timestamp_utc BETWEEN ?1 AND ?2 "
        "ORDER BY timestamp_utc DESC LIMIT ?3) ORDER BY timestamp_utc ASC;";
    const char *sql = server->history_has_quality ? sql_quality : sql_legacy;
    sqlite3_stmt *statement = NULL;
    int64_t from = 0;
    int64_t to = INT64_MAX;
    int64_t limit = API_HISTORY_DEFAULT_LIMIT;
    int result;
    bool first = true;

    if (database == NULL) {
        api_send_text_response(out, 503, "Service Unavailable",
                           "{\"error\":\"history database unavailable\"}\n");
        return;
    }
    if (query != NULL &&
        (api_query_i64(query, "from", &from) < 0 ||
         api_query_i64(query, "to", &to) < 0 ||
         api_query_i64(query, "limit", &limit) < 0)) {
        api_send_text_response(out, 400, "Bad Request",
                           "{\"error\":\"invalid query parameter\"}\n");
        return;
    }
    if (from < 0 || to < from || limit < 1 || limit > API_HISTORY_MAX_LIMIT) {
        api_send_text_response(out, 400, "Bad Request",
                           "{\"error\":\"expected from>=0, to>=from, limit=1..10000\"}\n");
        return;
    }

    result = sqlite3_prepare_v2(database, sql, -1, &statement, NULL);
    if (result != SQLITE_OK ||
        sqlite3_bind_int64(statement, 1, from) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 2, to) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 3, limit) != SQLITE_OK) {
        if (statement != NULL) {
            (void)sqlite3_finalize(statement);
        }
        api_send_text_response(out, 503, "Service Unavailable",
                           "{\"error\":\"database query failed\"}\n");
        return;
    }

    if (send_all(out, header, sizeof(header) - 1u) != 0) {
        (void)sqlite3_finalize(statement);
        return;
    }
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        if (write_history_row(out, statement, first,
                              server->history_has_quality) != 0) {
            break;
        }
        first = false;
    }
    (void)sqlite3_finalize(statement);
    if (result == SQLITE_DONE) {
        (void)send_all(out, footer, sizeof(footer) - 1u);
    }
}

static void handle_debug_raw_frames(api_server_t *server, strbuf_t *out)
{
    static const char header[] =
        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
        "Cache-Control: no-store\r\nConnection: close\r\n\r\n";

    if (server->capture == NULL) {
        api_send_text_response(out, 404, "Not Found",
                           "{\"error\":\"raw frame capture disabled\"}\n");
        return;
    }
    if (send_all(out, header, sizeof(header) - 1u) != 0 ||
        capture_format_json(server->capture, out) != 0) {
        strbuf_reset(out);
        api_send_text_response(out, 500, "Internal Server Error",
                           "{\"error\":\"response overflow\"}\n");
    }
}

/* Case-insensitive comparison of length n. */
static int prefix_equals_nocase(const char *text, const char *prefix)
{
    size_t index;

    for (index = 0u; prefix[index] != '\0'; ++index) {
        char a = text[index];
        char b = prefix[index];

        if (a >= 'A' && a <= 'Z') {
            a = (char)(a - 'A' + 'a');
        }
        if (b >= 'A' && b <= 'Z') {
            b = (char)(b - 'A' + 'a');
        }
        if (a != b) {
            return 0;
        }
    }
    return 1;
}

/*
 * Finds the header called name (with the colon, lower case, e.g.
 * "host:"). Returns 1 and copies the value (without surrounding spaces;
 * spaces inside are kept for headers other than Host), 0 when the header is
 * missing, -1 when it is empty or too long. Shared by all API modules.
 */
int api_find_header(const char *request, const char *name, char *value,
                    size_t capacity)
{
    const char *line = strchr(request, '\n');
    bool stop_at_space = strcmp(name, "host:") == 0;
    size_t name_length = strlen(name);

    while (line != NULL) {
        const char *start;
        size_t length = 0u;

        ++line;
        if (*line == '\r' || *line == '\n' || *line == '\0') {
            return 0; /* end of headers */
        }
        if (prefix_equals_nocase(line, name)) {
            start = line + name_length;
            while (*start == ' ' || *start == '\t') {
                ++start;
            }
            while (start[length] != '\0' && start[length] != '\r' &&
                   start[length] != '\n' &&
                   !(stop_at_space && (start[length] == ' ' || start[length] == '\t'))) {
                ++length;
            }
            while (length > 0u && (start[length - 1u] == ' ' || start[length - 1u] == '\t')) {
                --length;
            }
            if (length == 0u || length >= capacity) {
                return -1;
            }
            memcpy(value, start, length);
            value[length] = '\0';
            return 1;
        }
        line = strchr(line, '\n');
    }
    return 0;
}

/*
 * Protection against DNS rebinding: the browser sends the name from the page
 * address in Host, so a page from another domain that rebound its DNS to
 * 127.0.0.1 has a foreign name in Host. Allowed: 127.0.0.1, localhost, [::1]
 * (with or without the API port) and, with --allow-non-loopback, the listen
 * address. A missing header (HTTP/1.0, simple tools) is accepted, because a
 * browser always sends one.
 */
static int host_is_allowed(const api_server_t *server, const char *request)
{
    char host[256];
    char *port_text;
    const char *name = host;
    int found = api_find_header(request, "host:", host, sizeof(host));

    if (found == 0) {
        return 1;
    }
    if (found < 0) {
        return 0;
    }
    if (host[0] == '[') {
        char *close = strchr(host, ']');

        if (close == NULL) {
            return 0;
        }
        port_text = close[1] == ':' ? close + 2 : NULL;
        if (close[1] != '\0' && close[1] != ':') {
            return 0;
        }
        close[1] = '\0';
    } else {
        port_text = strchr(host, ':');
        if (port_text != NULL) {
            *port_text = '\0';
            ++port_text;
        }
    }
    if (port_text != NULL) {
        char *end = NULL;
        unsigned long port;

        errno = 0;
        port = strtoul(port_text, &end, 10);
        if (errno != 0 || end == port_text || *end != '\0' ||
            port != (unsigned long)server->port) {
            return 0;
        }
    }
    if (strcasecmp(name, "localhost") == 0 || strcmp(name, "127.0.0.1") == 0 ||
        strcmp(name, "[::1]") == 0) {
        return 1;
    }
    if (server->allow_non_loopback && strcmp(name, server->listen_address) == 0) {
        return 1;
    }
    return 0;
}

static void handle_client(api_server_t *server, sqlite3 *database,
                          char *request, strbuf_t *out, http_stream_t *stream)
{
    char method[8];
    char target[2048];
    char *query;

    if (sscanf(request, "%7s %2047s", method, target) != 2) {
        api_send_text_response(out, 400, "Bad Request",
                               "{\"error\":\"malformed request\"}\n");
        return;
    }
    if (server->check_host && !host_is_allowed(server, request)) {
        api_send_text_response(out, 403, "Forbidden",
                               "{\"error\":\"host not allowed\"}\n");
        return;
    }
    query = strchr(target, '?');
    if (query != NULL) {
        *query = '\0';
        ++query;
    }
    /* The only writes in the API - session metadata (POST with CSRF protection). */
    if (api_is_session_write_path(target)) {
        if (strcmp(method, "POST") == 0) {
            api_handle_session_write(server, request, out, target);
        } else {
            api_send_text_response(out, 405, "Method Not Allowed",
                                   "{\"error\":\"POST required\"}\n");
        }
        return;
    }
    if (strcmp(method, "GET") != 0) {
        api_send_text_response(out, 405, "Method Not Allowed",
                               "{\"error\":\"GET required\"}\n");
        return;
    }
    if (strcmp(target, "/api/v1/telemetry/latest") == 0) {
        handle_latest(server, out);
    } else if (strcmp(target, "/api/v1/telemetry/history") == 0) {
        handle_history(server, database, out, query);
    } else if (strcmp(target, "/api/v1/energy/today") == 0) {
        handle_energy_today(server, database, out);
    } else if (strcmp(target, "/api/v1/energy/total") == 0) {
        handle_energy_total(server, database, out);
    } else if (strcmp(target, "/api/v1/energy/history") == 0) {
        handle_energy_history(server, database, out, query);
    } else if (strcmp(target, "/api/v1/debug/raw-frames") == 0) {
        handle_debug_raw_frames(server, out);
    } else if (strcmp(target, "/api/v1/health") == 0) {
        api_handle_health(server, out);
    } else if (strcmp(target, "/api/v1/version") == 0) {
        api_handle_version(server, out);
    } else if (strcmp(target, "/api/v1/diagnostics") == 0) {
        api_handle_diagnostics(server, out);
    } else if (strcmp(target, "/api/v1/telemetry/aggregate") == 0) {
        api_handle_aggregate(server, database, out, query);
    } else if (strcmp(target, "/api/v1/storage") == 0) {
        api_handle_storage(server, database, out, query);
    } else if (strcmp(target, "/api/v1/export") == 0) {
        api_handle_export(server, database, out, query, stream);
    } else if (strcmp(target, "/api/v1/events") == 0) {
        api_handle_events(server, database, out, query);
    } else if (strcmp(target, "/api/v1/events/summary") == 0) {
        api_handle_events_summary(server, database, out, query);
    } else if (strcmp(target, "/api/v1/events/rules") == 0) {
        api_handle_events_rules(server, out);
    } else if (strcmp(target, "/api/v1/sessions") == 0 ||
               strncmp(target, "/api/v1/sessions/", 17u) == 0) {
        api_handle_sessions(server, database, out, target + 16, query);
    } else if (strncmp(target, "/api/v1/analytics/", 18u) == 0) {
        api_handle_analytics(server, database, out, target + 18, query);
    } else {
        api_send_text_response(out, 404, "Not Found",
                               "{\"error\":\"endpoint not found\"}\n");
    }
}

/* Opens the database read-only; 0 = success. */
static int open_database(api_server_t *server)
{
    sqlite3 *database = NULL;
    int result = sqlite3_open_v2(server->database_path, &database,
                                 SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX,
                                 NULL);

    if (result == SQLITE_OK) {
        /* The file may exist without being a database: check the schema. */
        (void)sqlite3_busy_timeout(database, 1000);
        (void)sqlite3_exec(database, "PRAGMA query_only=ON;", NULL, NULL, NULL);
        (void)sqlite3_exec(database, "PRAGMA cache_size=-1024;", NULL, NULL, NULL);
        result = sqlite3_exec(database, "SELECT 1 FROM telemetry LIMIT 0;",
                              NULL, NULL, NULL);
    }
    if (result != SQLITE_OK) {
        (void)snprintf(server->db_open_error, sizeof(server->db_open_error),
                       "%s", database != NULL ? sqlite3_errmsg(database) :
                       sqlite3_errstr(result));
        if (database != NULL) {
            (void)sqlite3_close(database);
        }
        ++server->db_open_failures;
        return -1;
    }
    server->db_open_error[0] = '\0';
    server->history_has_quality =
        db_column_exists(database, "telemetry", "quality") == 1;
    server->database = database;
    return 0;
}

/* A missing database at API start is not permanent; later requests
 * retry opening it at most every API_DB_RETRY_MS. */
static sqlite3 *ensure_database(api_server_t *server)
{
    int64_t now;

    if (server->database != NULL) {
        return server->database;
    }
    now = api_monotonic_ms();
    if (now < server->next_db_retry_ms) {
        return NULL;
    }
    if (open_database(server) != 0) {
        server->next_db_retry_ms = now + API_DB_RETRY_MS;
        return NULL;
    }
    return server->database;
}

int api_database_schema_version(api_server_t *server)
{
    int version = -1;

    if (ensure_database(server) == NULL ||
        db_schema_version(server->database, &version) != 0) {
        return -1;
    }
    return version;
}

static void api_handle_request(void *user, char *request, size_t length,
                               strbuf_t *response, http_stream_t *stream)
{
    api_server_t *server = user;

    (void)length;
    handle_client(server, ensure_database(server), request, response, stream);
}

static void *api_thread_main(void *argument)
{
    api_server_t *server = argument;
    http_config_t http_config;

    (void)open_database(server);
    memset(&http_config, 0, sizeof(http_config));
    http_config.listen_fd = server->listen_fd;
    http_config.max_connections = HTTP_DEFAULT_MAX_CONNECTIONS;
    http_config.request_timeout_ms = HTTP_DEFAULT_REQUEST_TIMEOUT_MS;
    http_config.write_timeout_ms = HTTP_DEFAULT_WRITE_TIMEOUT_MS;
    http_config.max_pending_output = HTTP_DEFAULT_MAX_PENDING_OUTPUT;
    http_config.stream_handler = api_handle_request;
    http_config.user = server;
    http_config.stopping = &server->stopping;
    (void)http_serve(&http_config);

    if (server->database != NULL) {
        (void)sqlite3_close(server->database);
        server->database = NULL;
    }
    api_sessions_close(server);
    return NULL;
}

int api_address_is_loopback(const char *address)
{
    struct in_addr parsed;

    if (address == NULL || inet_pton(AF_INET, address, &parsed) != 1) {
        return 0;
    }
    return (ntohl(parsed.s_addr) >> 24) == 127u;
}

static void copy_text(char *destination, size_t capacity, const char *source,
                      const char *fallback)
{
    (void)snprintf(destination, capacity, "%s",
                   source != NULL && source[0] != '\0' ? source : fallback);
}

int api_start(api_server_t **out_server, const api_config_t *config)
{
    api_server_t *server;
    struct sockaddr_in address;
    int reuse = 1;
    int path_length;
    int timezone_length;

    if (out_server == NULL || config == NULL ||
        config->listen_address == NULL || config->database_path == NULL ||
        config->port == 0u) {
        return -1;
    }
    *out_server = NULL;
    server = calloc(1u, sizeof(*server));
    if (server == NULL) {
        return -1;
    }
    server->listen_fd = -1;
    path_length = snprintf(server->database_path, sizeof(server->database_path),
                           "%s", config->database_path);
    if (path_length <= 0 || (size_t)path_length >= sizeof(server->database_path) ||
        pthread_mutex_init(&server->latest_mutex, NULL) != 0) {
        free(server);
        return -1;
    }
    if (timezone_is_safe(config->timezone)) {
        timezone_length = snprintf(server->timezone, sizeof(server->timezone),
                                   "%s", config->timezone);
    } else {
        timezone_length = snprintf(server->timezone, sizeof(server->timezone),
                                   "%s", "system-local");
    }
    if (timezone_length <= 0 ||
        (size_t)timezone_length >= sizeof(server->timezone)) {
        (void)pthread_mutex_destroy(&server->latest_mutex);
        free(server);
        return -1;
    }
    atomic_init(&server->stopping, false);
    server->clock_override_utc = config->clock_override_utc;
    server->check_host = config->check_host;
    server->allow_non_loopback = config->allow_non_loopback;
    copy_text(server->listen_address, sizeof(server->listen_address),
              config->listen_address, "127.0.0.1");
    server->port = config->port;
    server->sample_ms = config->sample_ms != 0u ? config->sample_ms : 1000u;
    server->flush_seconds = config->flush_seconds != 0u ? config->flush_seconds : 60u;
    server->configured_flush_seconds = config->configured_flush_seconds != 0u ?
                                       config->configured_flush_seconds :
                                       server->flush_seconds;
    server->usb_flags = config->usb_flags;
    server->capture_frames = config->capture_frames;
    server->retention = config->retention;
    /* Rule state (constant after start). */
    server->rules_valid = config->rules != NULL;
    if (config->rules != NULL) {
        server->rules = *config->rules;
    } else {
        rules_defaults(&server->rules);
    }
    server->events_running = config->events_running;
    /* Session writes over HTTP (disabled with --api-read-only). */
    server->sessions_writable = !config->read_only;
    copy_text(server->rules_path, sizeof(server->rules_path), config->rules_path,
              RULES_DEFAULT_PATH);
    copy_text(server->rules_source, sizeof(server->rules_source),
              config->rules_source, config->rules != NULL ? "defaults" : "none");
    copy_text(server->rules_error, sizeof(server->rules_error), config->rules_error, "");
    copy_text(server->sysfs_usb_root, sizeof(server->sysfs_usb_root),
              config->sysfs_usb_root, "/sys/bus/usb/devices");
    copy_text(server->dev_usb_root, sizeof(server->dev_usb_root),
              config->dev_usb_root, "/dev/bus/usb");
    server->started_monotonic_ms = api_monotonic_ms();
    server->started_utc = (int64_t)api_current_time(server);
    server->last_diag_stored_level = -1;
    server->capture = config->capture;
    (void)snprintf(server->source, sizeof(server->source), "%s",
                   config->simulated ? "simulated" : "hardware");

    server->listen_fd = socket(AF_INET,
                               SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (server->listen_fd < 0) {
        api_stop(server);
        return -1;
    }
    (void)setsockopt(server->listen_fd, SOL_SOCKET, SO_REUSEADDR,
                     &reuse, sizeof(reuse));
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(config->port);
    if (inet_pton(AF_INET, config->listen_address, &address.sin_addr) != 1 ||
        bind(server->listen_fd, (struct sockaddr *)&address,
             sizeof(address)) != 0 ||
        listen(server->listen_fd, 128) != 0) {
        api_stop(server);
        return -1;
    }
    if (pthread_create(&server->thread, NULL, api_thread_main, server) != 0) {
        api_stop(server);
        return -1;
    }
    server->thread_started = true;
    *out_server = server;
    return 0;
}

void api_publish(api_server_t *server, const psu_telemetry_t *telemetry)
{
    api_publish_ex(server, telemetry, PSU_QUALITY_OK);
}

void api_publish_ex(api_server_t *server, const psu_telemetry_t *telemetry,
                    uint32_t quality)
{
    if (server == NULL || telemetry == NULL) {
        return;
    }
    (void)pthread_mutex_lock(&server->latest_mutex);
    server->latest = *telemetry;
    server->latest_quality = quality;
    server->latest_valid = true;
    server->connected = true;
    (void)pthread_mutex_unlock(&server->latest_mutex);
}

void api_set_connected(api_server_t *server, bool connected)
{
    if (server == NULL) {
        return;
    }
    (void)pthread_mutex_lock(&server->latest_mutex);
    server->connected = connected;
    (void)pthread_mutex_unlock(&server->latest_mutex);
}

void api_update_runtime(api_server_t *server, const api_runtime_t *runtime)
{
    if (server == NULL || runtime == NULL) {
        return;
    }
    (void)pthread_mutex_lock(&server->latest_mutex);
    server->runtime = *runtime;
    server->runtime_valid = true;
    (void)pthread_mutex_unlock(&server->latest_mutex);
}

int api_take_diagnostic(api_server_t *server, api_diagnostic_record_t *out)
{
    int taken = 0;

    if (server == NULL || out == NULL) {
        return 0;
    }
    (void)pthread_mutex_lock(&server->latest_mutex);
    if (server->pending_diag_json != NULL) {
        out->timestamp_utc = server->pending_diag_utc;
        out->overall = server->pending_diag_level;
        out->report_json = server->pending_diag_json;
        server->pending_diag_json = NULL;
        taken = 1;
    }
    (void)pthread_mutex_unlock(&server->latest_mutex);
    return taken;
}

void api_stop(api_server_t *server)
{
    if (server == NULL) {
        return;
    }
    atomic_store_explicit(&server->stopping, true, memory_order_relaxed);
    if (server->thread_started) {
        (void)pthread_join(server->thread, NULL);
    }
    if (server->listen_fd >= 0) {
        (void)close(server->listen_fd);
    }
    free(server->pending_diag_json);
    api_analytics_cache_free(server);
    (void)pthread_mutex_destroy(&server->latest_mutex);
    free(server);
}
