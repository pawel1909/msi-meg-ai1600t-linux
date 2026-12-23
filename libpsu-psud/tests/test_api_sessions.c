/*
 * /api/v1/sessions... on a real API server (test port):
 * write protection (Host, X-PSU-Client, Origin, Sec-Fetch-Site,
 * Content-Type), requests with a body (Content-Length, body in two
 * parts, 413, Transfer-Encoding), start/stop and codes 409/404/405, list
 * with filters, details with statistics, comparison, profiles, write limit
 * (429), --api-read-only mode, database without a sessions table (503),
 * revision 7, no changes for POST on the old paths.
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

#define TEST_PORT 19196u
#define TEST_NOW_UTC INT64_C(1700100000)
#define RESPONSE_SIZE (1024u * 1024u)

static char *response;

static int connect_server(void)
{
    struct sockaddr_in address;
    struct timespec retry_delay = {0, 20000000L};
    int socket_fd = -1;
    int attempt;

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(TEST_PORT);
    (void)inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    for (attempt = 0; attempt < 100; ++attempt) {
        socket_fd = socket(AF_INET, SOCK_STREAM, 0);
        if (socket_fd >= 0 &&
            connect(socket_fd, (struct sockaddr *)&address, sizeof(address)) == 0) {
            return socket_fd;
        }
        if (socket_fd >= 0) {
            (void)close(socket_fd);
            socket_fd = -1;
        }
        (void)nanosleep(&retry_delay, NULL);
    }
    TEST_CHECK(socket_fd >= 0);
    return -1;
}

static void read_all(int socket_fd)
{
    size_t used = 0u;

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

/* Sends a raw request (optionally in two parts with a pause). */
static void raw(const char *first, const char *second)
{
    int socket_fd = connect_server();
    struct timespec pause = {0, 150000000L};

    TEST_CHECK(send(socket_fd, first, strlen(first), 0) == (ssize_t)strlen(first));
    if (second != NULL) {
        (void)nanosleep(&pause, NULL);
        TEST_CHECK(send(socket_fd, second, strlen(second), 0) == (ssize_t)strlen(second));
    }
    read_all(socket_fd);
}

static void get(const char *target)
{
    char text[600];

    (void)snprintf(text, sizeof(text), "GET %s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n\r\n",
                   target, TEST_PORT);
    raw(text, NULL);
}

