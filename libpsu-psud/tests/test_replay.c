/*
 * Simulation transport and read resilience (timeout, late response,
 * NAK, bad frame, disconnect) plus the drain and retry options.
 * Linked statically with the libpsu objects.
 */
#define _POSIX_C_SOURCE 200809L

#include "psu.h"
#include "psu_internal.h"
#include "test_harness.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static char scenario_path[64];

static psu_replay_t *load(const char *text)
{
    psu_replay_t *replay = NULL;
    char error[128];
    FILE *file;
    int fd;

    (void)snprintf(scenario_path, sizeof(scenario_path), "/tmp/psu-replay-XXXXXX");
    fd = mkstemp(scenario_path);
    TEST_CHECK(fd >= 0);
    file = fdopen(fd, "w");
    TEST_CHECK(file != NULL);
    TEST_CHECK(fputs(text, file) >= 0);
    TEST_CHECK(fclose(file) == 0);
    if (psu_replay_open(&replay, scenario_path, error, sizeof(error)) != PSU_OK) {
        (void)fprintf(stderr, "replay: %s\n", error);
        replay = NULL;
    }
    (void)unlink(scenario_path);
    return replay;
}

static psu_device_t *open_device(psu_replay_t *replay, unsigned int flags)
{
    psu_device_t *device = NULL;
    psu_options_t options = psu_default_options();

    options.flags = flags;
    options.replay = replay;
    TEST_CHECK(psu_init_ex(&device, NULL, &options) == PSU_OK);
    return device;
}

static void sleep_ms(long milliseconds)
{
    struct timespec delay;

    delay.tv_sec = milliseconds / 1000;
    delay.tv_nsec = (milliseconds % 1000) * 1000000L;
    (void)nanosleep(&delay, NULL);
}

static void test_parse_errors(void)
{
    psu_replay_t *replay = NULL;
    char error[128];

    TEST_CHECK(load("# just a comment\n") == NULL);
    TEST_CHECK(load("frame 51 e0 zz\n") == NULL);
    TEST_CHECK(load("values P=abc\n") == NULL);
    TEST_CHECK(load("values X=1\n") == NULL);
    TEST_CHECK(load("unknown\n") == NULL);
    TEST_CHECK(load("repeat 3\n") == NULL);
    TEST_CHECK(load("disconnect 0\n") == NULL);
    TEST_CHECK(psu_replay_open(&replay, "/nonexistent/psu-scenario", error,
                               sizeof(error)) == PSU_ERR_IO);
}

static void test_basic_and_handshake(void)
{
    psu_replay_t *replay = load(
        "handshake fa 51 41 42 43\n"
        "values P=412 EFF=92 T=40 V12=12.05 I12=30 FAN=800\n"
        "frame 51e0 0003 0000\n");
    psu_device_t *device;
    psu_reading_t reading;
    uint8_t handshake[PSU_FRAME_LENGTH];

    TEST_CHECK(replay != NULL);
    device = open_device(replay, 0u);
    TEST_CHECK(psu_get_handshake_frame(device, handshake) == PSU_OK);
    TEST_CHECK(handshake[0] == 0xfau && handshake[1] == 0x51u &&
               handshake[2] == 'A' && handshake[4] == 'C' && handshake[5] == 0u);

    TEST_CHECK(psu_read_ex(device, &reading) == PSU_OK);
    TEST_CHECK(reading.quality == PSU_QUALITY_OK);
    TEST_CHECK(reading.frame_length == PSU_FRAME_LENGTH);
    TEST_CHECK(reading.attempts == 1u);
    TEST_CHECK(fabs(reading.telemetry.total_power_w - 412.0) < 0.5);
    TEST_CHECK(reading.telemetry.timestamp_utc > 0);
    /* Second frame: all zeros except 12 V -> hard errors (e.g. 5 V = 0). */
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_OK);
    TEST_CHECK((reading.quality & PSU_QUALITY_OUT_OF_RANGE) != 0u);
    /* After the last step the replay returns to the beginning. */
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_OK);
    TEST_CHECK(fabs(reading.telemetry.fan_rpm - 800.0) < 1.0);
    psu_close(device);
    psu_replay_close(replay);
}

static void test_errors_default(void)
{
    psu_replay_t *replay = load(
        "values P=100\n"
        "timeout\n"
        "nak\n"
        "garbage\n"
        "values P=200\n");
    psu_device_t *device;
    psu_reading_t reading;
    psu_telemetry_t telemetry;

    TEST_CHECK(replay != NULL);
    device = open_device(replay, 0u);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_OK);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_ERR_TIMEOUT);
    TEST_CHECK(reading.frame_length == 0u);
    TEST_CHECK(reading.quality == PSU_QUALITY_PROTOCOL_ERROR);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_ERR_NAK);
    TEST_CHECK(reading.frame_length == PSU_FRAME_LENGTH && reading.frame[2] == 0xfeu);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_ERR_PROTOCOL);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_OK);
    TEST_CHECK(fabs(reading.telemetry.total_power_w - 200.0) < 0.5);
    psu_close(device);

    /* psu_read() keeps the 1.2.0 behaviour: a NAK is a "valid" frame. */
    device = open_device(replay, 0u);
    TEST_CHECK(psu_read(device, &telemetry) == PSU_OK);          /* P=100 */
    TEST_CHECK(psu_read(device, &telemetry) == PSU_ERR_TIMEOUT);
    TEST_CHECK(psu_read(device, &telemetry) == PSU_OK);          /* nak */
    TEST_CHECK(telemetry.total_power_w == 0.0 && telemetry.voltage_12v != 0.0);
    TEST_CHECK(psu_read(device, &telemetry) == PSU_ERR_PROTOCOL);
    psu_close(device);
    psu_replay_close(replay);
}

