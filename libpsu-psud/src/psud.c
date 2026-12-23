#define _GNU_SOURCE

#include "aggregate.h"
#include "api.h"
#include "capture.h"
#include "config.h"
#include "db.h"
#include "db_retention.h"
#include "db_migrate.h"
#include "events.h"
#include "psu.h"
#include "ring.h"
#include "rules.h"
#include "sd_notify.h"
#include "stats.h"

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/timerfd.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#define MAX_EPOLL_EVENTS 4
/* Settings with keys in /etc/psud.conf (index = position in config_keys()). */
#define SETTING_SLOTS 32u
#define CONFIG_NOTES 8u
#define LOG_THROTTLE_SECONDS 300
#define RECONNECT_MAX_SECONDS 60u
#define EARLY_FLUSH_RETRY_SECONDS 10
/* Interval of retention runs and of retries after a maintenance error. */
#define RETENTION_INTERVAL_SECONDS 3600
#define MAINTENANCE_RETRY_SECONDS 60
/* Most time spent on maintenance work in one tick (ms). A batch of
 * 10,000 rows takes about 30 ms on an SSD, so a year of 1 Hz data is
 * backfilled in about 10 min without delaying the next PSU reads. */
#define MAINTENANCE_BUDGET_MS 200
/* Event records written in one transaction. */
#define EVENTS_WRITE_BATCH 64u
/* How often [s] peak values and counters of active events are written
 * (opening/closing/level change - immediately). */
#define EVENTS_MINOR_WRITE_SECONDS 10

/* Where a setting's value comes from (printed by --check-config). */
typedef enum {
    SOURCE_DEFAULT = 0,
    SOURCE_FILE,
    SOURCE_OPTIONS,
    SOURCE_COMMAND_LINE
} setting_source_t;

typedef struct {
    const char *database_path;
    const char *listen_address;
    uint16_t api_port;
    unsigned int sample_ms;
    unsigned int flush_seconds;
    /* Since 1.3.0; default values = 1.2.0 behaviour. */
    const char *simulate_path;
    unsigned int capture_frames;
    unsigned int usb_flags;
    bool log_stderr;
    /* Since 1.4.0. */
    bool allow_non_loopback;
    unsigned int configured_flush_seconds;
    /* Since 1.5.0; zeros = never delete data. */
    retention_config_t retention;
    /* Since 1.7.0: event rules file; no file = default values. */
    const char *rules_path;
    bool rules_path_explicit;
    /* Since 1.8.0: API without writes (session POST -> 403). */
    bool api_read_only;
    /* Since 1.9.0: configuration file, time zone, check mode. */
    const char *config_path;          /* NULL = no file (as up to 1.8.0) */
    int config_status;                /* CONFIG_LOADED / _FILE_MISSING / _INVALID */
    bool check_config;
    const char *timezone;             /* NULL = system zone (or $TZ) */
    char timezone_name[64];           /* name actually used (API, journal) */
    setting_source_t origin[SETTING_SLOTS];
    unsigned int origin_line[SETTING_SLOTS];
    char notes[CONFIG_NOTES][200];
    size_t note_count;
} daemon_config_t;

typedef struct {
    daemon_config_t config;
    sample_ring_t ring;
    psud_stats_t stats;
    capture_t *capture;
    psu_replay_t *replay;
    int64_t next_early_flush;
    psu_device_t *device;
    psu_db_t *database;
    api_server_t *api;
    unsigned int reconnect_delay_seconds;
    int64_t reconnect_at;
    int64_t last_flush;
    int64_t last_hardware_log;
    int64_t last_database_log;
    int64_t last_overflow_log;
    int64_t last_loop_log;
    int64_t last_nak_log;
    int64_t last_quality_log;
    bool hardware_outage;
    /* State for /api/v1/health and /diagnostics. */
    int64_t last_error_utc;
    int64_t last_flush_utc;
    int64_t last_flush_attempt_utc;
    bool last_flush_ok;
    char last_flush_error[160];
    int64_t last_diag_log;
    /* Aggregates (background backfill) and retention. */
    bool agg_pending;
    bool agg_announced;
    int64_t agg_retry_at;
    int64_t agg_upto_id;
    int64_t telemetry_max_id;
    bool agg_status_valid;
    int64_t last_agg_log;
    bool retention_running;
    bool vacuum_pending;
    int64_t retention_next_run;        /* czas monotoniczny */
    int64_t retention_next_run_utc;
    int64_t retention_last_run_utc;
    retention_counts_t retention_pass;  /* current run */
    retention_counts_t retention_last;  /* last full run */
    retention_counts_t retention_total;
    char retention_error[160];
    int64_t last_retention_log;
    /* Events and anomalies. */
    rules_config_t rules;
    int rules_status;                   /* RULES_LOADED / _FILE_MISSING / _INVALID */
    char rules_error[256];
    events_engine_t *events;
    event_record_t event_batch[EVENTS_WRITE_BATCH];
    int64_t last_events_log;
    int64_t last_events_minor_write;
    uint64_t events_reported_dropped;
    /* systemd (Type=notify) - last reported PSU state. */
    int notified_hardware;            /* -1 unknown, 0 missing, 1 connected */
} daemon_state_t;

static daemon_state_t daemon_state;

static int64_t monotonic_seconds(void)
{
    struct timespec current_time;

    if (clock_gettime(CLOCK_MONOTONIC, &current_time) != 0) {
        return 0;
    }
    return (int64_t)current_time.tv_sec;
}

static int64_t monotonic_ms(void)
{
    struct timespec current_time;

    if (clock_gettime(CLOCK_MONOTONIC, &current_time) != 0) {
        return 0;
    }
    return (int64_t)current_time.tv_sec * 1000 + current_time.tv_nsec / 1000000;
}

/* UTC time in ms (events: start/end, gap length). */
static int64_t realtime_ms(void)
{
    struct timespec current_time;

    if (clock_gettime(CLOCK_REALTIME, &current_time) != 0) {
        return (int64_t)time(NULL) * 1000;
    }
    return (int64_t)current_time.tv_sec * 1000 + current_time.tv_nsec / 1000000;
}

static bool log_allowed(int64_t now, int64_t *last_log)
{
    if (*last_log == 0 || now - *last_log >= LOG_THROTTLE_SECONDS) {
        *last_log = now;
        return true;
    }
    return false;
}

static void push_sample(daemon_state_t *state, const psud_sample_t *sample,
                        int64_t now)
{
    if (ring_push(&state->ring, sample)) {
        ++state->stats.ring_overwrites;
        if (log_allowed(now, &state->last_overflow_log)) {
            syslog(LOG_ERR, "RAM telemetry buffer full; oldest samples are being overwritten");
        }
    }
}

static void flush_capture(daemon_state_t *state, int64_t now, bool final_flush)
{
    capture_record_t records[64];
    size_t count;

    if (state->capture == NULL) {
        return;
    }
    while ((count = capture_take_pending(state->capture, records,
                                         sizeof(records) / sizeof(records[0]))) > 0u) {
        if (db_insert_raw_frames(state->database, records, count) != 0) {
            capture_return_pending(state->capture, records, count);
            if (final_flush || log_allowed(now, &state->last_database_log)) {
                syslog(LOG_ERR, "SQLite raw frame write failed: %s",
                       db_error(state->database));
            }
            return;
        }
    }
}

static void refresh_aggregate_status(daemon_state_t *state)
{
    state->agg_status_valid =
        db_aggregate_status(state->database, &state->agg_upto_id,
                            &state->telemetry_max_id) == 0;
    if (state->agg_status_valid && state->agg_upto_id < state->telemetry_max_id) {
        state->agg_pending = true;
    }
}

static int64_t sum_counts(const retention_counts_t *counts)
{
    int64_t total = 0;
    int index;

    for (index = 0; index < RET_TABLE_COUNT; ++index) {
        total += counts->rows[index];
    }
    return total;
}

/*
 * Maintenance work within a sampling tick, in batches
 * (a batch = at most AGG_BACKFILL_CHUNK_ROWS / RETENTION_CHUNK_ROWS rows
 * in one short transaction), so sampling is not blocked.
 * Order: outstanding aggregates first, then retention, then returning
 * space (incremental_vacuum, only with auto_vacuum=INCREMENTAL).
 */
