/*
 * /api/v1/analytics/{load-profile,thermal,efficiency,rails,dynamics,
 * compare}. Computations are in analytics.c; here: parameters, data source
 * selection, JSON and the response cache (60 s). All endpoints only
 * read the database. Metric definitions: docs/ANALYTICS.md.
 */
#define _GNU_SOURCE

#include "aggregate.h"
#include "analytics.h"
#include "api_internal.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AN_DAY INT64_C(86400)
/* auto: raw samples up to 1 day, 1 min aggregates up to 31 days, then 1 h. */
#define AN_AUTO_RAW_MAX_SPAN AN_DAY
#define AN_AUTO_MINUTE_MAX_SPAN (31 * AN_DAY)
/* Longest ranges (query cost in the API thread). */
#define AN_RAW_MAX_SPAN (7 * AN_DAY)
#define AN_MINUTE_MAX_SPAN (400 * AN_DAY)
#define AN_HOUR_MAX_SPAN (3660 * AN_DAY)
#define AN_DEFAULT_SPAN (7 * AN_DAY)
#define AN_DYNAMICS_DEFAULT_SPAN AN_DAY

/* Appends a string literal (length computed by the compiler). */
#define LIT(buffer, text) strbuf_append((buffer), (text), sizeof(text) - 1u)

#define AN_CACHE_ENTRIES 16
#define AN_CACHE_KEY_SIZE 512
#define AN_CACHE_TTL_MS INT64_C(60000)

struct api_analytics_cache {
    struct {
        char key[AN_CACHE_KEY_SIZE];
        int64_t created_ms;
        char *body;
        size_t length;
    } entries[AN_CACHE_ENTRIES];
    int64_t hits;
    int64_t misses;
};

void api_analytics_cache_free(api_server_t *server)
{
    int index;

    if (server->analytics_cache == NULL) {
        return;
    }
    for (index = 0; index < AN_CACHE_ENTRIES; ++index) {
        free(server->analytics_cache->entries[index].body);
    }
    free(server->analytics_cache);
    server->analytics_cache = NULL;
}

/* Sends the body with a "cached" field first (the cached body lacks it). */
static void send_body(strbuf_t *out, const char *data, size_t length, bool cached)
{
    strbuf_t body;

    strbuf_init(&body, 0u);
    (void)strbuf_appendf(&body, "{\"cached\":%s,", cached ? "true" : "false");
    (void)strbuf_append(&body, data + 1, length - 1u);
    api_send_json_body(out, &body);
    strbuf_free(&body);
}

static int cache_lookup(api_server_t *server, const char *key, strbuf_t *out)
{
    struct api_analytics_cache *cache = server->analytics_cache;
    int64_t now = api_monotonic_ms();
    int index;

    if (cache == NULL || key[0] == '\0') {
        return 0;
    }
    for (index = 0; index < AN_CACHE_ENTRIES; ++index) {
        if (cache->entries[index].body != NULL &&
            strcmp(cache->entries[index].key, key) == 0) {
            if (now - cache->entries[index].created_ms < AN_CACHE_TTL_MS) {
                ++cache->hits;
                send_body(out, cache->entries[index].body,
                          cache->entries[index].length, true);
                return 1;
            }
            free(cache->entries[index].body);
            cache->entries[index].body = NULL;
        }
    }
    ++cache->misses;
    return 0;
}

static void cache_store(api_server_t *server, const char *key, const strbuf_t *body)
{
    struct api_analytics_cache *cache;
    int slot = 0;
    int index;
    char *copy;

    if (key[0] == '\0' || body->failed || body->data == NULL) {
        return;
    }
    if (server->analytics_cache == NULL) {
        server->analytics_cache = calloc(1u, sizeof(*server->analytics_cache));
        if (server->analytics_cache == NULL) {
            return;
        }
    }
    cache = server->analytics_cache;
    /* A free slot or the oldest entry. */
    for (index = 0; index < AN_CACHE_ENTRIES; ++index) {
        if (cache->entries[index].body == NULL) {
            slot = index;
            break;
        }
        if (cache->entries[index].created_ms < cache->entries[slot].created_ms) {
            slot = index;
        }
    }
    copy = malloc(body->length);
    if (copy == NULL) {
        return;
    }
    memcpy(copy, body->data, body->length);
    free(cache->entries[slot].body);
    (void)snprintf(cache->entries[slot].key, sizeof(cache->entries[slot].key), "%s", key);
    cache->entries[slot].created_ms = api_monotonic_ms();
    cache->entries[slot].body = copy;
    cache->entries[slot].length = body->length;
}

/* ------------------------------------------------------------------ */
/* JSON                                                                */
/* ------------------------------------------------------------------ */

