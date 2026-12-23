/*
 * Measurement sessions in the API.
 *
 * Reading (GET, read-only API connection):
 *   /api/v1/sessions            list (from, to, limit, profile, active)
 *   /api/v1/sessions/current    active session and whether writing is allowed
 *   /api/v1/sessions/profiles   built-in and used profiles
 *   /api/v1/sessions/compare    statistics of 2-4 sessions (ids=1,2,3)
 *   /api/v1/sessions/{id}       a session with statistics
 * Writing (POST - the only writes in the API, session metadata in the
 * database only, never the PSU):
 *   /api/v1/sessions/start, /api/v1/sessions/stop
 * Protection against browser CSRF: Host check, mandatory
 * X-PSU-Client header (forces a CORS preflight, which psud never approves),
 * Content-Type: application/json, rejection of any non-local Origin
 * and of Sec-Fetch-Site: cross-site, 2 KiB body limit and a write rate limit.
 * Description: docs/SESSIONS.md, docs/HTTP_API.md.
 */
#define _GNU_SOURCE

#include "api_internal.h"
#include "json_out.h"
#include "sessions.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define SESSIONS_DEFAULT_LIMIT 100
#define SESSIONS_MAX_LIMIT 500
/* Most writes (start/stop) per window; more = 429. */
#define SESSIONS_WRITE_WINDOW_MS 10000
#define SESSIONS_WRITE_LIMIT 10u
#define SESSIONS_WRITE_BUSY_MS 2000
#define SESSIONS_WRITE_RETRY_MS 2000

static void send_error(strbuf_t *out, int status, const char *reason,
                       const char *message)
{
    strbuf_t body;

    strbuf_init(&body, 4096u);
    (void)strbuf_append(&body, "{\"error\":", 9u);
    (void)json_append_string(&body, message);
    (void)strbuf_append(&body, "}\n", 2u);
    if (body.failed) {
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"response overflow\"}\n");
    } else {
        api_send_text_response(out, status, reason, body.data);
    }
    strbuf_free(&body);
}

static void append_session(strbuf_t *body, const session_t *session, int64_t now)
{
    int64_t end = session->active ? now : session->stop_utc;

    (void)strbuf_appendf(body, "{\"id\":%" PRId64 ",\"profile\":", session->id);
    (void)json_append_string(body, session->profile);
    (void)strbuf_appendf(body, ",\"builtin_profile\":%s,\"name\":",
                         session_is_builtin_profile(session->profile) ? "true" : "false");
    (void)json_append_string(body, session->name);
    (void)strbuf_append(body, ",\"note\":", 8u);
    (void)json_append_string(body, session->note);
    (void)strbuf_appendf(body, ",\"start_utc\":%" PRId64 ",\"stop_utc\":", session->start_utc);
    if (session->active) {
        (void)strbuf_append(body, "null", 4u);
    } else {
        (void)strbuf_appendf(body, "%" PRId64, session->stop_utc);
    }
    (void)strbuf_appendf(body, ",\"active\":%s,\"duration_seconds\":%" PRId64 ",\"source\":",
                         session->active ? "true" : "false",
                         end > session->start_utc ? end - session->start_utc : 0);
    (void)json_append_string(body, session->source);
    (void)strbuf_append(body, ",\"start_client\":", 16u);
    (void)json_append_string(body, session->start_client);
    (void)strbuf_append(body, ",\"stop_client\":", 15u);
    (void)json_append_string(body, session->stop_client[0] != '\0' ? session->stop_client : NULL);
    (void)strbuf_append(body, "}", 1u);
}

static void append_number(strbuf_t *body, double value, int precision)
{
    char text[40];

    (void)strbuf_appendf(body, "%s", json_number(text, sizeof(text), value, precision));
}

