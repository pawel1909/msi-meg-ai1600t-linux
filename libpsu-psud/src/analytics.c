/*
 * Advanced analytics. Sources and approximations are described in analytics.h,
 * metric definitions: docs/ANALYTICS.md.
 */
#include "analytics.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const double an_load_range_bounds[AN_LOAD_RANGE_COUNT + 1] = {
    0.0, 10.0, 20.0, 50.0, 80.0, 100.0, INFINITY
};

const an_rail_t an_rails[AN_RAIL_COUNT] = {
    {"12v", AN_V12, AN_I12, 12.0, 11.4, 12.6},
    {"5v", AN_V5, AN_I5, 5.0, 4.75, 5.25},
    {"3v3", AN_V33, AN_I33, 3.3, 3.135, 3.465}
};

const int64_t an_windows[AN_WINDOW_COUNT] = {1, 10, 60};

static const char *const field_names[AN_FIELD_COUNT] = {
    "total_power_w", "efficiency_percent", "temperature_c",
    "voltage_12v", "current_12v", "voltage_5v", "current_5v",
    "voltage_3v3", "current_3v3", "fan_rpm"
};

int64_t an_window_tolerance(int64_t window)
{
    return window < 10 ? 1 : window / 10;
}

static void set_error(char *buffer, size_t size, const char *message)
{
    if (buffer != NULL && size > 0u) {
        (void)snprintf(buffer, size, "%s", message != NULL ? message : "analytics error");
    }
}

/* ------------------------------------------------------------------ */
/* Statystyki                                                          */
/* ------------------------------------------------------------------ */

void an_stat_init(an_stat_t *stat)
{
    stat->weight = 0.0;
    stat->mean = 0.0;
    stat->m2 = 0.0;
    stat->min = NAN;
    stat->max = NAN;
}

void an_stat_add(an_stat_t *stat, double value, double weight, double low,
                 double high)
{
    double total;
    double delta;

    if (!isfinite(value) || !(weight > 0.0)) {
        return;
    }
    if (!isfinite(low)) {
        low = value;
    }
    if (!isfinite(high)) {
        high = value;
    }
    total = stat->weight + weight;
    delta = value - stat->mean;
    stat->mean += delta * weight / total;
    stat->m2 += weight * delta * (value - stat->mean);
    stat->weight = total;
    if (isnan(stat->min) || low < stat->min) {
        stat->min = low;
    }
    if (isnan(stat->max) || high > stat->max) {
        stat->max = high;
    }
}

double an_stat_stddev(const an_stat_t *stat)
{
    if (!(stat->weight > 0.0)) {
        return NAN;
    }
    return sqrt(stat->m2 > 0.0 ? stat->m2 / stat->weight : 0.0);
}

static void corr_add(an_corr_t *corr, double x, double y, double weight)
{
    double total;
    double dx;
    double dy;

    if (!isfinite(x) || !isfinite(y) || !(weight > 0.0)) {
        return;
    }
    total = corr->weight + weight;
    dx = x - corr->mean_x;
    dy = y - corr->mean_y;
    corr->mean_x += dx * weight / total;
    corr->mean_y += dy * weight / total;
    corr->cxy += weight * dx * (y - corr->mean_y);
    corr->mxx += weight * dx * (x - corr->mean_x);
    corr->myy += weight * dy * (y - corr->mean_y);
    corr->weight = total;
}

double an_corr_value(const an_corr_t *corr)
{
    double denominator;
    double value;

    if (!(corr->weight > 0.0) || !(corr->mxx > 0.0) || !(corr->myy > 0.0)) {
        return NAN;
    }
    denominator = sqrt(corr->mxx * corr->myy);
    if (!(denominator > 0.0)) {
        return NAN;
    }
    value = corr->cxy / denominator;
    if (value > 1.0) {
        value = 1.0;
    } else if (value < -1.0) {
        value = -1.0;
    }
    return value;
}

/* ------------------------------------------------------------------ */
/* Percentyle                                                          */
/* ------------------------------------------------------------------ */

void an_pairs_init(an_pairs_t *pairs)
{
    memset(pairs, 0, sizeof(*pairs));
}