static void test_late_response(void)
{
    psu_replay_t *replay = load(
        "values P=100\n"
        "late\n"
        "values P=300\n"
        "values P=400\n");
    psu_device_t *device;
    psu_device_t *second = NULL;
    psu_reading_t reading;
    psu_options_t options = psu_default_options();

    TEST_CHECK(replay != NULL);
    /* Without options (1.2.0): after a timeout the late frame stays in the IN
     * queue, and the handshake after reconnecting gets it instead of FA 51. */
    device = open_device(replay, 0u);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_OK);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_ERR_TIMEOUT);
    psu_close(device);
    options.replay = replay;
    TEST_CHECK(psu_init_ex(&second, NULL, &options) == PSU_ERR_PROTOCOL);
    TEST_CHECK(second == NULL);
    /* The next connection attempt succeeds (the queue has moved on). */
    device = open_device(replay, 0u);
    psu_close(device);
    psu_replay_close(replay);

    /* With drain and retry: timeout -> late frame drained -> success. */
    replay = load(
        "values P=100\n"
        "late\n"
        "values P=300\n"
        "values P=400\n");
    TEST_CHECK(replay != NULL);
    device = open_device(replay, PSU_OPT_DRAIN_STALE_INPUT | PSU_OPT_RETRY_ONCE);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_OK);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_OK);
    TEST_CHECK(reading.attempts == 2u);
    TEST_CHECK(reading.drained_frames == 1u);
    TEST_CHECK(fabs(reading.telemetry.total_power_w - 300.0) < 0.5);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_OK);
    TEST_CHECK(fabs(reading.telemetry.total_power_w - 400.0) < 0.5);
    psu_close(device);
    psu_replay_close(replay);
}

static void test_retry_nak(void)
{
    psu_replay_t *replay = load("nak\nvalues P=250\ntimeout\ntimeout\nvalues P=260\n");
    psu_device_t *device;
    psu_reading_t reading;

    TEST_CHECK(replay != NULL);
    device = open_device(replay, PSU_OPT_RETRY_ONCE);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_OK);
    TEST_CHECK(reading.attempts == 2u);
    TEST_CHECK(fabs(reading.telemetry.total_power_w - 250.0) < 0.5);
    /* Two timeouts in a row: one retry is not enough. */
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_ERR_TIMEOUT);
    TEST_CHECK(reading.attempts == 2u);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_OK);
    psu_close(device);
    psu_replay_close(replay);
}

static void test_disconnect(void)
{
    psu_replay_t *replay = load("values P=100\ndisconnect 300\nvalues P=120\n");
    psu_device_t *device;
    psu_device_t *second = NULL;
    psu_reading_t reading;
    psu_options_t options = psu_default_options();

    TEST_CHECK(replay != NULL);
    device = open_device(replay, PSU_OPT_RETRY_ONCE);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_OK);
    /* A disconnect is not retried. */
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_ERR_DISCONNECTED);
    TEST_CHECK(reading.attempts == 1u);
    psu_close(device);
    options.replay = replay;
    TEST_CHECK(psu_init_ex(&second, NULL, &options) == PSU_ERR_NOT_FOUND);
    sleep_ms(350);
    device = open_device(replay, 0u);
    TEST_CHECK(psu_read_ex(device, &reading) == PSU_OK);
    TEST_CHECK(fabs(reading.telemetry.total_power_w - 120.0) < 0.5);
    psu_close(device);
    psu_replay_close(replay);
}

static void test_options_abi(void)
{
    psu_options_t options = psu_default_options();
    psu_device_t *device = NULL;

    TEST_CHECK(options.struct_size == sizeof(psu_options_t));
    TEST_CHECK(options.flags == 0u && options.replay == NULL);
    options.struct_size = 4u;
    TEST_CHECK(psu_init_ex(&device, NULL, &options) == PSU_ERR_INVALID_ARGUMENT);
    TEST_CHECK(psu_read_ex(NULL, NULL) == PSU_ERR_INVALID_ARGUMENT);
    TEST_CHECK(strcmp(psu_strerror(PSU_ERR_NAK), "PSU rejected the request (NAK)") == 0);
}

int main(void)
{
    test_parse_errors();
    test_basic_and_handshake();
    test_errors_default();
    test_late_response();
    test_retry_nak();
    test_disconnect();
    test_options_abi();
    (void)puts("test_replay: OK");
    return 0;
}