static void append_stats(strbuf_t *body, const session_stats_t *stats)
{
    static const char *const field_names[AN_FIELD_COUNT] = {
        "total_power_w", "efficiency_percent", "temperature_c",
        "voltage_12v", "current_12v", "voltage_5v", "current_5v",
        "voltage_3v3", "current_3v3", "fan_rpm"
    };
    int field;

    (void)strbuf_appendf(body, "{\"resolution\":\"%s\",\"from\":%" PRId64 ",\"to\":%" PRId64
                         ",\"duration_seconds\":%" PRId64 ",\"samples\":%" PRId64
                         ",\"flagged_samples\":%" PRId64 ",\"valid_samples\":%.0f"
                         ",\"coverage_percent\":",
                         stats->source == AN_SOURCE_RAW ? "raw" : "1m", stats->from,
                         stats->to, stats->duration_seconds, stats->counts.samples,
                         stats->counts.flagged, stats->valid_samples);
    append_number(body, stats->coverage_percent, 6);
    (void)strbuf_append(body, ",\"energy_wh\":", 13u);
    append_number(body, stats->valid_samples > 0.0 ? stats->energy_wh : NAN, 9);
    (void)strbuf_append(body, ",\"fields\":{", 11u);
    for (field = 0; field < AN_FIELD_COUNT; ++field) {
        const an_stat_t *stat = &stats->fields[field];
        bool has = stat->weight > 0.0;

        (void)strbuf_appendf(body, "%s\"%s\":{\"avg\":", field == 0 ? "" : ",",
                             field_names[field]);
        append_number(body, has ? stat->mean : NAN, 6);
        (void)strbuf_append(body, ",\"min\":", 7u);
        append_number(body, has ? stat->min : NAN, 6);
        (void)strbuf_append(body, ",\"max\":", 7u);
        append_number(body, has ? stat->max : NAN, 6);
        (void)strbuf_append(body, "}", 1u);
    }
    (void)strbuf_append(body, "},\"events\":", 11u);
    if (stats->events_available) {
        (void)strbuf_appendf(body, "{\"total\":%" PRId64 ",\"info\":%" PRId64
                             ",\"warning\":%" PRId64 ",\"critical\":%" PRId64 "}",
                             stats->events_total, stats->events_by_level[0],
                             stats->events_by_level[1], stats->events_by_level[2]);
    } else {
        (void)strbuf_append(body, "null", 4u);
    }
    (void)strbuf_append(body, "}", 1u);
}

/* No database or no sessions table (a database before schema 5): 503. */
static bool require_sessions(sqlite3 *database, strbuf_t *out)
{
    if (database == NULL) {
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"history database unavailable\"}\n");
        return false;
    }
    if (!session_table_exists(database)) {
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"sessions table not available (database "
                               "schema < 5; restart psud 1.8.0 to migrate)\"}\n");
        return false;
    }
    return true;
}

static double sample_period(const api_server_t *server)
{
    return (double)(server->sample_ms != 0u ? server->sample_ms : 1000u) / 1000.0;
}

/* Session + statistics; 0 or -1 (the error response was already sent). */
static int append_session_with_stats(api_server_t *server, sqlite3 *database,
                                     strbuf_t *body, const session_t *session,
                                     int64_t now, strbuf_t *out)
{
    session_stats_t stats;
    char error[160];

    if (session_compute_stats(database, session, now, server->history_has_quality,
                              sample_period(server), &stats, error,
                              sizeof(error)) != 0) {
        send_error(out, 500, "Internal Server Error", error);
        return -1;
    }
    (void)strbuf_append(body, "{\"session\":", 11u);
    append_session(body, session, now);
    (void)strbuf_append(body, ",\"stats\":", 9u);
    append_stats(body, &stats);
    (void)strbuf_append(body, "}", 1u);
    return 0;
}