void an_pairs_free(an_pairs_t *pairs)
{
    free(pairs->items);
    an_pairs_init(pairs);
}

int an_pairs_add(an_pairs_t *pairs, double value, double weight)
{
    if (pairs->failed) {
        return -1;
    }
    if (pairs->count == pairs->capacity) {
        size_t capacity = pairs->capacity != 0u ? pairs->capacity * 2u : 4096u;
        an_pair_t *items = realloc(pairs->items, capacity * sizeof(*items));

        if (items == NULL) {
            pairs->failed = true;
            return -1;
        }
        pairs->items = items;
        pairs->capacity = capacity;
    }
    pairs->items[pairs->count].value = value;
    pairs->items[pairs->count].weight = weight;
    ++pairs->count;
    return 0;
}

static int compare_pairs(const void *left, const void *right)
{
    double a = ((const an_pair_t *)left)->value;
    double b = ((const an_pair_t *)right)->value;

    return (a > b) - (a < b);
}

void an_pairs_sort(an_pairs_t *pairs)
{
    if (pairs->count > 1u) {
        qsort(pairs->items, pairs->count, sizeof(pairs->items[0]), compare_pairs);
    }
}

double an_pairs_percentile(const an_pairs_t *pairs, double percent)
{
    double total = 0.0;
    double target;
    double cumulative = 0.0;
    size_t index;

    for (index = 0u; index < pairs->count; ++index) {
        total += pairs->items[index].weight;
    }
    if (pairs->count == 0u || !(total > 0.0)) {
        return NAN;
    }
    target = percent / 100.0 * total;
    for (index = 0u; index < pairs->count; ++index) {
        cumulative += pairs->items[index].weight;
        /* The relative tolerance protects against rounding error in the sum. */
        if (cumulative >= target - total * 1e-12) {
            return pairs->items[index].value;
        }
    }
    return pairs->items[pairs->count - 1u].value;
}

/* ------------------------------------------------------------------ */
/* Database scan */
/* ------------------------------------------------------------------ */

static double column_or_nan(sqlite3_stmt *statement, int column)
{
    return sqlite3_column_type(statement, column) == SQLITE_NULL ?
           NAN : sqlite3_column_double(statement, column);
}

