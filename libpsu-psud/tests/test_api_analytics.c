/*
 * /api/v1/analytics/... on a real API server (socket on a
 * test port): response shape, source selection, parameter errors,
 * 60 s cache and API revision 5.
 */
#define _POSIX_C_SOURCE 200809L

#include "api.h"
#include "db.h"
#include "test_harness.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define TEST_PORT 19194u
#define TEST_NOW_UTC INT64_C(1700100000)
#define SAMPLES 3600
#define RESPONSE_SIZE (4u * 1024u * 1024u)

static char *response;

static void get(const char *target)
{
    struct sockaddr_in address;
    struct timespec retry_delay = {0, 20000000L};
    char text[600];
    int socket_fd = -1;
    int attempt;
    size_t used = 0u;

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(TEST_PORT);
    (void)inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    for (attempt = 0; attempt < 100; ++attempt) {
        socket_fd = socket(AF_INET, SOCK_STREAM, 0);
        if (socket_fd >= 0 &&
            connect(socket_fd, (struct sockaddr *)&address, sizeof(address)) == 0) {
            break;
        }
        if (socket_fd >= 0) {
            (void)close(socket_fd);
            socket_fd = -1;
        }
        (void)nanosleep(&retry_delay, NULL);
    }
    TEST_CHECK(socket_fd >= 0);
    (void)snprintf(text, sizeof(text),
                   "GET %s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n\r\n", target, TEST_PORT);
    TEST_CHECK(send(socket_fd, text, strlen(text), 0) == (ssize_t)strlen(text));
    for (;;) {
        ssize_t received = recv(socket_fd, response + used, RESPONSE_SIZE - used - 1u, 0);

        if (received > 0) {
            used += (size_t)received;
            TEST_CHECK(used + 1u < RESPONSE_SIZE);
        } else if (received == 0 || errno != EINTR) {
            break;
        }
    }
    response[used] = '\0';
    (void)close(socket_fd);
}

static void expect(const char *needle)
{
    if (strstr(response, needle) == NULL) {
        (void)fprintf(stderr, "expected %s in:\n%.3000s\n", needle, response);
        exit(EXIT_FAILURE);
    }
}

static void reject(const char *needle)
{
    if (strstr(response, needle) != NULL) {
        (void)fprintf(stderr, "unexpected %s in:\n%.3000s\n", needle, response);
        exit(EXIT_FAILURE);
    }
}

/* The last hour: 500 W (first 30 min) and 1000 W (next 30 min);
 * the previous day has 1 h at 200 W (for the period comparison). */
static void fill_database(const char *path)
{
    psud_sample_t *samples = calloc(SAMPLES, sizeof(*samples));
    psu_db_t *db = NULL;
    char error[256];
    size_t index;
    int day;

    TEST_CHECK(samples != NULL);
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    for (day = 1; day >= 0; --day) {
        for (index = 0u; index < SAMPLES; ++index) {
            psu_telemetry_t *t = &samples[index].telemetry;
            double power = day == 1 ? 200.0 : index < SAMPLES / 2u ? 500.0 : 1000.0;

            samples[index].quality = 0u;
            t->timestamp_utc = TEST_NOW_UTC - day * 86400 - SAMPLES + 1 + (int64_t)index;
            t->total_power_w = power;
            t->efficiency_percent = power < 800.0 ? 92.0 : 94.0;
            t->temperature_c = 30.0 + power / 100.0;
            t->voltage_12v = 12.06;
            t->current_12v = power / 12.0;
            t->voltage_5v = 5.0;
            t->current_5v = 1.0;
            t->voltage_3v3 = 3.3;
            t->current_3v3 = 1.0;
            t->fan_rpm = power >= 1000.0 ? 900.0 : 0.0;
        }
        for (index = 0u; index < SAMPLES; index += 600u) {
            TEST_CHECK(db_insert_samples(db, samples + index, 600u, 0u, 600u) == 0);
        }
    }
    db_close(db);
    free(samples);
}