static void num(strbuf_t *body, double value)
{
    char text[32];

    (void)json_number(text, sizeof(text), value, 6);
    (void)strbuf_append(body, text, strlen(text));
}

static void key_num(strbuf_t *body, const char *prefix, const char *key, double value)
{
    (void)strbuf_appendf(body, "%s\"%s\":", prefix, key);
    num(body, value);
}

static double stat_mean(const an_stat_t *stat)
{
    return stat->weight > 0.0 ? stat->mean : NAN;
}

/* {"avg":..,"min":..,"max":..[,"stddev":..]} */
static void stat_json(strbuf_t *body, const an_stat_t *stat, bool stddev)
{
    key_num(body, "{", "avg", stat_mean(stat));
    key_num(body, ",", "min", stat->min);
    key_num(body, ",", "max", stat->max);
    if (stddev) {
        key_num(body, ",", "stddev", an_stat_stddev(stat));
    }
    (void)LIT(body, "}");
}

static double percent_of(int64_t part, int64_t whole)
{
    return whole > 0 ? (double)part * 100.0 / (double)whole : NAN;
}

/* ------------------------------------------------------------------ */
/* Parameters and source */
/* ------------------------------------------------------------------ */

typedef struct {
    int64_t from;
    int64_t to;
    an_source_t source;
    int bin_w;
    int64_t points;
    bool aggregates_complete;
} an_request_t;

static void bad_request(strbuf_t *out, const char *message)
{
    char body[256];

    (void)snprintf(body, sizeof(body), "{\"error\":\"%s\"}\n", message);
    api_send_text_response(out, 400, "Bad Request", body);
}

static void unavailable(strbuf_t *out, const char *message)
{
    char body[256];

    (void)snprintf(body, sizeof(body), "{\"error\":\"%s\"}\n", message);
    api_send_text_response(out, 503, "Service Unavailable", body);
}

static an_source_t auto_source(int64_t span)
{
    return span <= AN_AUTO_RAW_MAX_SPAN ? AN_SOURCE_RAW :
           span <= AN_AUTO_MINUTE_MAX_SPAN ? AN_SOURCE_MINUTE : AN_SOURCE_HOUR;
}

/*
 * Selects and checks the source for a range of length span. resolution:
 * API_RESOLUTION_AUTO or an api_source_t. 0 = OK, otherwise an error
 * response was sent.
 */
static int choose_source(sqlite3 *database, strbuf_t *out, int resolution,
                         int64_t span, an_source_t *source, bool *complete)
{
    *source = resolution == API_RESOLUTION_AUTO ? auto_source(span) :
              (an_source_t)resolution;
    if ((*source == AN_SOURCE_RAW && span > AN_RAW_MAX_SPAN) ||
        (*source == AN_SOURCE_MINUTE && span > AN_MINUTE_MAX_SPAN) ||
        span > AN_HOUR_MAX_SPAN) {
        bad_request(out, "range too long for this resolution "
                         "(raw <= 7 days, 1m <= 400 days, 1h <= 3660 days)");
        return -1;
    }
    *complete = true;
    if (*source != AN_SOURCE_RAW) {
        int64_t upto = 0;
        int64_t max_id = 0;
        int done = 0;

        if (!api_has_aggregates(database)) {
            unavailable(out, "aggregates unavailable (database schema < 3)");
            return -1;
        }
        if (api_aggregate_progress(database, &upto, &max_id, &done) == 0) {
            *complete = done != 0;
        }
    }
    return 0;
}

/* from/to/resolution/bin_w/points; default_span = default range length,
 * default_resolution = source when the resolution parameter is missing. */
static int parse_request(api_server_t *server, sqlite3 *database, strbuf_t *out,
                         const char *query, int64_t default_span,
                         int default_resolution, an_request_t *request)
{
    int64_t bin_w = AN_DEFAULT_BIN_W;
    int resolution = API_RESOLUTION_AUTO;

    memset(request, 0, sizeof(*request));
    request->to = (int64_t)api_current_time(server);
    request->from = request->to - default_span + 1;
    if (query != NULL &&
        (api_query_i64(query, "from", &request->from) < 0 ||
         api_query_i64(query, "to", &request->to) < 0 ||
         api_query_i64(query, "bin_w", &bin_w) < 0 ||
         api_query_i64(query, "points", &request->points) < 0)) {
        bad_request(out, "invalid query parameter");
        return -1;
    }
    if (api_parse_resolution(query, default_resolution, &resolution) != 0) {
        bad_request(out, "invalid resolution (auto, raw, 1m, 1h)");
        return -1;
    }
    if (request->from < 0 || request->to < request->from) {
        bad_request(out, "expected from>=0 and to>=from");
        return -1;
    }
    if (bin_w < AN_MIN_BIN_W || bin_w > AN_MAX_BIN_W) {
        bad_request(out, "bin_w must be 25..400");
        return -1;
    }
    if (request->points < 0 || request->points > AN_SCATTER_MAX_POINTS) {
        bad_request(out, "points must be 0..2000");
        return -1;
    }
    request->bin_w = (int)bin_w;
    return choose_source(database, out, resolution, request->to - request->from + 1,
                         &request->source, &request->aggregates_complete);
}

