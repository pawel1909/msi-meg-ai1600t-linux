/*
 * HTTP API compatibility test against "golden" responses of psud 1.2.0.
 *
 * The golden responses (tests/fixtures/golden/api-1.2.0/<name>.http) were
 * recorded by the same program compiled with api.c 1.2.0 (--record mode).
 * The comparison covers the whole response: status line, headers and body.
 * The only allowed difference is the fields added in 1.3.0 at the end of objects:
 * ,"quality":N and ,"source":"..." and, since 1.4.0, ,"age_seconds":N|null
 * (and the resulting Content-Length value). The Host header check
 * (api_config_t.check_host) is disabled here, as in 1.2.0; test_api_health
 * covers it. With those fields removed the response must be identical byte
 * for byte.
 *
 * Usage: test_api_compat            compare (run from tests/)
 *        test_api_compat --record D record golden responses into D
 */
#define _POSIX_C_SOURCE 200809L

#include "api.h"

#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define TEST_PORT 19188u
#define TEST_NOW_UTC INT64_C(1705322096)
#define GOLDEN_DIR "fixtures/golden/api-1.2.0"
#define RESPONSE_SIZE (1024u * 1024u)

#define FAIL(...)                                  \
    do {                                           \
        (void)fprintf(stderr, __VA_ARGS__);        \
        (void)fputc('\n', stderr);                 \
        exit(EXIT_FAILURE);                        \
    } while (0)

typedef struct {
    const char *name;
    const char *request;
} api_case_t;

/* The order matters: cases 01 and 02 come before api_publish(). */
static const api_case_t cases[] = {
    {"01-latest-no-sample", "GET /api/v1/telemetry/latest HTTP/1.1\r\nHost: x\r\n\r\n"},
    {"02-history-default", "GET /api/v1/telemetry/history HTTP/1.1\r\n\r\n"},
    {"03-latest", "GET /api/v1/telemetry/latest HTTP/1.1\r\n\r\n"},
    {"04-history-range", "GET /api/v1/telemetry/history?from=1705322000&to=1705322090&limit=3 HTTP/1.1\r\n\r\n"},
    {"05-history-limit1", "GET /api/v1/telemetry/history?limit=1 HTTP/1.0\n\n"},
    {"06-history-empty", "GET /api/v1/telemetry/history?from=1&to=2 HTTP/1.1\r\n\r\n"},
    {"07-history-bad-param", "GET /api/v1/telemetry/history?limit=abc HTTP/1.1\r\n\r\n"},
    {"08-history-bad-range", "GET /api/v1/telemetry/history?limit=10001 HTTP/1.1\r\n\r\n"},
    {"09-energy-today", "GET /api/v1/energy/today HTTP/1.1\r\n\r\n"},
    {"10-energy-total", "GET /api/v1/energy/total HTTP/1.1\r\n\r\n"},
    {"11-energy-history", "GET /api/v1/energy/history HTTP/1.1\r\n\r\n"},
    {"12-energy-history-3", "GET /api/v1/energy/history?days=3 HTTP/1.1\r\n\r\n"},
    {"13-energy-history-bad", "GET /api/v1/energy/history?days=0 HTTP/1.1\r\n\r\n"},
    {"14-not-found", "GET /api/v1/nothing HTTP/1.1\r\n\r\n"},
    {"15-post", "POST /api/v1/telemetry/latest HTTP/1.1\r\nContent-Length: 0\r\n\r\n"},
    {"16-malformed", "GARBAGE\r\n\r\n"},
};

static char response[RESPONSE_SIZE];
static char golden[RESPONSE_SIZE];