int an_scan(const an_query_t *query, an_row_fn fn, void *context,
            an_scan_counts_t *counts, char *error, size_t error_size)
{
    char sql[2048];
    size_t used = 0u;
    sqlite3_stmt *statement = NULL;
    int64_t from = query->from;
    int field;
    int result;
    int length;

    memset(counts, 0, sizeof(*counts));
    if (query->source == AN_SOURCE_RAW) {
        length = snprintf(sql, sizeof(sql), "SELECT timestamp_utc,%s",
                          query->has_quality ? "(quality & 11)!=0" : "0");
        used = (size_t)length;
        for (field = 0; field < AN_FIELD_COUNT; ++field) {
            length = snprintf(sql + used, sizeof(sql) - used, ",%s", field_names[field]);
            used += (size_t)length;
        }
        (void)snprintf(sql + used, sizeof(sql) - used,
                       " FROM telemetry WHERE timestamp_utc BETWEEN ?1 AND ?2 "
                       "ORDER BY timestamp_utc,id;");
    } else {
        int64_t bucket = query->source == AN_SOURCE_MINUTE ? 60 : 3600;

        from = from >= 0 ? (from / bucket) * bucket : from;
        length = snprintf(sql, sizeof(sql),
                          "SELECT bucket_start_utc,sample_count,flagged_count");
        used = (size_t)length;
        for (field = 0; field < AN_FIELD_COUNT; ++field) {
            const char *f = field_names[field];

            length = snprintf(sql + used, sizeof(sql) - used, ",%s_min,%s_sum,%s_max",
                              f, f, f);
            used += (size_t)length;
        }
        (void)snprintf(sql + used, sizeof(sql) - used,
                       " FROM %s WHERE bucket_start_utc BETWEEN ?1 AND ?2 ORDER BY 1;",
                       query->source == AN_SOURCE_MINUTE ? "agg_minute" : "agg_hour");
    }
    if (sqlite3_prepare_v2(query->database, sql, -1, &statement, NULL) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 1, from) != SQLITE_OK ||
        sqlite3_bind_int64(statement, 2, query->to) != SQLITE_OK) {
        set_error(error, error_size, sqlite3_errmsg(query->database));
        (void)sqlite3_finalize(statement);
        return -1;
    }
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        an_row_t row;

        row.timestamp_utc = (int64_t)sqlite3_column_int64(statement, 0);
        if (query->source == AN_SOURCE_RAW) {
            ++counts->samples;
            if (sqlite3_column_int(statement, 1) != 0) {
                ++counts->flagged;
                continue;
            }
            row.weight = 1;
            for (field = 0; field < AN_FIELD_COUNT; ++field) {
                double value = column_or_nan(statement, 2 + field);

                row.avg[field] = value;
                row.min[field] = value;
                row.max[field] = value;
            }
        } else {
            int64_t samples = (int64_t)sqlite3_column_int64(statement, 1);
            int64_t flagged = (int64_t)sqlite3_column_int64(statement, 2);

            counts->samples += samples;
            counts->flagged += flagged;
            row.weight = samples - flagged;
            if (row.weight <= 0) {
                continue;
            }
            for (field = 0; field < AN_FIELD_COUNT; ++field) {
                int column = 3 + field * 3;

                row.min[field] = column_or_nan(statement, column);
                row.avg[field] = sqlite3_column_double(statement, column + 1) /
                                 (double)row.weight;
                row.max[field] = column_or_nan(statement, column + 2);
                if (isnan(row.min[field]) || isnan(row.max[field])) {
                    row.avg[field] = NAN;
                }
            }
        }
        ++counts->rows;
        if (fn(&row, context) != 0) {
            set_error(error, error_size, "out of memory");
            (void)sqlite3_finalize(statement);
            return -1;
        }
    }
    if (result != SQLITE_DONE) {
        set_error(error, error_size, sqlite3_errmsg(query->database));
        (void)sqlite3_finalize(statement);
        return -1;
    }
    (void)sqlite3_finalize(statement);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Profil                                                              */
/* ------------------------------------------------------------------ */

int an_bin_index(double power_w, int bin_w)
{
    double index;

    if (!(power_w > 0.0) || bin_w <= 0) {
        return 0;
    }
    index = floor(power_w / (double)bin_w);
    if (index >= (double)(AN_MAX_BINS - 1)) {
        return AN_MAX_BINS - 1;
    }
    return (int)index;
}

int an_load_range_index(double power_w)
{
    double load = power_w / AN_RATED_POWER_W * 100.0;
    int index;

    for (index = AN_LOAD_RANGE_COUNT - 1; index > 0; --index) {
        if (load >= an_load_range_bounds[index]) {
            return index;
        }
    }
    return 0;
}

void an_profile_init(an_profile_t *profile, an_source_t source, int bin_w,
                     double sample_period_s, bool collect_scatter)
{
    int index;

    memset(profile, 0, sizeof(*profile));
    profile->source = source;
    profile->bin_w = bin_w;
    profile->sample_period_s = sample_period_s > 0.0 ? sample_period_s : 1.0;
    profile->collect_scatter = collect_scatter;
    for (index = 0; index < AN_MAX_BINS; ++index) {
        an_stat_init(&profile->bins[index].temperature);
        an_stat_init(&profile->bins[index].fan);
        an_stat_init(&profile->bins[index].efficiency);
        an_stat_init(&profile->bins[index].input_estimated);
        an_stat_init(&profile->bins[index].losses_estimated);
    }
    for (index = 0; index < AN_FIELD_COUNT; ++index) {
        an_stat_init(&profile->fields[index]);
    }
    for (index = 0; index < AN_LOAD_RANGE_COUNT; ++index) {
        an_stat_init(&profile->load_efficiency[index]);
    }
    an_stat_init(&profile->input_estimated);
    an_stat_init(&profile->losses_estimated);
    an_pairs_init(&profile->power);
}

