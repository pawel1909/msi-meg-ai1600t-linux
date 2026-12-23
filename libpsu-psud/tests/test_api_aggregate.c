/*
 * /api/v1/telemetry/aggregate, /api/v1/export (chunked stream)
 * and /api/v1/storage on a real API server (socket on a test port).
 */
#define _POSIX_C_SOURCE 200809L

#include "aggregate.h"
#include "api.h"
#include "db.h"
#include "db_migrate.h"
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

#define TEST_PORT 19193u
#define TEST_NOW_UTC INT64_C(1700100000)
#define SAMPLES 3000
#define RESPONSE_SIZE (8u * 1024u * 1024u)

static char *response;
static char *body;
static size_t body_length;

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

/* Assembles the body from chunks; checks the final zero chunk.
 * Returns the number of data chunks. */
static int decode_chunked(void)
{
    const char *position = strstr(response, "\r\n\r\n");
    int chunks = 0;

    TEST_CHECK(position != NULL);
    position += 4;
    body_length = 0u;
    for (;;) {
        char *end = NULL;
        unsigned long size = strtoul(position, &end, 16);

        TEST_CHECK(end != position && end[0] == '\r' && end[1] == '\n');
        position = end + 2;
        if (size == 0u) {
            TEST_CHECK(strcmp(position, "\r\n") == 0);
            break;
        }
        memcpy(body + body_length, position, size);
        body_length += size;
        position += size;
        TEST_CHECK(position[0] == '\r' && position[1] == '\n');
        position += 2;
        ++chunks;
    }
    body[body_length] = '\0';
    return chunks;
}

static size_t count_char(const char *text, char wanted)
{
    size_t count = 0u;

    for (; *text != '\0'; ++text) {
        count += *text == wanted;
    }
    return count;
}

static size_t count_text(const char *text, const char *needle)
{
    size_t count = 0u;

    while ((text = strstr(text, needle)) != NULL) {
        ++count;
        text += strlen(needle);
    }
    return count;
}

static void fill_database(const char *path)
{
    psud_sample_t *samples = calloc(SAMPLES + 2u, sizeof(*samples));
    psu_db_t *db = NULL;
    char error[256];
    size_t index;

    TEST_CHECK(samples != NULL);
    for (index = 0u; index < SAMPLES; ++index) {
        psu_telemetry_t *t = &samples[index].telemetry;

        t->timestamp_utc = TEST_NOW_UTC - SAMPLES + (int64_t)index;
        t->total_power_w = 100.0 + (double)(index % 100);
        t->efficiency_percent = 90.0;
        t->temperature_c = 40.0;
        t->voltage_12v = 12.0;
        t->current_12v = 10.0;
        t->voltage_5v = 5.0;
        t->current_5v = 1.0;
        t->voltage_3v3 = 3.3;
        t->current_3v3 = 1.0;
        t->fan_rpm = 600.0;
    }
    /* Two extra samples within the same second as the last one (export must
     * keep all of them). */
    samples[SAMPLES] = samples[SAMPLES - 1u];
    samples[SAMPLES + 1u] = samples[SAMPLES - 1u];
    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    for (index = 0u; index < SAMPLES + 2u; index += 500u) {
        size_t count = SAMPLES + 2u - index < 500u ? SAMPLES + 2u - index : 500u;

        TEST_CHECK(db_insert_samples(db, samples + index, count, 0u, count) == 0);
    }
    TEST_CHECK(db_insert_diagnostic(db, TEST_NOW_UTC - 10 * 86400, "OK", "{}") == 0);
    db_close(db);
    free(samples);
}