static int create_database(const char *path)
{
    sqlite3 *database = NULL;
    char sql[4096];
    int64_t minute = (TEST_NOW_UTC / 60) * 60;
    int length;
    int result;

    result = sqlite3_open_v2(path, &database,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL);
    if (result != SQLITE_OK) {
        return -1;
    }
    /* 1.3.0 schema (with quality); api.c 1.2.0 ignores the extra column. */
    length = snprintf(
        sql, sizeof(sql),
        "CREATE TABLE telemetry (id INTEGER PRIMARY KEY,timestamp_utc INTEGER NOT NULL,"
        "total_power_w REAL NOT NULL,efficiency_percent REAL NOT NULL,"
        "temperature_c REAL NOT NULL,voltage_12v REAL NOT NULL,current_12v REAL NOT NULL,"
        "voltage_5v REAL NOT NULL,current_5v REAL NOT NULL,voltage_3v3 REAL NOT NULL,"
        "current_3v3 REAL NOT NULL,fan_rpm REAL NOT NULL,"
        "quality INTEGER NOT NULL DEFAULT 0);"
        "CREATE TABLE energy_minute(minute_start_utc INTEGER PRIMARY KEY,"
        "reported_energy_wh REAL NOT NULL,estimated_input_energy_wh REAL NOT NULL,"
        "reported_coverage_seconds REAL NOT NULL,input_coverage_seconds REAL NOT NULL,"
        "segment_count INTEGER NOT NULL,updated_at_utc INTEGER NOT NULL);"
        "CREATE TABLE energy_total(singleton INTEGER PRIMARY KEY,"
        "reported_energy_wh REAL NOT NULL,estimated_input_energy_wh REAL NOT NULL,"
        "reported_coverage_seconds REAL NOT NULL,input_coverage_seconds REAL NOT NULL,"
        "segment_count INTEGER NOT NULL,first_minute_utc INTEGER NOT NULL,"
        "last_minute_utc INTEGER NOT NULL,updated_at_utc INTEGER NOT NULL);"
        "INSERT INTO telemetry VALUES(1,1705322000,412.5,92.25,40.125,12.0469,30.5,"
        "5.02344,2.25,3.30859,1.5,800,0);"
        "INSERT INTO telemetry VALUES(2,1705322001,0.0001234567,0,-3.5,11.96875,-0.5,"
        "4.75,0,3.135,0,0,0);"
        "INSERT INTO telemetry VALUES(3,1705322002,1599.9999,99.99,89.5,12.6,133.25,"
        "5.25,21.75,3.465,19.5,2047,0);"
        "INSERT INTO telemetry VALUES(4,1705322003,5000,92,40,12,30,5,2,3.3,1.5,800,257);"
        "INSERT INTO telemetry VALUES(5,1705322090,123456789,1e-7,1e21,12,30,5,2,3.3,1.5,800,0);"
        "INSERT INTO energy_minute VALUES(%lld,500.0,550.0,30.0,30.0,30,%lld);"
        "INSERT INTO energy_minute VALUES(%lld,1000.0,1100.0,60.0,60.0,60,%lld);"
        "INSERT INTO energy_minute VALUES(%lld,12.3456789,13.5,59.5,58.25,59,%lld);"
        "INSERT INTO energy_total VALUES(1,1512.3456789,1663.5,149.5,148.25,149,%lld,%lld,%lld);",
        (long long)(minute - 86400), (long long)(TEST_NOW_UTC - 86400),
        (long long)minute, (long long)TEST_NOW_UTC,
        (long long)(minute - 2 * 86400), (long long)(TEST_NOW_UTC - 2 * 86400),
        (long long)(minute - 2 * 86400), (long long)minute, (long long)TEST_NOW_UTC);
    if (length <= 0 || (size_t)length >= sizeof(sql) ||
        sqlite3_exec(database, sql, NULL, NULL, NULL) != SQLITE_OK) {
        (void)fprintf(stderr, "sqlite: %s\n", sqlite3_errmsg(database));
        (void)sqlite3_close(database);
        return -1;
    }
    (void)sqlite3_close(database);
    return 0;
}