static void run_maintenance(daemon_state_t *state, int64_t now)
{
    if (state->agg_pending && now >= state->agg_retry_at) {
        int64_t deadline = monotonic_ms() + MAINTENANCE_BUDGET_MS;
        int64_t processed = 0;
        bool more = false;
        int result;

        if (!state->agg_announced && state->agg_status_valid &&
            state->telemetry_max_id - state->agg_upto_id > AGG_FLUSH_MAX_ROWS) {
            syslog(LOG_INFO,
                   "aggregates: building minute/hour aggregates for about "
                   "%lld stored samples in the background",
                   (long long)(state->telemetry_max_id - state->agg_upto_id));
            state->agg_announced = true;
        }
        /* Several batches within the tick's time budget; each is a separate transaction. */
        do {
            result = db_aggregate_step(state->database, AGG_BACKFILL_CHUNK_ROWS,
                                       &processed, &more);
        } while (result == 0 && more && monotonic_ms() < deadline);
        if (result != 0) {
            const char *error = db_aggregate_error(state->database);

            state->agg_retry_at = now + MAINTENANCE_RETRY_SECONDS;
            if (log_allowed(now, &state->last_agg_log)) {
                syslog(LOG_WARNING, "aggregates: update failed: %s; retry in %d s",
                       error != NULL ? error : db_error(state->database),
                       MAINTENANCE_RETRY_SECONDS);
            }
            return;
        }
        state->agg_pending = more;
        refresh_aggregate_status(state);
        (void)processed;
        if (!more && state->agg_announced) {
            syslog(LOG_INFO, "aggregates: up to date");
            state->agg_announced = false;
        }
        return;
    }
    if (retention_enabled(&state->config.retention) && !state->retention_running &&
        now >= state->retention_next_run) {
        state->retention_running = true;
        memset(&state->retention_pass, 0, sizeof(state->retention_pass));
    }
    if (state->retention_running) {
        int64_t deadline = monotonic_ms() + MAINTENANCE_BUDGET_MS;
        retention_counts_t deleted;
        bool more = false;
        int index;
        int result;

        /* Batches of RETENTION_CHUNK_ROWS within the tick's time budget (measured:
         * about 12 ms per batch on an SSD). */
        do {
            result = db_retention_step(state->database, &state->config.retention,
                                       (int64_t)time(NULL), RETENTION_CHUNK_ROWS,
                                       &deleted, &more);
            if (result == 0) {
                for (index = 0; index < RET_TABLE_COUNT; ++index) {
                    state->retention_pass.rows[index] += deleted.rows[index];
                    state->retention_total.rows[index] += deleted.rows[index];
                }
            }
        } while (result == 0 && more && monotonic_ms() < deadline);
        if (result != 0) {
            (void)snprintf(state->retention_error, sizeof(state->retention_error),
                           "%s", db_error(state->database));
            state->retention_running = false;
            state->retention_next_run = now + MAINTENANCE_RETRY_SECONDS;
            state->retention_next_run_utc = (int64_t)time(NULL) + MAINTENANCE_RETRY_SECONDS;
            if (log_allowed(now, &state->last_retention_log)) {
                syslog(LOG_WARNING, "retention: delete failed: %s",
                       state->retention_error);
            }
            return;
        }
        state->retention_error[0] = '\0';
        if (!more) {
            state->retention_running = false;
            state->retention_last = state->retention_pass;
            state->retention_last_run_utc = (int64_t)time(NULL);
            state->retention_next_run = now + RETENTION_INTERVAL_SECONDS;
            state->retention_next_run_utc = state->retention_last_run_utc +
                                            RETENTION_INTERVAL_SECONDS;
            if (sum_counts(&state->retention_pass) > 0) {
                syslog(LOG_INFO,
                       "retention: removed %lld raw samples, %lld minute and "
                       "%lld hour aggregates, %lld diagnostics, %lld raw frames",
                       (long long)state->retention_pass.rows[RET_TELEMETRY],
                       (long long)state->retention_pass.rows[RET_AGG_MINUTE],
                       (long long)state->retention_pass.rows[RET_AGG_HOUR],
                       (long long)state->retention_pass.rows[RET_DIAGNOSTICS],
                       (long long)state->retention_pass.rows[RET_RAW_FRAMES]);
                state->vacuum_pending = true;
            }
        }
        return;
    }
    if (state->vacuum_pending) {
        bool more = false;

        if (db_vacuum_step(state->database, &more) != 0) {
            more = false;
            if (log_allowed(now, &state->last_retention_log)) {
                syslog(LOG_WARNING, "retention: incremental vacuum failed: %s",
                       db_error(state->database));
            }
        }
        state->vacuum_pending = more;
    }
}

/*
 * Writes event changes. Opening, closing and level changes go to the
 * database in the same tick; peak values and counters of active events
 * (include_minor) go with the sample flush. On error the changes stay
 * in the engine queue and come back in the next tick.
 */
static void persist_events(daemon_state_t *state, int64_t now, bool include_minor,
                           bool final_flush)
{
    size_t count;

    if (state->events == NULL || state->database == NULL) {
        return;
    }
    while ((count = events_take(state->events, state->event_batch,
                                EVENTS_WRITE_BATCH, include_minor)) > 0u) {
        if (db_events_write(state->database, state->event_batch, count) != 0) {
            if (final_flush || log_allowed(now, &state->last_events_log)) {
                syslog(LOG_ERR, "SQLite event write failed: %s",
                       db_error(state->database));
            }
            return;
        }
        events_commit(state->events, count);
        include_minor = false;
    }
    if (events_dropped(state->events) != state->events_reported_dropped) {
        syslog(LOG_WARNING, "events: %llu pending event changes were dropped "
               "(database writes failing for a long time)",
               (unsigned long long)(events_dropped(state->events) -
                                    state->events_reported_dropped));
        state->events_reported_dropped = events_dropped(state->events);
    }
}

static int flush_ring(daemon_state_t *state, int64_t now, bool final_flush)
{
    flush_capture(state, now, final_flush);
    persist_events(state, now, true, final_flush);
    if (state->ring.count == 0u) {
        state->last_flush = now;
        return 0;
    }
    state->last_flush_attempt_utc = (int64_t)time(NULL);
    if (db_insert_samples(state->database, state->ring.records, RING_CAPACITY,
                          state->ring.head, state->ring.count) != 0) {
        ++state->stats.flush_failures;
        state->last_flush_ok = false;
        (void)snprintf(state->last_flush_error, sizeof(state->last_flush_error),
                       "%s", db_error(state->database));
        if (final_flush || log_allowed(now, &state->last_database_log)) {
            syslog(LOG_ERR, "SQLite batch write failed: %s", db_error(state->database));
        }
        return -1;
    }
    ring_clear(&state->ring);
    refresh_aggregate_status(state);
    state->last_flush = now;
    state->last_flush_ok = true;
    state->last_flush_utc = state->last_flush_attempt_utc;
    state->last_flush_error[0] = '\0';
    return 0;
}

/* Publishes state for the API and writes diagnostic reports. */
static void publish_runtime(daemon_state_t *state, int64_t now)
{
    api_runtime_t runtime;
    api_diagnostic_record_t record;

    memset(&runtime, 0, sizeof(runtime));
    runtime.stats = state->stats;
    runtime.last_error_utc = state->last_error_utc;
    runtime.last_flush_utc = state->last_flush_utc;
    runtime.last_flush_attempt_utc = state->last_flush_attempt_utc;
    runtime.last_flush_ok = state->last_flush_ok;
    (void)snprintf(runtime.last_flush_error, sizeof(runtime.last_flush_error),
                   "%s", state->last_flush_error);
    runtime.pending_samples = (unsigned int)state->ring.count;
    runtime.hardware_outage = state->hardware_outage;
    runtime.agg_upto_id = state->agg_upto_id;
    runtime.telemetry_max_id = state->telemetry_max_id;
    runtime.agg_status_valid = state->agg_status_valid;
    if (db_aggregate_error(state->database) != NULL) {
        (void)snprintf(runtime.agg_error, sizeof(runtime.agg_error), "%s",
                       db_aggregate_error(state->database));
    }
    runtime.retention_running = state->retention_running;
    runtime.retention_last_run_utc = state->retention_last_run_utc;
    runtime.retention_next_run_utc =
        retention_enabled(&state->config.retention) ?
        (state->retention_running || state->agg_pending ?
         (int64_t)time(NULL) : state->retention_next_run_utc) : 0;
    runtime.retention_last_deleted = state->retention_last;
    runtime.retention_total_deleted = state->retention_total;
    (void)snprintf(runtime.retention_error, sizeof(runtime.retention_error), "%s",
                   state->retention_error);
    if (state->device == NULL && state->reconnect_at > now) {
        runtime.reconnect_in_seconds = (unsigned int)(state->reconnect_at - now);
    }
    api_update_runtime(state->api, &runtime);

    if (api_take_diagnostic(state->api, &record)) {
        if (db_insert_diagnostic(state->database, record.timestamp_utc,
                                 record.overall == DIAG_OK ? "OK" :
                                 record.overall == DIAG_INFO ? "INFO" :
                                 record.overall == DIAG_WARNING ? "WARNING" :
                                 record.overall == DIAG_ERROR ? "ERROR" : "CRITICAL",
                                 record.report_json) != 0 &&
            log_allowed(now, &state->last_diag_log)) {
            syslog(LOG_WARNING, "unable to store diagnostics report: %s",
                   db_error(state->database));
        }
        free(record.report_json);
    }
}