void an_profile_free(an_profile_t *profile)
{
    an_pairs_free(&profile->power);
    free(profile->scatter);
    profile->scatter = NULL;
    profile->scatter_count = 0u;
    profile->scatter_capacity = 0u;
}

static int profile_row(const an_row_t *row, void *context)
{
    an_profile_t *profile = context;
    double weight = (double)row->weight;
    double power = row->avg[AN_POWER];
    double efficiency = row->avg[AN_EFFICIENCY];
    int field;
    int rail;

    for (field = 0; field < AN_FIELD_COUNT; ++field) {
        an_stat_add(&profile->fields[field], row->avg[field], weight,
                    row->min[field], row->max[field]);
    }
    for (rail = 0; rail < AN_RAIL_COUNT; ++rail) {
        const an_rail_t *r = &an_rails[rail];
        double low = row->min[r->voltage_field];
        double high = row->max[r->voltage_field];

        if (isfinite(low) && isfinite(high) &&
            (low < r->band_low_v || high > r->band_high_v)) {
            profile->rail_outside_weight[rail] += row->weight;
        }
    }
    if (!isfinite(power)) {
        return 0;
    }
    {
        int bin = an_bin_index(power, profile->bin_w);
        int range = an_load_range_index(power);
        an_bin_t *b = &profile->bins[bin];

        if (bin + 1 > profile->bin_count) {
            profile->bin_count = bin + 1;
        }
        b->weight += row->weight;
        an_stat_add(&b->temperature, row->avg[AN_TEMPERATURE], weight,
                    row->min[AN_TEMPERATURE], row->max[AN_TEMPERATURE]);
        an_stat_add(&b->fan, row->avg[AN_FAN], weight, row->min[AN_FAN],
                    row->max[AN_FAN]);
        an_stat_add(&b->efficiency, efficiency, weight, row->min[AN_EFFICIENCY],
                    row->max[AN_EFFICIENCY]);
        profile->load_weight[range] += row->weight;
        an_stat_add(&profile->load_efficiency[range], efficiency, weight,
                    row->min[AN_EFFICIENCY], row->max[AN_EFFICIENCY]);
        if (isfinite(efficiency) && efficiency > 0.0) {
            double input = power / (efficiency / 100.0);

            an_stat_add(&b->input_estimated, input, weight, NAN, NAN);
            an_stat_add(&profile->input_estimated, input, weight, NAN, NAN);
            an_stat_add(&b->losses_estimated, input - power, weight, NAN, NAN);
            an_stat_add(&profile->losses_estimated, input - power, weight, NAN, NAN);
        }
    }
    corr_add(&profile->power_temperature, power, row->avg[AN_TEMPERATURE], weight);
    corr_add(&profile->power_fan, power, row->avg[AN_FAN], weight);
    profile->energy_wh += power * weight * profile->sample_period_s / 3600.0;
    if (an_pairs_add(&profile->power, power, weight) != 0) {
        return -1;
    }
    if (profile->collect_scatter && isfinite(row->avg[AN_TEMPERATURE]) &&
        isfinite(row->avg[AN_FAN])) {
        if (profile->scatter_count == profile->scatter_capacity) {
            size_t capacity = profile->scatter_capacity != 0u ?
                              profile->scatter_capacity * 2u : 4096u;
            an_scatter_t *items = realloc(profile->scatter, capacity * sizeof(*items));

            if (items == NULL) {
                return -1;
            }
            profile->scatter = items;
            profile->scatter_capacity = capacity;
        }
        profile->scatter[profile->scatter_count].power_w = (float)power;
        profile->scatter[profile->scatter_count].temperature_c =
            (float)row->avg[AN_TEMPERATURE];
        profile->scatter[profile->scatter_count].fan_rpm = (float)row->avg[AN_FAN];
        ++profile->scatter_count;
    }
    return 0;
}

int an_profile_compute(an_profile_t *profile, const an_query_t *query,
                       char *error, size_t error_size)
{
    if (an_scan(query, profile_row, profile, &profile->counts, error,
                error_size) != 0) {
        return -1;
    }
    an_pairs_sort(&profile->power);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Dynamika                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    int64_t *times;
    double *power;
    size_t count;
    size_t capacity;
} series_t;