static size_t raw_request(const char *text, char *output, size_t capacity)
{
    struct sockaddr_in address;
    struct timespec retry_delay = {0, 20000000L};
    int socket_fd = -1;
    int attempt;
    size_t used = 0u;

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(TEST_PORT);
    (void)inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    for (attempt = 0; attempt < 50; ++attempt) {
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
    if (socket_fd < 0) {
        FAIL("connect failed");
    }
    if (send(socket_fd, text, strlen(text), 0) != (ssize_t)strlen(text)) {
        FAIL("send failed");
    }
    for (;;) {
        ssize_t received = recv(socket_fd, output + used, capacity - used - 1u, 0);

        if (received > 0) {
            used += (size_t)received;
            if (used + 1u >= capacity) {
                FAIL("response too large");
            }
        } else if (received == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    output[used] = '\0';
    (void)close(socket_fd);
    return used;
}

/* Removes the fields added in 1.3.0 and recomputes Content-Length. */
static size_t normalize(char *text, size_t length)
{
    static const char *const prefixes[] = {",\"quality\":", ",\"source\":\"",
                                           ",\"age_seconds\":"};
    char *body;
    char *header;
    size_t index;

    for (index = 0u; index < sizeof(prefixes) / sizeof(prefixes[0]); ++index) {
        char *position;

        while ((position = strstr(text, prefixes[index])) != NULL) {
            char *end = position + strlen(prefixes[index]);

            if (index == 0u || index == 2u) {
                if (index == 2u && strncmp(end, "null", 4u) == 0) {
                    end += 4;
                }
                while (*end >= '0' && *end <= '9') {
                    ++end;
                }
            } else {
                end = strchr(end, '"');
                if (end == NULL) {
                    FAIL("unterminated source field");
                }
                ++end;
            }
            memmove(position, end, strlen(end) + 1u);
            length -= (size_t)(end - position);
        }
    }
    body = strstr(text, "\r\n\r\n");
    header = strstr(text, "Content-Length: ");
    if (body != NULL && header != NULL && header < body) {
        char replacement[32];
        char *value_end = strstr(header, "\r\n");
        size_t body_length = length - (size_t)(body + 4 - text);
        int written = snprintf(replacement, sizeof(replacement),
                               "Content-Length: %zu", body_length);

        memmove(header + written, value_end, strlen(value_end) + 1u);
        memcpy(header, replacement, (size_t)written);
        length = strlen(text);
    }
    return length;
}

static size_t read_file(const char *path, char *output, size_t capacity)
{
    FILE *file = fopen(path, "rb");
    size_t length;

    if (file == NULL) {
        FAIL("missing golden file %s", path);
    }
    length = fread(output, 1u, capacity - 1u, file);
    output[length] = '\0';
    (void)fclose(file);
    return length;
}

static void write_file(const char *path, const char *data, size_t length)
{
    FILE *file = fopen(path, "wb");

    if (file == NULL || fwrite(data, 1u, length, file) != length ||
        fclose(file) != 0) {
        FAIL("cannot write %s", path);
    }
}

#ifdef PSUD_API_HAS_QUALITY
static void check_contains(const char *needle)
{
    if (strstr(response, needle) == NULL) {
        FAIL("expected %s in:\n%s", needle, response);
    }
}
#endif

int main(int argc, char **argv)
{
    char path[] = "/tmp/psud-api-compat-XXXXXX";
    const char *record_dir = NULL;
    api_config_t config;
    api_server_t *server = NULL;
    psu_telemetry_t telemetry;
    size_t index;
    int fd;

    if (argc == 3 && strcmp(argv[1], "--record") == 0) {
        record_dir = argv[2];
    }
    fd = mkstemp(path);
    if (fd < 0) {
        FAIL("mkstemp");
    }
    (void)close(fd);
    (void)unlink(path);
    if (setenv("TZ", "Europe/Warsaw", 1) != 0) {
        FAIL("setenv");
    }
    tzset();
    if (create_database(path) != 0) {
        FAIL("create database");
    }
    memset(&config, 0, sizeof(config));
    config.listen_address = "127.0.0.1";
    config.port = TEST_PORT;
    config.database_path = path;
    config.timezone = "Europe/Warsaw";
    config.clock_override_utc = TEST_NOW_UTC;
    if (api_start(&server, &config) != 0) {
        FAIL("api_start");
    }

    memset(&telemetry, 0, sizeof(telemetry));
    telemetry.timestamp_utc = 1705322095;
    telemetry.total_power_w = 412.0;
    telemetry.efficiency_percent = 92.125;
    telemetry.temperature_c = 40.0;
    telemetry.voltage_12v = 12.046875;
    telemetry.current_12v = 30.0;
    telemetry.voltage_5v = 5.0234375;
    telemetry.current_5v = 2.0;
    telemetry.voltage_3v3 = 3.30859375;
    telemetry.current_3v3 = 1.5;
    telemetry.fan_rpm = 800.0;

    for (index = 0u; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        char file_path[512];
        size_t length;

        if (index == 2u) {
            api_publish(server, &telemetry);
        }
        length = raw_request(cases[index].request, response, sizeof(response));
        (void)snprintf(file_path, sizeof(file_path), "%s/%s.http",
                       record_dir != NULL ? record_dir : GOLDEN_DIR,
                       cases[index].name);
        if (record_dir != NULL) {
            write_file(file_path, response, length);
            continue;
        }
        length = normalize(response, length);
        if (read_file(file_path, golden, sizeof(golden)) != length ||
            memcmp(golden, response, length) != 0) {
            FAIL("%s differs from 1.2.0\n--- expected ---\n%s\n--- actual ---\n%s",
                 cases[index].name, golden, response);
        }
    }
    if (record_dir != NULL) {
        api_stop(server);
        (void)unlink(path);
        (void)puts("test_api_compat: recorded");
        return 0;
    }

#ifdef PSUD_API_HAS_QUALITY
    /* New 1.3.0 fields. */
    (void)raw_request("GET /api/v1/telemetry/latest HTTP/1.1\r\n\r\n",
                      response, sizeof(response));
    check_contains("\"fan_rpm\":800,\"quality\":0},\"source\":\"hardware\",");
#ifdef PSUD_API_HAS_HEALTH
    /* Sample 1705322095, test clock 1705322096: age 1 s. */
    check_contains("\"source\":\"hardware\",\"age_seconds\":1}");
#endif
    api_publish_ex(server, &telemetry, 0x101u);
    (void)raw_request("GET /api/v1/telemetry/latest HTTP/1.1\r\n\r\n",
                      response, sizeof(response));
    check_contains("\"quality\":257}");
    (void)raw_request("GET /api/v1/telemetry/history?limit=10 HTTP/1.1\r\n\r\n",
                      response, sizeof(response));
    check_contains("\"total_power_w\":5000,");
    check_contains("\"fan_rpm\":800,\"quality\":257}");
    (void)raw_request("GET /api/v1/debug/raw-frames HTTP/1.1\r\n\r\n",
                      response, sizeof(response));
    check_contains("HTTP/1.1 404 Not Found");
    check_contains("raw frame capture disabled");

    /* Infinity in the database: JSON with null instead of "inf" (1.2.0 gave
     * invalid JSON). NaN cannot be stored in SQLite (it becomes NULL). */
    {
        sqlite3 *database = NULL;

        if (sqlite3_open(path, &database) != SQLITE_OK ||
            sqlite3_exec(database,
                         "INSERT INTO telemetry VALUES(6,1705322091,9e999,92,40,12,"
                         "30,5,2,3.3,1.5,800,2);", NULL, NULL, NULL) != SQLITE_OK) {
            FAIL("insert inf");
        }
        (void)sqlite3_close(database);
    }
    (void)raw_request("GET /api/v1/telemetry/history?from=1705322091&to=1705322091 HTTP/1.1\r\n\r\n",
                      response, sizeof(response));
    check_contains("\"total_power_w\":null,");
    if (strstr(response, "inf") != NULL) {
        FAIL("non-finite value leaked into JSON: %s", response);
    }
    telemetry.total_power_w = NAN;
    api_publish_ex(server, &telemetry, 2u);
    (void)raw_request("GET /api/v1/telemetry/latest HTTP/1.1\r\n\r\n",
                      response, sizeof(response));
    check_contains("\"total_power_w\":null,");
#endif

    api_stop(server);
    (void)unlink(path);
    (void)printf("test_api_compat: OK (%zu responses identical to 1.2.0)\n",
                 sizeof(cases) / sizeof(cases[0]));
    return 0;
}
