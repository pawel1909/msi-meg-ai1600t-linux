#define _GNU_SOURCE

/*
 * /api/v1/diagnostics: checks on the daemon side.
 *
 * The checks only read state (sysfs, device node permissions, database
 * files, free space, configuration, counters). They send nothing to the PSU:
 * USB communication is done solely by the main psud loop.
 *
 * The report goes to the diagnostics table through the main thread (the only
 * database writer), at most every API_DIAG_STORE_INTERVAL_SECONDS or at once
 * when the overall level changed.
 */

#include "api_internal.h"
#include "sessions.h"
#include "db_migrate.h"

#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define MIB (1024.0 * 1024.0)
#define DISK_CRITICAL_BYTES (100ull * 1024ull * 1024ull)
#define DISK_WARNING_BYTES (1024ull * 1024ull * 1024ull)
#define DISK_WARNING_PERCENT 5.0
#define WAL_WARNING_BYTES (64ll * 1024ll * 1024ll)
/* Approximate database growth while capturing: about 380 B per frame. */
#define CAPTURE_BYTES_PER_FRAME 380.0

typedef struct {
    strbuf_t *body;
    int count;
    int per_level[DIAG_CRITICAL + 1];
    diag_level_t overall;
} diag_report_t;

/* vsnprintf instead of snprintf: truncating a long path in a description is
 * acceptable here and should not break a -Werror build. */
static void format_text(char *buffer, size_t size, const char *format, ...)
    __attribute__((format(printf, 3, 4)));

static void format_text(char *buffer, size_t size, const char *format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    (void)vsnprintf(buffer, size, format, arguments);
    va_end(arguments);
}

static void add_check(diag_report_t *report, const char *id, diag_level_t level,
                      const char *title, const char *detail)
{
    strbuf_t *body = report->body;

    if (report->count > 0) {
        (void)strbuf_append(body, ",", 1u);
    }
    (void)strbuf_appendf(body, "{\"id\":\"%s\",\"level\":\"%s\",\"title\":",
                         id, diag_level_name(level));
    (void)json_append_string(body, title);
    (void)strbuf_append(body, ",\"detail\":", 10u);
    (void)json_append_string(body, detail);
    (void)strbuf_append(body, "}", 1u);
    ++report->count;
    ++report->per_level[level];
    if (level > report->overall) {
        report->overall = level;
    }
}

static int read_small_file(const char *path, char *buffer, size_t capacity)
{
    FILE *file = fopen(path, "re");
    size_t length;

    if (file == NULL) {
        return -1;
    }
    length = fread(buffer, 1u, capacity - 1u, file);
    (void)fclose(file);
    buffer[length] = '\0';
    while (length > 0u && (buffer[length - 1u] == '\n' ||
                           buffer[length - 1u] == ' ')) {
        buffer[--length] = '\0';
    }
    return 0;
}

/* 1 = found (bus/dev set), 0 = missing, -1 = sysfs unreadable. */
static int find_usb_device(const api_server_t *server, unsigned int *bus,
                           unsigned int *device)
{
    const psu_model_t *model = psu_model_default();
    DIR *directory = opendir(server->sysfs_usb_root);
    struct dirent *entry;
    int found = 0;

    if (directory == NULL) {
        return -1;
    }
    while (found == 0 && (entry = readdir(directory)) != NULL) {
        char path[PATH_MAX];
        char vendor[16];
        char product[16];
        char number[16];

        if (entry->d_name[0] == '.') {
            continue;
        }
        if (snprintf(path, sizeof(path), "%s/%s/idVendor",
                     server->sysfs_usb_root, entry->d_name) >= (int)sizeof(path) ||
            read_small_file(path, vendor, sizeof(vendor)) != 0) {
            continue;
        }
        format_text(path, sizeof(path), "%s/%s/idProduct",
                       server->sysfs_usb_root, entry->d_name);
        if (read_small_file(path, product, sizeof(product)) != 0 ||
            strtoul(vendor, NULL, 16) != model->vendor_id ||
            strtoul(product, NULL, 16) != model->product_id) {
            continue;
        }
        *bus = 0u;
        *device = 0u;
        format_text(path, sizeof(path), "%s/%s/busnum",
                       server->sysfs_usb_root, entry->d_name);
        if (read_small_file(path, number, sizeof(number)) == 0) {
            *bus = (unsigned int)strtoul(number, NULL, 10);
        }
        format_text(path, sizeof(path), "%s/%s/devnum",
                       server->sysfs_usb_root, entry->d_name);
        if (read_small_file(path, number, sizeof(number)) == 0) {
            *device = (unsigned int)strtoul(number, NULL, 10);
        }
        found = 1;
    }
    (void)closedir(directory);
    return found;
}