static void handle_list(api_server_t *server, sqlite3 *database, strbuf_t *out,
                        const char *query)
{
    sqlite3_stmt *statement = NULL;
    strbuf_t body;
    char profile[SESSION_PROFILE_MAX + 8u];
    char active_text[8];
    int64_t now = (int64_t)api_current_time(server);
    int64_t from = 0;
    int64_t to = now;
    int64_t limit = SESSIONS_DEFAULT_LIMIT;
    int64_t count = 0;
    int found_profile = 0;
    int found_active = 0;
    int active_filter = -1;
    int result;
    bool truncated = false;

    if (query != NULL &&
        (api_query_i64(query, "from", &from) < 0 || api_query_i64(query, "to", &to) < 0 ||
         api_query_i64(query, "limit", &limit) < 0 ||
         (found_profile = api_query_text(query, "profile", profile, sizeof(profile))) < 0 ||
         (found_active = api_query_text(query, "active", active_text,
                                        sizeof(active_text))) < 0)) {
        api_send_text_response(out, 400, "Bad Request",
                               "{\"error\":\"invalid query parameter\"}\n");
        return;
    }
    if (from < 0 || to < from || limit < 1 || limit > SESSIONS_MAX_LIMIT) {
        api_send_text_response(out, 400, "Bad Request",
                               "{\"error\":\"expected from>=0, to>=from, limit=1..500\"}\n");
        return;
    }
    if (found_profile > 0 && !session_profile_valid(profile)) {
        api_send_text_response(out, 400, "Bad Request",
                               "{\"error\":\"invalid profile\"}\n");
        return;
    }
    if (found_active > 0) {
        if (strcmp(active_text, "1") == 0 || strcmp(active_text, "true") == 0) {
            active_filter = 1;
        } else if (strcmp(active_text, "0") == 0 || strcmp(active_text, "false") == 0) {
            active_filter = 0;
        } else {
            api_send_text_response(out, 400, "Bad Request",
                                   "{\"error\":\"invalid active (1, 0, true, false)\"}\n");
            return;
        }
    }
    /* A session belongs to the range when it overlaps it (an active one lasts until now). */
    if (sqlite3_prepare_v2(database,
                           "SELECT id,profile,name,note,start_utc,stop_utc,source,"
                           "start_client,stop_client FROM sessions "
                           "WHERE start_utc<=?1 AND (stop_utc IS NULL OR stop_utc>=?2) "
                           "AND (?3 IS NULL OR profile=?3) "
                           "AND (?4<0 OR (?4=1 AND stop_utc IS NULL) OR "
                           "(?4=0 AND stop_utc IS NOT NULL)) "
                           "ORDER BY start_utc DESC,id DESC LIMIT ?5;",
                           -1, &statement, NULL) != SQLITE_OK) {
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"sessions query failed\"}\n");
        return;
    }
    (void)sqlite3_bind_int64(statement, 1, to);
    (void)sqlite3_bind_int64(statement, 2, from);
    if (found_profile > 0) {
        (void)sqlite3_bind_text(statement, 3, profile, -1, SQLITE_TRANSIENT);
    }
    (void)sqlite3_bind_int(statement, 4, active_filter);
    (void)sqlite3_bind_int64(statement, 5, limit + 1);

    strbuf_init(&body, STRBUF_DEFAULT_LIMIT);
    (void)strbuf_appendf(&body, "{\"from\":%" PRId64 ",\"to\":%" PRId64 ",\"limit\":%" PRId64
                         ",\"sessions\":[", from, to, limit);
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        session_t session;

        if (count == limit) {
            truncated = true;
            break;
        }
        memset(&session, 0, sizeof(session));
        session.id = (int64_t)sqlite3_column_int64(statement, 0);
        if (session_get(database, session.id, &session) != 1) {
            continue;
        }
        if (count > 0) {
            (void)strbuf_append(&body, ",", 1u);
        }
        append_session(&body, &session, now);
        ++count;
    }
    (void)sqlite3_finalize(statement);
    if (result != SQLITE_ROW && result != SQLITE_DONE) {
        strbuf_free(&body);
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"sessions query failed\"}\n");
        return;
    }
    (void)strbuf_appendf(&body, "],\"count\":%" PRId64 ",\"truncated\":%s}\n", count,
                         truncated ? "true" : "false");
    api_send_json_body(out, &body);
    strbuf_free(&body);
}

