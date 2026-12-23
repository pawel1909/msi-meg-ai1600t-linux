/*
 * /api/v1/events (event list with filters), /api/v1/events/summary
 * (counters in a range and active events) and /api/v1/events/rules
 * (effective rules). Read-only database access (the API connection is
 * read-only); events are written by the main psud thread. Field descriptions:
 * docs/HTTP_API.md and docs/EVENTS_AND_ANOMALIES.md.
 */
#define _GNU_SOURCE

#include "api_internal.h"
#include "events.h"
#include "json_out.h"
#include "rules.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#define EVENTS_DEFAULT_SPAN (INT64_C(7) * 86400)
#define EVENTS_DEFAULT_LIMIT 200
#define EVENTS_MAX_LIMIT 1000

static void bad_request(strbuf_t *out, const char *message)
{
    char body[256];

    (void)snprintf(body, sizeof(body), "{\"error\":\"%s\"}\n", message);
    api_send_text_response(out, 400, "Bad Request", body);
}

static int has_events_table(sqlite3 *database)
{
    return database != NULL &&
           sqlite3_exec(database, "SELECT 1 FROM events LIMIT 0;", NULL, NULL,
                        NULL) == SQLITE_OK;
}

/* No database or no events table (a database before schema 4): 503. */
static bool require_events(sqlite3 *database, strbuf_t *out)
{
    if (database == NULL) {
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"history database unavailable\"}\n");
        return false;
    }
    if (!has_events_table(database)) {
        api_send_text_response(out, 503, "Service Unavailable",
                               "{\"error\":\"events table not available (database "
                               "schema < 4; restart psud 1.7.0 to migrate)\"}\n");
        return false;
    }
    return true;
}

/* The from/to range (last 7 days by default); -1 = error (response sent). */
static int parse_range(api_server_t *server, const char *query, strbuf_t *out,
                       int64_t *from, int64_t *to)
{
    int found_from = 0;
    int found_to = 0;

    *to = (int64_t)api_current_time(server);
    if (query != NULL) {
        found_to = api_query_i64(query, "to", to);
        found_from = api_query_i64(query, "from", from);
    }
    if (found_from < 0 || found_to < 0) {
        bad_request(out, "invalid query parameter");
        return -1;
    }
    if (found_from == 0) {
        *from = *to - EVENTS_DEFAULT_SPAN;
        if (*from < 0) {
            *from = 0;
        }
    }
    if (*from < 0 || *to < *from) {
        bad_request(out, "expected from>=0 and to>=from");
        return -1;
    }
    return 0;
}

/* Comma-separated list of names -> bit mask; -1 = unknown name. */
static int parse_name_list(const char *text, int (*lookup)(const char *), int *mask)
{
    char item[40];
    const char *position = text;

    *mask = 0;
    while (*position != '\0') {
        const char *end = strchr(position, ',');
        size_t length = end != NULL ? (size_t)(end - position) : strlen(position);
        int index;

        if (length == 0u || length >= sizeof(item)) {
            return -1;
        }
        memcpy(item, position, length);
        item[length] = '\0';
        index = lookup(item);
        if (index < 0) {
            return -1;
        }
        *mask |= 1 << index;
        if (end == NULL) {
            break;
        }
        position = end + 1;
        if (*position == '\0') {
            return -1;
        }
    }
    return *mask != 0 ? 0 : -1;
}

static int type_lookup(const char *name)
{
    return event_type_from_name(name);
}

static int level_lookup(const char *name)
{
    return event_level_from_name(name);
}

/* Appends a "name IN (...)" condition for the mask. */
static void append_in(strbuf_t *sql, const char *column, int mask, int count,
                      const char *(*name_of)(int))
{
    bool first = true;
    int index;

    (void)strbuf_appendf(sql, " AND %s IN (", column);
    for (index = 0; index < count; ++index) {
        if ((mask & (1 << index)) != 0) {
            (void)strbuf_appendf(sql, "%s'%s'", first ? "" : ",", name_of(index));
            first = false;
        }
    }
    (void)strbuf_append(sql, ")", 1u);
}

static const char *type_name_of(int index)
{
    return event_type_name((event_type_t)index);
}

static const char *level_name_of(int index)
{
    return event_level_name((event_level_t)index);
}

