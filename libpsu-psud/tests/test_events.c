/*
 * Event engine on scenarios with synthetic time (in-memory
 * replay, no USB and no database). Every scenario must give exactly the
 * expected number of events: short peak (0), sustained excess (1,
 * with start and end), oscillation around a threshold (1, hysteresis),
 * 30 s disconnect (1 communication + 1 no_data), bad frame (1 invalid_reading),
 * unusual change (1 statistical), deduplication (cooldown) and 24 h of
 * "normal" data without a single event.
 */
#define _POSIX_C_SOURCE 200809L

#include "events.h"
#include "rules.h"
#include "test_harness.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define T0_MS INT64_C(1700000000000)
#define MAX_STORED 512u

/* The "database": events written through take/commit (upsert by id). */
static event_record_t stored[MAX_STORED];
static size_t stored_count;
static event_record_t batch[64];
static events_engine_t *engine;
static rules_config_t rules;
static int64_t now_ms;

static void persist(bool include_minor)
{
    size_t count;

    while ((count = events_take(engine, batch, 64u, include_minor)) > 0u) {
        size_t index;

        for (index = 0u; index < count; ++index) {
            size_t existing;
            bool found = false;

            for (existing = 0u; existing < stored_count; ++existing) {
                if (stored[existing].id == batch[index].id) {
                    stored[existing] = batch[index];
                    found = true;
                }
            }
            if (!found) {
                TEST_CHECK(stored_count < MAX_STORED);
                stored[stored_count++] = batch[index];
            }
        }
        events_commit(engine, count);
        include_minor = false;
    }
}

static void start(unsigned int sample_ms)
{
    stored_count = 0u;
    now_ms = T0_MS;
    events_destroy(engine);
    engine = NULL;
    TEST_CHECK(events_create(&engine, &rules, sample_ms, 1, now_ms) == 0);
}

static psu_telemetry_t normal(void)
{
    psu_telemetry_t t;

    memset(&t, 0, sizeof(t));
    t.timestamp_utc = now_ms / 1000;
    t.total_power_w = 300.0;
    t.efficiency_percent = 92.0;
    t.temperature_c = 45.0;
    t.voltage_12v = 12.05;
    t.current_12v = 24.0;
    t.voltage_5v = 5.0;
    t.current_5v = 3.0;
    t.voltage_3v3 = 3.3;
    t.current_3v3 = 2.0;
    t.fan_rpm = 600.0;
    return t;
}

/* One 1 s tick: sample, tick, write as in psud. */
static void step_sample(const psu_telemetry_t *t, uint32_t quality)
{
    now_ms += 1000;
    events_sample(engine, now_ms, t, quality);
    events_tick(engine, now_ms);
    persist(now_ms % 10000 == 0);
}

static void step_error(const char *error)
{
    now_ms += 1000;
    if (error != NULL) {
        events_read_error(engine, now_ms, error);
    }
    events_tick(engine, now_ms);
    persist(false);
}

static void run_normal(int seconds)
{
    int index;

    for (index = 0; index < seconds; ++index) {
        psu_telemetry_t t = normal();

        step_sample(&t, 0u);
    }
}

static void run_temperature(int seconds, double first, double second)
{
    int index;

    for (index = 0; index < seconds; ++index) {
        psu_telemetry_t t = normal();

        t.temperature_c = index % 2 == 0 ? first : second;
        step_sample(&t, 0u);
    }
}

static void finish(void)
{
    persist(true);
}

static size_t count_type(event_type_t type)
{
    size_t total = 0u;
    size_t index;

    for (index = 0u; index < stored_count; ++index) {
        total += stored[index].type == type ? 1u : 0u;
    }
    return total;
}

static const event_record_t *find(event_type_t type, const char *rule)
{
    size_t index;

    for (index = 0u; index < stored_count; ++index) {
        if (stored[index].type == type &&
            (rule == NULL || strcmp(stored[index].rule, rule) == 0)) {
            return &stored[index];
        }
    }
    return NULL;
}

static void dump(const char *title)
{
    size_t index;

    (void)fprintf(stderr, "-- %s: %zu events\n", title, stored_count);
    for (index = 0u; index < stored_count; ++index) {
        (void)fprintf(stderr, "  #%lld %s/%s %s %lld..%lld active=%d occ=%lld v=%g: %s\n",
                      (long long)stored[index].id, event_type_name(stored[index].type),
                      stored[index].rule, event_level_name(stored[index].level),
                      (long long)(stored[index].start_utc - T0_MS / 1000),
                      (long long)(stored[index].end_utc - T0_MS / 1000),
                      stored[index].active, (long long)stored[index].occurrences,
                      stored[index].value, stored[index].description);
    }
}