static void check_usb(api_server_t *server, const api_snapshot_t *snapshot,
                      diag_report_t *report)
{
    const psu_model_t *model = psu_model_default();
    char detail[512];
    unsigned int bus = 0u;
    unsigned int device = 0u;
    int found;

    if (strcmp(server->source, "simulated") == 0) {
        add_check(report, "usb.device", DIAG_INFO, "USB device",
                  "skipped: simulation mode (data replayed from a file)");
    } else {
        found = find_usb_device(server, &bus, &device);
        if (found < 0) {
            format_text(detail, sizeof(detail), "cannot read %s: %s",
                           server->sysfs_usb_root, strerror(errno));
            add_check(report, "usb.device", DIAG_WARNING, "USB device", detail);
        } else if (found == 0) {
            format_text(detail, sizeof(detail),
                           "no USB device %04x:%04x (%s) found; check the "
                           "internal USB cable of the PSU",
                           (unsigned int)model->vendor_id,
                           (unsigned int)model->product_id, model->name);
            add_check(report, "usb.device", DIAG_ERROR, "USB device", detail);
        } else {
            char node[PATH_MAX];

            format_text(node, sizeof(node), "%s/%03u/%03u",
                           server->dev_usb_root, bus, device);
            format_text(detail, sizeof(detail),
                           "%04x:%04x found on bus %u, device %u (%s)",
                           (unsigned int)model->vendor_id,
                           (unsigned int)model->product_id, bus, device, node);
            add_check(report, "usb.device", DIAG_OK, "USB device", detail);
            if (access(node, R_OK | W_OK) == 0) {
                add_check(report, "usb.permissions", DIAG_OK,
                          "USB device permissions",
                          "psud can open the device node read-write");
            } else {
                format_text(detail, sizeof(detail),
                               "psud cannot open %s read-write: %s; check the "
                               "udev rule 99-msi-psu.rules and group psud",
                               node, strerror(errno));
                add_check(report, "usb.permissions", DIAG_ERROR,
                          "USB device permissions", detail);
            }
        }
    }

    if (snapshot->connected) {
        add_check(report, "usb.connection", DIAG_OK, "PSU connection",
                  "connected; samples are being read");
    } else {
        const api_runtime_t *runtime = &snapshot->runtime;

        if (snapshot->runtime_valid && runtime->stats.last_error != 0) {
            format_text(detail, sizeof(detail),
                           "not connected; last error %s (%s) at %" PRId64
                           "; next attempt in %u s",
                           api_error_name(runtime->stats.last_error),
                           psu_strerror(runtime->stats.last_error),
                           runtime->last_error_utc,
                           runtime->reconnect_in_seconds);
        } else {
            format_text(detail, sizeof(detail),
                           "not connected yet (no error reported)");
        }
        add_check(report, "usb.connection", DIAG_ERROR, "PSU connection", detail);
    }

    if (snapshot->runtime_valid) {
        const psud_stats_t *stats = &snapshot->runtime.stats;
        uint64_t errors = stats->timeouts + stats->protocol_errors +
                          stats->naks + stats->disconnects + stats->other_errors;
        diag_level_t level = DIAG_OK;

        if (errors > 0u) {
            level = errors * 100u > stats->reads_ok ? DIAG_WARNING : DIAG_INFO;
        }
        format_text(detail, sizeof(detail),
                       "since start: %" PRIu64 " reads, %" PRIu64 " errors "
                       "(timeouts %" PRIu64 ", protocol %" PRIu64 ", NAK %" PRIu64
                       ", disconnects %" PRIu64 ", other %" PRIu64 "), %" PRIu64
                       " reconnects, %" PRIu64 " failed init",
                       stats->reads_ok, errors, stats->timeouts,
                       stats->protocol_errors, stats->naks, stats->disconnects,
                       stats->other_errors, stats->reconnects,
                       stats->init_failures);
        add_check(report, "usb.errors", level, "USB error counters", detail);
    }
}

