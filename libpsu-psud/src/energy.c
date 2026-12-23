#include "energy.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>

static int valid_reported_power(double power_w)
{
    return isfinite(power_w) && power_w >= 0.0;
}

static int valid_efficiency(double efficiency_percent)
{
    return isfinite(efficiency_percent) &&
           efficiency_percent > 0.0 && efficiency_percent <= 100.0;
}

static double interpolate(double start, double end, double fraction)
{
    return start + (end - start) * fraction;
}

int energy_integrate_pair(const psu_telemetry_t *previous,
                          const psu_telemetry_t *current,
                          unsigned int maximum_gap_seconds,
                          energy_minute_callback_t callback,
                          void *user_data)
{
    int64_t cursor;
    int64_t duration;
    double previous_input_w = 0.0;
    double current_input_w = 0.0;
    int input_valid;

    if (previous == NULL || current == NULL || callback == NULL ||
        maximum_gap_seconds == 0u) {
        return ENERGY_PAIR_ERROR;
    }

    duration = current->timestamp_utc - previous->timestamp_utc;
    if (previous->timestamp_utc < 0 || duration <= 0 ||
        duration > (int64_t)maximum_gap_seconds ||
        !valid_reported_power(previous->total_power_w) ||
        !valid_reported_power(current->total_power_w)) {
        return ENERGY_PAIR_SKIPPED;
    }

    input_valid = valid_efficiency(previous->efficiency_percent) &&
                  valid_efficiency(current->efficiency_percent);
    if (input_valid != 0) {
        previous_input_w = previous->total_power_w * 100.0 /
                           previous->efficiency_percent;
        current_input_w = current->total_power_w * 100.0 /
                          current->efficiency_percent;
        if (!isfinite(previous_input_w) || !isfinite(current_input_w)) {
            input_valid = 0;
        }
    }

    cursor = previous->timestamp_utc;
    while (cursor < current->timestamp_utc) {
        energy_minute_delta_t delta;
        int64_t minute_start = (cursor / 60) * 60;
        int64_t minute_end = minute_start + 60;
        int64_t part_end = current->timestamp_utc < minute_end ?
                           current->timestamp_utc : minute_end;
        double start_fraction =
            (double)(cursor - previous->timestamp_utc) / (double)duration;
        double end_fraction =
            (double)(part_end - previous->timestamp_utc) / (double)duration;
        double part_seconds = (double)(part_end - cursor);
        double power_start = interpolate(previous->total_power_w,
                                         current->total_power_w,
                                         start_fraction);
        double power_end = interpolate(previous->total_power_w,
                                       current->total_power_w,
                                       end_fraction);

        delta.minute_start_utc = minute_start;
        delta.reported_energy_wh =
            (power_start + power_end) * 0.5 * part_seconds / 3600.0;
        delta.reported_coverage_seconds = part_seconds;
        delta.estimated_input_energy_wh = 0.0;
        delta.input_coverage_seconds = 0.0;
        delta.segment_count = 1u;

        if (input_valid != 0) {
            double input_start = interpolate(previous_input_w, current_input_w,
                                             start_fraction);
            double input_end = interpolate(previous_input_w, current_input_w,
                                           end_fraction);
            delta.estimated_input_energy_wh =
                (input_start + input_end) * 0.5 * part_seconds / 3600.0;
            delta.input_coverage_seconds = part_seconds;
        }

        if (callback(&delta, user_data) != 0) {
            return ENERGY_PAIR_ERROR;
        }
        cursor = part_end;
    }
    return ENERGY_PAIR_INTEGRATED;
}