#define EXPECT_COUNT(expected, title)                                         \
    do {                                                                      \
        if (stored_count != (expected)) {                                     \
            dump(title);                                                      \
        }                                                                     \
        TEST_CHECK(stored_count == (expected));                               \
    } while (0)

static void test_short_peak(void)
{
    start(1000u);
    run_normal(60);
    run_temperature(5, 75.0, 75.0);   /* 5 s < min_duration 10 s */
    run_normal(60);
    run_temperature(9, 80.0, 80.0);
    run_normal(60);
    finish();
    EXPECT_COUNT(0u, "short peak");
}

static void test_sustained(void)
{
    const event_record_t *event;

    start(1000u);
    run_normal(60);                   /* t = 1..60 */
    run_temperature(60, 75.0, 76.0);  /* t = 61..120 */
    run_normal(60);                   /* t = 121..180 */
    finish();
    EXPECT_COUNT(1u, "sustained");
    event = find(EVENT_THRESHOLD, "temperature_high");
    TEST_CHECK(event != NULL && !event->active);
    TEST_CHECK(event->level == EVENT_LEVEL_WARNING);
    TEST_CHECK(event->start_utc == T0_MS / 1000 + 61);
    TEST_CHECK(event->end_utc == T0_MS / 1000 + 121);
    TEST_CHECK(event->value == 76.0 && event->threshold == 70.0);
    TEST_CHECK(event->occurrences == 1);
    TEST_CHECK(strcmp(event->parameter, "temperature_c") == 0);
    TEST_CHECK(strstr(event->description, "Threshold exceeded") != NULL);
    TEST_CHECK(strstr(event->description, "failure") == NULL);
}

static void test_oscillation(void)
{
    const event_record_t *event;

    start(1000u);
    run_normal(60);
    /* Around the threshold 70 (inside hysteresis 3): one event, no flicker. */
    run_temperature(120, 69.0, 71.0);
    /* Around the exit threshold 67: the event lasts until it stays below. */
    run_temperature(60, 66.5, 68.0);
    run_normal(60);
    finish();
    EXPECT_COUNT(1u, "oscillation");
    event = find(EVENT_THRESHOLD, "temperature_high");
    TEST_CHECK(event != NULL && !event->active && event->occurrences == 1);
    TEST_CHECK(event->start_utc == T0_MS / 1000 + 62);       /* pierwsze 71 */
    TEST_CHECK(event->end_utc == T0_MS / 1000 + 241);        /* constant 45 */

    /* Oscillation across the whole hysteresis band (66 <-> 71) never meets min_duration. */
    start(1000u);
    run_normal(60);
    run_temperature(120, 66.0, 71.0);
    run_normal(60);
    finish();
    EXPECT_COUNT(0u, "oscillation across band");
}

static void test_critical(void)
{
    const event_record_t *event;

    start(1000u);
    run_normal(30);
    run_temperature(15, 75.0, 75.0);
    run_temperature(30, 90.0, 90.0);
    run_normal(30);
    finish();
    EXPECT_COUNT(1u, "critical");
    event = find(EVENT_THRESHOLD, "temperature_high");
    TEST_CHECK(event->level == EVENT_LEVEL_CRITICAL);
    TEST_CHECK(event->threshold == 85.0 && event->value == 90.0);
    TEST_CHECK(event->start_utc == T0_MS / 1000 + 31);
}

static void test_low_voltage(void)
{
    const event_record_t *event;
    int index;

    start(1000u);
    run_normal(30);
    for (index = 0; index < 20; ++index) {
        psu_telemetry_t t = normal();

        t.voltage_12v = 11.30;
        step_sample(&t, 0u);
    }
    run_normal(30);
    finish();
    /* 11.30 V: the voltage_12v_low threshold and an unusual change (different
     * causes, separate types). The median window needs 150 s, so there is no
     * statistical event here. */
    EXPECT_COUNT(1u, "low voltage");
    event = find(EVENT_THRESHOLD, "voltage_12v_low");
    TEST_CHECK(event != NULL && event->value == 11.30 && event->threshold == 11.40);
}

