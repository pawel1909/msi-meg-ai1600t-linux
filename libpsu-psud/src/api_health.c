#define _GNU_SOURCE

/*
 * /api/v1/health and /api/v1/version.
 *
 * /health always answers 200 and the state is in the "status" field, so a
 * client (widget, GUI, psuctl) can show the cause instead of an HTTP error.
 */

#include "api_internal.h"
#include "db_migrate.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

const char *api_error_name(int error_code)
{
    switch (error_code) {
    case PSU_OK:
        return "PSU_OK";
    case PSU_ERR_INVALID_ARGUMENT:
        return "PSU_ERR_INVALID_ARGUMENT";
    case PSU_ERR_NO_MEMORY:
        return "PSU_ERR_NO_MEMORY";
    case PSU_ERR_NOT_FOUND:
        return "PSU_ERR_NOT_FOUND";
    case PSU_ERR_ACCESS:
        return "PSU_ERR_ACCESS";
    case PSU_ERR_BUSY:
        return "PSU_ERR_BUSY";
    case PSU_ERR_TIMEOUT:
        return "PSU_ERR_TIMEOUT";
    case PSU_ERR_DISCONNECTED:
        return "PSU_ERR_DISCONNECTED";
    case PSU_ERR_PARTIAL_TRANSFER:
        return "PSU_ERR_PARTIAL_TRANSFER";
    case PSU_ERR_PROTOCOL:
        return "PSU_ERR_PROTOCOL";
    case PSU_ERR_IO:
        return "PSU_ERR_IO";
    case PSU_ERR_NAK:
        return "PSU_ERR_NAK";
    default:
        return "PSU_ERR_UNKNOWN";
    }
}

const char *diag_level_name(diag_level_t level)
{
    switch (level) {
    case DIAG_OK:
        return "OK";
    case DIAG_INFO:
        return "INFO";
    case DIAG_WARNING:
        return "WARNING";
    case DIAG_ERROR:
        return "ERROR";
    default:
        return "CRITICAL";
    }
}

const char *health_state_name(health_state_t state)
{
    switch (state) {
    case HEALTH_OK:
        return "ok";
    case HEALTH_DEGRADED:
        return "degraded";
    case HEALTH_DISCONNECTED:
        return "disconnected";
    default:
        return "error";
    }
}

int64_t api_stale_after_seconds(const api_server_t *server)
{
    int64_t interval = ((int64_t)server->sample_ms + 999) / 1000;
    int64_t limit = interval * 3;

    return limit < 5 ? 5 : limit;
}

static void add_reason(strbuf_t *reasons, const char *reason)
{
    if (reasons == NULL) {
        return;
    }
    if (reasons->length > 1u) {
        (void)strbuf_append(reasons, ",", 1u);
    }
    (void)json_append_string(reasons, reason);
}

/*
 * Rules (documentation: docs/HTTP_API.md):
 *   error        - the API cannot read the database or the last SQLite write
 *                  failed;
 *   disconnected - no connection to the PSU (also before the first sample);
 *   degraded     - connected, but the last sample is older than the limit
 *                  or has a hard quality flag;
 *   ok           - all other cases.
 */
health_state_t api_health_state(api_server_t *server,
                                const api_snapshot_t *snapshot,
                                strbuf_t *reasons)
{
    health_state_t state = HEALTH_OK;

    if (reasons != NULL) {
        (void)strbuf_append(reasons, "[", 1u);
    }
    if (server->database == NULL) {
        state = HEALTH_ERROR;
        add_reason(reasons, "database unavailable for API");
    }
    if (snapshot->runtime_valid && !snapshot->runtime.last_flush_ok &&
        snapshot->runtime.last_flush_attempt_utc != 0) {
        state = HEALTH_ERROR;
        add_reason(reasons, "last SQLite write failed");
    }
    if (!snapshot->connected) {
        if (state == HEALTH_OK) {
            state = HEALTH_DISCONNECTED;
        }
        add_reason(reasons, "PSU not connected");
    } else if (!snapshot->latest_valid) {
        if (state == HEALTH_OK) {
            state = HEALTH_DEGRADED;
        }
        add_reason(reasons, "no sample yet");
    } else {
        int64_t age = (int64_t)api_current_time(server) -
                      snapshot->latest.timestamp_utc;

        if (age > api_stale_after_seconds(server)) {
            if (state == HEALTH_OK) {
                state = HEALTH_DEGRADED;
            }
            add_reason(reasons, "last sample is stale");
        }
        if ((snapshot->latest_quality & PSU_QUALITY_HARD_MASK) != 0u) {
            if (state == HEALTH_OK) {
                state = HEALTH_DEGRADED;
            }
            add_reason(reasons, "last sample has a hard quality flag");
        }
    }
    if (reasons != NULL) {
        (void)strbuf_append(reasons, "]", 1u);
    }
    return state;
}