static void handle_current(api_server_t *server, sqlite3 *database, strbuf_t *out)
{
    strbuf_t body;
    session_t session;
    int found = session_get_active(database, &session);

    if (found < 0) {
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"sessions query failed\"}\n");
        return;
    }
    strbuf_init(&body, 64u * 1024u);
    (void)strbuf_append(&body, "{\"session\":", 11u);
    if (found > 0) {
        append_session(&body, &session, (int64_t)api_current_time(server));
    } else {
        (void)strbuf_append(&body, "null", 4u);
    }
    (void)strbuf_appendf(&body, ",\"writable\":%s,\"source\":\"%s\"}\n",
                         server->sessions_writable ? "true" : "false", server->source);
    api_send_json_body(out, &body);
    strbuf_free(&body);
}

static void handle_profiles(api_server_t *server, sqlite3 *database, strbuf_t *out)
{
    sqlite3_stmt *statement = NULL;
    strbuf_t body;
    int index;
    int result;
    bool first = true;

    (void)server;
    if (sqlite3_prepare_v2(database,
                           "SELECT profile,COUNT(*),MAX(start_utc) FROM sessions "
                           "GROUP BY profile ORDER BY MAX(start_utc) DESC LIMIT 200;",
                           -1, &statement, NULL) != SQLITE_OK) {
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"sessions query failed\"}\n");
        return;
    }
    strbuf_init(&body, 256u * 1024u);
    (void)strbuf_appendf(&body, "{\"default\":\"%s\",\"builtin\":[", SESSION_DEFAULT_PROFILE);
    for (index = 0; index < SESSION_BUILTIN_COUNT; ++index) {
        (void)strbuf_appendf(&body, "%s\"%s\"", index == 0 ? "" : ",",
                             session_builtin_profiles[index]);
    }
    (void)strbuf_append(&body, "],\"used\":[", 10u);
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        const unsigned char *profile = sqlite3_column_text(statement, 0);

        (void)strbuf_appendf(&body, "%s{\"profile\":", first ? "" : ",");
        (void)json_append_string(&body, profile != NULL ? (const char *)profile : "");
        (void)strbuf_appendf(&body, ",\"builtin\":%s,\"count\":%" PRId64
                             ",\"last_start_utc\":%" PRId64 "}",
                             session_is_builtin_profile((const char *)profile) ? "true" : "false",
                             (int64_t)sqlite3_column_int64(statement, 1),
                             (int64_t)sqlite3_column_int64(statement, 2));
        first = false;
    }
    (void)sqlite3_finalize(statement);
    if (result != SQLITE_DONE) {
        strbuf_free(&body);
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"sessions query failed\"}\n");
        return;
    }
    (void)strbuf_append(&body, "]}\n", 3u);
    api_send_json_body(out, &body);
    strbuf_free(&body);
}

static void handle_detail(api_server_t *server, sqlite3 *database, strbuf_t *out,
                          int64_t id)
{
    strbuf_t body;
    session_t session;
    int found = session_get(database, id, &session);

    if (found < 0) {
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"sessions query failed\"}\n");
        return;
    }
    if (found == 0) {
        api_send_text_response(out, 404, "Not Found",
                               "{\"error\":\"session not found\"}\n");
        return;
    }
    strbuf_init(&body, 256u * 1024u);
    if (append_session_with_stats(server, database, &body, &session,
                                  (int64_t)api_current_time(server), out) == 0) {
        (void)strbuf_append(&body, "\n", 1u);
        api_send_json_body(out, &body);
    }
    strbuf_free(&body);
}

