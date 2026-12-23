#include "ring.h"

bool ring_push(sample_ring_t *ring, const psud_sample_t *sample)
{
    if (ring->count == RING_CAPACITY) {
        ring->records[ring->head] = *sample;
        ring->head = (ring->head + 1u) % RING_CAPACITY;
        return true;
    }
    ring->records[(ring->head + ring->count) % RING_CAPACITY] = *sample;
    ++ring->count;
    return false;
}

void ring_clear(sample_ring_t *ring)
{
    ring->head = 0u;
    ring->count = 0u;
}

bool ring_needs_early_flush(const sample_ring_t *ring)
{
    return ring->count * 100u >= (size_t)RING_CAPACITY * RING_EARLY_FLUSH_PERCENT;
}

unsigned int ring_safe_flush_seconds(unsigned int sample_ms,
                                     unsigned int flush_seconds)
{
    unsigned long long fill_ms;
    unsigned long long safe_seconds;

    if (sample_ms == 0u) {
        return flush_seconds;
    }
    fill_ms = (unsigned long long)RING_CAPACITY * sample_ms;
    safe_seconds = fill_ms / 2000ull;
    if (safe_seconds < 1ull) {
        safe_seconds = 1ull;
    }
    return (unsigned long long)flush_seconds <= safe_seconds ?
           flush_seconds : (unsigned int)safe_seconds;
}