int main(void)
{
    char directory[] = "/tmp/psud-api-analytics-XXXXXX";
    char database_path[512];
    char target[512];
    api_config_t config;
    api_server_t *server = NULL;

    response = malloc(RESPONSE_SIZE);
    TEST_CHECK(response != NULL);
    TEST_CHECK(mkdtemp(directory) != NULL);
    (void)snprintf(database_path, sizeof(database_path), "%s/telemetry.db", directory);
    fill_database(database_path);

    memset(&config, 0, sizeof(config));
    config.listen_address = "127.0.0.1";
    config.port = TEST_PORT;
    config.database_path = database_path;
    config.timezone = "UTC";
    config.clock_override_utc = TEST_NOW_UTC;
    config.check_host = true;
    config.sample_ms = 1000u;
    config.flush_seconds = 60u;
    TEST_CHECK(api_start(&server, &config) == 0);

    get("/api/v1/version");
    expect("\"revision\":");  /* >= 5; exact revision: test_api_health */

    /* Load profile of the last hour: auto -> raw, 2 bins. */
    (void)snprintf(target, sizeof(target), "/api/v1/analytics/load-profile?from=%lld&to=%lld",
                   (long long)(TEST_NOW_UTC - SAMPLES + 1), (long long)TEST_NOW_UTC);
    get(target);
    expect("HTTP/1.1 200 OK");
    expect("{\"cached\":false,\"analytics\":\"load-profile\"");
    expect("\"resolution\":\"raw\",\"bucket_seconds\":1,\"distribution\":\"samples\"");
    expect("\"rated_power_w\":1600,\"samples\":3600,\"flagged_samples\":0,"
           "\"valid_samples\":3600,\"coverage_percent\":100");
    expect("\"power_w\":{\"avg\":750,\"min\":500,\"max\":1000,\"stddev\":250,"
           "\"p50\":500,\"p95\":1000,\"p99\":1000}");
    expect("{\"from_w\":500,\"to_w\":550,\"samples\":1800,\"percent\":50}");
    expect("{\"from_w\":1000,\"to_w\":1050,\"samples\":1800,\"percent\":50}]");
    expect("{\"from_percent\":20,\"to_percent\":50,\"from_w\":320,\"to_w\":800,"
           "\"samples\":1800,\"percent\":50}");
    expect("{\"from_percent\":100,\"to_percent\":null,\"from_w\":1600,\"to_w\":null,"
           "\"samples\":0,\"percent\":0}]");
    /* A second identical query: from the cache. */
    get(target);
    expect("{\"cached\":true,\"analytics\":\"load-profile\"");
    expect("\"p50\":500");

    /* Default 7-day range -> 1 min aggregates; 100 W bin. */
    get("/api/v1/analytics/load-profile?bin_w=100");
    expect("\"resolution\":\"1m\",\"bucket_seconds\":60,\"distribution\":\"bucket_means\"");
    expect("\"samples\":7200");
    expect("{\"from_w\":200,\"to_w\":300,\"samples\":3600,\"percent\":50}");

    /* Temperature and fan: correlation 1 (temperature linear in power). */
    (void)snprintf(target, sizeof(target),
                   "/api/v1/analytics/thermal?from=%lld&to=%lld&points=4",
                   (long long)(TEST_NOW_UTC - SAMPLES + 1), (long long)TEST_NOW_UTC);
    get(target);
    expect("\"analytics\":\"thermal\"");
    expect("\"correlation\":{\"power_temperature\":1,\"power_fan\":1}");
    expect("{\"from_w\":500,\"to_w\":550,\"samples\":1800,\"temperature_c\":{\"avg\":35,"
           "\"min\":35,\"max\":35},\"fan_rpm\":{\"avg\":0,\"min\":0,\"max\":0}}");
    expect("\"scatter\":{\"columns\":[\"total_power_w\",\"temperature_c\",\"fan_rpm\"],"
           "\"points\":[[500,35,0],[500,35,0],[1000,40,900],[1000,40,900]],"
           "\"available\":3600}");
    get("/api/v1/analytics/thermal");
    expect("\"scatter\":null");

    /* Reported efficiency and estimated input power. */
    (void)snprintf(target, sizeof(target), "/api/v1/analytics/efficiency?from=%lld&to=%lld",
                   (long long)(TEST_NOW_UTC - SAMPLES + 1), (long long)TEST_NOW_UTC);
    get(target);
    expect("\"note\":\"efficiency as reported by the PSU");
    expect("\"efficiency_percent\":{\"avg\":93,\"min\":92,\"max\":94,\"stddev\":1}");
    expect("{\"from_w\":1000,\"to_w\":1050,\"load_percent_mid\":64.0625,\"samples\":1800,"
           "\"efficiency_percent\":{\"avg\":94,\"min\":94,\"max\":94},"
           "\"input_power_estimated_w_avg\":1063.83,\"losses_estimated_w_avg\":63.8298}");
    expect("{\"from_percent\":0,\"to_percent\":10,\"from_w\":0,\"to_w\":160,\"samples\":0,"
           "\"efficiency_percent\":{\"avg\":null,\"min\":null,\"max\":null}}");

    /* Rails: 12.06 V = +0.5 % of nominal, within the ATX band. */
    get("/api/v1/analytics/rails?resolution=raw&from=1700096401&to=1700100000");
    expect("\"stddev_kind\":\"samples\",\"outside_band_kind\":\"samples\"");
    expect("{\"name\":\"12v\",\"nominal_v\":12,\"atx_band_v\":{\"low\":11.4,\"high\":12.6},"
           "\"voltage_v\":{\"avg\":12.06,\"min\":12.06,\"max\":12.06,\"stddev\":0},"
           "\"deviation_percent\":{\"avg\":0.5,\"min\":0.5,\"max\":0.5},"
           "\"within_atx_band\":true,\"outside_band_percent\":0");
    get("/api/v1/analytics/rails?resolution=1h");
    expect("\"stddev_kind\":\"bucket_means\",\"outside_band_kind\":\"buckets_upper_bound\"");

    /* Dynamics: one +500 W step. */
    get("/api/v1/analytics/dynamics");
    expect("\"analytics\":\"dynamics\"");
    expect("\"resolution\":\"raw\"");
    expect("{\"window_s\":1,\"tolerance_s\":1,\"pairs\":3599,\"max_rise_w\":500,"
           "\"max_rise_at\":1700098201,\"max_fall_w\":0,\"max_fall_at\":");
    expect("{\"window_s\":60,\"tolerance_s\":6,\"pairs\":3540,\"max_rise_w\":500");
    get("/api/v1/analytics/dynamics?resolution=1m");
    expect("HTTP/1.1 400");
    get("/api/v1/analytics/dynamics?from=0&to=1700100000");
    expect("HTTP/1.1 400");

    /* Comparison: the last day vs the previous one. */
    get("/api/v1/analytics/compare?preset=day");
    expect("\"analytics\":\"compare\",\"preset\":\"day\",\"resolution\":\"raw\"");
    expect("\"a\":{\"from\":1700013601,\"to\":1700100000,\"samples\":3600");
    expect("\"b\":{\"from\":1699927201,\"to\":1700013600,\"samples\":3600");
    expect("\"delta\":{\"power_w_avg\":550,");
    expect("\"delta_percent\":{\"power_w_avg\":275,");
    expect("\"energy_wh_from_samples\":750,");
    get("/api/v1/analytics/compare");
    expect("\"preset\":\"week\",\"resolution\":\"1m\"");
    (void)snprintf(target, sizeof(target),
                   "/api/v1/analytics/compare?a_from=%lld&a_to=%lld&b_from=%lld&b_to=%lld",
                   (long long)(TEST_NOW_UTC - 1799), (long long)TEST_NOW_UTC,
                   (long long)(TEST_NOW_UTC - 3599), (long long)(TEST_NOW_UTC - 1800));
    get(target);
    expect("\"preset\":\"custom\"");
    expect("\"delta\":{\"power_w_avg\":500,");

    /* Parameter errors and an unknown endpoint. */
    get("/api/v1/analytics/compare?preset=year");
    expect("HTTP/1.1 400");
    get("/api/v1/analytics/compare?preset=day&a_from=1");
    expect("HTTP/1.1 400");
    get("/api/v1/analytics/compare?a_from=1&a_to=2");
    expect("HTTP/1.1 400");
    get("/api/v1/analytics/load-profile?bin_w=10");
    expect("HTTP/1.1 400");
    get("/api/v1/analytics/load-profile?points=5");
    expect("HTTP/1.1 400");
    get("/api/v1/analytics/thermal?points=2001");
    expect("HTTP/1.1 400");
    get("/api/v1/analytics/load-profile?from=10&to=5");
    expect("HTTP/1.1 400");
    get("/api/v1/analytics/load-profile?resolution=5m");
    expect("HTTP/1.1 400");
    get("/api/v1/analytics/load-profile?resolution=raw&from=0&to=1700100000");
    expect("HTTP/1.1 400");
    expect("range too long");
    get("/api/v1/analytics/load-profile?resolution=1m&from=0&to=1700100000");
    expect("HTTP/1.1 400");
    get("/api/v1/analytics/nope");
    expect("HTTP/1.1 404");
    get("/api/v1/analytics/");
    expect("HTTP/1.1 404");
    /* Error responses are not cached. */
    get("/api/v1/analytics/load-profile?bin_w=10");
    expect("HTTP/1.1 400");
    reject("cached");
    /* Empty range: null numbers, no error. */
    get("/api/v1/analytics/load-profile?from=1000&to=2000");
    expect("HTTP/1.1 200 OK");
    expect("\"power_w\":{\"avg\":null,\"min\":null,\"max\":null,\"stddev\":null,"
           "\"p50\":null,\"p95\":null,\"p99\":null}");
    expect("\"histogram\":[]");
    /* Existing endpoints unchanged. */
    get("/api/v1/telemetry/aggregate?fields=total_power_w&resolution=1h&from=1700096400&to=1700100000");
    expect("\"resolution\":\"1h\"");

    api_stop(server);
    free(response);
    puts("test_api_analytics: OK");
    return 0;
}