static double sample_period_s(const api_server_t *server)
{
    return server->sample_ms > 0u ? (double)server->sample_ms / 1000.0 : 1.0;
}

static int64_t source_seconds(an_source_t source)
{
    return source == AN_SOURCE_MINUTE ? 60 : source == AN_SOURCE_HOUR ? 3600 : 1;
}

static const char *source_name(an_source_t source)
{
    return source == AN_SOURCE_MINUTE ? "1m" : source == AN_SOURCE_HOUR ? "1h" : "raw";
}

static double coverage_percent(const api_server_t *server, int64_t valid,
                               int64_t from, int64_t to)
{
    double value = (double)valid * sample_period_s(server) * 100.0 /
                   (double)(to - from + 1);

    return value > 100.0 ? 100.0 : value;
}

/* Common beginning of a response (without the closing brace). */
static void envelope(strbuf_t *body, const api_server_t *server, const char *name,
                     const an_request_t *request, const an_scan_counts_t *counts)
{
    int64_t valid = counts->samples - counts->flagged;

    (void)strbuf_appendf(body,
                         "{\"analytics\":\"%s\",\"from\":%" PRId64 ",\"to\":%" PRId64
                         ",\"resolution\":\"%s\",\"bucket_seconds\":%" PRId64
                         ",\"distribution\":\"%s\",\"aggregates_complete\":%s"
                         ",\"rated_power_w\":%.0f,\"samples\":%" PRId64
                         ",\"flagged_samples\":%" PRId64 ",\"valid_samples\":%" PRId64,
                         name, request->from, request->to, source_name(request->source),
                         source_seconds(request->source),
                         request->source == AN_SOURCE_RAW ? "samples" : "bucket_means",
                         request->aggregates_complete ? "true" : "false",
                         AN_RATED_POWER_W, counts->samples, counts->flagged, valid);
    key_num(body, ",", "coverage_percent",
            coverage_percent(server, valid, request->from, request->to));
}

static int compute_profile(api_server_t *server, sqlite3 *database, strbuf_t *out,
                           const an_request_t *request, bool scatter,
                           an_profile_t *profile)
{
    an_query_t query;
    char error[160];

    query.database = database;
    query.source = request->source;
    query.from = request->from;
    query.to = request->to;
    query.has_quality = server->history_has_quality;
    an_profile_init(profile, request->source, request->bin_w,
                    sample_period_s(server), scatter);
    if (an_profile_compute(profile, &query, error, sizeof(error)) != 0 ||
        profile->power.failed) {
        an_profile_free(profile);
        unavailable(out, "database query failed");
        return -1;
    }
    return 0;
}

static void bin_bounds(strbuf_t *body, const an_profile_t *profile, int bin)
{
    (void)strbuf_appendf(body, "{\"from_w\":%d,\"to_w\":", bin * profile->bin_w);
    if (bin == AN_MAX_BINS - 1) {
        (void)LIT(body, "null");
    } else {
        (void)strbuf_appendf(body, "%d", (bin + 1) * profile->bin_w);
    }
}

static void range_bounds(strbuf_t *body, int range)
{
    (void)strbuf_appendf(body, "{\"from_percent\":%.0f,\"to_percent\":",
                         an_load_range_bounds[range]);
    if (range == AN_LOAD_RANGE_COUNT - 1) {
        (void)LIT(body, "null");
    } else {
        (void)strbuf_appendf(body, "%.0f", an_load_range_bounds[range + 1]);
    }
    (void)strbuf_appendf(body, ",\"from_w\":%.0f,\"to_w\":",
                         an_load_range_bounds[range] * AN_RATED_POWER_W / 100.0);
    if (range == AN_LOAD_RANGE_COUNT - 1) {
        (void)LIT(body, "null");
    } else {
        (void)strbuf_appendf(body, "%.0f",
                             an_load_range_bounds[range + 1] * AN_RATED_POWER_W / 100.0);
    }
}

static int64_t profile_valid(const an_profile_t *profile)
{
    return profile->counts.samples - profile->counts.flagged;
}

/* ------------------------------------------------------------------ */
/* Endpointy                                                           */
/* ------------------------------------------------------------------ */