static void test_disconnect_30s(void)
{
    const event_record_t *communication;
    const event_record_t *no_data;
    int second;

    start(1000u);
    run_normal(60);                   /* last sample: t = 60 */
    /* 30 s disconnect: errors on reopen attempts with delays of
     * 1, 2, 4, 8, 16 s (as in psud), a tick every second. */
    for (second = 1; second <= 30; ++second) {
        bool attempt = second == 1 || second == 2 || second == 4 || second == 8 ||
                       second == 16;

        step_error(attempt ? (second == 1 ? "PSU disconnected" : "PSU not found") : NULL);
    }
    run_normal(60);                   /* first sample after the return: t = 91 */
    finish();
    EXPECT_COUNT(2u, "disconnect 30 s");
    TEST_CHECK(count_type(EVENT_COMMUNICATION) == 1u);
    TEST_CHECK(count_type(EVENT_NO_DATA) == 1u);
    communication = find(EVENT_COMMUNICATION, NULL);
    no_data = find(EVENT_NO_DATA, NULL);
    TEST_CHECK(!communication->active && !no_data->active);
    TEST_CHECK(communication->start_utc == T0_MS / 1000 + 61);
    TEST_CHECK(communication->end_utc == T0_MS / 1000 + 91);
    TEST_CHECK(communication->value == 5.0);
    TEST_CHECK(strstr(communication->description, "PSU not found") != NULL);
    TEST_CHECK(no_data->start_utc == T0_MS / 1000 + 60);
    TEST_CHECK(no_data->end_utc == T0_MS / 1000 + 91);
    TEST_CHECK(no_data->value == 31.0);
    TEST_CHECK(no_data->level == EVENT_LEVEL_WARNING);
    /* Thresholds do not react to the gap. */
    TEST_CHECK(count_type(EVENT_THRESHOLD) == 0u);

    /* A single timeout without a data gap: communication only. */
    start(1000u);
    run_normal(10);
    events_read_error(engine, now_ms + 500, "USB transfer timed out");
    run_normal(10);
    finish();
    EXPECT_COUNT(1u, "single timeout");
    TEST_CHECK(count_type(EVENT_COMMUNICATION) == 1u);
}

static void test_invalid_reading(void)
{
    const event_record_t *event;
    uint32_t quality = PSU_QUALITY_OUT_OF_RANGE |
                       ((uint32_t)PSU_FIELD_TOTAL_POWER << PSU_QUALITY_FIELD_SHIFT);
    int index;

    start(1000u);
    run_normal(30);
    /* 10 consecutive bad frames (P = 5000 W, hard flag): one invalid_reading
     * event, and the power_high threshold does not see these values. */
    for (index = 0; index < 10; ++index) {
        psu_telemetry_t t = normal();

        t.total_power_w = 5000.0;
        step_sample(&t, quality);
    }
    run_normal(5);
    /* Another series within the cooldown: the same event. */
    for (index = 0; index < 3; ++index) {
        psu_telemetry_t t = normal();

        t.total_power_w = 5000.0;
        step_sample(&t, quality);
    }
    run_normal(60);
    finish();
    EXPECT_COUNT(1u, "invalid reading");
    event = find(EVENT_INVALID_READING, NULL);
    TEST_CHECK(event != NULL && !event->active);
    TEST_CHECK(event->value == 13.0);
    TEST_CHECK(event->start_utc == T0_MS / 1000 + 31);
    TEST_CHECK(event->end_utc == T0_MS / 1000 + 48);
    TEST_CHECK(strstr(event->description, "total_power_w") != NULL);
    TEST_CHECK(strstr(event->description, "Reading anomaly") != NULL);

    /* A consistency warning (IMPLAUSIBLE, not hard) is not an
     * invalid_reading event. */
    start(1000u);
    for (index = 0; index < 30; ++index) {
        psu_telemetry_t t = normal();

        step_sample(&t, PSU_QUALITY_IMPLAUSIBLE);
    }
    finish();
    EXPECT_COUNT(0u, "implausible");
}

