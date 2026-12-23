#ifndef PSUD_STATS_H
#define PSUD_STATS_H

/*
 * psud runtime counters. Collected in the main thread; written to the
 * journal (syslog) when a connection is restored and on shutdown, and
 * exposed by the API (/api/v1/health, /diagnostics).
 */

#include "psu.h"

#include <stdint.h>

typedef struct {
    uint64_t reads_ok;
    uint64_t timeouts;
    uint64_t protocol_errors;
    uint64_t naks;
    uint64_t disconnects;
    uint64_t other_errors;
    uint64_t init_failures;
    uint64_t reconnects;
    uint64_t retries;
    uint64_t drained_frames;
    uint64_t flagged_samples;
    uint64_t hard_flagged_samples;
    uint64_t ring_overwrites;
    uint64_t early_flushes;
    uint64_t flush_failures;
    int64_t last_success_utc;
    int last_error;
} psud_stats_t;

void stats_record_read(psud_stats_t *stats, int result,
                       const psu_reading_t *reading);
/* Writes the counters to the journal with the given syslog priority. */
void stats_log(const psud_stats_t *stats, int priority, const char *prefix);

#endif
