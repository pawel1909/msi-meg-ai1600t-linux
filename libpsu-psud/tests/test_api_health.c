/*
 * /api/v1/health, /api/v1/version, /api/v1/diagnostics, age_seconds,
 * Host header check, database reopening by the API and concurrent
 * access (client threads + state published from the "main thread").
 *
 * No USB: the device is faked with a sysfs-style directory.
 */
#define _POSIX_C_SOURCE 200809L

#include "api.h"
#include "api_internal.h"
#include "db_migrate.h"
#include "test_harness.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define TEST_PORT 19189u
#define TEST_NOW_UTC INT64_C(1705322096)
#define RESPONSE_SIZE (256u * 1024u)
#define CLIENT_THREADS 8
#define CLIENT_REQUESTS 150

static char response[RESPONSE_SIZE];

static size_t request_to(uint16_t port, const char *text, char *output,
                         size_t capacity)
{
    struct sockaddr_in address;
    struct timespec retry_delay = {0, 20000000L};
    int socket_fd = -1;
    int attempt;
    size_t used = 0u;

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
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
    TEST_CHECK(send(socket_fd, text, strlen(text), 0) == (ssize_t)strlen(text));
    for (;;) {
        ssize_t received = recv(socket_fd, output + used, capacity - used - 1u, 0);

        if (received > 0) {
            used += (size_t)received;
            TEST_CHECK(used + 1u < capacity);
        } else if (received == 0 || errno != EINTR) {
            break;
        }
    }
    output[used] = '\0';
    (void)close(socket_fd);
    return used;
}

static void get(const char *target, const char *host)
{
    char text[512];

    if (host != NULL) {
        (void)snprintf(text, sizeof(text), "GET %s HTTP/1.1\r\nHost: %s\r\n\r\n",
                       target, host);
    } else {
        (void)snprintf(text, sizeof(text), "GET %s HTTP/1.0\r\n\r\n", target);
    }
    (void)request_to(TEST_PORT, text, response, sizeof(response));
}

static void expect(const char *needle)
{
    if (strstr(response, needle) == NULL) {
        (void)fprintf(stderr, "expected %s in:\n%s\n", needle, response);
        exit(EXIT_FAILURE);
    }
}

static void expect_not(const char *needle)
{
    if (strstr(response, needle) != NULL) {
        (void)fprintf(stderr, "unexpected %s in:\n%s\n", needle, response);
        exit(EXIT_FAILURE);
    }
}

static void write_text(const char *path, const char *text)
{
    FILE *file = fopen(path, "w");

    TEST_CHECK(file != NULL);
    TEST_CHECK(fputs(text, file) >= 0);
    TEST_CHECK(fclose(file) == 0);
}

static void create_database(const char *path)
{
    sqlite3 *database = NULL;

    TEST_CHECK(sqlite3_open(path, &database) == SQLITE_OK);
    TEST_CHECK(sqlite3_exec(database,
                            "PRAGMA journal_mode=WAL;"
                            "CREATE TABLE telemetry (id INTEGER PRIMARY KEY,"
                            "timestamp_utc INTEGER NOT NULL,total_power_w REAL,"
                            "efficiency_percent REAL,temperature_c REAL,voltage_12v REAL,"
                            "current_12v REAL,voltage_5v REAL,current_5v REAL,"
                            "voltage_3v3 REAL,current_3v3 REAL,fan_rpm REAL,"
                            "quality INTEGER NOT NULL DEFAULT 0);",
                            NULL, NULL, NULL) == SQLITE_OK);
    /* Current schema from db_migrate.h. */
    {
        char pragma[40];

        (void)snprintf(pragma, sizeof(pragma), "PRAGMA user_version=%d;",
                       DB_SCHEMA_VERSION);
        TEST_CHECK(sqlite3_exec(database, pragma, NULL, NULL, NULL) == SQLITE_OK);
    }
    (void)sqlite3_close(database);
}

static psu_telemetry_t sample(int64_t timestamp)
{
    psu_telemetry_t telemetry;

    memset(&telemetry, 0, sizeof(telemetry));
    telemetry.timestamp_utc = timestamp;
    telemetry.total_power_w = 412.0;
    telemetry.efficiency_percent = 92.0;
    telemetry.temperature_c = 40.0;
    telemetry.voltage_12v = 12.05;
    telemetry.current_12v = 30.0;
    telemetry.voltage_5v = 5.02;
    telemetry.current_5v = 2.0;
    telemetry.voltage_3v3 = 3.31;
    telemetry.current_3v3 = 1.5;
    telemetry.fan_rpm = 800.0;
    return telemetry;
}

