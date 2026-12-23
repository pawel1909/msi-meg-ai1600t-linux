#ifndef PSUD_SESSIONS_H
#define PSUD_SESSIONS_H

/*
 * Measurement sessions and profiles (schema v5).
 *
 * A session is only metadata in the sessions table: profile, name, note,
 * start and end (UTC), database data source (hardware/simulated) and the
 * name of the client that started/stopped it. A session does not change how
 * data is collected and does not touch the PSU; its statistics are computed
 * on read from the same data as analytics (telemetry or agg_minute).
 *
 * At most one session is active (stop_utc IS NULL) - enforced by the
 * partial unique index sessions_one_active and a BEGIN IMMEDIATE
 * transaction at start. The module knows nothing about HTTP
 * (api_sessions.c) and is tested without a server (tests/test_sessions.c).
 */

#include "analytics.h"

#include <sqlite3.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SESSION_PROFILE_MAX 32u      /* znaki [a-z0-9_-] */
#define SESSION_NAME_MAX 80u         /* UTF-8 bytes */
#define SESSION_NOTE_MAX 1000u       /* UTF-8 bytes, \n and \t allowed */
#define SESSION_CLIENT_MAX 32u       /* znaki [A-Za-z0-9._-] */
#define SESSION_BODY_MAX 2048u       /* POST body */
#define SESSION_BUILTIN_COUNT 4
#define SESSION_DEFAULT_PROFILE "custom"
/* Up to this length statistics are computed from raw samples, longer
 * sessions use minute aggregates (min/max/mean exact, edges +-1 min). */
#define SESSION_RAW_STATS_MAX_SECONDS (6 * 3600)
#define SESSION_COMPARE_MIN 2
#define SESSION_COMPARE_MAX 4

/* Built-in profiles (identifiers; clients translate the display names). */
extern const char *const session_builtin_profiles[SESSION_BUILTIN_COUNT];

typedef enum {
    SESSION_OK = 0,
    SESSION_ERR_DB = -1,          /* database error (message in error) */
    SESSION_ERR_ACTIVE = -2,      /* start: another session is already running */
    SESSION_ERR_NONE_ACTIVE = -3, /* stop without id: no active session */
    SESSION_ERR_NOT_FOUND = -4,   /* stop with id: no such session */
    SESSION_ERR_NOT_ACTIVE = -5   /* stop with id: session already finished */
} session_result_t;

typedef struct {
    char profile[SESSION_PROFILE_MAX + 1u];
    char name[SESSION_NAME_MAX + 1u];
    char note[SESSION_NOTE_MAX + 1u];
    bool has_note;                /* stop: note given (replaces the old one) */
    int64_t id;                   /* stop: 0 = active session */
} session_request_t;

typedef struct {
    int64_t id;
    char profile[SESSION_PROFILE_MAX + 1u];
    char name[SESSION_NAME_MAX + 1u];
    char note[SESSION_NOTE_MAX + 1u];
    int64_t start_utc;
    int64_t stop_utc;             /* 0 = aktywna */
    bool active;
    char source[16];
    char start_client[SESSION_CLIENT_MAX + 1u];
    char stop_client[SESSION_CLIENT_MAX + 1u];   /* empty = none */
} session_t;

typedef struct {
    an_source_t source;           /* RAW or MINUTE */
    int64_t from;
    int64_t to;                   /* end of the session or "now" */
    int64_t duration_seconds;
    an_scan_counts_t counts;
    double valid_samples;         /* sum of weights (samples without a hard flag) */
    double coverage_percent;      /* valid_samples x period / duration */
    double energy_wh;             /* sum of P x period / 3600 */
    an_stat_t fields[AN_FIELD_COUNT];
    bool events_available;        /* tabela events istnieje */
    int64_t events_total;
    int64_t events_by_level[3];   /* info, warning, critical */
} session_stats_t;

/* Validation (1 = valid). */
bool session_profile_valid(const char *profile);
bool session_client_valid(const char *client);
bool session_is_builtin_profile(const char *profile);
/* Valid UTF-8 (no overlong encodings or surrogates), no control
 * characters (except \n and \t when allow_newlines), length <= max_bytes. */
bool session_text_valid(const char *text, size_t max_bytes, bool allow_newlines);

/*
 * Body of POST /sessions/start: a JSON object with the optional fields
 * "profile" (default "custom"), "name", "note". POST /sessions/stop:
 * "id" (integer > 0) and "note". An empty body = an empty object. Unknown
 * fields and wrong types are errors. Returns 0 or -1 (description in error).
 */
int session_parse_start(const char *body, size_t length, session_request_t *out,
                        char *error, size_t error_size);
int session_parse_stop(const char *body, size_t length, session_request_t *out,
                       char *error, size_t error_size);

/* Writing (read-write connection). */
int session_start(sqlite3 *database, const session_request_t *request,
                  int64_t now_utc, const char *source, const char *client,
                  session_t *out, char *error, size_t error_size);
int session_stop(sqlite3 *database, const session_request_t *request,
                 int64_t now_utc, const char *client, session_t *out,
                 char *error, size_t error_size);

/* Reading. session_get: 1 = found, 0 = not found, -1 = error. */
int session_get(sqlite3 *database, int64_t id, session_t *out);
int session_get_active(sqlite3 *database, session_t *out);
/* 1 when the database has a sessions table (schema >= 5). */
bool session_table_exists(sqlite3 *database);

/* Session statistics: range [start; stop or now]. sample_period_s = psud
 * sampling period. Returns 0 or -1. */
int session_compute_stats(sqlite3 *database, const session_t *session,
                          int64_t now_utc, bool has_quality,
                          double sample_period_s, session_stats_t *out,
                          char *error, size_t error_size);

#endif