static void append_number_or_null(strbuf_t *body, sqlite3_stmt *statement, int column)
{
    char number[48];

    if (sqlite3_column_type(statement, column) == SQLITE_NULL) {
        (void)strbuf_append(body, "null", 4u);
        return;
    }
    (void)strbuf_appendf(body, "%s",
                         json_number(number, sizeof(number),
                                     sqlite3_column_double(statement, column), 9));
}

static void append_int_or_null(strbuf_t *body, sqlite3_stmt *statement, int column)
{
    if (sqlite3_column_type(statement, column) == SQLITE_NULL) {
        (void)strbuf_append(body, "null", 4u);
        return;
    }
    (void)strbuf_appendf(body, "%" PRId64, (int64_t)sqlite3_column_int64(statement, column));
}

static void append_text_or_null(strbuf_t *body, sqlite3_stmt *statement, int column)
{
    if (sqlite3_column_type(statement, column) == SQLITE_NULL) {
        (void)strbuf_append(body, "null", 4u);
        return;
    }
    (void)json_append_string(body, (const char *)sqlite3_column_text(statement, column));
}

/* Columns: 0 id, 1 type, 2 rule, 3 parameter, 4 level, 5 start, 6 end,
 * 7 value, 8 threshold, 9 occurrences, 10 acknowledged, 11 description,
 * 12 updated. */
#define EVENT_COLUMNS "id,type,rule,parameter,level,start_utc,end_utc,value," \
                      "threshold,occurrences,acknowledged_utc,description,updated_utc"

static void append_event(strbuf_t *body, sqlite3_stmt *statement, int64_t now)
{
    bool active = sqlite3_column_type(statement, 6) == SQLITE_NULL;
    int64_t start = sqlite3_column_int64(statement, 5);
    int64_t end = active ? now : sqlite3_column_int64(statement, 6);

    (void)strbuf_appendf(body, "{\"id\":%" PRId64 ",\"type\":",
                         (int64_t)sqlite3_column_int64(statement, 0));
    append_text_or_null(body, statement, 1);
    (void)strbuf_append(body, ",\"rule\":", 8u);
    append_text_or_null(body, statement, 2);
    (void)strbuf_append(body, ",\"parameter\":", 13u);
    append_text_or_null(body, statement, 3);
    (void)strbuf_append(body, ",\"level\":", 9u);
    append_text_or_null(body, statement, 4);
    (void)strbuf_appendf(body, ",\"start_utc\":%" PRId64 ",\"end_utc\":", start);
    append_int_or_null(body, statement, 6);
    (void)strbuf_appendf(body, ",\"active\":%s,\"duration_seconds\":%" PRId64
                         ",\"value\":", active ? "true" : "false",
                         end > start ? end - start : 0);
    append_number_or_null(body, statement, 7);
    (void)strbuf_append(body, ",\"threshold\":", 13u);
    append_number_or_null(body, statement, 8);
    (void)strbuf_appendf(body, ",\"occurrences\":%" PRId64 ",\"acknowledged\":%s,"
                         "\"acknowledged_utc\":",
                         (int64_t)sqlite3_column_int64(statement, 9),
                         sqlite3_column_type(statement, 10) == SQLITE_NULL ?
                         "false" : "true");
    append_int_or_null(body, statement, 10);
    (void)strbuf_append(body, ",\"description\":", 15u);
    append_text_or_null(body, statement, 11);
    (void)strbuf_appendf(body, ",\"updated_utc\":%" PRId64 "}",
                         (int64_t)sqlite3_column_int64(statement, 12));
}

