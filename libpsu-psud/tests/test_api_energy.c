#define _POSIX_C_SOURCE 200809L

#include "api.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <sqlite3.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define TEST_PORT 19187u
#define TEST_NOW_UTC INT64_C(1705322096)

static int create_database(const char *path, int64_t now_utc)
{
    sqlite3 *database = NULL;
    char sql[2048];
    int64_t minute = (now_utc / 60) * 60;
    int length;
    int result;

    result = sqlite3_open_v2(path, &database,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL);
    if (result != SQLITE_OK) {
        return -1;
    }
    length = snprintf(
        sql, sizeof(sql),
        "CREATE TABLE telemetry(timestamp_utc INTEGER NOT NULL);"
        "CREATE TABLE energy_minute("
        "minute_start_utc INTEGER PRIMARY KEY,"
        "reported_energy_wh REAL NOT NULL,"
        "estimated_input_energy_wh REAL NOT NULL,"
        "reported_coverage_seconds REAL NOT NULL,"
        "input_coverage_seconds REAL NOT NULL,"
        "segment_count INTEGER NOT NULL,"
        "updated_at_utc INTEGER NOT NULL);"
        "CREATE TABLE energy_total("
        "singleton INTEGER PRIMARY KEY,"
        "reported_energy_wh REAL NOT NULL,"
        "estimated_input_energy_wh REAL NOT NULL,"
        "reported_coverage_seconds REAL NOT NULL,"
        "input_coverage_seconds REAL NOT NULL,"
        "segment_count INTEGER NOT NULL,"
        "first_minute_utc INTEGER NOT NULL,"
        "last_minute_utc INTEGER NOT NULL,"
        "updated_at_utc INTEGER NOT NULL);"
        "INSERT INTO telemetry VALUES(%" PRId64 ");"
        "INSERT INTO energy_minute VALUES("
        "%" PRId64 ",500.0,550.0,30.0,30.0,30,%" PRId64 ");"
        "INSERT INTO energy_minute VALUES("
        "%" PRId64 ",1000.0,1100.0,60.0,60.0,60,%" PRId64 ");"
        "INSERT INTO energy_total VALUES("
        "1,1500.0,1650.0,90.0,90.0,90,%" PRId64 ",%" PRId64
        ",%" PRId64 ");",
        now_utc - 1,
        minute - INT64_C(86400), now_utc - INT64_C(86400),
        minute, now_utc,
        minute - INT64_C(86400), minute, now_utc);
    if (length <= 0 || (size_t)length >= sizeof(sql) ||
        sqlite3_exec(database, sql, NULL, NULL, NULL) != SQLITE_OK) {
        (void)sqlite3_close(database);
        return -1;
    }
    (void)sqlite3_close(database);
    return 0;
}

static int request(const char *target, char *response, size_t capacity)
{
    struct sockaddr_in address;
    struct timespec retry_delay = {0, 20000000L};
    char message[512];
    int socket_fd = -1;
    int length;
    int attempt;
    size_t used = 0u;

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(TEST_PORT);
    if (inet_pton(AF_INET, "127.0.0.1", &address.sin_addr) != 1) {
        return -1;
    }
    for (attempt = 0; attempt < 20; ++attempt) {
        socket_fd = socket(AF_INET, SOCK_STREAM, 0);
        if (socket_fd >= 0 &&
            connect(socket_fd, (struct sockaddr *)&address,
                    sizeof(address)) == 0) {
            break;
        }
        if (socket_fd >= 0) {
            (void)close(socket_fd);
            socket_fd = -1;
        }
        (void)nanosleep(&retry_delay, NULL);
    }
    if (socket_fd < 0) {
        return -1;
    }
    length = snprintf(message, sizeof(message),
                      "GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\n"
                      "Connection: close\r\n\r\n", target);
    if (length <= 0 || (size_t)length >= sizeof(message) ||
        send(socket_fd, message, (size_t)length, 0) != length) {
        (void)close(socket_fd);
        return -1;
    }
    while (used + 1u < capacity) {
        ssize_t received = recv(socket_fd, response + used,
                                capacity - used - 1u, 0);
        if (received > 0) {
            used += (size_t)received;
        } else if (received == 0) {
            break;
        } else if (errno != EINTR) {
            (void)close(socket_fd);
            return -1;
        }
    }
    response[used] = '\0';
    (void)close(socket_fd);
    return 0;
}

int main(void)
{
    char path[] = "/tmp/psud-api-energy-XXXXXX";
    char response[8192];
    api_config_t config;
    api_server_t *server = NULL;
    int file_descriptor = mkstemp(path);

    if (file_descriptor < 0) {
        return 1;
    }
    (void)close(file_descriptor);
    (void)unlink(path);
    if (setenv("TZ", "Europe/Warsaw", 1) != 0) {
        return 1;
    }
    tzset();
    if (create_database(path, TEST_NOW_UTC) != 0) {
        (void)unlink(path);
        return 1;
    }

    memset(&config, 0, sizeof(config));
    config.listen_address = "127.0.0.1";
    config.port = TEST_PORT;
    config.database_path = path;
    config.timezone = "Europe/Warsaw";
    config.clock_override_utc = TEST_NOW_UTC;
    if (api_start(&server, &config) != 0) {
        (void)unlink(path);
        return 1;
    }
    if (request("/api/v1/energy/today", response, sizeof(response)) != 0 ||
        strstr(response, "HTTP/1.1 200 OK") == NULL ||
        strstr(response, "\"date_local\":\"2024-01-15\"") == NULL ||
        strstr(response, "\"day_start_utc\":1705273200") == NULL ||
        strstr(response, "\"day_end_utc\":1705359600") == NULL ||
        strstr(response, "\"reported_energy_kwh\":1") == NULL ||
        strstr(response, "\"timezone\":\"Europe/Warsaw\"") == NULL) {
        (void)fprintf(stderr, "unexpected today response: %s\n", response);
        api_stop(server);
        (void)unlink(path);
        return 1;
    }
    if (request("/api/v1/energy/history?days=2",
                response, sizeof(response)) != 0 ||
        strstr(response, "HTTP/1.1 200 OK") == NULL ||
        strstr(response, "\"days\":[") == NULL ||
        strstr(response, "\"reported_energy_kwh\":1") == NULL) {
        (void)fprintf(stderr, "unexpected history response: %s\n", response);
        api_stop(server);
        (void)unlink(path);
        return 1;
    }
    if (request("/api/v1/energy/total", response, sizeof(response)) != 0 ||
        strstr(response, "HTTP/1.1 200 OK") == NULL ||
        strstr(response, "\"valid\":true") == NULL ||
        strstr(response, "\"reported_energy_kwh\":1.5") == NULL ||
        strstr(response, "\"estimated_input_energy_kwh\":1.65") == NULL ||
        strstr(response, "\"input_coverage_seconds\":90") == NULL ||
        strstr(response, "\"first_minute_utc\":1705235640") == NULL ||
        strstr(response, "\"last_minute_utc\":1705322040") == NULL) {
        (void)fprintf(stderr, "unexpected total response: %s\n", response);
        api_stop(server);
        (void)unlink(path);
        return 1;
    }

    api_stop(server);
    (void)unlink(path);
    (void)printf("API energy tests passed\n");
    return 0;
}
