#ifndef PSUD_ENERGY_H
#define PSUD_ENERGY_H

#include "psu.h"

#include <stdint.h>

#define ENERGY_MAX_GAP_SECONDS 5u

typedef struct {
    int64_t minute_start_utc;
    double reported_energy_wh;
    double estimated_input_energy_wh;
    double reported_coverage_seconds;
    double input_coverage_seconds;
    unsigned int segment_count;
} energy_minute_delta_t;

typedef int (*energy_minute_callback_t)(
    const energy_minute_delta_t *delta, void *user_data);

enum {
    ENERGY_PAIR_ERROR = -1,
    ENERGY_PAIR_SKIPPED = 0,
    ENERGY_PAIR_INTEGRATED = 1
};

int energy_integrate_pair(const psu_telemetry_t *previous,
                          const psu_telemetry_t *current,
                          unsigned int maximum_gap_seconds,
                          energy_minute_callback_t callback,
                          void *user_data);

#endif
