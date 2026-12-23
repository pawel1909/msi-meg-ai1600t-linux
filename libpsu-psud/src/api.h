#ifndef PSUD_API_H
#define PSUD_API_H

#include "capture.h"
#include "db_retention.h"
#include "psu.h"
#include "rules.h"
#include "stats.h"

#include <stdbool.h>
#include <stdint.h>

/* Marker for compatibility tests: API 1.3.0 with the quality field. */
#define PSUD_API_HAS_QUALITY 1
/* /health, /version, /diagnostics, age_seconds, Host check. */
#define PSUD_API_HAS_HEALTH 1
/* /telemetry/aggregate, /export, /storage. */
#define PSUD_API_HAS_AGGREGATE 1
/* /api/v1/analytics/... */
#define PSUD_API_HAS_ANALYTICS 1
/* /api/v1/events, /events/summary, /events/rules. */
#define PSUD_API_HAS_EVENTS 1
/* /api/v1/sessions... and POST /api/v1/sessions/start|stop. */
#define PSUD_API_HAS_SESSIONS 1

/*
 * API revision within /api/v1 (the api.revision field in /api/v1/version):
 *   1 = psud 1.2.0, 2 = psud 1.3.0 (quality, source, debug/raw-frames),
 *   3 = psud 1.4.0 (health, version, diagnostics, age_seconds),
 *   4 = psud 1.5.0 (telemetry/aggregate, export, storage),
 *   5 = psud 1.6.0 (analytics/load-profile, thermal, efficiency, rails,
 *       dynamics, compare),
 *   6 = psud 1.7.0 (events, events/summary, events/rules),
 *   7 = psud 1.8.0 (sessions, sessions/current, sessions/profiles,
 *       sessions/compare, sessions/{id}; POST sessions/start and stop).
 * Clients can check for features without comparing version strings.
 */
#define PSUD_API_REVISION 7

#ifndef PSUD_VERSION
#define PSUD_VERSION "unknown"
#endif

/* Diagnostic check levels (ascending). */
typedef enum {
    DIAG_OK = 0,
    DIAG_INFO = 1,
    DIAG_WARNING = 2,
    DIAG_ERROR = 3,
    DIAG_CRITICAL = 4
} diag_level_t;

/*
 * psud runtime state published to the API thread. The main thread calls
 * api_update_runtime() after every sampling tick; the API copies the structure
 * under a mutex, so it never reads main loop state unsynchronised.
 */
typedef struct {
    psud_stats_t stats;
    int64_t last_error_utc;        /* 0 = there was no error */
    int64_t last_flush_utc;        /* last successful SQLite write, 0 = none */
    int64_t last_flush_attempt_utc;
    bool last_flush_ok;            /* result of the last write attempt */
    char last_flush_error[160];
    unsigned int pending_samples;  /* samples in RAM waiting to be written */
    unsigned int reconnect_in_seconds; /* 0 = connected, or an attempt in this tick */
    bool hardware_outage;
    /* Aggregates and retention. */
    int64_t agg_upto_id;           /* telemetry rows with id <= this value are in the aggregates */
    int64_t telemetry_max_id;
    bool agg_status_valid;
    char agg_error[160];           /* pusty = OK */
    bool retention_running;        /* a deletion run is in progress (in batches) */
    int64_t retention_last_run_utc;    /* end of the last full run, 0 = none */
    int64_t retention_next_run_utc;    /* 0 = retention disabled */
    retention_counts_t retention_last_deleted;  /* last full run */
    retention_counts_t retention_total_deleted; /* since psud started */
    char retention_error[160];
} api_runtime_t;

/* A diagnostic report waiting to be written to the diagnostics table (by the
 * main thread, the only database writer). */
typedef struct {
    int64_t timestamp_utc;
    diag_level_t overall;
    char *report_json;             /* owned by the caller of api_take_diagnostic */
} api_diagnostic_record_t;

typedef struct api_server api_server_t;

typedef struct {
    const char *listen_address;
    uint16_t port;
    const char *database_path;
    const char *timezone;
    int64_t clock_override_utc;
    /* Since 1.3.0; zeroed = 1.2.0 behaviour. */
    bool simulated;          /* pole "source" w /telemetry/latest */
    capture_t *capture;      /* != NULL enables /api/v1/debug/raw-frames */
    /* Since 1.4.0; zeroed = 1.3.0 behaviour (no Host check, no state
     * publication, diagnostics with default values). */
    bool check_host;         /* reject foreign Host headers (DNS rebinding) */
    bool allow_non_loopback; /* listening outside 127.0.0.0/8 explicitly allowed */
    unsigned int sample_ms;
    unsigned int flush_seconds;
    unsigned int configured_flush_seconds;
    unsigned int usb_flags;
    unsigned int capture_frames;
    const char *sysfs_usb_root; /* NULL = /sys/bus/usb/devices (tests: a directory) */
    const char *dev_usb_root;   /* NULL = /dev/bus/usb */
    /* Since 1.5.0; zeroed = retention disabled (as in 1.4.0). */
    retention_config_t retention;
    /* Since 1.7.0; NULL/false = events are not detected (the events table
     * is still read if it exists). */
    const rules_config_t *rules;   /* kopiowane w api_start */
    const char *rules_path;
    const char *rules_source;      /* "file", "defaults", "defaults_after_error" */
    const char *rules_error;       /* NULL = no error */
    bool events_running;
    /* Since 1.8.0: true = strictly read-only API (session POSTs
     * return 403). Zeroed = session writes allowed. */
    bool read_only;
} api_config_t;

int api_start(api_server_t **out_server, const api_config_t *config);
void api_publish(api_server_t *server, const psu_telemetry_t *telemetry);
void api_publish_ex(api_server_t *server, const psu_telemetry_t *telemetry,
                    uint32_t quality);
void api_set_connected(api_server_t *server, bool connected);
/* Daemon runtime state for /health and /diagnostics. */
void api_update_runtime(api_server_t *server, const api_runtime_t *runtime);
/* Takes a report to be written (1) or returns 0 when nothing is waiting. */
int api_take_diagnostic(api_server_t *server, api_diagnostic_record_t *out);
/* 1 when the IPv4 address belongs to 127.0.0.0/8; 0 otherwise. */
int api_address_is_loopback(const char *address);
void api_stop(api_server_t *server);

#endif