static void check_data(api_server_t *server, const api_snapshot_t *snapshot,
                       diag_report_t *report)
{
    char detail[256];

    if (!snapshot->latest_valid) {
        add_check(report, "data.freshness", DIAG_WARNING, "Last sample",
                  "no sample has been read since psud started");
    } else {
        int64_t age = (int64_t)api_current_time(server) -
                      snapshot->latest.timestamp_utc;
        int64_t limit = api_stale_after_seconds(server);

        format_text(detail, sizeof(detail),
                       "last sample %" PRId64 " s old (limit %" PRId64 " s)",
                       age < 0 ? 0 : age, limit);
        add_check(report, "data.freshness", age > limit ? DIAG_WARNING : DIAG_OK,
                  "Last sample", detail);

        if ((snapshot->latest_quality & PSU_QUALITY_HARD_MASK) != 0u) {
            format_text(detail, sizeof(detail),
                           "last sample has quality 0x%08x (outside physical "
                           "limits or invalid); it is excluded from energy",
                           (unsigned int)snapshot->latest_quality);
            add_check(report, "data.quality", DIAG_ERROR, "Data quality", detail);
        } else if (snapshot->latest_quality != PSU_QUALITY_OK) {
            format_text(detail, sizeof(detail),
                           "last sample has warning flags 0x%08x (unusual "
                           "values; see docs/LIBPSU.md)",
                           (unsigned int)snapshot->latest_quality);
            add_check(report, "data.quality", DIAG_WARNING, "Data quality", detail);
        } else {
            format_text(detail, sizeof(detail),
                           "last sample valid; flagged since start: %" PRIu64
                           " (hard %" PRIu64 ")",
                           snapshot->runtime.stats.flagged_samples,
                           snapshot->runtime.stats.hard_flagged_samples);
            add_check(report, "data.quality", DIAG_OK, "Data quality", detail);
        }
    }
}

static long long file_size(const char *path)
{
    struct stat info;

    if (stat(path, &info) != 0) {
        return -1;
    }
    return (long long)info.st_size;
}

