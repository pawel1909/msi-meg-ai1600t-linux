#ifndef PSUD_ANALYTICS_H
#define PSUD_ANALYTICS_H

/*
 * Advanced analytics: computations on data from the psud database.
 *
 * The module only reads the database (the API connection is read-only) and
 * knows nothing about HTTP; the /api/v1/analytics/... endpoints are in
 * api_analytics.c. Metric definitions, units, sources: docs/ANALYTICS.md.
 *
 * Data sources (an_source_t):
 *   AN_SOURCE_RAW     telemetry table - every sample without a hard flag
 *                     (quality & 11 = 0) is a "row" of weight 1;
 *   AN_SOURCE_MINUTE  agg_minute - a row is a 1 min bucket: mean
 *   AN_SOURCE_HOUR    agg_hour     (sum / number of valid samples), min, max,
 *                     weight = sample_count - flagged_count.
 * For aggregates, distributions (histogram, percentiles, correlation,
 * standard deviation) use bucket means weighted by sample count -
 * an approximation clearly marked in the documentation and API responses.
 * Means, minima, maxima and sample counts are exact for every source.
 */

#include <sqlite3.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AN_FIELD_COUNT 10
/* Field indices as in agg_field_names (aggregate.c). */
enum {
    AN_POWER = 0, AN_EFFICIENCY, AN_TEMPERATURE, AN_V12, AN_I12, AN_V5, AN_I5,
    AN_V33, AN_I33, AN_FAN
};

typedef enum {
    AN_SOURCE_RAW = 0,
    AN_SOURCE_MINUTE = 1,
    AN_SOURCE_HOUR = 2
} an_source_t;

/* Rated power of the MSI MEG Ai1600T - the reference for "% load". */
#define AN_RATED_POWER_W 1600.0
#define AN_DEFAULT_BIN_W 50
#define AN_MIN_BIN_W 25
#define AN_MAX_BIN_W 400
/* The last bin collects everything above (3200 W / 25 W = 128). */
#define AN_MAX_BINS 129
/* Load ranges in % of rated power: 0-10, 10-20, 20-50, 50-80,
 * 80-100, > 100 (points known from 80 PLUS tests; reference only). */
#define AN_LOAD_RANGE_COUNT 6
#define AN_RAIL_COUNT 3
#define AN_WINDOW_COUNT 3
#define AN_SCATTER_MAX_POINTS 2000

extern const double an_load_range_bounds[AN_LOAD_RANGE_COUNT + 1];

/* Rail: voltage and current field indices, nominal value and ATX band +-5 %. */
typedef struct {
    const char *name;
    int voltage_field;
    int current_field;
    double nominal_v;
    double band_low_v;
    double band_high_v;
} an_rail_t;

extern const an_rail_t an_rails[AN_RAIL_COUNT];
/* Power change windows [s] and sample spacing tolerance [s]. */
extern const int64_t an_windows[AN_WINDOW_COUNT];
int64_t an_window_tolerance(int64_t window);

/* Weighted statistics (West's algorithm: mean and sum of squared deviations
 * computed incrementally, without losing precision at small variance). */
typedef struct {
    double weight;
    double mean;
    double m2;
    double min;
    double max;
} an_stat_t;

void an_stat_init(an_stat_t *stat);
/* value = row mean (weight weight), low/high = row min/max. */
void an_stat_add(an_stat_t *stat, double value, double weight, double low,
                 double high);
/* Population standard deviation; NAN when there is no data. */
double an_stat_stddev(const an_stat_t *stat);

/* A (value, weight) pair for weighted percentiles. */
typedef struct {
    double value;
    double weight;
} an_pair_t;

typedef struct {
    an_pair_t *items;
    size_t count;
    size_t capacity;
    bool failed;   /* out of memory */
} an_pairs_t;

void an_pairs_init(an_pairs_t *pairs);
void an_pairs_free(an_pairs_t *pairs);
int an_pairs_add(an_pairs_t *pairs, double value, double weight);
/* Sorts the pairs ascending (once, before computing percentiles). */
void an_pairs_sort(an_pairs_t *pairs);
/* Nearest-rank percentile: the smallest value v for which the sum of
 * weights of values <= v reaches p/100 of the total weight. NAN for an empty
 * set. Requires an earlier an_pairs_sort. */
double an_pairs_percentile(const an_pairs_t *pairs, double percent);

