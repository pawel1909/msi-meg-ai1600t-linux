/*
 * Analytics computations (analytics.c) on synthetic sets with a known
 * result: constant power -> one bin, percentiles, power steps with a
 * data gap, rail deviations, skipping samples with a hard flag,
 * agreement of raw and aggregate sources for means, minima and maxima.
 */
#define _POSIX_C_SOURCE 200809L

#include "analytics.h"
#include "db.h"
#include "test_harness.h"

#include <math.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define T0 INT64_C(1700002800) /* full UTC hour */

static int near(double a, double b, double tolerance)
{
    return fabs(a - b) <= tolerance;
}

static psud_sample_t make(int64_t t, double power)
{
    psud_sample_t sample;

    memset(&sample, 0, sizeof(sample));
    sample.telemetry.timestamp_utc = t;
    sample.telemetry.total_power_w = power;
    sample.telemetry.efficiency_percent = 90.0;
    sample.telemetry.temperature_c = 30.0 + power * 0.02;
    sample.telemetry.voltage_12v = 12.0;
    sample.telemetry.current_12v = power / 12.0;
    sample.telemetry.voltage_5v = 5.0;
    sample.telemetry.current_5v = 1.0;
    sample.telemetry.voltage_3v3 = 3.3;
    sample.telemetry.current_3v3 = 1.0;
    sample.telemetry.fan_rpm = power < 300.0 ? 0.0 : power;
    return sample;
}

static void insert(const char *path, const psud_sample_t *samples, size_t count)
{
    psu_db_t *db = NULL;
    char error[256];
    size_t index;

    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    for (index = 0u; index < count; index += 1000u) {
        size_t part = count - index < 1000u ? count - index : 1000u;

        TEST_CHECK(db_insert_samples(db, samples + index, part, 0u, part) == 0);
    }
    db_close(db);
}