static void check_database(api_server_t *server, const api_snapshot_t *snapshot,
                           diag_report_t *report)
{
    char detail[512];
    char wal_path[API_PATH_SIZE + 8];
    char directory[API_PATH_SIZE];
    char *slash;
    long long size = file_size(server->database_path);
    long long wal_size;
    int schema = api_database_schema_version(server);
    struct statvfs disk;

    if (server->database == NULL) {
        format_text(detail, sizeof(detail), "API cannot open %s: %s",
                       server->database_path,
                       server->db_open_error[0] != '\0' ?
                       server->db_open_error : "unknown error");
        add_check(report, "db.api_connection", DIAG_ERROR, "Database (API)",
                  detail);
    } else {
        format_text(detail, sizeof(detail), "%s open read-only",
                       server->database_path);
        add_check(report, "db.api_connection", DIAG_OK, "Database (API)", detail);
    }

    if (schema < 0) {
        add_check(report, "db.schema", DIAG_ERROR, "Database schema",
                  "schema version unavailable");
    } else if (schema == DB_SCHEMA_VERSION) {
        format_text(detail, sizeof(detail), "schema version %d (current)",
                       schema);
        add_check(report, "db.schema", DIAG_OK, "Database schema", detail);
    } else if (schema > DB_SCHEMA_VERSION) {
        format_text(detail, sizeof(detail),
                       "schema version %d is newer than this psud (%d); "
                       "newer tables are ignored", schema, DB_SCHEMA_VERSION);
        add_check(report, "db.schema", DIAG_INFO, "Database schema", detail);
    } else {
        format_text(detail, sizeof(detail),
                       "schema version %d, expected %d (migration pending)",
                       schema, DB_SCHEMA_VERSION);
        add_check(report, "db.schema", DIAG_WARNING, "Database schema", detail);
    }

    if (!snapshot->runtime_valid) {
        add_check(report, "db.writes", DIAG_INFO, "Database writes",
                  "no write status published yet");
    } else if (!snapshot->runtime.last_flush_ok) {
        format_text(detail, sizeof(detail),
                       "last write failed: %s; %u samples waiting in RAM",
                       snapshot->runtime.last_flush_error,
                       snapshot->runtime.pending_samples);
        add_check(report, "db.writes", DIAG_ERROR, "Database writes", detail);
    } else if (snapshot->runtime.stats.ring_overwrites > 0u) {
        format_text(detail, sizeof(detail),
                       "%" PRIu64 " samples were lost because the RAM buffer "
                       "overflowed (writes were failing)",
                       snapshot->runtime.stats.ring_overwrites);
        add_check(report, "db.writes", DIAG_WARNING, "Database writes", detail);
    } else if (snapshot->runtime.last_flush_utc == 0) {
        format_text(detail, sizeof(detail),
                    "no write yet since start (every %u s); %u samples waiting "
                    "in RAM", server->flush_seconds,
                    snapshot->runtime.pending_samples);
        add_check(report, "db.writes", DIAG_OK, "Database writes", detail);
    } else {
        format_text(detail, sizeof(detail),
                       "last write at %" PRId64 "; %" PRIu64 " failed writes "
                       "since start; %u samples waiting",
                       snapshot->runtime.last_flush_utc,
                       snapshot->runtime.stats.flush_failures,
                       snapshot->runtime.pending_samples);
        add_check(report, "db.writes",
                  snapshot->runtime.stats.flush_failures > 0u ? DIAG_INFO : DIAG_OK,
                  "Database writes", detail);
    }

    format_text(wal_path, sizeof(wal_path), "%s-wal", server->database_path);
    wal_size = file_size(wal_path);
    if (size < 0) {
        format_text(detail, sizeof(detail), "cannot stat %s: %s",
                       server->database_path, strerror(errno));
        add_check(report, "db.size", DIAG_ERROR, "Database size", detail);
    } else {
        format_text(detail, sizeof(detail),
                       "database %.1f MiB, WAL %.1f MiB", (double)size / MIB,
                       wal_size > 0 ? (double)wal_size / MIB : 0.0);
        add_check(report, "db.size",
                  wal_size > WAL_WARNING_BYTES ? DIAG_WARNING : DIAG_INFO,
                  "Database size", detail);
    }

    format_text(directory, sizeof(directory), "%s", server->database_path);
    slash = strrchr(directory, '/');
    if (slash == NULL) {
        format_text(directory, sizeof(directory), ".");
    } else if (slash == directory) {
        directory[1] = '\0';
    } else {
        *slash = '\0';
    }
    if (statvfs(directory, &disk) != 0) {
        format_text(detail, sizeof(detail), "statvfs(%s) failed: %s",
                       directory, strerror(errno));
        add_check(report, "disk.free", DIAG_WARNING, "Free disk space", detail);
    } else {
        unsigned long long available =
            (unsigned long long)disk.f_bavail * (unsigned long long)disk.f_frsize;
        unsigned long long total =
            (unsigned long long)disk.f_blocks * (unsigned long long)disk.f_frsize;
        double percent = total > 0u ? 100.0 * (double)available / (double)total : 0.0;
        diag_level_t level = DIAG_OK;

        if (available < DISK_CRITICAL_BYTES) {
            level = DIAG_CRITICAL;
        } else if (available < DISK_WARNING_BYTES || percent < DISK_WARNING_PERCENT) {
            level = DIAG_WARNING;
        }
        format_text(detail, sizeof(detail), "%.0f MiB free (%.1f %%) in %s",
                       (double)available / MIB, percent, directory);
        add_check(report, "disk.free", level, "Free disk space", detail);
    }
}