void api_handle_events(api_server_t *server, sqlite3 *database, strbuf_t *out,
                       const char *query)
{
    strbuf_t sql;
    strbuf_t body;
    sqlite3_stmt *statement = NULL;
    char text[160];
    int64_t from = 0;
    int64_t to = 0;
    int64_t limit = EVENTS_DEFAULT_LIMIT;
    int64_t now = (int64_t)api_current_time(server);
    int type_mask = 0;
    int level_mask = 0;
    int active_filter = -1;   /* -1 = all, 0 = finished, 1 = active */
    int found;
    int64_t count = 0;
    int result;
    bool truncated = false;

    if (!require_events(database, out) || parse_range(server, query, out, &from, &to) != 0) {
        return;
    }
    if (query != NULL && api_query_i64(query, "limit", &limit) < 0) {
        bad_request(out, "invalid query parameter");
        return;
    }
    if (limit < 1 || limit > EVENTS_MAX_LIMIT) {
        bad_request(out, "expected limit=1..1000");
        return;
    }
    found = query != NULL ? api_query_text(query, "type", text, sizeof(text)) : 0;
    if (found < 0 || (found > 0 && parse_name_list(text, type_lookup, &type_mask) != 0)) {
        bad_request(out, "invalid type (threshold, statistical, communication, "
                    "invalid_reading, no_data, service)");
        return;
    }
    found = query != NULL ? api_query_text(query, "level", text, sizeof(text)) : 0;
    if (found < 0 || (found > 0 && parse_name_list(text, level_lookup, &level_mask) != 0)) {
        bad_request(out, "invalid level (info, warning, critical)");
        return;
    }
    found = query != NULL ? api_query_text(query, "active", text, sizeof(text)) : 0;
    if (found > 0) {
        if (strcmp(text, "1") == 0 || strcmp(text, "true") == 0) {
            active_filter = 1;
        } else if (strcmp(text, "0") == 0 || strcmp(text, "false") == 0) {
            active_filter = 0;
        } else {
            found = -1;
        }
    }
    if (found < 0) {
        bad_request(out, "invalid active (1, 0, true, false)");
        return;
    }

    strbuf_init(&sql, 4096u);
    /* An event belongs to the range when it overlaps it (an active one lasts
     * until now). Order: newest first. */
    (void)strbuf_appendf(&sql, "SELECT " EVENT_COLUMNS " FROM events "
                         "WHERE start_utc<=?1 AND (end_utc IS NULL OR end_utc>=?2)");
    if (type_mask != 0) {
        append_in(&sql, "type", type_mask, EVENT_TYPE_COUNT, type_name_of);
    }
    if (level_mask != 0) {
        append_in(&sql, "level", level_mask, EVENT_LEVEL_COUNT, level_name_of);
    }
    if (active_filter == 1) {
        (void)strbuf_appendf(&sql, " AND end_utc IS NULL");
    } else if (active_filter == 0) {
        (void)strbuf_appendf(&sql, " AND end_utc IS NOT NULL");
    }
    (void)strbuf_appendf(&sql, " ORDER BY start_utc DESC,id DESC LIMIT ?3;");
    if (sql.failed || sqlite3_prepare_v2(database, sql.data, -1, &statement, NULL) != SQLITE_OK) {
        strbuf_free(&sql);
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"events query failed\"}\n");
        return;
    }
    strbuf_free(&sql);
    (void)sqlite3_bind_int64(statement, 1, to);
    (void)sqlite3_bind_int64(statement, 2, from);
    (void)sqlite3_bind_int64(statement, 3, limit + 1);

    strbuf_init(&body, STRBUF_DEFAULT_LIMIT);
    (void)strbuf_appendf(&body, "{\"from\":%" PRId64 ",\"to\":%" PRId64
                         ",\"limit\":%" PRId64 ",\"events\":[", from, to, limit);
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        if (count == limit) {
            truncated = true;
            break;
        }
        if (count > 0) {
            (void)strbuf_append(&body, ",", 1u);
        }
        append_event(&body, statement, now);
        ++count;
    }
    (void)sqlite3_finalize(statement);
    if (result != SQLITE_ROW && result != SQLITE_DONE) {
        strbuf_free(&body);
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"events query failed\"}\n");
        return;
    }
    (void)strbuf_appendf(&body, "],\"count\":%" PRId64 ",\"truncated\":%s}\n", count,
                         truncated ? "true" : "false");
    api_send_json_body(out, &body);
    strbuf_free(&body);
}

int api_events_active_counts(sqlite3 *database, int64_t counts[EVENT_LEVEL_COUNT])
{
    sqlite3_stmt *statement = NULL;
    int index;
    int result;

    for (index = 0; index < EVENT_LEVEL_COUNT; ++index) {
        counts[index] = 0;
    }
    if (!has_events_table(database) ||
        sqlite3_prepare_v2(database, "SELECT level,COUNT(*) FROM events "
                           "WHERE end_utc IS NULL GROUP BY level;", -1, &statement,
                           NULL) != SQLITE_OK) {
        return -1;
    }
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        int level = event_level_from_name((const char *)sqlite3_column_text(statement, 0));

        if (level >= 0) {
            counts[level] += sqlite3_column_int64(statement, 1);
        }
    }
    (void)sqlite3_finalize(statement);
    return result == SQLITE_DONE ? 0 : -1;
}