/* A data row passed to the accumulators. */
typedef struct {
    int64_t timestamp_utc;   /* sample, or start of the bucket */
    int64_t weight;          /* number of valid samples (raw: 1) */
    double avg[AN_FIELD_COUNT];
    double min[AN_FIELD_COUNT];
    double max[AN_FIELD_COUNT];
} an_row_t;

typedef int (*an_row_fn)(const an_row_t *row, void *context);

typedef struct {
    sqlite3 *database;
    an_source_t source;
    int64_t from;            /* inclusive, UTC [s] */
    int64_t to;              /* inclusive */
    bool has_quality;        /* telemetry has a quality column (schema >= 2) */
} an_query_t;

/* Liczniki skanu. */
typedef struct {
    int64_t samples;         /* all samples (including flagged) */
    int64_t flagged;         /* samples with a hard flag (skipped) */
    int64_t rows;            /* rows passed to fn */
} an_scan_counts_t;

/*
 * Reads rows from the selected source in time order and calls fn for every
 * row with weight > 0. Aggregates: buckets whose start lies in
 * [from aligned down to the bucket; to]. Returns 0 or -1 (database error
 * or fn != 0; message in error).
 */
int an_scan(const an_query_t *query, an_row_fn fn, void *context,
            an_scan_counts_t *counts, char *error, size_t error_size);

/* Power bin for the profile, temperature and efficiency. */
typedef struct {
    int64_t weight;
    an_stat_t temperature;
    an_stat_t fan;
    an_stat_t efficiency;
    an_stat_t input_estimated;   /* P / (eff/100), only when eff > 0 */
    an_stat_t losses_estimated;  /* P / (eff/100) - P, only when eff > 0 */
} an_bin_t;

/* Pearson correlation coefficient (weighted, incremental). */
typedef struct {
    double weight;
    double mean_x;
    double mean_y;
    double cxy;
    double mxx;
    double myy;
} an_corr_t;

double an_corr_value(const an_corr_t *corr);

typedef struct {
    float power_w;
    float temperature_c;
    float fan_rpm;
} an_scatter_t;

/*
 * Period profile: all metrics except dynamics, computed in one pass.
 * Filled by an_profile_compute.
 */
typedef struct {
    an_source_t source;
    int bin_w;
    int bin_count;               /* bins from 0 to the last non-empty one */
    an_bin_t bins[AN_MAX_BINS];
    an_stat_t fields[AN_FIELD_COUNT];
    int64_t load_weight[AN_LOAD_RANGE_COUNT];
    an_stat_t load_efficiency[AN_LOAD_RANGE_COUNT];
    int64_t rail_outside_weight[AN_RAIL_COUNT];
    an_stat_t input_estimated;
    an_stat_t losses_estimated;
    an_corr_t power_temperature;
    an_corr_t power_fan;
    an_pairs_t power;            /* for power percentiles */
    double energy_wh;            /* sum of P * weight * period / 3600 */
    an_scan_counts_t counts;
    /* Scatter (optional): all rows, thinned out later. */
    bool collect_scatter;
    an_scatter_t *scatter;
    size_t scatter_count;
    size_t scatter_capacity;
    double sample_period_s;      /* psud sampling period (energy, coverage) */
} an_profile_t;

void an_profile_init(an_profile_t *profile, an_source_t source, int bin_w,
                     double sample_period_s, bool collect_scatter);
void an_profile_free(an_profile_t *profile);
int an_profile_compute(an_profile_t *profile, const an_query_t *query,
                       char *error, size_t error_size);
/* Power bin index (negative power -> 0; above the range -> last). */
int an_bin_index(double power_w, int bin_w);
/* Load range index for a power in W. */
int an_load_range_index(double power_w);

/* Power dynamics (raw samples only). */
typedef struct {
    int64_t window_s;
    int64_t tolerance_s;
    int64_t pairs;
    double max_rise_w;            /* NAN when there are no pairs */
    int64_t max_rise_at;          /* time of the later sample of the pair */
    double max_fall_w;            /* ujemne (spadek) */
    int64_t max_fall_at;
    double abs_mean_w;
    double abs_p50_w;
    double abs_p95_w;
    double abs_p99_w;
} an_window_result_t;

typedef struct {
    an_window_result_t windows[AN_WINDOW_COUNT];
    an_stat_t power;
    double power_p50;
    double power_p95;
    double power_p99;
    an_scan_counts_t counts;
} an_dynamics_t;

int an_dynamics_compute(an_dynamics_t *result, const an_query_t *query,
                        char *error, size_t error_size);

#endif
