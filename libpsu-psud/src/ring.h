#ifndef PSUD_RING_H
#define PSUD_RING_H

/*
 * RAM buffer for samples between SQLite flushes.
 * Capacity: 4096 samples.
 */

#include "psu.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RING_CAPACITY 4096u
/* Flush early when the buffer is 75% full. */
#define RING_EARLY_FLUSH_PERCENT 75u

typedef struct {
    psu_telemetry_t telemetry;
    uint32_t quality;
} psud_sample_t;

typedef struct {
    psud_sample_t records[RING_CAPACITY];
    size_t head;
    size_t count;
} sample_ring_t;

/* Returns true when the oldest sample was overwritten (the buffer was full). */
bool ring_push(sample_ring_t *ring, const psud_sample_t *sample);
void ring_clear(sample_ring_t *ring);
bool ring_needs_early_flush(const sample_ring_t *ring);

/*
 * Longest safe flush interval: half the time it takes to fill the buffer
 * (margin for a failed write). Returns flush_seconds when it is
 * safe, or a shortened interval (at least 1 s).
 */
unsigned int ring_safe_flush_seconds(unsigned int sample_ms,
                                     unsigned int flush_seconds);

#endif
