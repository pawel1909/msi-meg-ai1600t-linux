#include "energy.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    energy_minute_delta_t buckets[4];
    size_t count;
} collector_t;

static int collect_delta(const energy_minute_delta_t *delta, void *user_data)
{
    collector_t *collector = user_data;

    if (collector == NULL || delta == NULL ||
        collector->count >= sizeof(collector->buckets) /
                            sizeof(collector->buckets[0])) {
        return -1;
    }
    collector->buckets[collector->count] = *delta;
    ++collector->count;
    return 0;
}

static int near(double left, double right)
{
    return fabs(left - right) < 0.000001;
}

static psu_telemetry_t sample(int64_t timestamp, double power,
                              double efficiency)
{
    psu_telemetry_t result;

    memset(&result, 0, sizeof(result));
    result.timestamp_utc = timestamp;
    result.total_power_w = power;
    result.efficiency_percent = efficiency;
    return result;
}

static int test_constant_power(void)
{
    psu_telemetry_t previous = sample(120, 1000.0, 80.0);
    psu_telemetry_t current = sample(121, 1000.0, 80.0);
    collector_t collector;
    int result;

    memset(&collector, 0, sizeof(collector));
    result = energy_integrate_pair(&previous, &current,
                                   ENERGY_MAX_GAP_SECONDS,
                                   collect_delta, &collector);
    return result == ENERGY_PAIR_INTEGRATED && collector.count == 1u &&
           near(collector.buckets[0].reported_energy_wh, 1000.0 / 3600.0) &&
           near(collector.buckets[0].estimated_input_energy_wh,
                1250.0 / 3600.0) &&
           near(collector.buckets[0].reported_coverage_seconds, 1.0);
}

static int test_minute_boundary(void)
{
    psu_telemetry_t previous = sample(179, 100.0, 100.0);
    psu_telemetry_t current = sample(181, 300.0, 100.0);
    collector_t collector;
    int result;

    memset(&collector, 0, sizeof(collector));
    result = energy_integrate_pair(&previous, &current,
                                   ENERGY_MAX_GAP_SECONDS,
                                   collect_delta, &collector);
    return result == ENERGY_PAIR_INTEGRATED && collector.count == 2u &&
           collector.buckets[0].minute_start_utc == 120 &&
           collector.buckets[1].minute_start_utc == 180 &&
           near(collector.buckets[0].reported_energy_wh, 150.0 / 3600.0) &&
           near(collector.buckets[1].reported_energy_wh, 250.0 / 3600.0);
}

static int test_gap_is_skipped(void)
{
    psu_telemetry_t previous = sample(100, 500.0, 90.0);
    psu_telemetry_t current = sample(110, 500.0, 90.0);
    collector_t collector;
    int result;

    memset(&collector, 0, sizeof(collector));
    result = energy_integrate_pair(&previous, &current,
                                   ENERGY_MAX_GAP_SECONDS,
                                   collect_delta, &collector);
    return result == ENERGY_PAIR_SKIPPED && collector.count == 0u;
}

static int test_invalid_efficiency(void)
{
    psu_telemetry_t previous = sample(200, 400.0, 0.0);
    psu_telemetry_t current = sample(201, 400.0, 0.0);
    collector_t collector;
    int result;

    memset(&collector, 0, sizeof(collector));
    result = energy_integrate_pair(&previous, &current,
                                   ENERGY_MAX_GAP_SECONDS,
                                   collect_delta, &collector);
    return result == ENERGY_PAIR_INTEGRATED && collector.count == 1u &&
           collector.buckets[0].reported_energy_wh > 0.0 &&
           collector.buckets[0].estimated_input_energy_wh == 0.0 &&
           collector.buckets[0].input_coverage_seconds == 0.0;
}

int main(void)
{
    if (!test_constant_power() || !test_minute_boundary() ||
        !test_gap_is_skipped() || !test_invalid_efficiency()) {
        (void)fprintf(stderr, "energy tests failed\n");
        return 1;
    }
    (void)printf("energy tests passed\n");
    return 0;
}