static void test_statistical(void)
{
    const event_record_t *event;
    int index;

    start(1000u);
    /* 10 min with a little noise, then a 0.35 V step on 12 V for 20 s. */
    for (index = 0; index < 600; ++index) {
        psu_telemetry_t t = normal();

        t.voltage_12v = 12.05 + (index % 3 - 1) * 0.01;
        step_sample(&t, 0u);
    }
    for (index = 0; index < 20; ++index) {
        psu_telemetry_t t = normal();

        t.voltage_12v = 11.70;
        step_sample(&t, 0u);
    }
    run_normal(120);
    finish();
    EXPECT_COUNT(1u, "statistical");
    event = find(EVENT_STATISTICAL, "voltage_12v_jump");
    TEST_CHECK(event != NULL && !event->active);
    TEST_CHECK(event->level == EVENT_LEVEL_INFO);
    TEST_CHECK(event->start_utc == T0_MS / 1000 + 601);
    TEST_CHECK(event->end_utc == T0_MS / 1000 + 621);
    TEST_CHECK(fabs(event->value - 11.70) < 1e-9);
    TEST_CHECK(fabs(event->threshold - 12.05) < 0.011);
    TEST_CHECK(strstr(event->description, "Unusual change") != NULL);

    /* Warm-up: a step in the first minutes (window < half) - no event. */
    start(1000u);
    run_normal(60);
    for (index = 0; index < 20; ++index) {
        psu_telemetry_t t = normal();

        t.voltage_12v = 11.70;
        step_sample(&t, 0u);
    }
    run_normal(60);
    finish();
    EXPECT_COUNT(0u, "statistical warm-up");
}

static void test_cooldown(void)
{
    const event_record_t *event;

    start(1000u);
    run_normal(30);
    run_temperature(30, 75.0, 75.0);
    run_normal(60);
    run_temperature(30, 77.0, 77.0);
    run_normal(60);
    finish();
    EXPECT_COUNT(1u, "cooldown merge");
    event = find(EVENT_THRESHOLD, "temperature_high");
    TEST_CHECK(event->occurrences == 2 && event->value == 77.0);
    TEST_CHECK(event->start_utc == T0_MS / 1000 + 31);
    TEST_CHECK(event->end_utc == T0_MS / 1000 + 151);

    /* After the cooldown (300 s) - a new event. */
    run_normal(400);
    run_temperature(30, 75.0, 75.0);
    run_normal(30);
    finish();
    /* A new threshold event; the same sudden 45 -> 75 C step after the median
     * window warmed up is also an unusual change (separate type and cause). */
    EXPECT_COUNT(3u, "after cooldown");
    TEST_CHECK(count_type(EVENT_THRESHOLD) == 2u);
    TEST_CHECK(count_type(EVENT_STATISTICAL) == 1u);
}

/* Prosty deterministyczny generator (xorshift). */
static uint32_t random_state = 12345u;

static double random_unit(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return (double)random_state / 4294967296.0;
}

static void test_normal_24h(void)
{
    double temperature = 38.0;
    double load = 100.0;
    int segment_left = 0;
    bool gaming = false;
    int second;

    start(1000u);
    for (second = 0; second < 86400; ++second) {
        psu_telemetry_t t = normal();
        double power;

        if (segment_left-- <= 0) {
            /* Idle for 5-60 min or load for 10-120 min. */
            gaming = !gaming && random_unit() < 0.6;
            segment_left = gaming ? 600 + (int)(random_unit() * 6600) :
                                    300 + (int)(random_unit() * 3300);
            load = gaming ? 400.0 + random_unit() * 350.0 : 80.0 + random_unit() * 70.0;
        }
        power = load + (random_unit() - 0.5) * (gaming ? 160.0 : 20.0);
        if (gaming && random_unit() < 0.01) {
            power += 300.0;   /* short peaks */
        }
        /* Temperature: thermal inertia (time constant about 5 min). */
        temperature += (32.0 + power * 0.03 - temperature) / 300.0;
        t.total_power_w = power;
        t.temperature_c = round(temperature * 10.0) / 10.0;
        t.voltage_12v = round((12.10 - power * 0.00008 +
                               (random_unit() - 0.5) * 0.02) * 100.0) / 100.0;
        t.current_12v = power / t.voltage_12v;
        t.fan_rpm = temperature < 45.0 ? 0.0 : 400.0 + (temperature - 45.0) * 40.0;
        t.efficiency_percent = 88.0 + power / 200.0;
        step_sample(&t, 0u);
    }
    finish();
    EXPECT_COUNT(0u, "24 h normal");
}