static void load_profile_json(strbuf_t *body, const an_profile_t *profile)
{
    const an_stat_t *power = &profile->fields[AN_POWER];
    int64_t valid = profile_valid(profile);
    int index;

    (void)strbuf_appendf(body, ",\"bin_w\":%d,\"power_w\":", profile->bin_w);
    key_num(body, "{", "avg", stat_mean(power));
    key_num(body, ",", "min", power->min);
    key_num(body, ",", "max", power->max);
    key_num(body, ",", "stddev", an_stat_stddev(power));
    key_num(body, ",", "p50", an_pairs_percentile(&profile->power, 50.0));
    key_num(body, ",", "p95", an_pairs_percentile(&profile->power, 95.0));
    key_num(body, ",", "p99", an_pairs_percentile(&profile->power, 99.0));
    key_num(body, "},", "load_avg_percent", stat_mean(power) / AN_RATED_POWER_W * 100.0);
    key_num(body, ",", "load_max_percent", power->max / AN_RATED_POWER_W * 100.0);
    (void)LIT(body, ",\"histogram\":[");
    for (index = 0; index < profile->bin_count; ++index) {
        bin_bounds(body, profile, index);
        (void)strbuf_appendf(body, ",\"samples\":%" PRId64, profile->bins[index].weight);
        key_num(body, ",", "percent", percent_of(profile->bins[index].weight, valid));
        (void)strbuf_appendf(body, "}%s", index + 1 < profile->bin_count ? "," : "");
    }
    (void)LIT(body, "],\"load_ranges\":[");
    for (index = 0; index < AN_LOAD_RANGE_COUNT; ++index) {
        range_bounds(body, index);
        (void)strbuf_appendf(body, ",\"samples\":%" PRId64, profile->load_weight[index]);
        key_num(body, ",", "percent", percent_of(profile->load_weight[index], valid));
        (void)strbuf_appendf(body, "}%s", index + 1 < AN_LOAD_RANGE_COUNT ? "," : "");
    }
    (void)LIT(body, "]");
}

static void thermal_json(strbuf_t *body, const an_profile_t *profile, int64_t points)
{
    bool first = true;
    int index;

    (void)strbuf_appendf(body, ",\"bin_w\":%d,\"temperature_c\":", profile->bin_w);
    stat_json(body, &profile->fields[AN_TEMPERATURE], true);
    (void)LIT(body, ",\"fan_rpm\":");
    stat_json(body, &profile->fields[AN_FAN], true);
    key_num(body, ",\"correlation\":{", "power_temperature",
            an_corr_value(&profile->power_temperature));
    key_num(body, ",", "power_fan", an_corr_value(&profile->power_fan));
    (void)LIT(body, "},\"bins\":[");
    for (index = 0; index < profile->bin_count; ++index) {
        const an_bin_t *bin = &profile->bins[index];

        if (bin->weight == 0) {
            continue;
        }
        (void)strbuf_append(body, first ? "" : ",", first ? 0u : 1u);
        first = false;
        bin_bounds(body, profile, index);
        (void)strbuf_appendf(body, ",\"samples\":%" PRId64 ",\"temperature_c\":",
                             bin->weight);
        stat_json(body, &bin->temperature, false);
        (void)LIT(body, ",\"fan_rpm\":");
        stat_json(body, &bin->fan, false);
        (void)LIT(body, "}");
    }
    (void)LIT(body, "],\"scatter\":");
    if (points <= 0) {
        (void)LIT(body, "null");
        return;
    }
    (void)LIT(body, "{\"columns\":[\"total_power_w\",\"temperature_c\",\"fan_rpm\"],"
                    "\"points\":[");
    {
        size_t count = profile->scatter_count;
        size_t wanted = (size_t)points < count ? (size_t)points : count;
        size_t k;

        for (k = 0u; k < wanted; ++k) {
            /* Uniform thinning in time (the rows are sorted). */
            size_t at = wanted == count ? k : (size_t)((double)k * (double)count /
                                                       (double)wanted);
            const an_scatter_t *point = &profile->scatter[at];

            (void)strbuf_append(body, k == 0u ? "[" : ",[", k == 0u ? 1u : 2u);
            num(body, point->power_w);
            (void)LIT(body, ",");
            num(body, point->temperature_c);
            (void)LIT(body, ",");
            num(body, point->fan_rpm);
            (void)LIT(body, "]");
        }
        (void)strbuf_appendf(body, "],\"available\":%zu}", count);
    }
}