static int series_row(const an_row_t *row, void *context)
{
    series_t *series = context;

    if (!isfinite(row->avg[AN_POWER])) {
        return 0;
    }
    if (series->count == series->capacity) {
        size_t capacity = series->capacity != 0u ? series->capacity * 2u : 4096u;
        int64_t *times = realloc(series->times, capacity * sizeof(*times));
        double *power;

        if (times == NULL) {
            return -1;
        }
        series->times = times;
        power = realloc(series->power, capacity * sizeof(*power));
        if (power == NULL) {
            return -1;
        }
        series->power = power;
        series->capacity = capacity;
    }
    series->times[series->count] = row->timestamp_utc;
    series->power[series->count] = row->avg[AN_POWER];
    ++series->count;
    return 0;
}

static int compute_window(an_window_result_t *out, const series_t *series,
                          int64_t window)
{
    an_pairs_t changes;
    size_t pivot = 0u;
    size_t index;
    double abs_sum = 0.0;

    memset(out, 0, sizeof(*out));
    out->window_s = window;
    out->tolerance_s = an_window_tolerance(window);
    out->max_rise_w = NAN;
    out->max_fall_w = NAN;
    an_pairs_init(&changes);
    for (index = 1u; index < series->count; ++index) {
        int64_t limit = series->times[index] - window;
        double delta;

        /* pivot = the last sample with time <= t_i - window. */
        while (pivot + 1u < index && series->times[pivot + 1u] <= limit) {
            ++pivot;
        }
        if (series->times[pivot] > limit ||
            series->times[index] - series->times[pivot] > window + out->tolerance_s) {
            continue;
        }
        delta = series->power[index] - series->power[pivot];
        if (isnan(out->max_rise_w) || delta > out->max_rise_w) {
            out->max_rise_w = delta;
            out->max_rise_at = series->times[index];
        }
        if (isnan(out->max_fall_w) || delta < out->max_fall_w) {
            out->max_fall_w = delta;
            out->max_fall_at = series->times[index];
        }
        abs_sum += fabs(delta);
        ++out->pairs;
        if (an_pairs_add(&changes, fabs(delta), 1.0) != 0) {
            an_pairs_free(&changes);
            return -1;
        }
    }
    an_pairs_sort(&changes);
    out->abs_mean_w = out->pairs > 0 ? abs_sum / (double)out->pairs : NAN;
    out->abs_p50_w = an_pairs_percentile(&changes, 50.0);
    out->abs_p95_w = an_pairs_percentile(&changes, 95.0);
    out->abs_p99_w = an_pairs_percentile(&changes, 99.0);
    an_pairs_free(&changes);
    return 0;
}

int an_dynamics_compute(an_dynamics_t *result, const an_query_t *query,
                        char *error, size_t error_size)
{
    series_t series;
    an_pairs_t levels;
    an_query_t raw = *query;
    size_t index;
    int window;
    int status = 0;

    memset(result, 0, sizeof(*result));
    memset(&series, 0, sizeof(series));
    an_stat_init(&result->power);
    raw.source = AN_SOURCE_RAW;
    if (an_scan(&raw, series_row, &series, &result->counts, error, error_size) != 0) {
        free(series.times);
        free(series.power);
        return -1;
    }
    an_pairs_init(&levels);
    for (index = 0u; index < series.count; ++index) {
        an_stat_add(&result->power, series.power[index], 1.0, NAN, NAN);
        if (an_pairs_add(&levels, series.power[index], 1.0) != 0) {
            status = -1;
            break;
        }
    }
    an_pairs_sort(&levels);
    result->power_p50 = an_pairs_percentile(&levels, 50.0);
    result->power_p95 = an_pairs_percentile(&levels, 95.0);
    result->power_p99 = an_pairs_percentile(&levels, 99.0);
    an_pairs_free(&levels);
    for (window = 0; status == 0 && window < AN_WINDOW_COUNT; ++window) {
        status = compute_window(&result->windows[window], &series, an_windows[window]);
    }
    free(series.times);
    free(series.power);
    if (status != 0) {
        set_error(error, error_size, "out of memory");
    }
    return status;
}