/* ids=1,2,3 -> array; number of elements or -1. */
static int parse_ids(const char *text, int64_t ids[SESSION_COMPARE_MAX])
{
    const char *position = text;
    int count = 0;

    while (*position != '\0') {
        char *end = NULL;
        long long value;
        int index;

        if (*position < '1' || *position > '9' || count >= SESSION_COMPARE_MAX) {
            return -1;
        }
        value = strtoll(position, &end, 10);
        if (end == NULL || value < 1 || value > INT64_C(9007199254740991) ||
            (*end != ',' && *end != '\0')) {
            return -1;
        }
        for (index = 0; index < count; ++index) {
            if (ids[index] == (int64_t)value) {
                return -1;
            }
        }
        ids[count++] = (int64_t)value;
        if (*end == ',') {
            ++end;
            if (*end == '\0') {
                return -1;
            }
        }
        position = end;
    }
    return count;
}

static void handle_compare(api_server_t *server, sqlite3 *database, strbuf_t *out,
                           const char *query)
{
    char text[128];
    int64_t ids[SESSION_COMPARE_MAX];
    int64_t now = (int64_t)api_current_time(server);
    strbuf_t body;
    int count;
    int index;
    int found = query != NULL ? api_query_text(query, "ids", text, sizeof(text)) : 0;

    count = found > 0 ? parse_ids(text, ids) : -1;
    if (count < SESSION_COMPARE_MIN) {
        api_send_text_response(out, 400, "Bad Request",
                               "{\"error\":\"expected ids=ID,ID[,ID[,ID]] (2-4 different "
                               "session ids)\"}\n");
        return;
    }
    strbuf_init(&body, STRBUF_DEFAULT_LIMIT);
    (void)strbuf_append(&body, "{\"sessions\":[", 13u);
    for (index = 0; index < count; ++index) {
        session_t session;
        int status = session_get(database, ids[index], &session);

        if (status <= 0) {
            char message[80];

            (void)snprintf(message, sizeof(message), "session %" PRId64 " not found",
                           ids[index]);
            send_error(out, status < 0 ? 500 : 404,
                       status < 0 ? "Internal Server Error" : "Not Found",
                       status < 0 ? "sessions query failed" : message);
            strbuf_free(&body);
            return;
        }
        if (index > 0) {
            (void)strbuf_append(&body, ",", 1u);
        }
        if (append_session_with_stats(server, database, &body, &session, now, out) != 0) {
            strbuf_free(&body);
            return;
        }
    }
    (void)strbuf_append(&body, "]}\n", 3u);
    api_send_json_body(out, &body);
    strbuf_free(&body);
}

void api_handle_sessions(api_server_t *server, sqlite3 *database, strbuf_t *out,
                         const char *subpath, const char *query)
{
    if (!require_sessions(database, out)) {
        return;
    }
    if (subpath[0] == '\0') {
        handle_list(server, database, out, query);
    } else if (strcmp(subpath, "/current") == 0) {
        handle_current(server, database, out);
    } else if (strcmp(subpath, "/profiles") == 0) {
        handle_profiles(server, database, out);
    } else if (strcmp(subpath, "/compare") == 0) {
        handle_compare(server, database, out, query);
    } else {
        const char *digits = subpath + 1;
        char *end = NULL;
        long long id;

        if (subpath[0] != '/' || digits[0] < '1' || digits[0] > '9') {
            api_send_text_response(out, 404, "Not Found",
                                   "{\"error\":\"endpoint not found\"}\n");
            return;
        }
        id = strtoll(digits, &end, 10);
        if (end == NULL || *end != '\0' || id < 1 || id > INT64_C(9007199254740991)) {
            api_send_text_response(out, 404, "Not Found",
                                   "{\"error\":\"endpoint not found\"}\n");
            return;
        }
        handle_detail(server, database, out, (int64_t)id);
    }
}

/* ------------------------------------------------------------------ */
/* Zapis (POST)                                                        */
/* ------------------------------------------------------------------ */

bool api_is_session_write_path(const char *target)
{
    return strcmp(target, "/api/v1/sessions/start") == 0 ||
           strcmp(target, "/api/v1/sessions/stop") == 0;
}

