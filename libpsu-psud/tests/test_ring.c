/* Sample buffer, early flush threshold, safe flush interval. */
#include "ring.h"
#include "test_harness.h"

#include <stdio.h>
#include <string.h>

static sample_ring_t ring;

int main(void)
{
    psud_sample_t sample;
    size_t index;
    unsigned int overwrites = 0u;

    memset(&ring, 0, sizeof(ring));
    memset(&sample, 0, sizeof(sample));
    for (index = 0u; index < RING_CAPACITY; ++index) {
        sample.telemetry.timestamp_utc = (int64_t)index;
        TEST_CHECK(!ring_push(&ring, &sample));
        if (index + 1u < RING_CAPACITY * 3u / 4u) {
            TEST_CHECK(!ring_needs_early_flush(&ring));
        }
    }
    TEST_CHECK(ring.count == RING_CAPACITY);
    TEST_CHECK(ring_needs_early_flush(&ring));
    /* 75% threshold: exactly from 3072 samples. */
    {
        static sample_ring_t partial;

        memset(&partial, 0, sizeof(partial));
        partial.count = RING_CAPACITY * 3u / 4u - 1u;
        TEST_CHECK(!ring_needs_early_flush(&partial));
        partial.count += 1u;
        TEST_CHECK(ring_needs_early_flush(&partial));
    }
    /* Overflow overwrites the oldest and is reported. */
    for (index = 0u; index < 10u; ++index) {
        sample.telemetry.timestamp_utc = (int64_t)(RING_CAPACITY + index);
        if (ring_push(&ring, &sample)) {
            ++overwrites;
        }
    }
    TEST_CHECK(overwrites == 10u);
    TEST_CHECK(ring.count == RING_CAPACITY);
    TEST_CHECK(ring.records[ring.head].telemetry.timestamp_utc == 10);
    ring_clear(&ring);
    TEST_CHECK(ring.count == 0u && ring.head == 0u);

    /* Default 1000 ms / 60 s: unchanged. */
    TEST_CHECK(ring_safe_flush_seconds(1000u, 60u) == 60u);
    TEST_CHECK(ring_safe_flush_seconds(1000u, 3600u) == 2048u);
    /* 100 ms: the buffer lasts 409.6 s, safely 204 s. */
    TEST_CHECK(ring_safe_flush_seconds(100u, 3600u) == 204u);
    TEST_CHECK(ring_safe_flush_seconds(100u, 60u) == 60u);
    TEST_CHECK(ring_safe_flush_seconds(60000u, 3600u) == 3600u);
    (void)puts("test_ring: OK");
    return 0;
}
