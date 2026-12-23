#ifndef PSUD_API_INTERNAL_H
#define PSUD_API_INTERNAL_H

/*
 * Shared parts of the API modules: api.c (routing, original
 * endpoints), api_health.c (/health, /version), api_diag.c (/diagnostics).
 * All handlers run in the single API thread.
 */

#include "api.h"
#include "http.h"
#include "json_out.h"

#include <pthread.h>
#include <sqlite3.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#define API_PATH_SIZE 4096
#define API_TIMEZONE_SIZE 64
#define API_ADDRESS_SIZE 64
#define API_ROOT_SIZE 256
/* A diagnostic report goes to the database at most this often [s], unless
 * the overall level changed. */
#define API_DIAG_STORE_INTERVAL_SECONDS 60
/* How often [ms] the API retries opening a database that was unavailable. */
#define API_DB_RETRY_MS 2000

struct api_server {
    int listen_fd;
    pthread_t thread;
    pthread_mutex_t latest_mutex;
    psu_telemetry_t latest;
    uint32_t latest_quality;
    bool latest_valid;
    bool connected;
    bool thread_started;
    atomic_bool stopping;
    char database_path[API_PATH_SIZE];
    char timezone[API_TIMEZONE_SIZE];
    int64_t clock_override_utc;
    char source[16];
    capture_t *capture;
    bool history_has_quality;

    /* The fields below (up to runtime) are constant after api_start. */
    bool check_host;
    bool allow_non_loopback;
    char listen_address[API_ADDRESS_SIZE];
    uint16_t port;
    unsigned int sample_ms;
    unsigned int flush_seconds;
    unsigned int configured_flush_seconds;
    unsigned int usb_flags;
    unsigned int capture_frames;
    retention_config_t retention;  /* 0 = no pruning */
    char sysfs_usb_root[API_ROOT_SIZE];
    char dev_usb_root[API_ROOT_SIZE];
    int64_t started_monotonic_ms;
    int64_t started_utc;

    /* Chronione latest_mutex. */
    api_runtime_t runtime;
    bool runtime_valid;
    char *pending_diag_json;
    int64_t pending_diag_utc;
    diag_level_t pending_diag_level;

    /* API thread only. */
    sqlite3 *database;
    int64_t next_db_retry_ms;
    int64_t db_open_failures;
    char db_open_error[160];
    int64_t last_diag_stored_utc;
    int last_diag_stored_level;    /* -1 = not stored yet */
    /* Analytics response cache (API thread only). */
    struct api_analytics_cache *analytics_cache;
    /* Event rules (constant after api_start). */
    rules_config_t rules;
    bool rules_valid;              /* false = psud did not pass any rules */
    bool events_running;           /* the event engine is running in psud */
    char rules_path[API_PATH_SIZE];
    char rules_source[32];
    char rules_error[256];         /* empty = no error */
    /* Sessions (API thread only). A separate connection for writing the
     * sessions table - the read connection has query_only. */
    bool sessions_writable;        /* constant after api_start */
    sqlite3 *write_database;
    int64_t next_write_retry_ms;
    int64_t write_window_start_ms; /* limit of writes per time window */
    unsigned int write_count;
};

/* Consistent state snapshot for building a response (copied under the mutex). */
typedef struct {
    psu_telemetry_t latest;
    uint32_t latest_quality;
    bool latest_valid;
    bool connected;
    api_runtime_t runtime;
    bool runtime_valid;
} api_snapshot_t;

time_t api_current_time(const api_server_t *server);
int64_t api_monotonic_ms(void);
void api_snapshot(api_server_t *server, api_snapshot_t *out);
void api_send_text_response(strbuf_t *out, int status, const char *reason,
                            const char *body);
/* Sends the strbuf as a JSON body with 200 (or 500 on overflow). */
void api_send_json_body(strbuf_t *out, const strbuf_t *body);
/* Database schema version from the API connection; -1 when unavailable. */
int api_database_schema_version(api_server_t *server);
const char *api_error_name(int error_code);
const char *diag_level_name(diag_level_t level);