static void efficiency_json(strbuf_t *body, const an_profile_t *profile)
{
    bool first = true;
    int index;

    (void)strbuf_appendf(body,
                         ",\"bin_w\":%d,\"note\":\"efficiency as reported by the PSU; "
                         "input power and losses are estimated from it\","
                         "\"efficiency_percent\":", profile->bin_w);
    stat_json(body, &profile->fields[AN_EFFICIENCY], true);
    key_num(body, ",", "input_power_estimated_w_avg", stat_mean(&profile->input_estimated));
    key_num(body, ",", "losses_estimated_w_avg", stat_mean(&profile->losses_estimated));
    (void)LIT(body, ",\"bins\":[");
    for (index = 0; index < profile->bin_count; ++index) {
        const an_bin_t *bin = &profile->bins[index];

        if (bin->weight == 0) {
            continue;
        }
        (void)strbuf_append(body, first ? "" : ",", first ? 0u : 1u);
        first = false;
        bin_bounds(body, profile, index);
        key_num(body, ",", "load_percent_mid",
                index == AN_MAX_BINS - 1 ? NAN :
                ((double)index + 0.5) * profile->bin_w / AN_RATED_POWER_W * 100.0);
        (void)strbuf_appendf(body, ",\"samples\":%" PRId64 ",\"efficiency_percent\":",
                             bin->weight);
        stat_json(body, &bin->efficiency, false);
        key_num(body, ",", "input_power_estimated_w_avg", stat_mean(&bin->input_estimated));
        key_num(body, ",", "losses_estimated_w_avg", stat_mean(&bin->losses_estimated));
        (void)LIT(body, "}");
    }
    (void)LIT(body, "],\"load_ranges\":[");
    for (index = 0; index < AN_LOAD_RANGE_COUNT; ++index) {
        range_bounds(body, index);
        (void)strbuf_appendf(body, ",\"samples\":%" PRId64 ",\"efficiency_percent\":",
                             profile->load_weight[index]);
        stat_json(body, &profile->load_efficiency[index], false);
        (void)strbuf_appendf(body, "}%s", index + 1 < AN_LOAD_RANGE_COUNT ? "," : "");
    }
    (void)LIT(body, "]");
}

static void rails_json(strbuf_t *body, const an_profile_t *profile)
{
    int64_t valid = profile_valid(profile);
    int index;

    (void)strbuf_appendf(body,
                         ",\"stddev_kind\":\"%s\",\"outside_band_kind\":\"%s\",\"rails\":[",
                         profile->source == AN_SOURCE_RAW ? "samples" : "bucket_means",
                         profile->source == AN_SOURCE_RAW ? "samples" :
                         "buckets_upper_bound");
    for (index = 0; index < AN_RAIL_COUNT; ++index) {
        const an_rail_t *rail = &an_rails[index];
        const an_stat_t *voltage = &profile->fields[rail->voltage_field];
        double mean = stat_mean(voltage);

        (void)strbuf_appendf(body, "%s{\"name\":\"%s\"", index == 0 ? "" : ",", rail->name);
        key_num(body, ",", "nominal_v", rail->nominal_v);
        key_num(body, ",\"atx_band_v\":{", "low", rail->band_low_v);
        key_num(body, ",", "high", rail->band_high_v);
        (void)LIT(body, "},\"voltage_v\":");
        stat_json(body, voltage, true);
        key_num(body, ",\"deviation_percent\":{", "avg",
                (mean - rail->nominal_v) / rail->nominal_v * 100.0);
        key_num(body, ",", "min", (voltage->min - rail->nominal_v) / rail->nominal_v * 100.0);
        key_num(body, ",", "max", (voltage->max - rail->nominal_v) / rail->nominal_v * 100.0);
        (void)strbuf_appendf(body, "},\"within_atx_band\":%s",
                             voltage->weight > 0.0 ?
                             (voltage->min >= rail->band_low_v &&
                              voltage->max <= rail->band_high_v ? "true" : "false") :
                             "null");
        key_num(body, ",", "outside_band_percent",
                percent_of(profile->rail_outside_weight[index], valid));
        (void)LIT(body, ",\"current_a\":");
        stat_json(body, &profile->fields[rail->current_field], true);
        (void)LIT(body, "}");
    }
    (void)LIT(body, "]");
}

/* Period comparison metrics (one list for a, b and the difference). */
#define AN_COMPARE_METRICS 25

static const char *const compare_names[AN_COMPARE_METRICS] = {
    "power_w_avg", "power_w_min", "power_w_max", "power_w_p50", "power_w_p95",
    "power_w_p99", "energy_wh_from_samples", "coverage_percent",
    "load_0_10_percent", "load_10_20_percent", "load_20_50_percent",
    "load_50_80_percent", "load_80_100_percent", "load_over_100_percent",
    "efficiency_percent_avg", "input_power_estimated_w_avg",
    "losses_estimated_w_avg", "temperature_c_avg", "temperature_c_max",
    "fan_rpm_avg", "fan_rpm_max", "voltage_12v_avg", "voltage_12v_min",
    "voltage_5v_avg", "voltage_3v3_avg"
};