/* POST with typical client headers; extra = additional header lines. */
static void post(const char *target, const char *extra, const char *body)
{
    char text[4096];

    (void)snprintf(text, sizeof(text),
                   "POST %s HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n%s"
                   "Content-Type: application/json\r\nContent-Length: %zu\r\n\r\n%s",
                   target, TEST_PORT, extra, strlen(body), body);
    raw(text, NULL);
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

static void fill_database(const char *path)
{
    psu_db_t *db = NULL;
    char error[256];
    psud_sample_t samples[120];
    int index;

    TEST_CHECK(db_open(&db, path, 5u, error, sizeof(error)) == 0);
    memset(samples, 0, sizeof(samples));
    /* 120 s at 300 W ending at TEST_NOW_UTC - 1000. */
    for (index = 0; index < 120; ++index) {
        samples[index].telemetry.timestamp_utc = TEST_NOW_UTC - 1120 + index;
        samples[index].telemetry.total_power_w = 300.0;
        samples[index].telemetry.efficiency_percent = 92.0;
        samples[index].telemetry.temperature_c = 41.0;
        samples[index].telemetry.voltage_12v = 12.05;
        samples[index].telemetry.current_12v = 24.9;
        samples[index].telemetry.voltage_5v = 5.0;
        samples[index].telemetry.voltage_3v3 = 3.3;
        samples[index].telemetry.fan_rpm = 650.0;
    }
    TEST_CHECK(db_insert_samples(db, samples, 120u, 0u, 120u) == 0);
    db_close(db);
}

/* Inserts a finished session directly (times differ from the test clock). */
static void insert_session(const char *path, const char *profile, int64_t start,
                           int64_t stop)
{
    sqlite3 *database = NULL;
    char sql[512];

    TEST_CHECK(sqlite3_open(path, &database) == SQLITE_OK);
    (void)snprintf(sql, sizeof(sql),
                   "INSERT INTO sessions(profile,name,note,start_utc,stop_utc,source,"
                   "start_client,stop_client,updated_utc) VALUES('%s','','',%lld,%lld,"
                   "'hardware','test','test',%lld);", profile, (long long)start,
                   (long long)stop, (long long)stop);
    TEST_CHECK(sqlite3_exec(database, sql, NULL, NULL, NULL) == SQLITE_OK);
    (void)sqlite3_close(database);
}

static void start_server(api_server_t **server, const char *database_path, bool read_only)
{
    api_config_t config;

    memset(&config, 0, sizeof(config));
    config.listen_address = "127.0.0.1";
    config.port = TEST_PORT;
    config.database_path = database_path;
    config.timezone = "UTC";
    config.clock_override_utc = TEST_NOW_UTC;
    config.check_host = true;
    config.sample_ms = 1000u;
    config.flush_seconds = 60u;
    config.read_only = read_only;
    TEST_CHECK(api_start(server, &config) == 0);
}

#define CLIENT "X-PSU-Client: test-suite\r\n"

static void test_protection(void)
{
    char text[1024];

    /* Without X-PSU-Client (what an HTML form or fetch without preflight sends). */
    post("/api/v1/sessions/start", "", "{}");
    expect("HTTP/1.1 403 Forbidden");
    expect("X-PSU-Client");
    post("/api/v1/sessions/start", "X-PSU-Client: <bad>\r\n", "{}");
    expect("HTTP/1.1 403");
    /* Obce Origin, "null", https i Origin z innym hostem. */
    post("/api/v1/sessions/start", CLIENT "Origin: http://evil.example\r\n", "{}");
    expect("HTTP/1.1 403");
    expect("cross-origin request rejected");
    post("/api/v1/sessions/start", CLIENT "Origin: null\r\n", "{}");
    expect("HTTP/1.1 403");
    post("/api/v1/sessions/start", CLIENT "Origin: http://localhost.evil.example\r\n", "{}");
    expect("HTTP/1.1 403");
    post("/api/v1/sessions/start", CLIENT "Origin: https://127.0.0.1\r\n", "{}");
    expect("HTTP/1.1 403");
    post("/api/v1/sessions/start", CLIENT "Sec-Fetch-Site: cross-site\r\n", "{}");
    expect("HTTP/1.1 403");
    expect("cross-site");
    /* Foreign Host (DNS rebinding) - the check applies to POST too. */
    (void)snprintf(text, sizeof(text),
                   "POST /api/v1/sessions/start HTTP/1.1\r\nHost: evil.example:%u\r\n"
                   CLIENT "Content-Type: application/json\r\nContent-Length: 2\r\n\r\n{}",
                   TEST_PORT);
    raw(text, NULL);
    expect("HTTP/1.1 403");
    expect("host not allowed");
    /* Body without a JSON Content-Type (simple form). */
    (void)snprintf(text, sizeof(text),
                   "POST /api/v1/sessions/start HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n" CLIENT
                   "Content-Type: text/plain\r\nContent-Length: 2\r\n\r\n{}", TEST_PORT);
    raw(text, NULL);
    expect("HTTP/1.1 415");
    /* HTTP layer: body too large, Transfer-Encoding, bad length. */
    (void)snprintf(text, sizeof(text),
                   "POST /api/v1/sessions/start HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n" CLIENT
                   "Content-Type: application/json\r\nContent-Length: 5000\r\n\r\n{",
                   TEST_PORT);
    raw(text, NULL);
    expect("HTTP/1.1 413");
    (void)snprintf(text, sizeof(text),
                   "POST /api/v1/sessions/start HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n" CLIENT
                   "Transfer-Encoding: chunked\r\n\r\n2\r\n{}\r\n0\r\n\r\n", TEST_PORT);
    raw(text, NULL);
    expect("HTTP/1.1 400");
    (void)snprintf(text, sizeof(text),
                   "POST /api/v1/sessions/start HTTP/1.1\r\nHost: 127.0.0.1:%u\r\n" CLIENT
                   "Content-Length: -1\r\n\r\n", TEST_PORT);
    raw(text, NULL);
    expect("HTTP/1.1 400");
    /* Metody. */
    get("/api/v1/sessions/start");
    expect("HTTP/1.1 405");
    expect("POST required");
    post("/api/v1/sessions", CLIENT, "{}");
    expect("HTTP/1.1 405");
    expect("GET required");
    raw("POST /api/v1/telemetry/latest HTTP/1.1\r\nContent-Length: 0\r\n\r\n", NULL);
    expect("HTTP/1.1 405 Method Not Allowed");
    expect("{\"error\":\"GET required\"}");
    /* Bad body. */
    post("/api/v1/sessions/start", CLIENT, "{\"profile\":\"Not Valid\"}");
    expect("HTTP/1.1 400");
    expect("profile:");
    post("/api/v1/sessions/start", CLIENT, "{\"unknown\":1}");
    expect("unknown field: unknown");
    post("/api/v1/sessions/start", CLIENT, "not json");
    expect("HTTP/1.1 400");
    get("/api/v1/sessions/current");
    expect("{\"session\":null,\"writable\":true,\"source\":\"hardware\"}");
}

static void test_lifecycle(const char *database_path)
{
    char text[1024];

    /* Start; the body is sent separately after the headers (the server waits for it). */
    (void)snprintf(text, sizeof(text),
                   "POST /api/v1/sessions/start HTTP/1.1\r\nHost: localhost:%u\r\n" CLIENT
                   "Origin: http://localhost:%u\r\nSec-Fetch-Site: same-origin\r\n"
                   "Content-Type: application/json; charset=utf-8\r\n"
                   "Content-Length: %zu\r\n\r\n", TEST_PORT, TEST_PORT,
                   strlen("{\"profile\":\"benchmark\",\"name\":\"Cinebench \\\"R23\\\"\","
                          "\"note\":\"é\\n2\"}"));
    raw(text, "{\"profile\":\"benchmark\",\"name\":\"Cinebench \\\"R23\\\"\",\"note\":\"é\\n2\"}");
    expect("HTTP/1.1 200 OK");
    expect("{\"session\":{\"id\":3,\"profile\":\"benchmark\",\"builtin_profile\":true,"
           "\"name\":\"Cinebench \\\"R23\\\"\",\"note\":\"é\\n2\",\"start_utc\":1700100000,"
           "\"stop_utc\":null,\"active\":true,\"duration_seconds\":0,\"source\":\"hardware\","
           "\"start_client\":\"test-suite\",\"stop_client\":null}}");
    post("/api/v1/sessions/start", CLIENT, "");
    expect("HTTP/1.1 409 Conflict");
    expect("\"active_session_id\":3");
    get("/api/v1/sessions/current");
    expect("\"session\":{\"id\":3,");
    get("/api/v1/sessions?active=1");
    expect("\"count\":1,");
    expect("\"id\":3,");

    post("/api/v1/sessions/stop", CLIENT, "{\"id\":1}");
    expect("HTTP/1.1 409");
    expect("session already stopped");
    post("/api/v1/sessions/stop", CLIENT, "{\"id\":99}");
    expect("HTTP/1.1 404");
    post("/api/v1/sessions/stop", "X-PSU-Client: psuctl\r\n", "{\"note\":\"done\"}");
    expect("HTTP/1.1 200 OK");
    expect("\"stop_utc\":1700100000,\"active\":false");
    expect("\"note\":\"done\"");
    expect("\"stop_client\":\"psuctl\"");
    post("/api/v1/sessions/stop", CLIENT, "");
    expect("HTTP/1.1 409");
    expect("no active session");

    /* List: newest first; filters. */
    get("/api/v1/sessions");
    expect("\"count\":3,\"truncated\":false}");
    TEST_CHECK(strstr(response, "\"id\":3,") < strstr(response, "\"id\":2,") &&
               strstr(response, "\"id\":2,") < strstr(response, "\"id\":1,"));
    get("/api/v1/sessions?profile=gaming");
    expect("\"count\":1,");
    expect("\"id\":1,");
    get("/api/v1/sessions?limit=1");
    expect("\"count\":1,\"truncated\":true}");
    get("/api/v1/sessions?active=0&from=1700098800&to=1700099000");
    expect("\"count\":1,");
    expect("\"id\":1,");
    get("/api/v1/sessions?limit=0");
    expect("HTTP/1.1 400");
    get("/api/v1/sessions?profile=Bad%20x");
    expect("HTTP/1.1 400");
    get("/api/v1/sessions?active=maybe");
    expect("HTTP/1.1 400");

    /* Details: session 1 covers 60 samples at 300 W. */
    get("/api/v1/sessions/1");
    expect("HTTP/1.1 200 OK");
    expect("\"stats\":{\"resolution\":\"raw\",\"from\":1700098900,\"to\":1700098959,"
           "\"duration_seconds\":59,\"samples\":60,\"flagged_samples\":0,"
           "\"valid_samples\":60,\"coverage_percent\":100,\"energy_wh\":5,");
    expect("\"total_power_w\":{\"avg\":300,\"min\":300,\"max\":300}");
    expect("\"fan_rpm\":{\"avg\":650,");
    expect("\"events\":{\"total\":0,\"info\":0,\"warning\":0,\"critical\":0}");
    (void)database_path;
    get("/api/v1/sessions/99");
    expect("HTTP/1.1 404");
    get("/api/v1/sessions/abc");
    expect("HTTP/1.1 404");
    get("/api/v1/sessions/0");
    expect("HTTP/1.1 404");

    get("/api/v1/sessions/compare?ids=1,2");
    expect("HTTP/1.1 200 OK");
    expect("{\"sessions\":[{\"session\":{\"id\":1,");
    expect("]}");
    TEST_CHECK(strstr(response, "\"session\":{\"id\":2,") != NULL);
    get("/api/v1/sessions/compare?ids=1");
    expect("HTTP/1.1 400");
    get("/api/v1/sessions/compare?ids=1,1");
    expect("HTTP/1.1 400");
    get("/api/v1/sessions/compare?ids=1,2,3,4,5");
    expect("HTTP/1.1 400");
    get("/api/v1/sessions/compare?ids=1,99");
    expect("HTTP/1.1 404");
    expect("session 99 not found");

    get("/api/v1/sessions/profiles");
    expect("{\"default\":\"custom\",\"builtin\":[\"idle\",\"gaming\",\"high_load\","
           "\"benchmark\"],\"used\":[");
    expect("{\"profile\":\"my-render\",\"builtin\":false,\"count\":1,");
    expect("{\"profile\":\"benchmark\",\"builtin\":true,\"count\":1,");
}

static void test_rate_limit(void)
{
    int index;

    /* Write counter: after 10 changes in 10 s further ones get 429. */
    for (index = 0; index < 12; ++index) {
        post("/api/v1/sessions/stop", CLIENT, "");
    }
    expect("HTTP/1.1 429");
}

int main(void)
{
    char directory[] = "/tmp/psud-api-sessions-XXXXXX";
    char database_path[512];
    char target[512];
    api_server_t *server = NULL;
    sqlite3 *database = NULL;

    response = malloc(RESPONSE_SIZE);
    TEST_CHECK(response != NULL);
    TEST_CHECK(mkdtemp(directory) != NULL);
    (void)snprintf(database_path, sizeof(database_path), "%s/telemetry.db", directory);
    fill_database(database_path);
    insert_session(database_path, "gaming", TEST_NOW_UTC - 1100, TEST_NOW_UTC - 1041);
    insert_session(database_path, "my-render", TEST_NOW_UTC - 600, TEST_NOW_UTC - 300);
    start_server(&server, database_path, false);

    get("/api/v1/version");
    expect("\"revision\":7");
    test_protection();
    test_lifecycle(database_path);
    test_rate_limit();
    api_stop(server);
    server = NULL;

    /* Read-only mode: reading works, writing gives 403. */
    start_server(&server, database_path, true);
    get("/api/v1/sessions/current");
    expect("\"writable\":false");
    post("/api/v1/sessions/start", CLIENT, "{}");
    expect("HTTP/1.1 403");
    expect("read-only");
    get("/api/v1/sessions");
    expect("\"count\":3,");
    api_stop(server);
    server = NULL;

    /* Database from before schema 5: 503 for reads and writes. */
    TEST_CHECK(sqlite3_open(database_path, &database) == SQLITE_OK);
    TEST_CHECK(sqlite3_exec(database, "DROP TABLE sessions; PRAGMA user_version=4;",
                            NULL, NULL, NULL) == SQLITE_OK);
    (void)sqlite3_close(database);
    start_server(&server, database_path, false);
    get("/api/v1/sessions");
    expect("HTTP/1.1 503");
    expect("schema < 5");
    post("/api/v1/sessions/start", CLIENT, "{}");
    expect("HTTP/1.1 503");
    reject("\"session\":{");
    get("/api/v1/telemetry/latest");
    expect("HTTP/1.1 200 OK");
    api_stop(server);

    (void)snprintf(target, sizeof(target), "rm -rf '%s'", directory);
    TEST_CHECK(system(target) == 0);
    free(response);
    (void)printf("test_api_sessions: OK\n");
    return 0;
}