void api_sessions_close(api_server_t *server)
{
    if (server->write_database != NULL) {
        (void)sqlite3_close(server->write_database);
        server->write_database = NULL;
    }
}

static sqlite3 *ensure_write_database(api_server_t *server)
{
    sqlite3 *database = NULL;
    int64_t now = api_monotonic_ms();

    if (server->write_database != NULL) {
        return server->write_database;
    }
    if (now < server->next_write_retry_ms) {
        return NULL;
    }
    /* No SQLITE_OPEN_CREATE: the main psud thread creates and migrates the database. */
    if (sqlite3_open_v2(server->database_path, &database,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOMUTEX, NULL) != SQLITE_OK ||
        sqlite3_busy_timeout(database, SESSIONS_WRITE_BUSY_MS) != SQLITE_OK ||
        sqlite3_exec(database, "PRAGMA synchronous=NORMAL;", NULL, NULL, NULL) != SQLITE_OK ||
        !session_table_exists(database)) {
        if (database != NULL) {
            (void)sqlite3_close(database);
        }
        server->next_write_retry_ms = now + SESSIONS_WRITE_RETRY_MS;
        return NULL;
    }
    server->write_database = database;
    return database;
}

/* Allowed Origin: http://localhost, http://127.0.0.1 or http://[::1]
 * (any port). "null" and everything else = rejected. */
static bool origin_is_local(const char *origin)
{
    static const char *const hosts[] = {"localhost", "127.0.0.1", "[::1]"};
    size_t index;

    if (strncasecmp(origin, "http://", 7u) != 0) {
        return false;
    }
    origin += 7;
    for (index = 0u; index < sizeof(hosts) / sizeof(hosts[0]); ++index) {
        size_t length = strlen(hosts[index]);

        if (strncasecmp(origin, hosts[index], length) == 0) {
            const char *rest = origin + length;

            if (*rest == '\0' || strcmp(rest, "/") == 0) {
                return true;
            }
            if (*rest == ':') {
                ++rest;
                if (*rest == '\0') {
                    return false;
                }
                while (*rest >= '0' && *rest <= '9') {
                    ++rest;
                }
                return *rest == '\0' || strcmp(rest, "/") == 0;
            }
        }
    }
    return false;
}

static bool content_type_is_json(const char *value)
{
    size_t length = strlen("application/json");

    return strncasecmp(value, "application/json", length) == 0 &&
           (value[length] == '\0' || value[length] == ';' || value[length] == ' ');
}

/* Request body after the blank line; *length from Content-Length (0 = none). */
static const char *request_body(const char *request, size_t *length)
{
    const char *crlf = strstr(request, "\r\n\r\n");
    const char *lf = strstr(request, "\n\n");
    const char *body;
    char value[32];
    size_t available;

    *length = 0u;
    if (crlf == NULL && lf == NULL) {
        return "";
    }
    body = (crlf != NULL && (lf == NULL || crlf < lf)) ? crlf + 4 : lf + 2;
    available = strlen(body);
    if (api_find_header(request, "content-length:", value, sizeof(value)) == 1) {
        unsigned long long declared = strtoull(value, NULL, 10);

        *length = declared < available ? (size_t)declared : available;
    }
    return body;
}