static void compare_values(const api_server_t *server, const an_profile_t *profile,
                           int64_t from, int64_t to, double values[])
{
    int64_t valid = profile_valid(profile);
    const an_stat_t *f = profile->fields;
    int index = 0;
    int range;

    values[index++] = stat_mean(&f[AN_POWER]);
    values[index++] = f[AN_POWER].min;
    values[index++] = f[AN_POWER].max;
    values[index++] = an_pairs_percentile(&profile->power, 50.0);
    values[index++] = an_pairs_percentile(&profile->power, 95.0);
    values[index++] = an_pairs_percentile(&profile->power, 99.0);
    values[index++] = profile->energy_wh;
    values[index++] = coverage_percent(server, valid, from, to);
    for (range = 0; range < AN_LOAD_RANGE_COUNT; ++range) {
        values[index++] = percent_of(profile->load_weight[range], valid);
    }
    values[index++] = stat_mean(&f[AN_EFFICIENCY]);
    values[index++] = stat_mean(&profile->input_estimated);
    values[index++] = stat_mean(&profile->losses_estimated);
    values[index++] = stat_mean(&f[AN_TEMPERATURE]);
    values[index++] = f[AN_TEMPERATURE].max;
    values[index++] = stat_mean(&f[AN_FAN]);
    values[index++] = f[AN_FAN].max;
    values[index++] = stat_mean(&f[AN_V12]);
    values[index++] = f[AN_V12].min;
    values[index++] = stat_mean(&f[AN_V5]);
    values[index++] = stat_mean(&f[AN_V33]);
}

static void metrics_json(strbuf_t *body, const double values[])
{
    int index;

    for (index = 0; index < AN_COMPARE_METRICS; ++index) {
        key_num(body, index == 0 ? "{" : ",", compare_names[index], values[index]);
    }
    (void)LIT(body, "}");
}

static void period_json(strbuf_t *body, const char *name, const an_profile_t *profile,
                        int64_t from, int64_t to, const double values[])
{
    (void)strbuf_appendf(body,
                         ",\"%s\":{\"from\":%" PRId64 ",\"to\":%" PRId64
                         ",\"samples\":%" PRId64 ",\"flagged_samples\":%" PRId64
                         ",\"valid_samples\":%" PRId64 ",\"metrics\":",
                         name, from, to, profile->counts.samples,
                         profile->counts.flagged, profile_valid(profile));
    metrics_json(body, values);
    (void)LIT(body, "}");
}

