/*
 * Measurement sessions - validation, reading and writing the sessions table,
 * and session statistics. Description: sessions.h, docs/SESSIONS.md.
 */
#define _GNU_SOURCE

#include "sessions.h"

#include "json_reader.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const session_builtin_profiles[SESSION_BUILTIN_COUNT] = {
    "idle", "gaming", "high_load", "benchmark"
};

static void set_error(char *buffer, size_t size, const char *message)
{
    if (buffer != NULL && size > 0u) {
        (void)snprintf(buffer, size, "%s", message != NULL ? message : "session error");
    }
}

bool session_profile_valid(const char *profile)
{
    size_t length = 0u;

    if (profile == NULL || profile[0] == '\0') {
        return false;
    }
    for (; profile[length] != '\0'; ++length) {
        char c = profile[length];

        if (length >= SESSION_PROFILE_MAX ||
            !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

bool session_client_valid(const char *client)
{
    size_t length = 0u;

    if (client == NULL || client[0] == '\0') {
        return false;
    }
    for (; client[length] != '\0'; ++length) {
        char c = client[length];

        if (length >= SESSION_CLIENT_MAX ||
            !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-' || c == '.')) {
            return false;
        }
    }
    return true;
}

bool session_is_builtin_profile(const char *profile)
{
    int index;

    for (index = 0; index < SESSION_BUILTIN_COUNT; ++index) {
        if (profile != NULL && strcmp(profile, session_builtin_profiles[index]) == 0) {
            return true;
        }
    }
    return false;
}

bool session_text_valid(const char *text, size_t max_bytes, bool allow_newlines)
{
    const unsigned char *p = (const unsigned char *)text;
    size_t length;

    if (text == NULL) {
        return false;
    }
    length = strlen(text);
    if (length > max_bytes) {
        return false;
    }
    while (*p != 0u) {
        unsigned int c = *p;
        unsigned int code;
        int extra;
        int index;

        if (c < 0x80u) {
            if ((c < 0x20u && !(allow_newlines && (c == '\n' || c == '\t'))) || c == 0x7fu) {
                return false;
            }
            ++p;
            continue;
        }
        if (c >= 0xc2u && c <= 0xdfu) {
            extra = 1;
            code = c & 0x1fu;
        } else if (c >= 0xe0u && c <= 0xefu) {
            extra = 2;
            code = c & 0x0fu;
        } else if (c >= 0xf0u && c <= 0xf4u) {
            extra = 3;
            code = c & 0x07u;
        } else {
            return false;
        }
        for (index = 1; index <= extra; ++index) {
            if ((p[index] & 0xc0u) != 0x80u) {
                return false;
            }
            code = (code << 6) | (p[index] & 0x3fu);
        }
        if ((extra == 2 && code < 0x800u) || (extra == 3 && code < 0x10000u) ||
            code > 0x10ffffu || (code >= 0xd800u && code <= 0xdfffu) ||
            (code >= 0x80u && code < 0xa0u)) {
            return false;
        }
        p += extra + 1;
    }
    return true;
}

/* Common body parser: a JSON object with allowed keys. */
static int parse_body(const char *body, size_t length, bool stop,
                      session_request_t *out, char *error, size_t error_size)
{
    json_value_t *root;
    char parse_error[128];
    size_t index;
    int status = 0;

    memset(out, 0, sizeof(*out));
    (void)snprintf(out->profile, sizeof(out->profile), "%s", SESSION_DEFAULT_PROFILE);
    if (length > SESSION_BODY_MAX) {
        set_error(error, error_size, "request body too large");
        return -1;
    }
    {
        size_t position = 0u;

        while (position < length && (body[position] == ' ' || body[position] == '\t' ||
                                     body[position] == '\r' || body[position] == '\n')) {
            ++position;
        }
        if (position == length) {
            return 0;   /* no body = {} */
        }
    }
    if (memchr(body, '\0', length) != NULL || memmem(body, length, "\\u0000", 6u) != NULL) {
        /* NUL (also as \u0000) would silently truncate the text. */
        set_error(error, error_size, "invalid JSON body");
        return -1;
    }
    root = json_parse(body, length, parse_error, sizeof(parse_error));
    if (root == NULL || root->type != JSON_OBJECT) {
        set_error(error, error_size, "request body must be a JSON object");
        json_free(root);
        return -1;
    }
    for (index = 0u; index < root->count && status == 0; ++index) {
        const json_value_t *item = root->items[index];
        const char *key = item->key != NULL ? item->key : "";

        if (!stop && strcmp(key, "profile") == 0) {
            if (item->type != JSON_STRING || !session_profile_valid(item->text)) {
                set_error(error, error_size,
                          "profile: 1-32 characters a-z, 0-9, '_' or '-'");
                status = -1;
            } else {
                (void)snprintf(out->profile, sizeof(out->profile), "%s", item->text);
            }
        } else if (!stop && strcmp(key, "name") == 0) {
            if (item->type != JSON_STRING ||
                !session_text_valid(item->text, SESSION_NAME_MAX, false)) {
                set_error(error, error_size,
                          "name: UTF-8 text up to 80 bytes without control characters");
                status = -1;
            } else {
                (void)snprintf(out->name, sizeof(out->name), "%s", item->text);
            }
        } else if (strcmp(key, "note") == 0) {
            if (item->type != JSON_STRING ||
                !session_text_valid(item->text, SESSION_NOTE_MAX, true)) {
                set_error(error, error_size,
                          "note: UTF-8 text up to 1000 bytes (control characters "
                          "other than newline and tab are not allowed)");
                status = -1;
            } else {
                (void)snprintf(out->note, sizeof(out->note), "%s", item->text);
                out->has_note = true;
            }
        } else if (stop && strcmp(key, "id") == 0) {
            if (item->type != JSON_NUMBER || !(item->number >= 1.0) ||
                item->number > 9007199254740991.0 || floor(item->number) != item->number) {
                set_error(error, error_size, "id: positive integer");
                status = -1;
            } else {
                out->id = (int64_t)item->number;
            }
        } else {
            char message[96];

            (void)snprintf(message, sizeof(message), "unknown field: %.40s", key);
            set_error(error, error_size, message);
            status = -1;
        }
    }
    json_free(root);
    return status;
}

int session_parse_start(const char *body, size_t length, session_request_t *out,
                        char *error, size_t error_size)
{
    return parse_body(body, length, false, out, error, error_size);
}

int session_parse_stop(const char *body, size_t length, session_request_t *out,
                       char *error, size_t error_size)
{
    return parse_body(body, length, true, out, error, error_size);
}

/* ------------------------------------------------------------------ */
/* Odczyt                                                              */
/* ------------------------------------------------------------------ */

#define SESSION_COLUMNS "id,profile,name,note,start_utc,stop_utc,source," \
                        "start_client,stop_client"

static void copy_column(char *destination, size_t capacity, sqlite3_stmt *statement,
                        int column)
{
    const unsigned char *text = sqlite3_column_text(statement, column);

    (void)snprintf(destination, capacity, "%s", text != NULL ? (const char *)text : "");
}

static void read_row(sqlite3_stmt *statement, session_t *out)
{
    memset(out, 0, sizeof(*out));
    out->id = (int64_t)sqlite3_column_int64(statement, 0);
    copy_column(out->profile, sizeof(out->profile), statement, 1);
    copy_column(out->name, sizeof(out->name), statement, 2);
    copy_column(out->note, sizeof(out->note), statement, 3);
    out->start_utc = (int64_t)sqlite3_column_int64(statement, 4);
    out->active = sqlite3_column_type(statement, 5) == SQLITE_NULL;
    out->stop_utc = out->active ? 0 : (int64_t)sqlite3_column_int64(statement, 5);
    copy_column(out->source, sizeof(out->source), statement, 6);
    copy_column(out->start_client, sizeof(out->start_client), statement, 7);
    copy_column(out->stop_client, sizeof(out->stop_client), statement, 8);
}

static int query_one(sqlite3 *database, const char *sql, int64_t id, session_t *out)
{
    sqlite3_stmt *statement = NULL;
    int result;

    if (sqlite3_prepare_v2(database, sql, -1, &statement, NULL) != SQLITE_OK) {
        return -1;
    }
    if (id > 0) {
        (void)sqlite3_bind_int64(statement, 1, id);
    }
    result = sqlite3_step(statement);
    if (result == SQLITE_ROW) {
        read_row(statement, out);
        (void)sqlite3_finalize(statement);
        return 1;
    }
    (void)sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int session_get(sqlite3 *database, int64_t id, session_t *out)
{
    return query_one(database, "SELECT " SESSION_COLUMNS " FROM sessions WHERE id=?1;",
                     id, out);
}

int session_get_active(sqlite3 *database, session_t *out)
{
    return query_one(database, "SELECT " SESSION_COLUMNS " FROM sessions "
                     "WHERE stop_utc IS NULL ORDER BY id DESC LIMIT 1;", 0, out);
}

bool session_table_exists(sqlite3 *database)
{
    return database != NULL &&
           sqlite3_exec(database, "SELECT 1 FROM sessions LIMIT 0;", NULL, NULL,
                        NULL) == SQLITE_OK;
}

/* ------------------------------------------------------------------ */
/* Zapis                                                               */
/* ------------------------------------------------------------------ */

static int exec_simple(sqlite3 *database, const char *sql, char *error, size_t error_size)
{
    if (sqlite3_exec(database, sql, NULL, NULL, NULL) != SQLITE_OK) {
        set_error(error, error_size, sqlite3_errmsg(database));
        return -1;
    }
    return 0;
}

static void rollback(sqlite3 *database)
{
    (void)sqlite3_exec(database, "ROLLBACK;", NULL, NULL, NULL);
}

int session_start(sqlite3 *database, const session_request_t *request,
                  int64_t now_utc, const char *source, const char *client,
                  session_t *out, char *error, size_t error_size)
{
    sqlite3_stmt *statement = NULL;
    session_t active;
    int found;
    int64_t id;

    if (exec_simple(database, "BEGIN IMMEDIATE;", error, error_size) != 0) {
        return SESSION_ERR_DB;
    }
    found = session_get_active(database, &active);
    if (found != 0) {
        rollback(database);
        if (found > 0) {
            *out = active;
            return SESSION_ERR_ACTIVE;
        }
        set_error(error, error_size, sqlite3_errmsg(database));
        return SESSION_ERR_DB;
    }
    if (sqlite3_prepare_v2(database,
                           "INSERT INTO sessions(profile,name,note,start_utc,stop_utc,"
                           "source,start_client,stop_client,updated_utc) "
                           "VALUES(?1,?2,?3,?4,NULL,?5,?6,NULL,?4);",
                           -1, &statement, NULL) != SQLITE_OK ||
        sqlite3_bind_text(statement, 1, request->profile, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_text(statement, 2, request->name, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_text(statement, 3, request->note, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 4, now_utc) != SQLITE_OK ||
        sqlite3_bind_text(statement, 5, source, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_text(statement, 6, client, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_step(statement) != SQLITE_DONE) {
        set_error(error, error_size, sqlite3_errmsg(database));
        (void)sqlite3_finalize(statement);
        rollback(database);
        return SESSION_ERR_DB;
    }
    (void)sqlite3_finalize(statement);
    id = (int64_t)sqlite3_last_insert_rowid(database);
    if (exec_simple(database, "COMMIT;", error, error_size) != 0) {
        rollback(database);
        return SESSION_ERR_DB;
    }
    return session_get(database, id, out) == 1 ? SESSION_OK : SESSION_ERR_DB;
}

int session_stop(sqlite3 *database, const session_request_t *request,
                 int64_t now_utc, const char *client, session_t *out,
                 char *error, size_t error_size)
{
    sqlite3_stmt *statement = NULL;
    session_t target;
    int found;
    int64_t stop_utc;

    if (exec_simple(database, "BEGIN IMMEDIATE;", error, error_size) != 0) {
        return SESSION_ERR_DB;
    }
    found = request->id > 0 ? session_get(database, request->id, &target) :
                              session_get_active(database, &target);
    if (found <= 0) {
        rollback(database);
        if (found < 0) {
            set_error(error, error_size, sqlite3_errmsg(database));
            return SESSION_ERR_DB;
        }
        return request->id > 0 ? SESSION_ERR_NOT_FOUND : SESSION_ERR_NONE_ACTIVE;
    }
    if (!target.active) {
        rollback(database);
        *out = target;
        return SESSION_ERR_NOT_ACTIVE;
    }
    /* System clock moved back: the end cannot precede the start. */
    stop_utc = now_utc < target.start_utc ? target.start_utc : now_utc;
    if (sqlite3_prepare_v2(database,
                           "UPDATE sessions SET stop_utc=?1,stop_client=?2,updated_utc=?3,"
                           "note=CASE WHEN ?4 THEN ?5 ELSE note END "
                           "WHERE id=?6 AND stop_utc IS NULL;",
                           -1, &statement, NULL) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 1, stop_utc) != SQLITE_OK ||
        sqlite3_bind_text(statement, 2, client, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 3, now_utc) != SQLITE_OK ||
        sqlite3_bind_int(statement, 4, request->has_note ? 1 : 0) != SQLITE_OK ||
        sqlite3_bind_text(statement, 5, request->note, -1, SQLITE_TRANSIENT) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 6, target.id) != SQLITE_OK ||
        sqlite3_step(statement) != SQLITE_DONE) {
        set_error(error, error_size, sqlite3_errmsg(database));
        (void)sqlite3_finalize(statement);
        rollback(database);
        return SESSION_ERR_DB;
    }
    (void)sqlite3_finalize(statement);
    if (exec_simple(database, "COMMIT;", error, error_size) != 0) {
        rollback(database);
        return SESSION_ERR_DB;
    }
    return session_get(database, target.id, out) == 1 ? SESSION_OK : SESSION_ERR_DB;
}

/* ------------------------------------------------------------------ */
/* Statystyki                                                          */
/* ------------------------------------------------------------------ */

static int stats_row(const an_row_t *row, void *context)
{
    session_stats_t *stats = context;
    int field;

    stats->valid_samples += (double)row->weight;
    for (field = 0; field < AN_FIELD_COUNT; ++field) {
        an_stat_add(&stats->fields[field], row->avg[field], (double)row->weight,
                    row->min[field], row->max[field]);
    }
    if (isfinite(row->avg[AN_POWER])) {
        stats->energy_wh += row->avg[AN_POWER] * (double)row->weight;
    }
    return 0;
}

static int count_events(sqlite3 *database, session_stats_t *stats)
{
    static const char *const levels[3] = {"info", "warning", "critical"};
    sqlite3_stmt *statement = NULL;
    int result;

    if (sqlite3_exec(database, "SELECT 1 FROM events LIMIT 0;", NULL, NULL, NULL) !=
        SQLITE_OK) {
        stats->events_available = false;
        return 0;
    }
    stats->events_available = true;
    if (sqlite3_prepare_v2(database,
                           "SELECT level,COUNT(*) FROM events WHERE start_utc<=?1 AND "
                           "(end_utc IS NULL OR end_utc>=?2) GROUP BY level;",
                           -1, &statement, NULL) != SQLITE_OK) {
        return -1;
    }
    (void)sqlite3_bind_int64(statement, 1, stats->to);
    (void)sqlite3_bind_int64(statement, 2, stats->from);
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        const unsigned char *level = sqlite3_column_text(statement, 0);
        int64_t count = (int64_t)sqlite3_column_int64(statement, 1);
        int index;

        stats->events_total += count;
        for (index = 0; index < 3; ++index) {
            if (level != NULL && strcmp((const char *)level, levels[index]) == 0) {
                stats->events_by_level[index] += count;
            }
        }
    }
    (void)sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

int session_compute_stats(sqlite3 *database, const session_t *session,
                          int64_t now_utc, bool has_quality,
                          double sample_period_s, session_stats_t *out,
                          char *error, size_t error_size)
{
    an_query_t query;
    int field;

    memset(out, 0, sizeof(*out));
    for (field = 0; field < AN_FIELD_COUNT; ++field) {
        an_stat_init(&out->fields[field]);
    }
    out->from = session->start_utc;
    out->to = session->active ? now_utc : session->stop_utc;
    if (out->to < out->from) {
        out->to = out->from;
    }
    out->duration_seconds = out->to - out->from;
    out->source = out->duration_seconds <= SESSION_RAW_STATS_MAX_SECONDS ?
                  AN_SOURCE_RAW : AN_SOURCE_MINUTE;
    if (!(sample_period_s > 0.0)) {
        sample_period_s = 1.0;
    }
    memset(&query, 0, sizeof(query));
    query.database = database;
    query.source = out->source;
    query.from = out->from;
    query.to = out->to;
    query.has_quality = has_quality;
    if (an_scan(&query, stats_row, out, &out->counts, error, error_size) != 0) {
        return -1;
    }
    out->energy_wh = out->energy_wh * sample_period_s / 3600.0;
    if (out->duration_seconds > 0) {
        out->coverage_percent = out->valid_samples * sample_period_s * 100.0 /
                                (double)out->duration_seconds;
        if (out->coverage_percent > 100.0) {
            out->coverage_percent = 100.0;
        }
    } else {
        out->coverage_percent = NAN;
    }
    if (count_events(database, out) != 0) {
        set_error(error, error_size, sqlite3_errmsg(database));
        return -1;
    }
    return 0;
}