void api_handle_session_write(api_server_t *server, const char *request,
                              strbuf_t *out, const char *target)
{
    char client[SESSION_CLIENT_MAX + 8u];
    char header[256];
    char error[192];
    session_request_t parsed;
    session_t session;
    sqlite3 *database;
    strbuf_t body;
    const char *content;
    size_t content_length;
    int64_t now_ms;
    int found;
    int result;
    bool start = strcmp(target, "/api/v1/sessions/start") == 0;

    if (!server->sessions_writable) {
        api_send_text_response(out, 403, "Forbidden",
                               "{\"error\":\"API is read-only (psud --api-read-only); "
                               "sessions cannot be started or stopped\"}\n");
        return;
    }
    found = api_find_header(request, "x-psu-client:", client, sizeof(client));
    if (found != 1 || !session_client_valid(client)) {
        api_send_text_response(out, 403, "Forbidden",
                               "{\"error\":\"missing or invalid X-PSU-Client header "
                               "(1-32 characters A-Z, a-z, 0-9, '.', '_', '-')\"}\n");
        return;
    }
    found = api_find_header(request, "origin:", header, sizeof(header));
    if (found < 0 || (found == 1 && !origin_is_local(header))) {
        api_send_text_response(out, 403, "Forbidden",
                               "{\"error\":\"cross-origin request rejected\"}\n");
        return;
    }
    found = api_find_header(request, "sec-fetch-site:", header, sizeof(header));
    if (found == 1 && strcasecmp(header, "cross-site") == 0) {
        api_send_text_response(out, 403, "Forbidden",
                               "{\"error\":\"cross-site request rejected\"}\n");
        return;
    }
    content = request_body(request, &content_length);
    if (content_length > 0u) {
        found = api_find_header(request, "content-type:", header, sizeof(header));
        if (found != 1 || !content_type_is_json(header)) {
            api_send_text_response(out, 415, "Unsupported Media Type",
                                   "{\"error\":\"Content-Type: application/json required\"}\n");
            return;
        }
    }
    now_ms = api_monotonic_ms();
    if (now_ms - server->write_window_start_ms >= SESSIONS_WRITE_WINDOW_MS) {
        server->write_window_start_ms = now_ms;
        server->write_count = 0u;
    }
    if (server->write_count >= SESSIONS_WRITE_LIMIT) {
        api_send_text_response(out, 429, "Too Many Requests",
                               "{\"error\":\"too many session changes; try again later\"}\n");
        return;
    }
    ++server->write_count;
    result = start ? session_parse_start(content, content_length, &parsed, error, sizeof(error))
                   : session_parse_stop(content, content_length, &parsed, error, sizeof(error));
    if (result != 0) {
        send_error(out, 400, "Bad Request", error);
        return;
    }
    database = ensure_write_database(server);
    if (database == NULL) {
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"sessions table not writable (database "
                               "unavailable or schema < 5)\"}\n");
        return;
    }
    error[0] = '\0';
    result = start ? session_start(database, &parsed, (int64_t)api_current_time(server),
                                   server->source, client, &session, error, sizeof(error))
                   : session_stop(database, &parsed, (int64_t)api_current_time(server),
                                  client, &session, error, sizeof(error));
    strbuf_init(&body, 64u * 1024u);
    switch (result) {
    case SESSION_OK:
        (void)strbuf_append(&body, "{\"session\":", 11u);
        append_session(&body, &session, (int64_t)api_current_time(server));
        (void)strbuf_append(&body, "}\n", 2u);
        api_send_json_body(out, &body);
        break;
    case SESSION_ERR_ACTIVE:
        (void)strbuf_appendf(&body, "{\"error\":\"another session is active\","
                             "\"active_session_id\":%" PRId64 "}\n", session.id);
        api_send_text_response(out, 409, "Conflict", body.data);
        break;
    case SESSION_ERR_NONE_ACTIVE:
        api_send_text_response(out, 409, "Conflict", "{\"error\":\"no active session\"}\n");
        break;
    case SESSION_ERR_NOT_ACTIVE:
        api_send_text_response(out, 409, "Conflict",
                               "{\"error\":\"session already stopped\"}\n");
        break;
    case SESSION_ERR_NOT_FOUND:
        api_send_text_response(out, 404, "Not Found", "{\"error\":\"session not found\"}\n");
        break;
    default:
        /* The connection may be permanently broken (e.g. the database file was
         * replaced): the next write opens it again. */
        api_sessions_close(server);
        send_error(out, 503, "Service Unavailable",
                   error[0] != '\0' ? error : "database write failed");
        break;
    }
    strbuf_free(&body);
}