static void check_config(api_server_t *server, diag_report_t *report)
{
    char detail[256];

    if (api_address_is_loopback(server->listen_address)) {
        format_text(detail, sizeof(detail), "API on %s:%u (local only)",
                       server->listen_address, (unsigned int)server->port);
        add_check(report, "config.listen", DIAG_OK, "API address", detail);
    } else {
        format_text(detail, sizeof(detail),
                       "API on %s:%u is reachable from other hosts; there is "
                       "no authentication", server->listen_address,
                       (unsigned int)server->port);
        add_check(report, "config.listen", DIAG_WARNING, "API address", detail);
    }
    if (server->check_host) {
        add_check(report, "config.host_check", DIAG_OK, "Host header check",
                  "requests with a foreign Host header are rejected");
    } else {
        add_check(report, "config.host_check", DIAG_WARNING, "Host header check",
                  "disabled");
    }
    if (server->usb_flags == 0u) {
        add_check(report, "config.usb_options", DIAG_OK, "USB options",
                  "defaults (USB traffic identical to psud 1.2.0)");
    } else {
        format_text(detail, sizeof(detail),
                       "experimental options enabled:%s%s (not yet verified on "
                       "hardware)",
                       (server->usb_flags & PSU_OPT_DRAIN_STALE_INPUT) != 0u ?
                       " --usb-drain" : "",
                       (server->usb_flags & PSU_OPT_RETRY_ONCE) != 0u ?
                       " --usb-retry" : "");
        add_check(report, "config.usb_options", DIAG_INFO, "USB options", detail);
    }
    if (server->capture == NULL) {
        add_check(report, "config.capture", DIAG_OK, "Raw frame capture",
                  "disabled");
    } else {
        double per_day = 86400.0 * 1000.0 / (double)server->sample_ms *
                         CAPTURE_BYTES_PER_FRAME / MIB;

        format_text(detail, sizeof(detail),
                       "enabled (last %u frames in RAM); the database grows by "
                       "about %.0f MiB per day while enabled",
                       server->capture_frames, per_day);
        add_check(report, "config.capture", DIAG_INFO, "Raw frame capture", detail);
    }
    if (server->configured_flush_seconds != server->flush_seconds) {
        format_text(detail, sizeof(detail),
                       "flush interval reduced from %u s to %u s to protect "
                       "the RAM buffer at %u ms sampling",
                       server->configured_flush_seconds, server->flush_seconds,
                       server->sample_ms);
        add_check(report, "config.flush", DIAG_INFO, "Write interval", detail);
    } else {
        format_text(detail, sizeof(detail), "sampling %u ms, write every %u s",
                       server->sample_ms, server->flush_seconds);
        add_check(report, "config.flush", DIAG_OK, "Write interval", detail);
    }
    if (strcmp(server->source, "simulated") == 0) {
        add_check(report, "daemon.source", DIAG_INFO, "Data source",
                  "simulation mode: data does not come from the PSU");
    } else {
        add_check(report, "daemon.source", DIAG_OK, "Data source",
                  "hardware (USB)");
    }
}

/* Event rules and active events (only when psud passed the
 * rules; test servers without rules do not get these checks). */
static void check_events(api_server_t *server, diag_report_t *report)
{
    char detail[512];
    int64_t active[EVENT_LEVEL_COUNT];

    if (!server->rules_valid) {
        return;
    }
    if (!server->rules.enabled) {
        add_check(report, "events.rules", DIAG_INFO, "Event rules",
                  "event detection disabled in rules ([general] enabled = no)");
    } else if (strcmp(server->rules_source, "defaults_after_error") == 0) {
        format_text(detail, sizeof(detail),
                    "%s is invalid (%s); built-in default rules are used. Check "
                    "with: psuctl rules check %s", server->rules_path,
                    server->rules_error, server->rules_path);
        add_check(report, "events.rules", DIAG_WARNING, "Event rules", detail);
    } else if (!server->events_running) {
        add_check(report, "events.rules", DIAG_WARNING, "Event rules",
                  "event detection is not running (see the psud log)");
    } else if (strcmp(server->rules_source, "file") == 0) {
        format_text(detail, sizeof(detail), "rules from %s", server->rules_path);
        add_check(report, "events.rules", DIAG_OK, "Event rules", detail);
    } else {
        format_text(detail, sizeof(detail), "built-in default rules (%s not present)",
                    server->rules_path);
        add_check(report, "events.rules", DIAG_OK, "Event rules", detail);
    }
    if (api_database_schema_version(server) < 0 ||
        api_events_active_counts(server->database, active) != 0) {
        return;
    }
    if (active[EVENT_LEVEL_CRITICAL] > 0) {
        format_text(detail, sizeof(detail),
                    "%" PRId64 " active critical and %" PRId64 " warning event(s) "
                    "(threshold exceeded or reading anomaly; see psuctl events "
                    "--active)", active[EVENT_LEVEL_CRITICAL],
                    active[EVENT_LEVEL_WARNING]);
        add_check(report, "events.active", DIAG_WARNING, "Active events", detail);
    } else if (active[EVENT_LEVEL_WARNING] > 0 || active[EVENT_LEVEL_INFO] > 0) {
        format_text(detail, sizeof(detail),
                    "%" PRId64 " warning and %" PRId64 " info event(s) active "
                    "(see psuctl events --active)", active[EVENT_LEVEL_WARNING],
                    active[EVENT_LEVEL_INFO]);
        add_check(report, "events.active", DIAG_INFO, "Active events", detail);
    } else {
        add_check(report, "events.active", DIAG_OK, "Active events",
                  "no active events");
    }
}