static void capture_frame(daemon_state_t *state, capture_kind_t kind,
                          int result, const psu_reading_t *reading,
                          const uint8_t *frame)
{
    capture_record_t record;

    if (state->capture == NULL) {
        return;
    }
    memset(&record, 0, sizeof(record));
    record.timestamp_utc = (int64_t)time(NULL);
    record.kind = kind;
    record.result = result;
    if (frame != NULL) {
        memcpy(record.frame, frame, PSU_FRAME_LENGTH);
        record.frame_length = PSU_FRAME_LENGTH;
    } else if (reading != NULL && reading->frame_length > 0u) {
        memcpy(record.frame, reading->frame, PSU_FRAME_LENGTH);
        record.frame_length = reading->frame_length;
    }
    if (reading != NULL) {
        record.quality = reading->quality;
        if (result == PSU_OK) {
            record.timestamp_utc = reading->telemetry.timestamp_utc;
        }
    }
    capture_add(state->capture, &record);
}

static void disconnect_hardware(daemon_state_t *state, int error_code,
                                int64_t now)
{
    psu_close(state->device);
    state->device = NULL;
    api_set_connected(state->api, false);
    if (!state->hardware_outage ||
        log_allowed(now, &state->last_hardware_log)) {
        syslog(LOG_WARNING, "PSU unavailable: %s; reconnect in %u s",
               psu_strerror(error_code), state->reconnect_delay_seconds);
        state->last_hardware_log = now;
    }
    state->hardware_outage = true;
    if (state->notified_hardware != 0) {
        char status[200];

        state->notified_hardware = 0;
        (void)snprintf(status, sizeof(status), "STATUS=PSU unavailable (%s); retrying",
                       psu_strerror(error_code));
        (void)notify_send(status);
    }
    state->reconnect_at = now + (int64_t)state->reconnect_delay_seconds;
    if (state->reconnect_delay_seconds < RECONNECT_MAX_SECONDS) {
        state->reconnect_delay_seconds *= 2u;
        if (state->reconnect_delay_seconds > RECONNECT_MAX_SECONDS) {
            state->reconnect_delay_seconds = RECONNECT_MAX_SECONDS;
        }
    }
}

static void sample_hardware(daemon_state_t *state, int64_t now)
{
    psu_reading_t reading;
    psud_sample_t sample;
    int result;

    if (state->device == NULL) {
        psu_config_t hardware_config;
        psu_options_t options;

        if (now < state->reconnect_at) {
            return;
        }
        hardware_config = psu_default_config();
        hardware_config.timeout_ms = 750u;
        options = psu_default_options();
        options.flags = state->config.usb_flags;
        options.replay = state->replay;
        result = psu_init_ex(&state->device, &hardware_config, &options);
        if (result != PSU_OK) {
            ++state->stats.init_failures;
            state->stats.last_error = result;
            state->last_error_utc = (int64_t)time(NULL);
            events_read_error(state->events, realtime_ms(), psu_strerror(result));
            disconnect_hardware(state, result, now);
            return;
        }
        if (state->capture != NULL) {
            uint8_t handshake[PSU_FRAME_LENGTH];

            if (psu_get_handshake_frame(state->device, handshake) == PSU_OK) {
                capture_frame(state, CAPTURE_HANDSHAKE, PSU_OK, NULL, handshake);
            }
        }
    }

    result = psu_read_ex(state->device, &reading);
    stats_record_read(&state->stats, result, &reading);
    if (result != PSU_OK) {
        state->last_error_utc = (int64_t)time(NULL);
    }
    capture_frame(state, CAPTURE_TELEMETRY, result, &reading, NULL);
    if (result != PSU_OK) {
        events_read_error(state->events, realtime_ms(), psu_strerror(result));
    }
    if (result == PSU_ERR_NAK) {
        /*
         * The PSU rejected the request. 1.2.0 stored such a frame as a sample
         * full of zeros; now it is skipped. The connection stays open and the next
         * request goes out in the next tick (same traffic as 1.2.0).
         */
        if (log_allowed(now, &state->last_nak_log)) {
            syslog(LOG_WARNING, "PSU returned NAK; sample skipped");
        }
        return;
    }
    if (result != PSU_OK) {
        disconnect_hardware(state, result, now);
        return;
    }
    if (state->hardware_outage) {
        ++state->stats.reconnects;
        syslog(LOG_INFO, "PSU connection restored");
        stats_log(&state->stats, LOG_INFO, "counters");
    }
    if ((reading.quality & PSU_QUALITY_HARD_MASK) != 0u &&
        log_allowed(now, &state->last_quality_log)) {
        syslog(LOG_WARNING,
               "PSU sample outside physical limits (quality=0x%08x); "
               "stored with flag, excluded from energy",
               (unsigned int)reading.quality);
    }
    state->hardware_outage = false;
    if (state->notified_hardware != 1) {
        state->notified_hardware = 1;
        (void)notify_send(state->replay != NULL ?
                          "STATUS=Reading simulated PSU data (--simulate)" :
                          "STATUS=PSU connected; sampling");
    }
    state->last_hardware_log = 0;
    state->reconnect_delay_seconds = 1u;
    sample.telemetry = reading.telemetry;
    sample.quality = reading.quality;
    push_sample(state, &sample, now);
    api_publish_ex(state->api, &reading.telemetry, reading.quality);
    events_sample(state->events, realtime_ms(), &reading.telemetry, reading.quality);
}

static int parse_unsigned(const char *text, unsigned long minimum,
                          unsigned long maximum, unsigned long *out_value)
{
    char *end = NULL;
    unsigned long value;

    if (text == NULL || text[0] == '\0' || text[0] == '-' || text[0] == '+') {
        return -1;
    }
    errno = 0;
    value = strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' ||
        value < minimum || value > maximum) {
        return -1;
    }
    *out_value = value;
    return 0;
}

static void print_usage(const char *program)
{
    (void)fprintf(stderr,
                  "Usage: %s [options]\n"
                  "  --config FILE         Read settings from FILE (key = value, see\n"
                  "                        docs/CONFIGURATION.md); the psud.service unit\n"
                  "                        uses --config " PSUD_CONFIG_DEFAULT_PATH "\n"
                  "  --check-config        Validate the configuration, print the effective\n"
                  "                        settings and exit (0 = OK, 1 = errors)\n"
                  "  --database PATH       SQLite file (default /var/lib/psud/telemetry.db)\n"
                  "  --flush-seconds N     Batch interval, 30..3600 (default 60)\n"
                  "  --sample-ms N         Sampling interval, 100..60000 (default 1000)\n"
                  "  --listen IPv4         API bind address (default 127.0.0.1)\n"
                  "  --allow-non-loopback  Permit --listen outside 127.0.0.0/8 (no auth!)\n"
                  "  --port N              API TCP port (default 9187)\n"
                  "  --timezone NAME       Time zone for day boundaries, e.g. Europe/Warsaw\n"
                  "                        (default: system time zone, /etc/localtime)\n"
                  "  --capture-raw-frames N  Keep the last N raw PSU frames, 0..3600\n"
                  "                        (default 0 = off); see /api/v1/debug/raw-frames\n"
                  "  --simulate FILE       Replay frames/scenario from FILE instead of USB;\n"
                  "                        requires a database without hardware data\n"
                  "  --retention-raw-days N     Delete raw samples older than N days\n"
                  "                        (default 0 = keep forever); see docs/DATA_MANAGEMENT.md\n"
                  "  --retention-minute-days N  Same for 1-minute aggregates (default 0)\n"
                  "  --retention-hour-days N    Same for 1-hour aggregates (default 0)\n"
                  "  --retention-debug-days N   Same for diagnostics and raw frames (default 0)\n"
                  "  --usb-drain           Read stale IN frames before each query (default off)\n"
                  "  --usb-retry           Retry once after timeout/bad frame/NAK (default off)\n"
                  "  --rules FILE          Event rules (default " RULES_DEFAULT_PATH ";\n"
                  "                        missing file = built-in defaults); see\n"
                  "                        docs/EVENTS_AND_ANOMALIES.md\n"
                  "  --api-read-only       Refuse all API writes (session start/stop);\n"
                  "                        see docs/SESSIONS.md\n"
                  "  --log-stderr          Also print log messages to stderr\n"
                  "  --version             Print version and exit\n"
                  "  --help                Show this message\n"
                  "Order: built-in defaults < keys in --config FILE < PSUD_OPTIONS in FILE\n"
                  "< command line.\n",
                  program);
}