static void handle_compare(api_server_t *server, sqlite3 *database, strbuf_t *out,
                           const char *query, strbuf_t *body)
{
    char preset[16] = "week";
    int64_t now = (int64_t)api_current_time(server);
    int64_t a_from = -1, a_to = -1, b_from = -1, b_to = -1;
    int64_t length = 7 * AN_DAY;
    int explicit_count = 0;
    int preset_found = 0;
    int resolution = API_RESOLUTION_AUTO;
    an_request_t request;
    an_profile_t a;
    an_profile_t b;
    double va[AN_COMPARE_METRICS];
    double vb[AN_COMPARE_METRICS];
    int index;
    int64_t span;

    if (query != NULL) {
        int r[4];

        r[0] = api_query_i64(query, "a_from", &a_from);
        r[1] = api_query_i64(query, "a_to", &a_to);
        r[2] = api_query_i64(query, "b_from", &b_from);
        r[3] = api_query_i64(query, "b_to", &b_to);
        for (index = 0; index < 4; ++index) {
            if (r[index] < 0) {
                bad_request(out, "invalid query parameter");
                return;
            }
            explicit_count += r[index];
        }
        preset_found = api_query_text(query, "preset", preset, sizeof(preset));
        if (preset_found < 0) {
            bad_request(out, "invalid preset (day, week, month)");
            return;
        }
    }
    if (api_parse_resolution(query, API_RESOLUTION_AUTO, &resolution) != 0) {
        bad_request(out, "invalid resolution (auto, raw, 1m, 1h)");
        return;
    }
    if (explicit_count != 0 && (explicit_count != 4 || preset_found != 0)) {
        bad_request(out, "use preset or all of a_from, a_to, b_from, b_to");
        return;
    }
    if (explicit_count == 0) {
        if (strcmp(preset, "day") == 0) {
            length = AN_DAY;
        } else if (strcmp(preset, "week") == 0) {
            length = 7 * AN_DAY;
        } else if (strcmp(preset, "month") == 0) {
            length = 30 * AN_DAY;
        } else {
            bad_request(out, "invalid preset (day, week, month)");
            return;
        }
        a_to = now;
        a_from = now - length + 1;
        b_to = a_from - 1;
        b_from = b_to - length + 1;
    } else {
        (void)snprintf(preset, sizeof(preset), "custom");
    }
    if (a_from < 0 || a_to < a_from || b_from < 0 || b_to < b_from) {
        bad_request(out, "expected from>=0 and to>=from for both periods");
        return;
    }
    span = a_to - a_from > b_to - b_from ? a_to - a_from + 1 : b_to - b_from + 1;
    memset(&request, 0, sizeof(request));
    request.bin_w = AN_DEFAULT_BIN_W;
    if (choose_source(database, out, resolution, span, &request.source,
                      &request.aggregates_complete) != 0) {
        return;
    }
    request.from = a_from;
    request.to = a_to;
    if (compute_profile(server, database, out, &request, false, &a) != 0) {
        return;
    }
    request.from = b_from;
    request.to = b_to;
    if (compute_profile(server, database, out, &request, false, &b) != 0) {
        an_profile_free(&a);
        return;
    }
    compare_values(server, &a, a_from, a_to, va);
    compare_values(server, &b, b_from, b_to, vb);
    (void)strbuf_appendf(body,
                         "{\"analytics\":\"compare\",\"preset\":\"%s\",\"resolution\":\"%s\""
                         ",\"bucket_seconds\":%" PRId64 ",\"distribution\":\"%s\""
                         ",\"aggregates_complete\":%s,\"rated_power_w\":%.0f",
                         preset, source_name(request.source),
                         source_seconds(request.source),
                         request.source == AN_SOURCE_RAW ? "samples" : "bucket_means",
                         request.aggregates_complete ? "true" : "false",
                         AN_RATED_POWER_W);
    period_json(body, "a", &a, a_from, a_to, va);
    period_json(body, "b", &b, b_from, b_to, vb);
    for (index = 0; index < AN_COMPARE_METRICS; ++index) {
        double delta = va[index] - vb[index];

        key_num(body, index == 0 ? ",\"delta\":{" : ",", compare_names[index], delta);
    }
    for (index = 0; index < AN_COMPARE_METRICS; ++index) {
        double percent = isfinite(vb[index]) && vb[index] != 0.0 ?
                         (va[index] - vb[index]) / fabs(vb[index]) * 100.0 : NAN;

        key_num(body, index == 0 ? "},\"delta_percent\":{" : ",", compare_names[index],
                percent);
    }
    (void)LIT(body, "}}\n");
    an_profile_free(&a);
    an_profile_free(&b);
}

static void handle_dynamics(api_server_t *server, sqlite3 *database, strbuf_t *out,
                            const char *query, strbuf_t *body)
{
    an_request_t request;
    an_query_t scan;
    an_dynamics_t result;
    char error[160];
    int index;

    /* Dynamics always use raw samples (raw is the default also for 7 days). */
    if (parse_request(server, database, out, query, AN_DYNAMICS_DEFAULT_SPAN,
                      API_SOURCE_RAW, &request) != 0) {
        return;
    }
    if (request.source != AN_SOURCE_RAW) {
        bad_request(out, "dynamics needs raw samples (range <= 7 days, resolution=raw)");
        return;
    }
    scan.database = database;
    scan.source = AN_SOURCE_RAW;
    scan.from = request.from;
    scan.to = request.to;
    scan.has_quality = server->history_has_quality;
    if (an_dynamics_compute(&result, &scan, error, sizeof(error)) != 0) {
        unavailable(out, "database query failed");
        return;
    }
    envelope(body, server, "dynamics", &request, &result.counts);
    (void)LIT(body, ",\"power_w\":");
    key_num(body, "{", "avg", stat_mean(&result.power));
    key_num(body, ",", "min", result.power.min);
    key_num(body, ",", "max", result.power.max);
    key_num(body, ",", "stddev", an_stat_stddev(&result.power));
    key_num(body, ",", "p50", result.power_p50);
    key_num(body, ",", "p95", result.power_p95);
    key_num(body, ",", "p99", result.power_p99);
    (void)LIT(body, "},\"windows\":[");
    for (index = 0; index < AN_WINDOW_COUNT; ++index) {
        const an_window_result_t *w = &result.windows[index];

        (void)strbuf_appendf(body,
                             "%s{\"window_s\":%" PRId64 ",\"tolerance_s\":%" PRId64
                             ",\"pairs\":%" PRId64,
                             index == 0 ? "" : ",", w->window_s, w->tolerance_s, w->pairs);
        key_num(body, ",", "max_rise_w", w->max_rise_w);
        if (w->pairs > 0) {
            (void)strbuf_appendf(body, ",\"max_rise_at\":%" PRId64, w->max_rise_at);
        } else {
            (void)LIT(body, ",\"max_rise_at\":null");
        }
        key_num(body, ",", "max_fall_w", w->max_fall_w);
        if (w->pairs > 0) {
            (void)strbuf_appendf(body, ",\"max_fall_at\":%" PRId64, w->max_fall_at);
        } else {
            (void)LIT(body, ",\"max_fall_at\":null");
        }
        key_num(body, ",\"abs_change_w\":{", "avg", w->abs_mean_w);
        key_num(body, ",", "p50", w->abs_p50_w);
        key_num(body, ",", "p95", w->abs_p95_w);
        key_num(body, ",", "p99", w->abs_p99_w);
        (void)LIT(body, "}}");
    }
    (void)LIT(body, "]}\n");
}