/* Session writes through the API and the active session (information only). */
static void check_sessions(api_server_t *server, diag_report_t *report)
{
    char detail[256];
    session_t session;
    int found;

    if (api_database_schema_version(server) < 0 ||
        !session_table_exists(server->database)) {
        return;
    }
    found = session_get_active(server->database, &session);
    if (found < 0) {
        return;
    }
    if (found > 0) {
        int64_t now = (int64_t)api_current_time(server);

        format_text(detail, sizeof(detail),
                    "session #%" PRId64 " (%s) active for %" PRId64 " s; API writes %s",
                    session.id, session.profile,
                    now > session.start_utc ? now - session.start_utc : 0,
                    server->sessions_writable ? "enabled" : "disabled (--api-read-only)");
    } else {
        format_text(detail, sizeof(detail), "no active session; API writes %s",
                    server->sessions_writable ? "enabled (POST /api/v1/sessions/start|stop)"
                                              : "disabled (--api-read-only)");
    }
    add_check(report, "sessions", DIAG_OK, "Measurement sessions", detail);
}

static void queue_for_storage(api_server_t *server, const strbuf_t *report,
                              diag_level_t overall, int64_t now, bool *stored)
{
    char *copy;

    *stored = false;
    if (report->failed || report->data == NULL) {
        return;
    }
    if (server->last_diag_stored_level == (int)overall &&
        now - server->last_diag_stored_utc < API_DIAG_STORE_INTERVAL_SECONDS) {
        return;
    }
    copy = malloc(report->length + 1u);
    if (copy == NULL) {
        return;
    }
    memcpy(copy, report->data, report->length + 1u);
    (void)pthread_mutex_lock(&server->latest_mutex);
    free(server->pending_diag_json); /* starszy, niezapisany raport */
    server->pending_diag_json = copy;
    server->pending_diag_utc = now;
    server->pending_diag_level = overall;
    (void)pthread_mutex_unlock(&server->latest_mutex);
    server->last_diag_stored_utc = now;
    server->last_diag_stored_level = (int)overall;
    *stored = true;
}

void api_handle_diagnostics(api_server_t *server, strbuf_t *out)
{
    api_snapshot_t snapshot;
    strbuf_t checks;
    strbuf_t body;
    diag_report_t report;
    health_state_t health;
    int64_t now = (int64_t)api_current_time(server);
    bool stored = false;
    size_t report_length;

    api_snapshot(server, &snapshot);
    if (!snapshot.runtime_valid) {
        memset(&snapshot.runtime, 0, sizeof(snapshot.runtime));
        snapshot.runtime.last_flush_ok = true;
    }
    strbuf_init(&checks, 256u * 1024u);
    strbuf_init(&body, 512u * 1024u);
    memset(&report, 0, sizeof(report));
    report.body = &checks;
    report.overall = DIAG_OK;

    check_usb(server, &snapshot, &report);
    check_data(server, &snapshot, &report);
    check_database(server, &snapshot, &report);
    check_config(server, &report);
    check_events(server, &report);
    check_sessions(server, &report);
    health = api_health_state(server, &snapshot, NULL);

    (void)strbuf_appendf(&body,
                         "{\"generated_utc\":%" PRId64 ",\"overall\":\"%s\","
                         "\"health\":\"%s\",\"source\":\"%s\",\"daemon\":",
                         now, diag_level_name(report.overall),
                         health_state_name(health), server->source);
    (void)json_append_string(&body, PSUD_VERSION);
    (void)strbuf_appendf(&body,
                         ",\"counts\":{\"OK\":%d,\"INFO\":%d,\"WARNING\":%d,"
                         "\"ERROR\":%d,\"CRITICAL\":%d},\"checks\":[%s]",
                         report.per_level[DIAG_OK], report.per_level[DIAG_INFO],
                         report.per_level[DIAG_WARNING],
                         report.per_level[DIAG_ERROR],
                         report.per_level[DIAG_CRITICAL],
                         checks.failed || checks.data == NULL ? "" : checks.data);
    /* The stored version of the report ends here (without the "stored" field). */
    report_length = body.length;
    (void)strbuf_append(&body, "}", 1u);
    queue_for_storage(server, &body, report.overall, now, &stored);
    body.length = report_length;
    (void)strbuf_appendf(&body, ",\"stored\":%s}\n", stored ? "true" : "false");

    api_send_json_body(out, &body);
    strbuf_free(&checks);
    strbuf_free(&body);
}