/* Configuration errors - to stderr ("psud: ..."), and with --check-config
 * to stdout ("ERROR: ..."), so psuctl diagnose and the installer see the cause. */
static bool config_check_mode;

static void config_error(const char *format, ...) __attribute__((format(printf, 1, 2)));

static void config_error(const char *format, ...)
{
    va_list arguments;
    FILE *out = config_check_mode ? stdout : stderr;

    (void)fputs(config_check_mode ? "ERROR: " : "psud: ", out);
    va_start(arguments, format);
    (void)vfprintf(out, format, arguments);
    va_end(arguments);
}

static const char *const source_names[] = {
    "default", "config file", "PSUD_OPTIONS", "command line"
};

static void config_defaults(daemon_config_t *config)
{
    memset(config, 0, sizeof(*config));
    config->database_path = "/var/lib/psud/telemetry.db";
    config->listen_address = "127.0.0.1";
    config->api_port = 9187u;
    config->sample_ms = 1000u;
    config->flush_seconds = 60u;
    config->simulate_path = NULL;
    config->capture_frames = 0u;
    config->usb_flags = 0u;
    config->log_stderr = false;
    config->allow_non_loopback = false;
    memset(&config->retention, 0, sizeof(config->retention));
    config->rules_path = RULES_DEFAULT_PATH;
    config->rules_path_explicit = false;
    config->api_read_only = false;
    config->config_path = NULL;
    config->config_status = CONFIG_FILE_MISSING;
    config->timezone = NULL;
}