static void append_counters(strbuf_t *body, const psud_stats_t *stats)
{
    (void)strbuf_appendf(
        body,
        "{\"reads_ok\":%" PRIu64 ",\"timeouts\":%" PRIu64
        ",\"protocol_errors\":%" PRIu64 ",\"naks\":%" PRIu64
        ",\"disconnects\":%" PRIu64 ",\"other_errors\":%" PRIu64
        ",\"init_failures\":%" PRIu64 ",\"reconnects\":%" PRIu64
        ",\"retries\":%" PRIu64 ",\"drained_frames\":%" PRIu64
        ",\"flagged_samples\":%" PRIu64 ",\"hard_flagged_samples\":%" PRIu64
        ",\"ring_overwrites\":%" PRIu64 ",\"early_flushes\":%" PRIu64
        ",\"flush_failures\":%" PRIu64 "}",
        stats->reads_ok, stats->timeouts, stats->protocol_errors, stats->naks,
        stats->disconnects, stats->other_errors, stats->init_failures,
        stats->reconnects, stats->retries, stats->drained_frames,
        stats->flagged_samples, stats->hard_flagged_samples,
        stats->ring_overwrites, stats->early_flushes, stats->flush_failures);
}

static void append_optional_time(strbuf_t *body, int64_t value)
{
    if (value > 0) {
        (void)strbuf_appendf(body, "%" PRId64, value);
    } else {
        (void)strbuf_append(body, "null", 4u);
    }
}