static void test_service_and_shutdown(void)
{
    const event_record_t *event;
    size_t index;

    start(1000u);
    events_service(engine, now_ms, "service_start", EVENT_LEVEL_INFO, "psud started");
    events_offline_gap(engine, now_ms - 600000, now_ms, "No data while psud was not running");
    /* A gap shorter than the threshold: no event. */
    events_offline_gap(engine, now_ms - 2000, now_ms, "short");
    run_normal(10);
    run_temperature(20, 80.0, 80.0);
    TEST_CHECK(events_active_count(engine, -1) == 1u);
    TEST_CHECK(events_active_count(engine, EVENT_LEVEL_WARNING) == 1u);
    TEST_CHECK(events_active_count(engine, EVENT_LEVEL_CRITICAL) == 0u);
    events_shutdown(engine, now_ms);
    events_service(engine, now_ms, "service_stop", EVENT_LEVEL_INFO, "psud stopped");
    finish();
    EXPECT_COUNT(4u, "service");
    TEST_CHECK(events_active_count(engine, -1) == 0u);
    for (index = 0u; index < stored_count; ++index) {
        TEST_CHECK(!stored[index].active);
    }
    event = find(EVENT_SERVICE, "service_start");
    TEST_CHECK(event != NULL && event->id == 1 && event->start_utc == event->end_utc);
    event = find(EVENT_NO_DATA, NULL);
    TEST_CHECK(event != NULL && event->level == EVENT_LEVEL_INFO && event->value == 600.0);
    event = find(EVENT_THRESHOLD, NULL);
    TEST_CHECK(event != NULL && event->end_utc == now_ms / 1000);
    TEST_CHECK(strstr(event->description, "[ended by psud stop]") != NULL);
    TEST_CHECK(find(EVENT_SERVICE, "service_stop")->id == 4);

    /* Detection disabled: nothing is created. */
    rules.enabled = false;
    start(1000u);
    events_service(engine, now_ms, "service_start", EVENT_LEVEL_INFO, "x");
    run_temperature(60, 90.0, 90.0);
    step_error("x");
    finish();
    EXPECT_COUNT(0u, "disabled");
    rules_defaults(&rules);
}

static void test_outbox(void)
{
    size_t count;

    start(200u);
    /* A gap at 200 ms: the min_gap threshold is 3 s (not 0.6 s). */
    events_sample(engine, now_ms + 200, &(psu_telemetry_t){.temperature_c = 45.0,
                  .voltage_12v = 12.0}, 0u);
    events_tick(engine, now_ms + 3000);
    TEST_CHECK(events_pending(engine) == 0u);
    events_tick(engine, now_ms + 3300);
    TEST_CHECK(events_pending(engine) == 1u);
    /* Without a commit the change stays queued (write error). */
    count = events_take(engine, batch, 64u, false);
    TEST_CHECK(count == 1u && batch[0].active && batch[0].type == EVENT_NO_DATA);
    TEST_CHECK(events_pending(engine) == 1u);
    events_commit(engine, count);
    TEST_CHECK(events_pending(engine) == 0u);
    /* A value of an active event (minor) is written only with
     * include_minor. */
    events_tick(engine, now_ms + 10000);
    TEST_CHECK(events_take(engine, batch, 64u, false) == 0u);
    count = events_take(engine, batch, 64u, true);
    TEST_CHECK(count == 1u && batch[0].value == 9.0);
    events_commit(engine, count);
    /* Resuming within the cooldown does not change the id. */
    events_sample(engine, now_ms + 11000, &(psu_telemetry_t){.temperature_c = 45.0,
                  .voltage_12v = 12.0}, 0u);
    events_tick(engine, now_ms + 20000);
    count = events_take(engine, batch, 64u, true);
    TEST_CHECK(count == 1u && batch[0].id == 1 && batch[0].active &&
               batch[0].occurrences == 2);
    events_commit(engine, count);
    TEST_CHECK(events_dropped(engine) == 0u);
}

int main(void)
{
    rules_defaults(&rules);
    test_short_peak();
    test_sustained();
    test_oscillation();
    test_critical();
    test_low_voltage();
    test_disconnect_30s();
    test_invalid_reading();
    test_statistical();
    test_cooldown();
    test_normal_24h();
    test_service_and_shutdown();
    test_outbox();
    events_destroy(engine);
    (void)printf("test_events: OK\n");
    return 0;
}