static void add_note(daemon_config_t *config, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static void add_note(daemon_config_t *config, const char *format, ...)
{
    va_list arguments;

    if (config->note_count >= CONFIG_NOTES) {
        return;
    }
    va_start(arguments, format);
    (void)vsnprintf(config->notes[config->note_count], sizeof(config->notes[0]),
                    format, arguments);
    va_end(arguments);
    ++config->note_count;
}

/* Error message context: "command line", "/etc/psud.conf:3" etc. */
static void describe_origin(const daemon_config_t *config, setting_source_t source,
                            unsigned int line, char *out, size_t size)
{
    if (source == SOURCE_FILE || source == SOURCE_OPTIONS) {
        (void)snprintf(out, size, "%s:%u%s",
                       config->config_path != NULL ? config->config_path : "?", line,
                       source == SOURCE_OPTIONS ? " (PSUD_OPTIONS)" : "");
    } else {
        (void)snprintf(out, size, "%s", source_names[source]);
    }
}

static void record_origin(daemon_config_t *config, const char *option,
                          setting_source_t source, unsigned int line)
{
    const config_key_t *key = config_find_option(option);
    size_t slot;

    if (key == NULL) {
        return;
    }
    slot = (size_t)(key - config_keys());
    if (slot >= SETTING_SLOTS) {
        return;
    }
    if (config->origin[slot] == SOURCE_FILE && source == SOURCE_OPTIONS) {
        add_note(config, "%s: PSUD_OPTIONS (line %u) overrides the key on line %u",
                 key->key, line, config->origin_line[slot]);
    }
    config->origin[slot] = source;
    config->origin_line[slot] = line;
}

static int invalid_value(const daemon_config_t *config, const char *option,
                         const char *value, const char *allowed,
                         setting_source_t source, unsigned int line)
{
    char where[600];

    describe_origin(config, source, line, where, sizeof(where));
    config_error("%s: invalid value '%s' for %s (%s)\n", where,
                  value != NULL ? value : "", option, allowed);
    return -1;
}

/*
 * Sets one option. value == NULL for a switch given without a value
 * (command line); for switches from the file value is yes/no.
 * Returns 0, -1 (bad value/unknown option, message on stderr).
 */
static int apply_option(daemon_config_t *config, const char *option,
                        const char *value, setting_source_t source,
                        unsigned int line)
{
    const config_key_t *key = config_find_option(option);
    unsigned long number;
    bool flag = true;

    if (key != NULL && key->kind == CONFIG_KIND_FLAG && value != NULL &&
        config_parse_bool(value, &flag) != 0) {
        return invalid_value(config, option, value, "yes or no", source, line);
    }
    if (strcmp(option, "--allow-non-loopback") == 0) {
        config->allow_non_loopback = flag;
    } else if (strcmp(option, "--usb-drain") == 0) {
        config->usb_flags = flag ? (config->usb_flags | PSU_OPT_DRAIN_STALE_INPUT) :
                            (config->usb_flags & ~(unsigned int)PSU_OPT_DRAIN_STALE_INPUT);
    } else if (strcmp(option, "--usb-retry") == 0) {
        config->usb_flags = flag ? (config->usb_flags | PSU_OPT_RETRY_ONCE) :
                            (config->usb_flags & ~(unsigned int)PSU_OPT_RETRY_ONCE);
    } else if (strcmp(option, "--api-read-only") == 0) {
        config->api_read_only = flag;
    } else if (strcmp(option, "--log-stderr") == 0) {
        config->log_stderr = true;
    } else if (strcmp(option, "--database") == 0) {
        if (value[0] == '\0') {
            return invalid_value(config, option, value, "path", source, line);
        }
        config->database_path = value;
    } else if (strcmp(option, "--listen") == 0) {
        struct in_addr address;

        if (inet_pton(AF_INET, value, &address) != 1) {
            return invalid_value(config, option, value, "IPv4 address", source, line);
        }
        config->listen_address = value;
    } else if (strcmp(option, "--flush-seconds") == 0) {
        if (parse_unsigned(value, 30u, 3600u, &number) != 0) {
            return invalid_value(config, option, value, "30..3600", source, line);
        }
        config->flush_seconds = (unsigned int)number;
    } else if (strcmp(option, "--sample-ms") == 0) {
        if (parse_unsigned(value, 100u, 60000u, &number) != 0) {
            return invalid_value(config, option, value, "100..60000", source, line);
        }
        config->sample_ms = (unsigned int)number;
    } else if (strcmp(option, "--port") == 0) {
        if (parse_unsigned(value, 1u, 65535u, &number) != 0) {
            return invalid_value(config, option, value, "1..65535", source, line);
        }
        config->api_port = (uint16_t)number;
    } else if (strcmp(option, "--capture-raw-frames") == 0) {
        if (parse_unsigned(value, 0u, CAPTURE_MAX_FRAMES, &number) != 0) {
            return invalid_value(config, option, value, "0..3600", source, line);
        }
        config->capture_frames = (unsigned int)number;
    } else if (strcmp(option, "--retention-raw-days") == 0 ||
               strcmp(option, "--retention-minute-days") == 0 ||
               strcmp(option, "--retention-hour-days") == 0 ||
               strcmp(option, "--retention-debug-days") == 0) {
        if (parse_unsigned(value, 0u, RETENTION_MAX_DAYS, &number) != 0) {
            char allowed[32];

            (void)snprintf(allowed, sizeof(allowed), "0..%u", (unsigned int)RETENTION_MAX_DAYS);
            return invalid_value(config, option, value, allowed, source, line);
        }
        if (strcmp(option, "--retention-raw-days") == 0) {
            config->retention.raw_days = (unsigned int)number;
        } else if (strcmp(option, "--retention-minute-days") == 0) {
            config->retention.minute_days = (unsigned int)number;
        } else if (strcmp(option, "--retention-hour-days") == 0) {
            config->retention.hour_days = (unsigned int)number;
        } else {
            config->retention.debug_days = (unsigned int)number;
        }
    } else if (strcmp(option, "--rules") == 0) {
        if (value[0] == '\0') {
            return invalid_value(config, option, value, "path", source, line);
        }
        config->rules_path = value;
        config->rules_path_explicit = true;
    } else if (strcmp(option, "--timezone") == 0) {
        if (strcmp(value, "system") != 0 && !config_timezone_name_valid(value)) {
            return invalid_value(config, option, value,
                                 "zone name such as Europe/Warsaw, or 'system'",
                                 source, line);
        }
        config->timezone = value;
    } else if (strcmp(option, "--simulate") == 0) {
        if (value[0] == '\0') {
            return invalid_value(config, option, value, "path", source, line);
        }
        config->simulate_path = value;
    } else {
        char where[600];

        describe_origin(config, source, line, where, sizeof(where));
        config_error("%s: unknown option %s\n", where, option);
        return -1;
    }
    record_origin(config, option, source, line);
    return 0;
}

static bool option_is_switch(const char *option)
{
    const config_key_t *key = config_find_option(option);

    return (key != NULL && key->kind == CONFIG_KIND_FLAG) ||
           strcmp(option, "--log-stderr") == 0;
}

/* Words from PSUD_OPTIONS or from the command line. */
static int apply_words(daemon_config_t *config, int count, char **words,
                       setting_source_t source, unsigned int line)
{
    int index;

    for (index = 0; index < count; ++index) {
        const char *word = words[index];

        if (strcmp(word, "--check-config") == 0 || strcmp(word, "--config") == 0) {
            if (source != SOURCE_COMMAND_LINE) {
                char where[600];

                describe_origin(config, source, line, where, sizeof(where));
                config_error("%s: %s is not allowed here\n", where, word);
                return -1;
            }
            if (strcmp(word, "--config") == 0) {
                ++index;   /* the path was handled by parse_arguments */
            }
            continue;
        }
        if (option_is_switch(word)) {
            if (apply_option(config, word, NULL, source, line) != 0) {
                return -1;
            }
            continue;
        }
        if (index + 1 >= count) {
            char where[600];

            describe_origin(config, source, line, where, sizeof(where));
            config_error("%s: %s requires a value (see --help)\n", where,
                          word);
            return -1;
        }
        if (apply_option(config, word, words[index + 1], source, line) != 0) {
            return -1;
        }
        ++index;
    }
    return 0;
}

/* The configuration file is kept for the whole run (daemon_config_t
 * holds pointers to its values). */
static config_file_t config_file;

/*
 * Precedence: built-in values < file keys < PSUD_OPTIONS from the file <
 * command line. Returns 0, 1 (--help/--version, exit with success),
 * -1 (error; message on stderr).
 */
static int parse_arguments(int argc, char **argv, daemon_config_t *config)
{
    int index;
    char error[CONFIG_MESSAGE_SIZE];

    config_defaults(config);
    for (index = 1; index < argc; ++index) {
        const char *argument = argv[index];

        if (strcmp(argument, "--help") == 0) {
            print_usage(argv[0]);
            return 1;
        }
        if (strcmp(argument, "--version") == 0) {
            (void)printf("psud %s (libpsu %s, API revision %d, schema %d)\n",
                         PSUD_VERSION, psu_library_version(), PSUD_API_REVISION,
                         DB_SCHEMA_VERSION);
            return 1;
        }
        if (strcmp(argument, "--check-config") == 0) {
            config->check_config = true;
        } else if (strcmp(argument, "--config") == 0) {
            if (index + 1 >= argc || argv[index + 1][0] == '\0') {
                config_error("--config requires a file name\n");
                return -1;
            }
            config->config_path = argv[++index];
        } else if (!option_is_switch(argument)) {
            ++index;   /* option value; checked below */
        }
    }
    config_check_mode = config->check_config;

    if (config->config_path != NULL) {
        size_t entry;

        config->config_status = config_load_file(&config_file, config->config_path,
                                                 error, sizeof(error));
        if (config->config_status == CONFIG_INVALID) {
            config_error("%s: %s\n", config->config_path, error);
            return -1;
        }
        for (entry = 0u; entry < config_file.warning_count; ++entry) {
            add_note(config, "%s", config_file.warnings[entry]);
        }
        for (entry = 0u; entry < config_file.entry_count; ++entry) {
            const config_entry_t *item = &config_file.entries[entry];

            if (apply_option(config, item->definition->option, item->value,
                             SOURCE_FILE, item->line) != 0) {
                return -1;
            }
        }
        if (config_file.has_options &&
            apply_words(config, (int)config_file.option_count, config_file.option_tokens,
                        SOURCE_OPTIONS, config_file.options_line) != 0) {
            return -1;
        }
    }
    return apply_words(config, argc - 1, argv + 1, SOURCE_COMMAND_LINE, 0u);
}

/*
 * Time zone. Set before any thread is started.
 *   timezone = NAME    -> TZ=NAME (the zone file must exist)
 *   timezone = system  -> system zone (/etc/localtime), $TZ ignored
 *   no key             -> $TZ if set (an old unit with
 *                         Environment=TZ=...), otherwise the system zone
 */
static int apply_timezone(daemon_config_t *config, char *error, size_t error_size)
{
    const char *environment = getenv("TZ");

    if (config->timezone != NULL && strcmp(config->timezone, "system") != 0) {
        if (!config_timezone_exists(config->timezone, NULL)) {
            (void)snprintf(error, error_size,
                           "time zone '%s' not found in /usr/share/zoneinfo",
                           config->timezone);
            return -1;
        }
        if (setenv("TZ", config->timezone, 1) != 0) {
            (void)snprintf(error, error_size, "cannot set TZ");
            return -1;
        }
        (void)snprintf(config->timezone_name, sizeof(config->timezone_name), "%s",
                       config->timezone);
    } else if (config->timezone == NULL && environment != NULL && environment[0] != '\0') {
        (void)snprintf(config->timezone_name, sizeof(config->timezone_name), "%s",
                       environment[0] == ':' ? environment + 1 : environment);
    } else {
        (void)unsetenv("TZ");
        config_system_timezone(NULL, config->timezone_name, sizeof(config->timezone_name));
    }
    tzset();
    return 0;
}

static void format_setting(const daemon_config_t *config, const config_key_t *key,
                           char *out, size_t size)
{
    const char *name = key->key;

    if (strcmp(name, "database") == 0) {
        (void)snprintf(out, size, "%s", config->database_path);
    } else if (strcmp(name, "sample_ms") == 0) {
        (void)snprintf(out, size, "%u", config->sample_ms);
    } else if (strcmp(name, "flush_seconds") == 0) {
        (void)snprintf(out, size, "%u", config->flush_seconds);
    } else if (strcmp(name, "listen") == 0) {
        (void)snprintf(out, size, "%s", config->listen_address);
    } else if (strcmp(name, "port") == 0) {
        (void)snprintf(out, size, "%u", (unsigned int)config->api_port);
    } else if (strcmp(name, "allow_non_loopback") == 0) {
        (void)snprintf(out, size, "%s", config->allow_non_loopback ? "yes" : "no");
    } else if (strcmp(name, "capture_raw_frames") == 0) {
        (void)snprintf(out, size, "%u", config->capture_frames);
    } else if (strcmp(name, "usb_drain") == 0) {
        (void)snprintf(out, size, "%s",
                       (config->usb_flags & PSU_OPT_DRAIN_STALE_INPUT) != 0u ? "yes" : "no");
    } else if (strcmp(name, "usb_retry") == 0) {
        (void)snprintf(out, size, "%s",
                       (config->usb_flags & PSU_OPT_RETRY_ONCE) != 0u ? "yes" : "no");
    } else if (strcmp(name, "retention_raw_days") == 0) {
        (void)snprintf(out, size, "%u", config->retention.raw_days);
    } else if (strcmp(name, "retention_minute_days") == 0) {
        (void)snprintf(out, size, "%u", config->retention.minute_days);
    } else if (strcmp(name, "retention_hour_days") == 0) {
        (void)snprintf(out, size, "%u", config->retention.hour_days);
    } else if (strcmp(name, "retention_debug_days") == 0) {
        (void)snprintf(out, size, "%u", config->retention.debug_days);
    } else if (strcmp(name, "rules") == 0) {
        (void)snprintf(out, size, "%s", config->rules_path);
    } else if (strcmp(name, "api_read_only") == 0) {
        (void)snprintf(out, size, "%s", config->api_read_only ? "yes" : "no");
    } else if (strcmp(name, "timezone") == 0) {
        (void)snprintf(out, size, "%s%s", config->timezone_name,
                       config->timezone == NULL ? " (system)" : "");
    } else {
        (void)snprintf(out, size, "?");
    }
}

/*
 * --check-config: checks everything the way a service start would (without
 * opening USB, the database or the port) and prints the effective settings.
 * Returns the exit code: 0 - can be started, 1 - errors.
 */
static int check_configuration(daemon_config_t *config, int parse_result)
{
    unsigned int errors = 0u;
    unsigned int warnings = 0u;
    char message[512];
    size_t index;
    const config_key_t *key;

    (void)printf("psud %s configuration check\n", PSUD_VERSION);
    if (config->config_path == NULL) {
        (void)printf("  config file: none (--config not given)\n");
    } else if (config->config_status == CONFIG_FILE_MISSING) {
        (void)printf("  config file: %s not found - built-in defaults\n",
                     config->config_path);
    } else {
        (void)printf("  config file: %s (%zu key(s)%s)\n", config->config_path,
                     config_file.entry_count,
                     config_file.has_options ? ", PSUD_OPTIONS" : "");
    }
    if (parse_result != 0) {
        (void)printf("ERROR: configuration rejected\n");
        (void)printf("Result: ERRORS - psud would not start\n");
        return 1;
    }
    for (index = 0u; index < config->note_count; ++index) {
        (void)printf("WARNING: %s\n", config->notes[index]);
        ++warnings;
    }
    if (apply_timezone(config, message, sizeof(message)) != 0) {
        (void)printf("ERROR: %s\n", message);
        ++errors;
    }
    if (!api_address_is_loopback(config->listen_address) && !config->allow_non_loopback) {
        (void)printf("ERROR: listen = %s is outside 127.0.0.0/8; add "
                     "allow_non_loopback = yes only if other hosts really need the "
                     "API (it has no authentication)\n", config->listen_address);
        ++errors;
    } else if (!api_address_is_loopback(config->listen_address)) {
        (void)printf("WARNING: API reachable from other hosts without "
                     "authentication (listen = %s); the psud.service unit also "
                     "blocks non-local IP traffic unless overridden\n",
                     config->listen_address);
        ++warnings;
    }
    {
        unsigned int safe_flush = ring_safe_flush_seconds(config->sample_ms,
                                                          config->flush_seconds);

        if (safe_flush != config->flush_seconds) {
            (void)printf("WARNING: flush_seconds = %u would overflow the RAM buffer at "
                         "sample_ms = %u; psud will use %u\n", config->flush_seconds,
                         config->sample_ms, safe_flush);
            ++warnings;
        }
    }
    {
        rules_config_t *rules = malloc(sizeof(*rules));
        char rules_error[256];
        int status;

        if (rules == NULL) {
            (void)printf("ERROR: out of memory\n");
            ++errors;
        } else {
            status = rules_load_file(rules, config->rules_path, rules_error,
                                     sizeof(rules_error));
            if (status == RULES_INVALID) {
                (void)printf("ERROR: event rules %s: %s (psud would start with "
                             "built-in rules)\n", config->rules_path, rules_error);
                ++errors;
            } else if (status == RULES_FILE_MISSING && config->rules_path_explicit) {
                (void)printf("ERROR: event rules file %s does not exist\n",
                             config->rules_path);
                ++errors;
            }
            free(rules);
        }
    }
    if (retention_enabled(&config->retention)) {
        (void)printf("NOTE: retention is ENABLED - old data will be deleted "
                     "(docs/DATA_MANAGEMENT.md)\n");
    }
    if ((config->usb_flags & (PSU_OPT_DRAIN_STALE_INPUT | PSU_OPT_RETRY_ONCE)) != 0u) {
        (void)printf("NOTE: experimental USB options enabled (usb_drain/usb_retry)\n");
    }
    if (config->capture_frames > 0u) {
        (void)printf("NOTE: raw frame capture enabled (%u frames)\n",
                     config->capture_frames);
    }

    (void)printf("Effective settings:\n");
    for (key = config_keys(); key->key != NULL; ++key) {
        size_t slot = (size_t)(key - config_keys());
        char value[300];
        char origin[64];

        format_setting(config, key, value, sizeof(value));
        if (slot < SETTING_SLOTS &&
            (config->origin[slot] == SOURCE_FILE || config->origin[slot] == SOURCE_OPTIONS)) {
            (void)snprintf(origin, sizeof(origin), "%s, line %u",
                           source_names[config->origin[slot]], config->origin_line[slot]);
        } else {
            (void)snprintf(origin, sizeof(origin), "%s",
                           source_names[slot < SETTING_SLOTS ? config->origin[slot] : 0]);
        }
        (void)printf("  %-22s %-34s [%s]\n", key->key, value, origin);
    }
    if (errors > 0u) {
        (void)printf("Result: ERRORS (%u error(s), %u warning(s)) - fix before "
                     "restarting psud\n", errors, warnings);
        return 1;
    }
    (void)printf("Result: OK (%u warning(s))\n", warnings);
    return 0;
}

/* Rules from the file; error = a readable message and default values. */
static void load_rules(daemon_state_t *state)
{
    const char *path = state->config.rules_path;

    state->rules_status = rules_load_file(&state->rules, path, state->rules_error,
                                          sizeof(state->rules_error));
    if (state->rules_status == RULES_LOADED) {
        syslog(LOG_INFO, "events: rules loaded from %s", path);
    } else if (state->rules_status == RULES_FILE_MISSING) {
        if (state->config.rules_path_explicit) {
            (void)snprintf(state->rules_error, sizeof(state->rules_error),
                           "%s: file not found", path);
            state->rules_status = RULES_INVALID;
            syslog(LOG_ERR, "events: rules file %s not found; using built-in "
                   "default rules", path);
        } else {
            syslog(LOG_INFO, "events: %s not found; using built-in default rules", path);
        }
    } else {
        syslog(LOG_ERR, "events: invalid rules file %s: %s; the whole file is "
               "ignored and built-in default rules are used (check with: "
               "psuctl rules check %s)", path, state->rules_error, path);
    }
}

static void start_events(daemon_state_t *state)
{
    events_startup_t startup;
    int64_t now_ms = realtime_ms();
    char text[EVENT_DESCRIPTION_SIZE];

    if (!state->rules.enabled) {
        syslog(LOG_INFO, "events: event detection disabled in rules ([general] enabled = no)");
        return;
    }
    if (db_events_prepare(state->database, now_ms / 1000, &startup) != 0) {
        syslog(LOG_ERR, "events: unable to prepare the events table: %s; "
               "event detection disabled", db_error(state->database));
        return;
    }
    if (events_create(&state->events, &state->rules, state->config.sample_ms,
                      startup.next_id, now_ms) != 0) {
        syslog(LOG_ERR, "events: out of memory; event detection disabled");
        return;
    }
    if (startup.stale_closed > 0) {
        syslog(LOG_INFO, "events: closed %lld event(s) left active by the previous run",
               (long long)startup.stale_closed);
    }
    if (startup.previous_unclean) {
        (void)snprintf(text, sizeof(text),
                       "Previous psud run ended without a clean stop (crash, kill or "
                       "power loss); last stored sample at %lld UTC",
                       (long long)(startup.has_last_sample ? startup.last_sample_utc : 0));
        events_service(state->events,
                       startup.has_last_sample ? startup.last_sample_utc * 1000 : now_ms,
                       "service_unclean_stop", EVENT_LEVEL_WARNING, text);
    }
    if (startup.has_last_sample) {
        events_offline_gap(state->events, startup.last_sample_utc * 1000, now_ms,
                           "No data while psud was not running");
    }
    (void)snprintf(text, sizeof(text), "psud %s started (sampling %u ms, %s rules)",
                   PSUD_VERSION, state->config.sample_ms,
                   state->rules_status == RULES_LOADED ? "file" :
                   state->rules_status == RULES_FILE_MISSING ? "default" :
                   "default (rules file invalid)");
    events_service(state->events, now_ms, "service_start", EVENT_LEVEL_INFO, text);
    persist_events(state, monotonic_seconds(), false, false);
}

static int add_epoll_descriptor(int epoll_fd, int descriptor)
{
    struct epoll_event event;

    memset(&event, 0, sizeof(event));
    event.events = EPOLLIN;
    event.data.fd = descriptor;
    return epoll_ctl(epoll_fd, EPOLL_CTL_ADD, descriptor, &event);
}

static int create_sample_timer(unsigned int sample_ms)
{
    struct itimerspec interval;
    int timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);

    if (timer_fd < 0) {
        return -1;
    }
    memset(&interval, 0, sizeof(interval));
    interval.it_value.tv_sec = (time_t)(sample_ms / 1000u);
    interval.it_value.tv_nsec = (long)(sample_ms % 1000u) * 1000000L;
    interval.it_interval = interval.it_value;
    if (timerfd_settime(timer_fd, 0, &interval, NULL) != 0) {
        (void)close(timer_fd);
        return -1;
    }
    return timer_fd;
}