static sqlite3 *open_ro(const char *path)
{
    sqlite3 *database = NULL;

    TEST_CHECK(sqlite3_open_v2(path, &database, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK);
    return database;
}

static void profile(an_profile_t *out, sqlite3 *database, an_source_t source,
                    int64_t from, int64_t to, int bin_w)
{
    an_query_t query = {database, source, from, to, true};
    char error[160];

    an_profile_init(out, source, bin_w, 1.0, true);
    TEST_CHECK(an_profile_compute(out, &query, error, sizeof(error)) == 0);
}

static void test_helpers(void)
{
    an_pairs_t pairs;
    an_stat_t stat;
    int index;

    an_pairs_init(&pairs);
    for (index = 100; index >= 1; --index) {
        TEST_CHECK(an_pairs_add(&pairs, (double)index, 1.0) == 0);
    }
    an_pairs_sort(&pairs);
    TEST_CHECK(an_pairs_percentile(&pairs, 50.0) == 50.0);
    TEST_CHECK(an_pairs_percentile(&pairs, 95.0) == 95.0);
    TEST_CHECK(an_pairs_percentile(&pairs, 99.0) == 99.0);
    TEST_CHECK(an_pairs_percentile(&pairs, 100.0) == 100.0);
    an_pairs_free(&pairs);
    /* Weights: 10 W with weight 9, 1000 W with weight 1 -> P50 = 10, P95 = 1000. */
    TEST_CHECK(an_pairs_add(&pairs, 1000.0, 1.0) == 0);
    TEST_CHECK(an_pairs_add(&pairs, 10.0, 9.0) == 0);
    an_pairs_sort(&pairs);
    TEST_CHECK(an_pairs_percentile(&pairs, 50.0) == 10.0);
    TEST_CHECK(an_pairs_percentile(&pairs, 90.0) == 10.0);
    TEST_CHECK(an_pairs_percentile(&pairs, 95.0) == 1000.0);
    an_pairs_free(&pairs);
    TEST_CHECK(isnan(an_pairs_percentile(&pairs, 50.0)));

    /* Weighted standard deviation: {2,4,4,4,5,5,7,9} -> 2. */
    an_stat_init(&stat);
    an_stat_add(&stat, 2.0, 1.0, NAN, NAN);
    an_stat_add(&stat, 4.0, 3.0, NAN, NAN);
    an_stat_add(&stat, 5.0, 2.0, NAN, NAN);
    an_stat_add(&stat, 7.0, 1.0, NAN, NAN);
    an_stat_add(&stat, 9.0, 1.0, NAN, NAN);
    an_stat_add(&stat, NAN, 1.0, NAN, NAN); /* ignorowane */
    TEST_CHECK(near(stat.mean, 5.0, 1e-12));
    TEST_CHECK(near(an_stat_stddev(&stat), 2.0, 1e-12));
    TEST_CHECK(stat.min == 2.0 && stat.max == 9.0);

    TEST_CHECK(an_bin_index(-5.0, 50) == 0);
    TEST_CHECK(an_bin_index(49.99, 50) == 0);
    TEST_CHECK(an_bin_index(50.0, 50) == 1);
    TEST_CHECK(an_bin_index(1e9, 25) == AN_MAX_BINS - 1);
    TEST_CHECK(an_load_range_index(0.0) == 0);
    TEST_CHECK(an_load_range_index(159.9) == 0);
    TEST_CHECK(an_load_range_index(160.0) == 1);
    TEST_CHECK(an_load_range_index(800.0) == 3);
    TEST_CHECK(an_load_range_index(1280.0) == 4);
    TEST_CHECK(an_load_range_index(1600.0) == 5);
    TEST_CHECK(an_window_tolerance(1) == 1 && an_window_tolerance(10) == 1 &&
               an_window_tolerance(60) == 6);
}

/* Constant 500 W for 2 h: one bin, range 20-50 %, deviation 0. */
static void test_constant(const char *directory)
{
    char path[512];
    psud_sample_t *samples = calloc(7200u, sizeof(*samples));
    sqlite3 *database;
    an_profile_t p;
    int source;
    size_t index;

    TEST_CHECK(samples != NULL);
    (void)snprintf(path, sizeof(path), "%s/constant.db", directory);
    for (index = 0u; index < 7200u; ++index) {
        samples[index] = make(T0 + (int64_t)index, 500.0);
    }
    insert(path, samples, 7200u);
    free(samples);
    database = open_ro(path);
    for (source = AN_SOURCE_RAW; source <= AN_SOURCE_HOUR; ++source) {
        int bin;

        profile(&p, database, (an_source_t)source, T0, T0 + 7199, 50);
        TEST_CHECK(p.counts.samples == 7200 && p.counts.flagged == 0);
        TEST_CHECK(p.bin_count == 11);
        for (bin = 0; bin < 10; ++bin) {
            TEST_CHECK(p.bins[bin].weight == 0);
        }
        TEST_CHECK(p.bins[10].weight == 7200);
        TEST_CHECK(p.load_weight[2] == 7200);
        TEST_CHECK(near(p.fields[AN_POWER].mean, 500.0, 1e-9));
        TEST_CHECK(near(an_stat_stddev(&p.fields[AN_POWER]), 0.0, 1e-6));
        TEST_CHECK(an_pairs_percentile(&p.power, 99.0) == 500.0);
        TEST_CHECK(near(p.energy_wh, 1000.0, 1e-6));       /* 500 W × 2 h */
        TEST_CHECK(near(p.fields[AN_EFFICIENCY].mean, 90.0, 1e-9));
        TEST_CHECK(near(p.input_estimated.mean, 500.0 / 0.9, 1e-6));
        TEST_CHECK(near(p.losses_estimated.mean, 500.0 / 0.9 - 500.0, 1e-6));
        TEST_CHECK(p.rail_outside_weight[0] == 0);
        /* Constant temperature: correlation undefined (null), no division by 0. */
        TEST_CHECK(isnan(an_corr_value(&p.power_temperature)));
        an_profile_free(&p);
    }
    (void)sqlite3_close(database);
}

/*
 * Ramp 0..1990 W (10 W per second), every 50th sample has a hard flag
 * and 3000 W, every 7th sample has 12 V = 11.3 V (outside the ATX band).
 * Checks flag exclusion, histogram, correlation, rails and agreement of
 * aggregates with the raw source.
 */
static void test_ramp(const char *directory)
{
    char path[512];
    psud_sample_t samples[1200];
    sqlite3 *database;
    an_profile_t raw;
    an_profile_t minute;
    int64_t flagged = 0;
    int64_t outside = 0;
    size_t index;
    int field;

    (void)snprintf(path, sizeof(path), "%s/ramp.db", directory);
    for (index = 0u; index < 1200u; ++index) {
        samples[index] = make(T0 + (int64_t)index, (double)(index % 200u) * 10.0);
        if (index % 50u == 0u) {
            samples[index].telemetry.total_power_w = 3000.0;
            samples[index].quality = PSU_QUALITY_OUT_OF_RANGE;
            ++flagged;
        } else if (index % 7u == 0u) {
            samples[index].telemetry.voltage_12v = 11.3;
            ++outside;
        }
    }
    insert(path, samples, 1200u);
    database = open_ro(path);
    profile(&raw, database, AN_SOURCE_RAW, T0, T0 + 1199, 50);
    TEST_CHECK(raw.counts.samples == 1200 && raw.counts.flagged == flagged);
    TEST_CHECK(raw.fields[AN_POWER].max == 1990.0);   /* 3000 W skipped */
    TEST_CHECK(raw.fields[AN_POWER].min == 10.0);     /* 0 W is flagged (index%50) */
    TEST_CHECK(raw.bin_count == 40);                  /* 1950–2000 W */
    /* Bin 0-50 W: powers 10..40 (0 W flagged), 6 cycles x 4. */
    TEST_CHECK(raw.bins[0].weight == 24);
    TEST_CHECK(raw.rail_outside_weight[0] == outside);
    TEST_CHECK(raw.fields[AN_V12].min == 11.3);
    /* Temperature linear in power -> correlation 1. */
    TEST_CHECK(near(an_corr_value(&raw.power_temperature), 1.0, 1e-9));
    TEST_CHECK(an_corr_value(&raw.power_fan) > 0.9);
    TEST_CHECK(raw.scatter_count == (size_t)(1200 - flagged));
    {
        int64_t total = 0;
        int range;

        for (range = 0; range < AN_LOAD_RANGE_COUNT; ++range) {
            total += raw.load_weight[range];
        }
        TEST_CHECK(total == 1200 - flagged);
        TEST_CHECK(raw.load_weight[5] > 0);           /* 1600..1990 W */
    }

    /* 1 min aggregates: means, min, max and counts agree with the raw source. */
    profile(&minute, database, AN_SOURCE_MINUTE, T0, T0 + 1199, 50);
    TEST_CHECK(minute.counts.samples == raw.counts.samples);
    TEST_CHECK(minute.counts.flagged == raw.counts.flagged);
    for (field = 0; field < AN_FIELD_COUNT; ++field) {
        TEST_CHECK(near(minute.fields[field].mean, raw.fields[field].mean, 1e-9));
        TEST_CHECK(minute.fields[field].min == raw.fields[field].min);
        TEST_CHECK(minute.fields[field].max == raw.fields[field].max);
        TEST_CHECK(minute.fields[field].weight == raw.fields[field].weight);
    }
    TEST_CHECK(near(minute.energy_wh, raw.energy_wh, 1e-6));
    /* Band: a bucket with 11.3 V counts as a whole (upper estimate). */
    TEST_CHECK(minute.rail_outside_weight[0] >= raw.rail_outside_weight[0]);
    an_profile_free(&raw);
    an_profile_free(&minute);

    /* The aggregate range is aligned down to the start of a bucket. */
    profile(&minute, database, AN_SOURCE_HOUR, T0 + 1800, T0 + 1801, 50);
    TEST_CHECK(minute.counts.samples == 1200);
    an_profile_free(&minute);
    (void)sqlite3_close(database);
}

/*
 * Dynamics: 100 W, a +300 W step at t=30, a drop to 50 W at t=100, then a
 * 10 s data gap (no 1 s/10 s pairs across it), then 50 W.
 */
static void test_dynamics(const char *directory)
{
    char path[512];
    psud_sample_t samples[300];
    size_t count = 0u;
    sqlite3 *database;
    an_query_t query;
    an_dynamics_t result;
    char error[160];
    int64_t t;

    (void)snprintf(path, sizeof(path), "%s/dynamics.db", directory);
    for (t = 0; t < 200; ++t) {
        double power = t < 30 ? 100.0 : t < 100 ? 400.0 : 50.0;

        if (t >= 120 && t < 130) {
            continue; /* przerwa 10 s */
        }
        samples[count++] = make(T0 + t, power);
    }
    /* One flagged sample inside a constant stretch: skipped. */
    samples[60].telemetry.total_power_w = 3000.0;
    samples[60].quality = PSU_QUALITY_OUT_OF_RANGE;
    insert(path, samples, count);
    database = open_ro(path);
    query.database = database;
    query.source = AN_SOURCE_MINUTE; /* dynamics always read raw samples */
    query.from = T0;
    query.to = T0 + 199;
    query.has_quality = true;
    TEST_CHECK(an_dynamics_compute(&result, &query, error, sizeof(error)) == 0);
    TEST_CHECK(result.counts.samples == (int64_t)count && result.counts.flagged == 1);
    TEST_CHECK(result.windows[0].window_s == 1);
    TEST_CHECK(result.windows[0].max_rise_w == 300.0);
    TEST_CHECK(result.windows[0].max_rise_at == T0 + 30);
    TEST_CHECK(result.windows[0].max_fall_w == -350.0);
    TEST_CHECK(result.windows[0].max_fall_at == T0 + 100);
    /*
     * 1 s pairs: 189 valid samples; the first has no predecessor, t=130
     * (after the gap) has no pair within <= 2 s. The pair (59,61) across the
     * flagged sample is 2 s apart = window + tolerance, so it counts.
     */
    TEST_CHECK(result.windows[0].pairs == 187);
    TEST_CHECK(result.windows[0].abs_p50_w == 0.0);
    /* 185 zer, 300 i 350: P99 (cel 185,13) = 300. */
    TEST_CHECK(result.windows[0].abs_p99_w == 300.0);
    TEST_CHECK(result.windows[0].abs_p95_w == 0.0);
    TEST_CHECK(result.windows[1].max_rise_w == 300.0);
    TEST_CHECK(result.windows[2].max_rise_w == 300.0);
    TEST_CHECK(result.windows[2].max_fall_w == -350.0);
    TEST_CHECK(result.power.max == 400.0);
    /* 50 W × 90, 100 W × 30, 400 W × 69: P50 = 100, P95 = 400. */
    TEST_CHECK(result.power_p50 == 100.0);
    TEST_CHECK(result.power_p95 == 400.0);
    TEST_CHECK(result.power.min == 50.0);
    (void)sqlite3_close(database);
}

int main(void)
{
    char directory[] = "/tmp/psud-analytics-XXXXXX";

    TEST_CHECK(mkdtemp(directory) != NULL);
    test_helpers();
    test_constant(directory);
    test_ramp(directory);
    test_dynamics(directory);
    puts("test_analytics: OK");
    return 0;
}