void api_handle_health(api_server_t *server, strbuf_t *out)
{
    api_snapshot_t snapshot;
    strbuf_t body;
    strbuf_t reasons;
    health_state_t state;
    const api_runtime_t *runtime = &snapshot.runtime;
    int64_t now;
    int schema;

    api_snapshot(server, &snapshot);
    if (!snapshot.runtime_valid) {
        memset(&snapshot.runtime, 0, sizeof(snapshot.runtime));
        snapshot.runtime.last_flush_ok = true;
    }
    schema = api_database_schema_version(server);
    strbuf_init(&body, 64u * 1024u);
    strbuf_init(&reasons, 4096u);
    state = api_health_state(server, &snapshot, &reasons);
    now = (int64_t)api_current_time(server);

    (void)strbuf_appendf(&body, "{\"status\":\"%s\",\"reasons\":%s,"
                         "\"source\":\"%s\",\"connected\":%s,"
                         "\"server_time_utc\":%" PRId64 ",",
                         health_state_name(state),
                         reasons.failed ? "[]" : reasons.data,
                         server->source, snapshot.connected ? "true" : "false",
                         now);
    if (snapshot.latest_valid) {
        int64_t age = now - snapshot.latest.timestamp_utc;

        (void)strbuf_appendf(&body,
                             "\"last_sample\":{\"timestamp_utc\":%" PRId64
                             ",\"age_seconds\":%" PRId64 ",\"quality\":%" PRIu32
                             ",\"stale\":%s},",
                             snapshot.latest.timestamp_utc, age < 0 ? 0 : age,
                             snapshot.latest_quality,
                             age > api_stale_after_seconds(server) ? "true" : "false");
    } else {
        (void)strbuf_append(&body, "\"last_sample\":null,", 19u);
    }
    (void)strbuf_appendf(&body,
                         "\"sample_interval_ms\":%u,\"stale_after_seconds\":%" PRId64
                         ",\"uptime_seconds\":%" PRId64 ",\"started_utc\":%" PRId64 ",",
                         server->sample_ms, api_stale_after_seconds(server),
                         (api_monotonic_ms() - server->started_monotonic_ms) / 1000,
                         server->started_utc);
    if (runtime->stats.last_error != 0) {
        (void)strbuf_appendf(&body, "\"last_error\":{\"code\":%d,\"name\":\"%s\","
                             "\"message\":", runtime->stats.last_error,
                             api_error_name(runtime->stats.last_error));
        (void)json_append_string(&body, psu_strerror(runtime->stats.last_error));
        (void)strbuf_append(&body, ",\"utc\":", 7u);
        append_optional_time(&body, runtime->last_error_utc);
        (void)strbuf_append(&body, "},", 2u);
    } else {
        (void)strbuf_append(&body, "\"last_error\":null,", 18u);
    }
    (void)strbuf_append(&body, "\"last_success_utc\":", 19u);
    append_optional_time(&body, runtime->stats.last_success_utc);
    if (!snapshot.connected && runtime->reconnect_in_seconds > 0u) {
        (void)strbuf_appendf(&body, ",\"reconnect_in_seconds\":%u",
                             runtime->reconnect_in_seconds);
    } else {
        (void)strbuf_append(&body, ",\"reconnect_in_seconds\":null", 28u);
    }

    (void)strbuf_appendf(&body, ",\"database\":{\"api_connection\":\"%s\",",
                         server->database != NULL ? "open" : "unavailable");
    if (server->database == NULL) {
        (void)strbuf_append(&body, "\"api_error\":", 12u);
        (void)json_append_string(&body, server->db_open_error);
        (void)strbuf_append(&body, ",", 1u);
    }
    if (schema >= 0) {
        (void)strbuf_appendf(&body, "\"schema_version\":%d,", schema);
    } else {
        (void)strbuf_append(&body, "\"schema_version\":null,", 22u);
    }
    (void)strbuf_append(&body, "\"last_flush_utc\":", 17u);
    append_optional_time(&body, runtime->last_flush_utc);
    (void)strbuf_appendf(&body, ",\"last_flush_ok\":%s,\"last_write_error\":",
                         runtime->last_flush_ok ? "true" : "false");
    (void)json_append_string(&body, runtime->last_flush_ok ||
                             runtime->last_flush_error[0] == '\0' ?
                             NULL : runtime->last_flush_error);
    (void)strbuf_appendf(&body, ",\"pending_samples\":%u,\"flush_seconds\":%u},",
                         runtime->pending_samples, server->flush_seconds);
    (void)strbuf_append(&body, "\"counters\":", 11u);
    append_counters(&body, &runtime->stats);
    (void)strbuf_appendf(&body, ",\"capture\":{\"enabled\":%s,\"limit\":%u}}\n",
                         server->capture != NULL ? "true" : "false",
                         server->capture != NULL ? server->capture_frames : 0u);

    api_send_json_body(out, &body);
    strbuf_free(&reasons);
    strbuf_free(&body);
}

void api_handle_version(api_server_t *server, strbuf_t *out)
{
    const psu_model_t *model = psu_model_default();
    strbuf_t body;
    int schema = api_database_schema_version(server);

    strbuf_init(&body, 16u * 1024u);
    (void)strbuf_append(&body, "{\"daemon\":", 10u);
    (void)json_append_string(&body, PSUD_VERSION);
    (void)strbuf_append(&body, ",\"libpsu\":", 10u);
    (void)json_append_string(&body, psu_library_version());
    (void)strbuf_appendf(&body, ",\"api\":{\"path\":\"/api/v1\",\"revision\":%d},"
                         "\"database\":{\"schema_version\":", PSUD_API_REVISION);
    if (schema >= 0) {
        (void)strbuf_appendf(&body, "%d", schema);
    } else {
        (void)strbuf_append(&body, "null", 4u);
    }
    (void)strbuf_appendf(&body, ",\"schema_supported\":%d},\"psu_model\":{\"name\":",
                         DB_SCHEMA_VERSION);
    (void)json_append_string(&body, model->name);
    (void)strbuf_appendf(&body, ",\"vendor_id\":\"%04x\",\"product_id\":\"%04x\"},"
                         "\"source\":\"%s\",\"sqlite\":",
                         (unsigned int)model->vendor_id,
                         (unsigned int)model->product_id, server->source);
    (void)json_append_string(&body, sqlite3_libversion());
    (void)strbuf_append(&body, "}\n", 2u);
    api_send_json_body(out, &body);
    strbuf_free(&body);
}