static void append_rules_state(api_server_t *server, strbuf_t *body)
{
    size_t index;
    size_t enabled_threshold = 0u;
    size_t enabled_statistical = 0u;

    for (index = 0u; index < server->rules.threshold_count; ++index) {
        enabled_threshold += server->rules.threshold[index].enabled ? 1u : 0u;
    }
    for (index = 0u; index < server->rules.statistical_count; ++index) {
        enabled_statistical += server->rules.statistical[index].enabled ? 1u : 0u;
    }
    (void)strbuf_appendf(body, "{\"detection\":%s,\"source\":",
                         server->events_running ? "true" : "false");
    (void)json_append_string(body, server->rules_source);
    (void)strbuf_append(body, ",\"path\":", 8u);
    (void)json_append_string(body, server->rules_path);
    (void)strbuf_append(body, ",\"error\":", 9u);
    (void)json_append_string(body, server->rules_error[0] != '\0' ?
                             server->rules_error : NULL);
    (void)strbuf_appendf(body, ",\"threshold_rules\":%zu,\"statistical_rules\":%zu}",
                         enabled_threshold, enabled_statistical);
}

void api_handle_events_summary(api_server_t *server, sqlite3 *database,
                               strbuf_t *out, const char *query)
{
    static const char range_sql[] =
        "SELECT type,level,rule,COUNT(*),"
        "SUM(MIN(COALESCE(end_utc,?3),?1)-MAX(start_utc,?2)),"
        "SUM(occurrences) FROM events "
        "WHERE start_utc<=?1 AND (end_utc IS NULL OR end_utc>=?2) "
        "GROUP BY type,level,rule ORDER BY rule,type,level;";
    strbuf_t body;
    strbuf_t rules_json;
    sqlite3_stmt *statement = NULL;
    int64_t from = 0;
    int64_t to = 0;
    int64_t now = (int64_t)api_current_time(server);
    int64_t by_type[EVENT_TYPE_COUNT] = {0};
    int64_t by_level[EVENT_LEVEL_COUNT] = {0};
    int64_t active[EVENT_LEVEL_COUNT];
    int64_t total = 0;
    int64_t active_total = 0;
    char previous_rule[RULES_NAME_SIZE + 8] = "";
    char previous_type[24] = "";
    int64_t rule_count = 0;
    int64_t rule_duration = 0;
    int64_t rule_occurrences = 0;
    int rule_level = -1;
    bool first_rule = true;
    int result;
    int index;

    if (!require_events(database, out) || parse_range(server, query, out, &from, &to) != 0) {
        return;
    }
    if (api_events_active_counts(database, active) != 0 ||
        sqlite3_prepare_v2(database, range_sql, -1, &statement, NULL) != SQLITE_OK) {
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"events query failed\"}\n");
        return;
    }
    (void)sqlite3_bind_int64(statement, 1, to);
    (void)sqlite3_bind_int64(statement, 2, from);
    (void)sqlite3_bind_int64(statement, 3, now);

    strbuf_init(&body, STRBUF_DEFAULT_LIMIT);
    strbuf_init(&rules_json, STRBUF_DEFAULT_LIMIT);
    /* Rows grouped by (rule, type): merge the levels into one by_rule
     * entry (level = the highest). */
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        const char *type = (const char *)sqlite3_column_text(statement, 0);
        const char *level_text = (const char *)sqlite3_column_text(statement, 1);
        const char *rule = (const char *)sqlite3_column_text(statement, 2);
        int type_index = event_type_from_name(type);
        int level = event_level_from_name(level_text);
        int64_t rows = sqlite3_column_int64(statement, 3);
        int64_t duration = sqlite3_column_int64(statement, 4);
        int64_t occurrences = sqlite3_column_int64(statement, 5);

        if (rule == NULL || type == NULL) {
            continue;
        }
        total += rows;
        if (type_index >= 0) {
            by_type[type_index] += rows;
        }
        if (level >= 0) {
            by_level[level] += rows;
        }
        if (strcmp(previous_rule, rule) != 0 || strcmp(previous_type, type) != 0) {
            if (previous_rule[0] != '\0') {
                (void)strbuf_appendf(&rules_json, "%s{\"rule\":", first_rule ? "" : ",");
                (void)json_append_string(&rules_json, previous_rule);
                (void)strbuf_append(&rules_json, ",\"type\":", 8u);
                (void)json_append_string(&rules_json, previous_type);
                (void)strbuf_appendf(&rules_json, ",\"count\":%" PRId64
                                     ",\"occurrences\":%" PRId64
                                     ",\"duration_seconds\":%" PRId64 ",\"max_level\":\"%s\"}",
                                     rule_count, rule_occurrences,
                                     rule_duration > 0 ? rule_duration : 0,
                                     event_level_name((event_level_t)(rule_level < 0 ? 0 :
                                                                      rule_level)));
                first_rule = false;
            }
            (void)snprintf(previous_rule, sizeof(previous_rule), "%s", rule);
            (void)snprintf(previous_type, sizeof(previous_type), "%s", type);
            rule_count = 0;
            rule_duration = 0;
            rule_occurrences = 0;
            rule_level = -1;
        }
        rule_count += rows;
        rule_duration += duration > 0 ? duration : 0;
        rule_occurrences += occurrences;
        if (level > rule_level) {
            rule_level = level;
        }
    }
    (void)sqlite3_finalize(statement);
    if (result == SQLITE_DONE && previous_rule[0] != '\0') {
        (void)strbuf_appendf(&rules_json, "%s{\"rule\":", first_rule ? "" : ",");
        (void)json_append_string(&rules_json, previous_rule);
        (void)strbuf_append(&rules_json, ",\"type\":", 8u);
        (void)json_append_string(&rules_json, previous_type);
        (void)strbuf_appendf(&rules_json, ",\"count\":%" PRId64 ",\"occurrences\":%" PRId64
                             ",\"duration_seconds\":%" PRId64 ",\"max_level\":\"%s\"}",
                             rule_count, rule_occurrences,
                             rule_duration > 0 ? rule_duration : 0,
                             event_level_name((event_level_t)(rule_level < 0 ? 0 :
                                                              rule_level)));
    }
    if (result != SQLITE_DONE) {
        strbuf_free(&body);
        strbuf_free(&rules_json);
        api_send_text_response(out, 500, "Internal Server Error",
                               "{\"error\":\"events query failed\"}\n");
        return;
    }
    for (index = 0; index < EVENT_LEVEL_COUNT; ++index) {
        active_total += active[index];
    }
    (void)strbuf_appendf(&body, "{\"from\":%" PRId64 ",\"to\":%" PRId64
                         ",\"total\":%" PRId64 ",\"by_type\":{", from, to, total);
    for (index = 0; index < EVENT_TYPE_COUNT; ++index) {
        (void)strbuf_appendf(&body, "%s\"%s\":%" PRId64, index > 0 ? "," : "",
                             event_type_name((event_type_t)index), by_type[index]);
    }
    (void)strbuf_append(&body, "},\"by_level\":{", 14u);
    for (index = 0; index < EVENT_LEVEL_COUNT; ++index) {
        (void)strbuf_appendf(&body, "%s\"%s\":%" PRId64, index > 0 ? "," : "",
                             event_level_name((event_level_t)index), by_level[index]);
    }
    (void)strbuf_append(&body, "},\"by_rule\":[", 13u);
    if (rules_json.length > 0u) {
        (void)strbuf_append(&body, rules_json.data, rules_json.length);
    }
    (void)strbuf_appendf(&body, "],\"active\":{\"count\":%" PRId64, active_total);
    for (index = 0; index < EVENT_LEVEL_COUNT; ++index) {
        (void)strbuf_appendf(&body, ",\"%s\":%" PRId64,
                             event_level_name((event_level_t)index), active[index]);
    }
    (void)strbuf_append(&body, "},\"latest\":", 11u);
    statement = NULL;
    if (sqlite3_prepare_v2(database, "SELECT " EVENT_COLUMNS " FROM events "
                           "WHERE start_utc<=?1 AND (end_utc IS NULL OR end_utc>=?2) "
                           "ORDER BY start_utc DESC,id DESC LIMIT 1;", -1, &statement,
                           NULL) == SQLITE_OK) {
        (void)sqlite3_bind_int64(statement, 1, to);
        (void)sqlite3_bind_int64(statement, 2, from);
        if (sqlite3_step(statement) == SQLITE_ROW) {
            append_event(&body, statement, now);
        } else {
            (void)strbuf_append(&body, "null", 4u);
        }
        (void)sqlite3_finalize(statement);
    } else {
        (void)strbuf_append(&body, "null", 4u);
    }
    (void)strbuf_append(&body, ",\"rules\":", 9u);
    append_rules_state(server, &body);
    (void)strbuf_append(&body, "}\n", 2u);
    api_send_json_body(out, &body);
    strbuf_free(&body);
    strbuf_free(&rules_json);
}