typedef struct {
    int index;
    int failures;
} client_t;

static void *client_main(void *argument)
{
    static const char *const targets[] = {
        "/api/v1/health", "/api/v1/diagnostics", "/api/v1/version",
        "/api/v1/telemetry/latest"
    };
    client_t *client = argument;
    char *buffer = malloc(RESPONSE_SIZE);
    int request;

    TEST_CHECK(buffer != NULL);
    for (request = 0; request < CLIENT_REQUESTS; ++request) {
        char text[256];

        (void)snprintf(text, sizeof(text),
                       "GET %s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n\r\n",
                       targets[(client->index + request) % 4], TEST_PORT);
        (void)request_to(TEST_PORT, text, buffer, RESPONSE_SIZE);
        /* 503 "server busy" is a valid answer at the connection limit. */
        if (strncmp(buffer, "HTTP/1.1 200 OK", 15) != 0 &&
            strncmp(buffer, "HTTP/1.1 503", 12) != 0) {
            ++client->failures;
        }
    }
    free(buffer);
    return NULL;
}

int main(void)
{
    char directory[] = "/tmp/psud-health-XXXXXX";
    char database_path[512];
    char path[600];
    api_config_t config;
    api_server_t *server = NULL;
    api_runtime_t runtime;
    api_diagnostic_record_t record;
    psu_telemetry_t telemetry;
    pthread_t threads[CLIENT_THREADS];
    client_t clients[CLIENT_THREADS];
    struct timespec reopen_wait = {2, 200000000L};
    int index;

    TEST_CHECK(mkdtemp(directory) != NULL);
    (void)snprintf(database_path, sizeof(database_path), "%s/telemetry.db", directory);

    /* Fake sysfs with a PSU on bus 3, device 7, and a node in /dev. */
    (void)snprintf(path, sizeof(path), "%s/sys", directory);
    TEST_CHECK(mkdir(path, 0700) == 0);
    (void)snprintf(path, sizeof(path), "%s/sys/3-2", directory);
    TEST_CHECK(mkdir(path, 0700) == 0);
    (void)snprintf(path, sizeof(path), "%s/sys/3-2/idVendor", directory);
    write_text(path, "0db0\n");
    (void)snprintf(path, sizeof(path), "%s/sys/3-2/idProduct", directory);
    write_text(path, "c9eb\n");
    (void)snprintf(path, sizeof(path), "%s/sys/3-2/busnum", directory);
    write_text(path, "3\n");
    (void)snprintf(path, sizeof(path), "%s/sys/3-2/devnum", directory);
    write_text(path, "7\n");
    (void)snprintf(path, sizeof(path), "%s/sys/usb1", directory);
    TEST_CHECK(mkdir(path, 0700) == 0);
    (void)snprintf(path, sizeof(path), "%s/sys/usb1/idVendor", directory);
    write_text(path, "1d6b\n");
    (void)snprintf(path, sizeof(path), "%s/dev", directory);
    TEST_CHECK(mkdir(path, 0700) == 0);
    (void)snprintf(path, sizeof(path), "%s/dev/003", directory);
    TEST_CHECK(mkdir(path, 0700) == 0);
    (void)snprintf(path, sizeof(path), "%s/dev/003/007", directory);
    write_text(path, "");

    /* The database does not exist yet: the API starts, /health = error. */
    memset(&config, 0, sizeof(config));
    config.listen_address = "127.0.0.1";
    config.port = TEST_PORT;
    config.database_path = database_path;
    config.timezone = "UTC";
    config.clock_override_utc = TEST_NOW_UTC;
    config.check_host = true;
    config.sample_ms = 1000u;
    config.flush_seconds = 60u;
    (void)snprintf(path, sizeof(path), "%s/sys", directory);
    config.sysfs_usb_root = strdup(path);
    (void)snprintf(path, sizeof(path), "%s/dev", directory);
    config.dev_usb_root = strdup(path);
    TEST_CHECK(api_start(&server, &config) == 0);

    get("/api/v1/health", "127.0.0.1:19189");
    expect("HTTP/1.1 200 OK");
    expect("\"status\":\"error\"");
    expect("\"database unavailable for API\"");
    expect("\"api_connection\":\"unavailable\"");
    expect("\"schema_version\":null");
    expect("\"last_sample\":null");
    get("/api/v1/version", "localhost");
    /* Revision from api.h, so later versions do not change the test. */
    {
        char revision[32];

        (void)snprintf(revision, sizeof(revision), "\"revision\":%d", PSUD_API_REVISION);
        expect(revision);
    }
    expect("\"daemon\":\"" PSUD_VERSION "\"");
    /* Supported schema from db_migrate.h, like the revision above. */
    {
        char supported[64];

        (void)snprintf(supported, sizeof(supported),
                       "\"schema_version\":null,\"schema_supported\":%d", DB_SCHEMA_VERSION);
        expect(supported);
    }
    expect("\"vendor_id\":\"0db0\",\"product_id\":\"c9eb\"");
    get("/api/v1/telemetry/history", NULL);
    expect("HTTP/1.1 503");

    /* The database appears: the API retries opening it (at most every 2 s). */
    create_database(database_path);
    (void)nanosleep(&reopen_wait, NULL);
    get("/api/v1/health", "127.0.0.1:19189");
    expect("\"api_connection\":\"open\"");
    {
        char schema[40];

        (void)snprintf(schema, sizeof(schema), "\"schema_version\":%d", DB_SCHEMA_VERSION);
        expect(schema);
    }
    expect("\"status\":\"disconnected\"");
    get("/api/v1/telemetry/history", NULL);
    expect("HTTP/1.1 200 OK");

    /* Kontrola Host (DNS rebinding). */
    get("/api/v1/health", "evil.example");
    expect("HTTP/1.1 403 Forbidden");
    expect("host not allowed");
    get("/api/v1/telemetry/latest", "evil.example:19189");
    expect("HTTP/1.1 403 Forbidden");
    get("/api/v1/health", "127.0.0.1:80");
    expect("HTTP/1.1 403 Forbidden");
    get("/api/v1/health", "127.0.0.1.evil.example");
    expect("HTTP/1.1 403 Forbidden");
    get("/api/v1/health", "[::1]:19189");
    expect("HTTP/1.1 200 OK");
    get("/api/v1/health", "LOCALHOST:19189");
    expect("HTTP/1.1 200 OK");
    get("/api/v1/health", NULL);
    expect("HTTP/1.1 200 OK");
    (void)request_to(TEST_PORT, "GET /api/v1/health HTTP/1.1\r\nhost:127.0.0.1:19189\r\n\r\n",
                     response, sizeof(response));
    expect("HTTP/1.1 200 OK");
    (void)request_to(TEST_PORT, "GET /api/v1/health HTTP/1.1\r\nHost: \r\n\r\n",
                     response, sizeof(response));
    expect("HTTP/1.1 403 Forbidden");
    (void)request_to(TEST_PORT, "GET /api/v1/health HTTP/1.1\r\nX-Host: evil\r\n"
                     "Host: 127.0.0.1\r\n\r\n", response, sizeof(response));
    expect("HTTP/1.1 200 OK");

    /* Sample and runtime state: ok. */
    telemetry = sample(TEST_NOW_UTC - 1);
    api_publish_ex(server, &telemetry, PSU_QUALITY_OK);
    memset(&runtime, 0, sizeof(runtime));
    runtime.stats.reads_ok = 1000u;
    runtime.stats.timeouts = 2u;
    runtime.stats.last_success_utc = TEST_NOW_UTC - 1;
    runtime.last_flush_ok = true;
    runtime.last_flush_utc = TEST_NOW_UTC - 30;
    runtime.last_flush_attempt_utc = TEST_NOW_UTC - 30;
    runtime.pending_samples = 30u;
    api_update_runtime(server, &runtime);
    get("/api/v1/health", "127.0.0.1:19189");
    expect("\"status\":\"ok\",\"reasons\":[]");
    expect("\"age_seconds\":1,\"quality\":0,\"stale\":false");
    expect("\"timeouts\":2");
    expect("\"pending_samples\":30");
    get("/api/v1/telemetry/latest", "127.0.0.1:19189");
    expect("\"source\":\"hardware\",\"age_seconds\":1}");

    /* Diagnostics: device in sysfs, node with permissions, queued write. */
    get("/api/v1/diagnostics", "127.0.0.1:19189");
    expect("HTTP/1.1 200 OK");
    expect("\"id\":\"usb.device\",\"level\":\"OK\"");
    expect("bus 3, device 7");
    expect("\"id\":\"usb.permissions\",\"level\":\"OK\"");
    expect("\"id\":\"usb.errors\",\"level\":\"INFO\"");
    expect("\"id\":\"db.schema\",\"level\":\"OK\"");
    expect("\"id\":\"config.host_check\",\"level\":\"OK\"");
    expect("\"overall\":\"INFO\"");
    expect("\"stored\":true");
    TEST_CHECK(api_take_diagnostic(server, &record) == 1);
    TEST_CHECK(record.overall == DIAG_INFO);
    TEST_CHECK(record.timestamp_utc == TEST_NOW_UTC);
    TEST_CHECK(strstr(record.report_json, "\"stored\"") == NULL);
    TEST_CHECK(record.report_json[strlen(record.report_json) - 1u] == '}');
    free(record.report_json);
    TEST_CHECK(api_take_diagnostic(server, &record) == 0);
    /* The same level within 60 s: not stored again. */
    get("/api/v1/diagnostics", "127.0.0.1:19189");
    expect("\"stored\":false");
    TEST_CHECK(api_take_diagnostic(server, &record) == 0);

    /* Hard quality flag: degraded + ERROR in data.quality, stored at once. */
    api_publish_ex(server, &telemetry, PSU_QUALITY_OUT_OF_RANGE);
    get("/api/v1/health", "127.0.0.1:19189");
    expect("\"status\":\"degraded\"");
    expect("\"last sample has a hard quality flag\"");
    get("/api/v1/diagnostics", "127.0.0.1:19189");
    expect("\"id\":\"data.quality\",\"level\":\"ERROR\"");
    expect("\"overall\":\"ERROR\"");
    expect("\"stored\":true");
    TEST_CHECK(api_take_diagnostic(server, &record) == 1);
    TEST_CHECK(record.overall == DIAG_ERROR);
    free(record.report_json);

    /* Failed database write: error; no connection: usb.connection ERROR. */
    api_publish_ex(server, &telemetry, PSU_QUALITY_OK);
    runtime.last_flush_ok = false;
    runtime.last_flush_attempt_utc = TEST_NOW_UTC;
    (void)snprintf(runtime.last_flush_error, sizeof(runtime.last_flush_error),
                   "database is locked");
    runtime.stats.flush_failures = 1u;
    runtime.stats.last_error = PSU_ERR_TIMEOUT;
    runtime.last_error_utc = TEST_NOW_UTC - 5;
    runtime.reconnect_in_seconds = 4u;
    api_update_runtime(server, &runtime);
    api_set_connected(server, false);
    get("/api/v1/health", "127.0.0.1:19189");
    expect("\"status\":\"error\"");
    expect("\"last SQLite write failed\",\"PSU not connected\"");
    expect("\"last_error\":{\"code\":-1005,\"name\":\"PSU_ERR_TIMEOUT\"");
    expect("\"utc\":1705322091}");
    expect("\"reconnect_in_seconds\":4");
    expect("\"last_write_error\":\"database is locked\"");
    get("/api/v1/diagnostics", "127.0.0.1:19189");
    expect("\"id\":\"usb.connection\",\"level\":\"ERROR\"");
    expect("PSU_ERR_TIMEOUT");
    expect("\"id\":\"db.writes\",\"level\":\"ERROR\"");
    expect_not("\"level\":\"CRITICAL\"");
    TEST_CHECK(api_take_diagnostic(server, &record) == 0 ||
               (free(record.report_json), 1));

    /* Concurrency: clients in threads, the "main thread" publishes state. */
    runtime.last_flush_ok = true;
    api_set_connected(server, true);
    for (index = 0; index < CLIENT_THREADS; ++index) {
        clients[index].index = index;
        clients[index].failures = 0;
        TEST_CHECK(pthread_create(&threads[index], NULL, client_main,
                                  &clients[index]) == 0);
    }
    for (index = 0; index < 3000; ++index) {
        runtime.stats.reads_ok += 1u;
        api_update_runtime(server, &runtime);
        telemetry.timestamp_utc = TEST_NOW_UTC;
        api_publish_ex(server, &telemetry, PSU_QUALITY_OK);
        if (api_take_diagnostic(server, &record)) {
            free(record.report_json);
        }
    }
    for (index = 0; index < CLIENT_THREADS; ++index) {
        TEST_CHECK(pthread_join(threads[index], NULL) == 0);
        TEST_CHECK(clients[index].failures == 0);
    }

    api_stop(server);
    (void)snprintf(path, sizeof(path), "rm -rf -- '%s'", directory);
    TEST_CHECK(system(path) == 0);
    free((void *)config.sysfs_usb_root);
    free((void *)config.dev_usb_root);
    (void)puts("test_api_health: OK");
    return 0;
}