int main(void)
{
    char directory[] = "/tmp/psud-api-aggregate-XXXXXX";
    char database_path[512];
    char target[512];
    api_config_t config;
    api_server_t *server = NULL;
    sqlite3 *raw = NULL;

    /* The expected time_local is in UTC - independent of the computer's zone. */
    TEST_CHECK(setenv("TZ", "UTC", 1) == 0);
    tzset();
    response = malloc(RESPONSE_SIZE);
    body = malloc(RESPONSE_SIZE);
    TEST_CHECK(response != NULL && body != NULL);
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
    config.retention.raw_days = 30u;
    TEST_CHECK(api_start(&server, &config) == 0);

    /* auto: 1 h -> raw samples (2 s step); 30 days -> aggregates. */
    get("/api/v1/telemetry/aggregate?fields=total_power_w");
    expect("HTTP/1.1 200 OK");
    expect("\"resolution\":\"raw\",\"bucket_seconds\":2,\"aggregates_complete\":true");
    expect("\"fields\":[\"total_power_w\"],\"values\":[\"min\",\"avg\",\"max\"]");
    TEST_CHECK(strstr(response, "\"temperature_c\"") == NULL);
    (void)snprintf(target, sizeof(target),
                   "/api/v1/telemetry/aggregate?from=%lld&to=%lld",
                   (long long)(TEST_NOW_UTC - 30 * 86400), (long long)TEST_NOW_UTC);
    get(target);
    expect("\"resolution\":\"1m\",\"bucket_seconds\":1320");
    (void)snprintf(target, sizeof(target),
                   "/api/v1/telemetry/aggregate?from=%lld&to=%lld",
                   (long long)(TEST_NOW_UTC - 400 * 86400), (long long)TEST_NOW_UTC);
    get(target);
    expect("\"resolution\":\"1h\"");
    /* Explicit 1m for 1 h: data covers only the last 50 minutes, so 50 points. */
    (void)snprintf(target, sizeof(target),
                   "/api/v1/telemetry/aggregate?from=%lld&to=%lld&resolution=1m"
                   "&fields=total_power_w,fan_rpm",
                   (long long)(TEST_NOW_UTC - 3600), (long long)TEST_NOW_UTC);
    get(target);
    expect("\"resolution\":\"1m\",\"bucket_seconds\":60");
    expect("\"fan_rpm\":[600,600,600]");
    expect("\"count\":50}");
    expect("{\"t\":1700097120,\"samples\":60,\"flagged\":0,\"warnings\":0,"
           "\"total_power_w\":[120,149.5,179]");
    /* max_points limits the number of points. */
    get("/api/v1/telemetry/aggregate?resolution=1m&max_points=10");
    expect("\"bucket_seconds\":420");
    /* Parameter errors. */
    get("/api/v1/telemetry/aggregate?fields=nope");
    expect("HTTP/1.1 400");
    get("/api/v1/telemetry/aggregate?fields=total_power_w,total_power_w");
    expect("HTTP/1.1 400");
    get("/api/v1/telemetry/aggregate?resolution=5m");
    expect("HTTP/1.1 400");
    get("/api/v1/telemetry/aggregate?max_points=2001");
    expect("HTTP/1.1 400");
    (void)snprintf(target, sizeof(target),
                   "/api/v1/telemetry/aggregate?from=%lld&to=%lld&resolution=raw",
                   (long long)(TEST_NOW_UTC - 8 * 86400), (long long)TEST_NOW_UTC);
    get(target);
    expect("HTTP/1.1 400");
    expect("range too long");

    /* Raw CSV export: all samples (3 within the same second), many
     * chunks, proper end of the stream. */
    (void)snprintf(target, sizeof(target), "/api/v1/export?from=%lld&to=%lld",
                   (long long)(TEST_NOW_UTC - SAMPLES), (long long)TEST_NOW_UTC);
    get(target);
    expect("HTTP/1.1 200 OK");
    expect("Content-Type: text/csv; charset=utf-8");
    expect("Transfer-Encoding: chunked");
    TEST_CHECK(decode_chunked() >= 3);
    TEST_CHECK(strncmp(body, "timestamp_utc,time_local,total_power_w,efficiency_percent,"
                       "temperature_c,voltage_12v,current_12v,voltage_5v,current_5v,"
                       "voltage_3v3,current_3v3,fan_rpm,quality\n", 140) == 0);
    TEST_CHECK(count_char(body, '\n') == SAMPLES + 2u + 1u);
    TEST_CHECK(count_text(body, "1700099999,2023-11-16T01:59:59+0000,199,") == 3u);
    TEST_CHECK(strstr(body, "1699097000,") == NULL);
    /* JSON with selected fields. */
    (void)snprintf(target, sizeof(target),
                   "/api/v1/export?format=json&fields=fan_rpm&from=%lld&to=%lld",
                   (long long)(TEST_NOW_UTC - 100), (long long)TEST_NOW_UTC);
    get(target);
    expect("Content-Type: application/json");
    (void)decode_chunked();
    TEST_CHECK(strstr(body, "\"resolution\":\"raw\",\"bucket_seconds\":1,\"timezone\":\"UTC\","
                      "\"fields\":[\"fan_rpm\"],\"telemetry\":[{\"timestamp_utc\":1700099900,"
                      "\"fan_rpm\":600,\"quality\":0}") != NULL);
    TEST_CHECK(strstr(body, "],\"count\":102}\n") != NULL);
    /* Hour aggregates as CSV and minute aggregates as JSON. */
    (void)snprintf(target, sizeof(target),
                   "/api/v1/export?resolution=1h&fields=total_power_w&from=%lld&to=%lld",
                   (long long)(TEST_NOW_UTC - SAMPLES), (long long)TEST_NOW_UTC);
    get(target);
    (void)decode_chunked();
    TEST_CHECK(strncmp(body, "bucket_start_utc,time_local,bucket_seconds,sample_count,"
                       "flagged_count,warning_count,total_power_w_min,total_power_w_avg,"
                       "total_power_w_max\n", 129) == 0);
    TEST_CHECK(count_char(body, '\n') == 2u); /* header + 1 hour */
    (void)snprintf(target, sizeof(target),
                   "/api/v1/export?format=json&resolution=1m&fields=total_power_w&from=%lld&to=%lld",
                   (long long)(TEST_NOW_UTC - 120), (long long)TEST_NOW_UTC);
    get(target);
    (void)decode_chunked();
    TEST_CHECK(strstr(body, "\"aggregates\":[{\"bucket_start_utc\":1700099880,"
                      "\"sample_count\":60,\"flagged_count\":0,\"warning_count\":0,"
                      "\"total_power_w\":{\"min\":") != NULL);
    TEST_CHECK(strstr(body, "\"count\":2}") != NULL);
    get("/api/v1/export?format=xml");
    expect("HTTP/1.1 400");
    get("/api/v1/export?resolution=auto");
    expect("HTTP/1.1 400");

    /* storage: tables, aggregates, configured retention and its preview. */
    get("/api/v1/storage");
    expect("HTTP/1.1 200 OK");
    /* Schemat z db_migrate.h (F2: 3, F5: 4). */
    {
        char schema[80];

        (void)snprintf(schema, sizeof(schema),
                       "\"auto_vacuum\":\"incremental\",\"schema_version\":%d",
                       DB_SCHEMA_VERSION);
        expect(schema);
    }
    expect("\"telemetry\":{\"rows\":3002,\"rows_exact\":false");
    expect("\"aggregates\":{\"available\":true,\"complete\":true,\"upto_id\":3002,\"max_id\":3002");
    expect("\"retention\":{\"enabled\":true,\"raw_days\":30,\"minute_days\":0");
    TEST_CHECK(strstr(response, "\"preview\"") == NULL);
    get("/api/v1/storage?raw_days=0&debug_days=7");
    expect("\"preview\":{\"enabled\":true,\"raw_days\":0,\"minute_days\":0,\"hour_days\":0,"
           "\"debug_days\":7");
    expect("\"diagnostics\":{\"cutoff_utc\":1699495200,\"rows\":1,\"rows_exact\":true");
    expect("\"telemetry\":{\"cutoff_utc\":null,\"rows\":0");
    expect("\"file_shrinks\":true");
    get("/api/v1/storage?raw_days=99999");
    expect("HTTP/1.1 400");

    /* Database without aggregates (schema < 3): aggregates 503, raw still works. */
    TEST_CHECK(sqlite3_open(database_path, &raw) == SQLITE_OK);
    TEST_CHECK(sqlite3_exec(raw, "DROP TABLE agg_minute;", NULL, NULL, NULL) == SQLITE_OK);
    (void)sqlite3_close(raw);
    get("/api/v1/telemetry/aggregate?resolution=1m");
    expect("HTTP/1.1 503");
    expect("aggregates unavailable");
    get("/api/v1/telemetry/aggregate?resolution=raw");
    expect("HTTP/1.1 200 OK");
    get("/api/v1/export?resolution=1m");
    expect("HTTP/1.1 503");
    get("/api/v1/storage");
    expect("\"aggregates\":{\"available\":false");

    api_stop(server);
    free(response);
    free(body);
    (void)puts("test_api_aggregate: OK");
    return 0;
}