static void append_number(strbuf_t *body, double value)
{
    char number[48];

    (void)strbuf_appendf(body, "%s", json_number(number, sizeof(number), value, 9));
}

static void append_simple(strbuf_t *body, const char *name, const simple_rule_t *rule)
{
    (void)strbuf_appendf(body, "\"%s\":{\"enabled\":%s,\"level\":\"%s\",\"cooldown_s\":%u",
                         name, rule->enabled ? "true" : "false",
                         event_level_name(rule->level), rule->cooldown_s);
}

void api_handle_events_rules(api_server_t *server, strbuf_t *out)
{
    const rules_config_t *rules = &server->rules;
    strbuf_t body;
    size_t index;

    strbuf_init(&body, STRBUF_DEFAULT_LIMIT);
    (void)strbuf_append(&body, "{\"state\":", 9u);
    append_rules_state(server, &body);
    (void)strbuf_appendf(&body, ",\"enabled\":%s,\"threshold\":[",
                         rules->enabled ? "true" : "false");
    for (index = 0u; index < rules->threshold_count; ++index) {
        const threshold_rule_t *rule = &rules->threshold[index];

        (void)strbuf_appendf(&body, "%s{\"name\":", index > 0u ? "," : "");
        (void)json_append_string(&body, rule->name);
        (void)strbuf_appendf(&body, ",\"enabled\":%s,\"builtin\":%s,\"parameter\":\"%s\","
                             "\"unit\":\"%s\",\"direction\":\"%s\",\"warning\":",
                             rule->enabled ? "true" : "false",
                             rule->is_default ? "true" : "false",
                             rule_parameter_name(rule->parameter),
                             rule_parameter_unit(rule->parameter),
                             rule->above ? "above" : "below");
        append_number(&body, rule->warning);
        (void)strbuf_append(&body, ",\"critical\":", 12u);
        if (rule->has_critical) {
            append_number(&body, rule->critical);
        } else {
            (void)strbuf_append(&body, "null", 4u);
        }
        (void)strbuf_append(&body, ",\"hysteresis\":", 14u);
        append_number(&body, rule->hysteresis);
        (void)strbuf_appendf(&body, ",\"min_duration_s\":%u,\"cooldown_s\":%u}",
                             rule->min_duration_s, rule->cooldown_s);
    }
    (void)strbuf_append(&body, "],\"statistical\":[", 17u);
    for (index = 0u; index < rules->statistical_count; ++index) {
        const statistical_rule_t *rule = &rules->statistical[index];

        (void)strbuf_appendf(&body, "%s{\"name\":", index > 0u ? "," : "");
        (void)json_append_string(&body, rule->name);
        (void)strbuf_appendf(&body, ",\"enabled\":%s,\"builtin\":%s,\"parameter\":\"%s\","
                             "\"unit\":\"%s\",\"window_s\":%u,\"k\":",
                             rule->enabled ? "true" : "false",
                             rule->is_default ? "true" : "false",
                             rule_parameter_name(rule->parameter),
                             rule_parameter_unit(rule->parameter), rule->window_s);
        append_number(&body, rule->k);
        (void)strbuf_append(&body, ",\"min_delta\":", 13u);
        append_number(&body, rule->min_delta);
        (void)strbuf_appendf(&body, ",\"min_samples\":%u,\"level\":\"%s\",\"cooldown_s\":%u}",
                             rule->min_samples, event_level_name(rule->level),
                             rule->cooldown_s);
    }
    (void)strbuf_append(&body, "],", 2u);
    append_simple(&body, "communication", &rules->communication);
    (void)strbuf_append(&body, "},", 2u);
    append_simple(&body, "invalid_reading", &rules->invalid_reading);
    (void)strbuf_appendf(&body, ",\"clear_after_s\":%u},", rules->invalid_clear_s);
    append_simple(&body, "no_data", &rules->no_data);
    (void)strbuf_appendf(&body, ",\"gap_factor\":%u,\"min_gap_s\":%u,"
                         "\"gap_threshold_ms\":%u},",
                         rules->no_data_gap_factor, rules->no_data_min_gap_s,
                         rules->no_data_gap_factor * server->sample_ms >
                         rules->no_data_min_gap_s * 1000u ?
                         rules->no_data_gap_factor * server->sample_ms :
                         rules->no_data_min_gap_s * 1000u);
    (void)strbuf_appendf(&body, "\"service\":{\"enabled\":%s}}\n",
                         rules->service_enabled ? "true" : "false");
    api_send_json_body(out, &body);
    strbuf_free(&body);
}