/* Shared query parameter helpers. Return 1 = found,
 * 0 = missing, -1 = invalid. Text: only [A-Za-z0-9_,-]. */
int api_query_i64(const char *query, const char *name, int64_t *value);
int api_query_text(const char *query, const char *name, char *value,
                   size_t capacity);

/* History data source and field selection (api_aggregate.c). */
typedef enum {
    API_SOURCE_RAW = 0,     /* telemetry */
    API_SOURCE_MINUTE,      /* agg_minute */
    API_SOURCE_HOUR         /* agg_hour */
} api_source_t;

#define API_RESOLUTION_AUTO (-1)
#define API_AGGREGATE_MAX_POINTS 2000

const char *api_source_name(api_source_t source);
int64_t api_source_seconds(api_source_t source);
/* "auto" -> API_RESOLUTION_AUTO, "raw"/"1m"/"1h" -> api_source_t; -1 = error.
 * Missing parameter = the default value. */
int api_parse_resolution(const char *query, int default_value, int *out);
/* Parameter fields=a,b,c -> agg_field_names indices; missing = all fields.
 * Returns the number of fields or -1. */
int api_parse_fields(const char *query, int fields[], int capacity);
/* 1 when the database has the aggregate tables (schema >= 3). */
int api_has_aggregates(sqlite3 *database);
/* Aggregate backfill state: complete = 1 when all telemetry rows
 * are in the aggregates. */
int api_aggregate_progress(sqlite3 *database, int64_t *upto_id, int64_t *max_id,
                           int *complete);

/* Endpoint handlers. */
void api_handle_health(api_server_t *server, strbuf_t *out);
void api_handle_version(api_server_t *server, strbuf_t *out);
void api_handle_diagnostics(api_server_t *server, strbuf_t *out);
/* api_aggregate.c, api_export.c. */
void api_handle_aggregate(api_server_t *server, sqlite3 *database, strbuf_t *out,
                          const char *query);
void api_handle_storage(api_server_t *server, sqlite3 *database, strbuf_t *out,
                        const char *query);
void api_handle_export(api_server_t *server, sqlite3 *database, strbuf_t *out,
                       const char *query, http_stream_t *stream);
/* api_analytics.c: /api/v1/analytics/<name>. */
void api_handle_analytics(api_server_t *server, sqlite3 *database, strbuf_t *out,
                          const char *name, const char *query);
void api_analytics_cache_free(api_server_t *server);
/* api_events.c: /api/v1/events, /events/summary, /events/rules. */
void api_handle_events(api_server_t *server, sqlite3 *database, strbuf_t *out,
                       const char *query);
void api_handle_events_summary(api_server_t *server, sqlite3 *database,
                               strbuf_t *out, const char *query);
void api_handle_events_rules(api_server_t *server, strbuf_t *out);
/* Number of active events by level (event_level_t index); -1 = no
 * events table or an error. Also used by the diagnostics. */
int api_events_active_counts(sqlite3 *database, int64_t counts[EVENT_LEVEL_COUNT]);

/* api_sessions.c. */
int api_find_header(const char *request, const char *name, char *value,
                    size_t capacity);
bool api_is_session_write_path(const char *target);
void api_handle_session_write(api_server_t *server, const char *request,
                              strbuf_t *out, const char *target);
/* /api/v1/sessions... ; subpath = "" or "/current", "/profiles", "/compare",
 * "/<id>". */
void api_handle_sessions(api_server_t *server, sqlite3 *database, strbuf_t *out,
                         const char *subpath, const char *query);
void api_sessions_close(api_server_t *server);

/* Overall state for /health (also used by the diagnostics). */
typedef enum {
    HEALTH_OK = 0,
    HEALTH_DEGRADED,
    HEALTH_DISCONNECTED,
    HEALTH_ERROR
} health_state_t;

const char *health_state_name(health_state_t state);
/* Computes the state and optionally appends reasons (JSON string array). */
health_state_t api_health_state(api_server_t *server,
                                const api_snapshot_t *snapshot,
                                strbuf_t *reasons_json);
/* The "stale sample" limit in seconds. */
int64_t api_stale_after_seconds(const api_server_t *server);

#endif