static unsigned int energy_gap_seconds(unsigned int sample_ms)
{
    unsigned int interval_seconds = (sample_ms + 999u) / 1000u;
    unsigned int maximum_gap = interval_seconds * 3u;

    return maximum_gap < 5u ? 5u : maximum_gap;
}

/* systemd watchdog - ping every half of WATCHDOG_USEC from the main loop
 * (a hung loop = no pings = restart by systemd). */
static int create_watchdog_timer(uint64_t watchdog_usec)
{
    struct itimerspec interval;
    uint64_t period_usec = watchdog_usec / 2u;
    int timer_fd;

    if (period_usec == 0u) {
        return -1;
    }
    timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    if (timer_fd < 0) {
        return -1;
    }
    memset(&interval, 0, sizeof(interval));
    interval.it_value.tv_sec = (time_t)(period_usec / 1000000u);
    interval.it_value.tv_nsec = (long)(period_usec % 1000000u) * 1000L;
    interval.it_interval = interval.it_value;
    if (timerfd_settime(timer_fd, 0, &interval, NULL) != 0) {
        (void)close(timer_fd);
        return -1;
    }
    return timer_fd;
}

static int run_event_loop(daemon_state_t *state, int timer_fd, int signal_fd,
                          int watchdog_fd, int epoll_fd)
{
    struct epoll_event events[MAX_EPOLL_EVENTS];
    bool running = true;

    while (running) {
        int event_count = epoll_wait(epoll_fd, events, MAX_EPOLL_EVENTS, -1);
        int index;

        if (event_count < 0) {
            if (errno == EINTR) {
                continue;
            }
            syslog(LOG_ERR, "epoll_wait failed: %s", strerror(errno));
            return -1;
        }
        for (index = 0; index < event_count; ++index) {
            if (events[index].data.fd == signal_fd) {
                struct signalfd_siginfo signal_info;
                ssize_t bytes = read(signal_fd, &signal_info, sizeof(signal_info));

                if (bytes == (ssize_t)sizeof(signal_info)) {
                    syslog(LOG_INFO, "received signal %u; shutting down",
                           signal_info.ssi_signo);
                    running = false;
                }
            } else if (watchdog_fd >= 0 && events[index].data.fd == watchdog_fd) {
                uint64_t expirations = 0u;

                if (read(watchdog_fd, &expirations, sizeof(expirations)) ==
                    (ssize_t)sizeof(expirations)) {
                    (void)notify_send("WATCHDOG=1");
                }
            } else if (events[index].data.fd == timer_fd) {
                uint64_t expirations = 0u;
                ssize_t bytes = read(timer_fd, &expirations, sizeof(expirations));
                int64_t now = monotonic_seconds();

                if (bytes != (ssize_t)sizeof(expirations)) {
                    continue;
                }
                if (expirations > 1u &&
                    log_allowed(now, &state->last_loop_log)) {
                    syslog(LOG_WARNING, "sampling loop missed %llu timer intervals",
                           (unsigned long long)(expirations - 1u));
                }
                sample_hardware(state, now);
                events_tick(state->events, realtime_ms());
                if (now - state->last_events_minor_write >= EVENTS_MINOR_WRITE_SECONDS) {
                    state->last_events_minor_write = now;
                    persist_events(state, now, true, false);
                } else {
                    persist_events(state, now, false, false);
                }
                if (now - state->last_flush >=
                    (int64_t)state->config.flush_seconds) {
                    (void)flush_ring(state, now, false);
                } else if (ring_needs_early_flush(&state->ring) &&
                           now >= state->next_early_flush) {
                    /* Buffer 75% full before the flush deadline. */
                    ++state->stats.early_flushes;
                    if (flush_ring(state, now, false) != 0) {
                        state->next_early_flush = now + EARLY_FLUSH_RETRY_SECONDS;
                    }
                }
                run_maintenance(state, now);
                publish_runtime(state, now);
            }
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    sigset_t signal_mask;
    api_config_t api_config;
    int timer_fd = -1;
    int signal_fd = -1;
    int watchdog_fd = -1;
    int epoll_fd = -1;
    uint64_t watchdog_usec;
    char timezone_error[256];
    int parse_result;
    int exit_status = EXIT_FAILURE;
    char database_error[256];

    memset(&daemon_state, 0, sizeof(daemon_state));
    daemon_state.reconnect_delay_seconds = 1u;
    daemon_state.notified_hardware = -1;
    parse_result = parse_arguments(argc, argv, &daemon_state.config);
    if (parse_result > 0) {
        return EXIT_SUCCESS;
    }
    if (daemon_state.config.check_config) {
        return check_configuration(&daemon_state.config, parse_result);
    }
    if (parse_result != 0) {
        (void)fprintf(stderr, "psud: configuration rejected; check it with: "
                      "psud --config %s --check-config\n",
                      daemon_state.config.config_path != NULL ?
                      daemon_state.config.config_path : PSUD_CONFIG_DEFAULT_PATH);
        (void)notify_send("STATUS=Configuration rejected; see journalctl -u psud");
        return EXIT_FAILURE;
    }

    openlog("psud", LOG_PID | (daemon_state.config.log_stderr ? LOG_PERROR : 0),
            LOG_DAEMON);
    if (daemon_state.config.config_path != NULL) {
        size_t note;

        if (daemon_state.config.config_status == CONFIG_FILE_MISSING) {
            syslog(LOG_INFO, "config file %s not found; using defaults",
                   daemon_state.config.config_path);
        } else {
            syslog(LOG_INFO, "config file %s loaded", daemon_state.config.config_path);
        }
        for (note = 0u; note < daemon_state.config.note_count; ++note) {
            syslog(LOG_WARNING, "config: %s", daemon_state.config.notes[note]);
        }
    }
    if (apply_timezone(&daemon_state.config, timezone_error,
                       sizeof(timezone_error)) != 0) {
        syslog(LOG_ERR, "config: %s", timezone_error);
        (void)notify_send("STATUS=Invalid time zone in configuration");
        goto cleanup;
    }
    daemon_state.last_flush_ok = true;
    load_rules(&daemon_state);
    daemon_state.config.configured_flush_seconds = daemon_state.config.flush_seconds;
    if (!api_address_is_loopback(daemon_state.config.listen_address)) {
        if (!daemon_state.config.allow_non_loopback) {
            syslog(LOG_ERR,
                   "refusing to listen on %s: the API has no authentication; "
                   "use 127.0.0.1, or add --allow-non-loopback if you really "
                   "want other hosts to reach it",
                   daemon_state.config.listen_address);
            goto cleanup;
        }
        syslog(LOG_WARNING,
               "API listens on %s (--allow-non-loopback): reachable from other "
               "hosts without authentication",
               daemon_state.config.listen_address);
    }
    {
        unsigned int safe_flush = ring_safe_flush_seconds(
            daemon_state.config.sample_ms, daemon_state.config.flush_seconds);

        if (safe_flush != daemon_state.config.flush_seconds) {
            syslog(LOG_WARNING,
                   "flush interval %u s would overflow the %u-sample RAM buffer at "
                   "%u ms sampling; using %u s instead",
                   daemon_state.config.flush_seconds, RING_CAPACITY,
                   daemon_state.config.sample_ms, safe_flush);
            daemon_state.config.flush_seconds = safe_flush;
        }
    }
    if (daemon_state.config.simulate_path != NULL) {
        char replay_error[256];

        if (psu_replay_open(&daemon_state.replay, daemon_state.config.simulate_path,
                            replay_error, sizeof(replay_error)) != PSU_OK) {
            syslog(LOG_ERR, "unable to load simulation file %s: %s",
                   daemon_state.config.simulate_path, replay_error);
            goto cleanup;
        }
        syslog(LOG_WARNING, "SIMULATION MODE: data comes from %s, not from the PSU",
               daemon_state.config.simulate_path);
    }
    if (daemon_state.config.capture_frames > 0u) {
        if (capture_create(&daemon_state.capture,
                           daemon_state.config.capture_frames) != 0) {
            syslog(LOG_ERR, "unable to allocate raw frame capture buffer");
            goto cleanup;
        }
        syslog(LOG_INFO, "raw frame capture enabled: last %u frames "
               "(no additional USB commands are sent)",
               daemon_state.config.capture_frames);
    }
    (void)signal(SIGPIPE, SIG_IGN);
    (void)sigemptyset(&signal_mask);
    (void)sigaddset(&signal_mask, SIGTERM);
    (void)sigaddset(&signal_mask, SIGINT);
    if (pthread_sigmask(SIG_BLOCK, &signal_mask, NULL) != 0) {
        syslog(LOG_ERR, "unable to block termination signals");
        goto cleanup;
    }

    if (db_open_ex(&daemon_state.database, daemon_state.config.database_path,
                   energy_gap_seconds(daemon_state.config.sample_ms),
                   daemon_state.config.simulate_path != NULL ? "simulated" : "hardware",
                   database_error, sizeof(database_error)) != 0) {
        syslog(LOG_ERR, "unable to open SQLite database at %s: %s",
               daemon_state.config.database_path, database_error);
        goto cleanup;
    }
    api_config.listen_address = daemon_state.config.listen_address;
    api_config.port = daemon_state.config.api_port;
    api_config.database_path = daemon_state.config.database_path;
    api_config.timezone = daemon_state.config.timezone_name;
    api_config.clock_override_utc = 0;
    api_config.simulated = daemon_state.config.simulate_path != NULL;
    api_config.capture = daemon_state.capture;
    api_config.check_host = true;
    api_config.allow_non_loopback = daemon_state.config.allow_non_loopback;
    api_config.sample_ms = daemon_state.config.sample_ms;
    api_config.flush_seconds = daemon_state.config.flush_seconds;
    api_config.configured_flush_seconds = daemon_state.config.configured_flush_seconds;
    api_config.usb_flags = daemon_state.config.usb_flags;
    api_config.capture_frames = daemon_state.config.capture_frames;
    api_config.sysfs_usb_root = NULL;
    api_config.dev_usb_root = NULL;
    api_config.retention = daemon_state.config.retention;
    start_events(&daemon_state);
    api_config.rules = &daemon_state.rules;
    api_config.rules_path = daemon_state.config.rules_path;
    api_config.rules_source = daemon_state.rules_status == RULES_LOADED ? "file" :
                              daemon_state.rules_status == RULES_FILE_MISSING ?
                              "defaults" : "defaults_after_error";
    api_config.rules_error = daemon_state.rules_status == RULES_INVALID ?
                             daemon_state.rules_error : NULL;
    api_config.events_running = daemon_state.events != NULL;
    api_config.read_only = daemon_state.config.api_read_only;
    if (api_start(&daemon_state.api, &api_config) != 0) {
        syslog(LOG_ERR, "unable to start HTTP API on %s:%u",
               api_config.listen_address, api_config.port);
        goto cleanup;
    }

    timer_fd = create_sample_timer(daemon_state.config.sample_ms);
    signal_fd = signalfd(-1, &signal_mask, SFD_CLOEXEC | SFD_NONBLOCK);
    epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (timer_fd < 0 || signal_fd < 0 || epoll_fd < 0 ||
        add_epoll_descriptor(epoll_fd, timer_fd) != 0 ||
        add_epoll_descriptor(epoll_fd, signal_fd) != 0) {
        syslog(LOG_ERR, "unable to initialize event loop: %s", strerror(errno));
        goto cleanup;
    }
    watchdog_usec = notify_watchdog_usec();
    if (watchdog_usec > 0u) {
        watchdog_fd = create_watchdog_timer(watchdog_usec);
        if (watchdog_fd < 0 || add_epoll_descriptor(epoll_fd, watchdog_fd) != 0) {
            syslog(LOG_ERR, "unable to start systemd watchdog timer: %s",
                   strerror(errno));
            goto cleanup;
        }
        syslog(LOG_INFO, "systemd watchdog: ping every %llu ms",
               (unsigned long long)(watchdog_usec / 2000u));
    }

    daemon_state.last_flush = monotonic_seconds();
    /* Outstanding aggregates (e.g. after migration v3) and the first retention
     * run right after they are backfilled. */
    refresh_aggregate_status(&daemon_state);
    daemon_state.retention_next_run = daemon_state.last_flush;
    if (retention_enabled(&daemon_state.config.retention)) {
        const retention_config_t *r = &daemon_state.config.retention;

        syslog(LOG_INFO, "retention enabled: raw %u d, minute %u d, hour %u d, "
               "debug %u d (0 = keep)", r->raw_days, r->minute_days, r->hour_days,
               r->debug_days);
    }
    publish_runtime(&daemon_state, monotonic_seconds());
    syslog(LOG_INFO,
           "started: version %s, sample=%u ms, flush=%u s, API=http://%s:%u%s%s%s",
           PSUD_VERSION, daemon_state.config.sample_ms,
           daemon_state.config.flush_seconds,
           daemon_state.config.listen_address, daemon_state.config.api_port,
           (daemon_state.config.usb_flags & PSU_OPT_DRAIN_STALE_INPUT) != 0u ?
           ", usb-drain" : "",
           (daemon_state.config.usb_flags & PSU_OPT_RETRY_ONCE) != 0u ?
           ", usb-retry" : "",
           daemon_state.config.api_read_only ? ", API read-only" : "");
    syslog(LOG_INFO, "time zone for day boundaries: %s",
           daemon_state.config.timezone_name);
    {
        char ready[256];

        (void)snprintf(ready, sizeof(ready),
                       "READY=1\nSTATUS=Started; API http://%s:%u; waiting for the PSU",
                       daemon_state.config.listen_address, daemon_state.config.api_port);
        (void)notify_send(ready);
    }
    exit_status = run_event_loop(&daemon_state, timer_fd, signal_fd, watchdog_fd,
                                 epoll_fd) == 0 ? EXIT_SUCCESS : EXIT_FAILURE;

cleanup:
    (void)notify_send("STOPPING=1");
    if (watchdog_fd >= 0) {
        (void)close(watchdog_fd);
    }
    if (timer_fd >= 0) {
        (void)close(timer_fd);
    }
    if (signal_fd >= 0) {
        (void)close(signal_fd);
    }
    if (epoll_fd >= 0) {
        (void)close(epoll_fd);
    }
    psu_close(daemon_state.device);
    daemon_state.device = NULL;
    if (daemon_state.api != NULL && daemon_state.database != NULL) {
        /* Write a diagnostic report still waiting in the API. */
        publish_runtime(&daemon_state, monotonic_seconds());
    }
    api_stop(daemon_state.api);
    daemon_state.api = NULL;
    if (daemon_state.events != NULL) {
        int64_t stop_ms = realtime_ms();

        events_shutdown(daemon_state.events, stop_ms);
        events_service(daemon_state.events, stop_ms, "service_stop", EVENT_LEVEL_INFO,
                       exit_status == EXIT_SUCCESS ? "psud stopped" :
                       "psud stopped after an internal error");
    }
    if (daemon_state.database != NULL) {
        (void)flush_ring(&daemon_state, monotonic_seconds(), true);
    }
    db_close(daemon_state.database);
    daemon_state.database = NULL;
    events_destroy(daemon_state.events);
    daemon_state.events = NULL;
    capture_destroy(daemon_state.capture);
    daemon_state.capture = NULL;
    psu_replay_close(daemon_state.replay);
    daemon_state.replay = NULL;
    stats_log(&daemon_state.stats, LOG_INFO, "counters at shutdown");
    syslog(LOG_INFO, "stopped");
    closelog();
    return exit_status;
}