typedef enum {
    AN_EP_LOAD_PROFILE, AN_EP_THERMAL, AN_EP_EFFICIENCY, AN_EP_RAILS
} an_endpoint_t;

static void handle_profile_endpoint(api_server_t *server, sqlite3 *database,
                                    strbuf_t *out, const char *query,
                                    an_endpoint_t endpoint, const char *name,
                                    strbuf_t *body)
{
    an_request_t request;
    an_profile_t profile;

    if (parse_request(server, database, out, query, AN_DEFAULT_SPAN,
                      API_RESOLUTION_AUTO, &request) != 0) {
        return;
    }
    if (endpoint != AN_EP_THERMAL && request.points != 0) {
        bad_request(out, "points is only valid for thermal");
        return;
    }
    if (compute_profile(server, database, out, &request,
                        endpoint == AN_EP_THERMAL && request.points > 0, &profile) != 0) {
        return;
    }
    envelope(body, server, name, &request, &profile.counts);
    switch (endpoint) {
    case AN_EP_LOAD_PROFILE:
        load_profile_json(body, &profile);
        break;
    case AN_EP_THERMAL:
        thermal_json(body, &profile, request.points);
        break;
    case AN_EP_EFFICIENCY:
        efficiency_json(body, &profile);
        break;
    default:
        rails_json(body, &profile);
        break;
    }
    (void)LIT(body, "}\n");
    an_profile_free(&profile);
}

void api_handle_analytics(api_server_t *server, sqlite3 *database, strbuf_t *out,
                          const char *name, const char *query)
{
    char key[AN_CACHE_KEY_SIZE];
    strbuf_t body;
    int length;

    if (database == NULL) {
        unavailable(out, "history database unavailable");
        return;
    }
    length = snprintf(key, sizeof(key), "%s?%s", name, query != NULL ? query : "");
    if (length < 0 || (size_t)length >= sizeof(key)) {
        key[0] = '\0';     /* query too long: no caching */
    }
    if (strcmp(name, "load-profile") != 0 && strcmp(name, "thermal") != 0 &&
        strcmp(name, "efficiency") != 0 && strcmp(name, "rails") != 0 &&
        strcmp(name, "dynamics") != 0 && strcmp(name, "compare") != 0) {
        api_send_text_response(out, 404, "Not Found",
                               "{\"error\":\"endpoint not found\"}\n");
        return;
    }
    if (cache_lookup(server, key, out)) {
        return;
    }
    strbuf_init(&body, 0u);
    if (strcmp(name, "load-profile") == 0) {
        handle_profile_endpoint(server, database, out, query, AN_EP_LOAD_PROFILE,
                                name, &body);
    } else if (strcmp(name, "thermal") == 0) {
        handle_profile_endpoint(server, database, out, query, AN_EP_THERMAL, name, &body);
    } else if (strcmp(name, "efficiency") == 0) {
        handle_profile_endpoint(server, database, out, query, AN_EP_EFFICIENCY,
                                name, &body);
    } else if (strcmp(name, "rails") == 0) {
        handle_profile_endpoint(server, database, out, query, AN_EP_RAILS, name, &body);
    } else if (strcmp(name, "dynamics") == 0) {
        handle_dynamics(server, database, out, query, &body);
    } else {
        handle_compare(server, database, out, query, &body);
    }
    /* The handler sent an error (out not empty) or built a body. */
    if (out->length == 0u) {
        if (body.failed || body.data == NULL || body.length < 2u) {
            api_send_text_response(out, 500, "Internal Server Error",
                                   "{\"error\":\"response overflow\"}\n");
        } else {
            cache_store(server, key, &body);
            send_body(out, body.data, body.length, false);
        }
    }
    strbuf_free(&body);
}
