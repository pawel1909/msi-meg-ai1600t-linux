#define _GNU_SOURCE

/*
 * psuctl - command line tool for psud. The only commands that write
 * anything through the API are session start/stop (session
 * metadata).
 *
 * psuctl has no USB access: all data comes from the local psud HTTP API
 * (the sole owner of PSU communication). It also checks the installation
 * on this computer (systemd, udev, files, versions, URL handler, widget).
 *
 * Exit codes:
 *   0  everything OK (or only INFO)       1  warnings (WARNING)
 *   2  errors (ERROR/CRITICAL)            3  psud API unreachable
 *   64 usage error
 *
 * Environment variables for tests (not needed in normal use):
 *   PSUCTL_ROOT       prefix of system paths (e.g. /usr/bin/psud)
 *   PSUCTL_SYSTEMCTL  command to use instead of systemctl
 *   PSUCTL_XDG_MIME   command to use instead of xdg-mime
 *   PSUCTL_PSUD       psud binary to read the version from (default ROOT/usr/bin/psud)
 *   PSUCTL_GUI        msipsumonitor binary to read the version from
 */

#include "json_reader.h"
#include "rules.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <grp.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef PSUD_VERSION
#define PSUD_VERSION "unknown"
#endif

#define EXIT_WARN 1
#define EXIT_ERR 2
#define EXIT_UNREACHABLE 3
#define EXIT_USAGE 64

#define MAX_RESPONSE (64u * 1024u * 1024u)
#define HISTORY_LIMIT 10000
#define MAX_CHECKS 64

typedef enum {
    LEVEL_OK = 0,
    LEVEL_INFO,
    LEVEL_WARNING,
    LEVEL_ERROR,
    LEVEL_CRITICAL
} level_t;

static const char *const level_names[] = {"OK", "INFO", "WARNING", "ERROR", "CRITICAL"};

typedef struct {
    char id[48];
    level_t level;
    char title[96];
    char detail[512];
} check_t;

typedef struct {
    check_t items[MAX_CHECKS];
    size_t count;
} check_list_t;

typedef struct {
    char *data;
    size_t length;
} buffer_t;

static const char *api_host = "127.0.0.1";
static unsigned int api_port = 9187u;
static int timeout_ms = 3000;

/* ------------------------------------------------------------------ */
/* Pomocnicze                                                          */
/* ------------------------------------------------------------------ */

static void die_usage(const char *message)
{
    if (message != NULL) {
        (void)fprintf(stderr, "psuctl: %s\n", message);
    }
    (void)fprintf(stderr,
        "Usage: psuctl [--host ADDRESS] [--port N] [--timeout S] COMMAND\n"
        "\n"
        "Commands:\n"
        "  status                         short psud status and the latest sample\n"
        "  health [--json]                /api/v1/health state\n"
        "  version [--json]               versions of the daemon, libpsu, API and database\n"
        "  diagnose [--json | --html FILE] [--no-client-checks]\n"
        "                                 full diagnostics (daemon + this computer)\n"
        "  export [--from T] [--to T] [--format csv|json] [--output FILE]\n"
        "         [--resolution raw|1m|1h] [--fields FIELD,FIELD...]\n"
        "                                 history export (default: 24 h of raw\n"
        "                                 samples); 1m/1h = aggregates min/avg/max\n"
        "                                 T: epoch seconds, YYYY-MM-DD, -24h, -7d\n"
        "  storage [--json]               database size, aggregates, retention state\n"
        "  retention preview [--raw-days N] [--minute-days N] [--hour-days N]\n"
        "                    [--debug-days N] [--json]\n"
        "                                 how many rows and MiB retention would delete\n"
        "                                 (deletes nothing; no options: current settings)\n"
        "  capture dump [--output FILE] [--replay]\n"
        "                                 captured raw frames (JSON) or a file\n"
        "                                 for psud --simulate (--replay)\n"
        "  capture on [N] | off [--config FILE] [--no-restart]\n"
        "                                 enables/disables capture in psud.conf\n"
        "                                 and restarts the service (needs sudo)\n"
        "  events [--from T] [--to T] [--type TYPE,...] [--level LEVEL,...]\n"
        "         [--active] [--limit N] [--json]\n"
        "                                 events and anomalies (default: 7 days)\n"
        "  events summary [--from T] [--to T] [--json]\n"
        "                                 event counts by type, level and rule\n"
        "  session [status] [--json]      measurement session in progress\n"
        "  session start [--profile P] [--name TEXT] [--note TEXT] [--json]\n"
        "                                 starts a session; P: idle, gaming,\n"
        "                                 high_load, benchmark or custom (a-z0-9_-)\n"
        "  session stop [--id N] [--note TEXT] [--json]\n"
        "                                 stops the current session (or the given id)\n"
        "  session show ID [--json]       a session with statistics\n"
        "  session compare ID ID [ID [ID]] [--json]\n"
        "                                 comparison of 2-4 sessions\n"
        "  sessions [--from T] [--to T] [--profile P] [--active] [--limit N] [--json]\n"
        "                                 session list (newest first)\n"
        "  rules check [FILE]             checks a rules file (default\n"
        "                                 " RULES_DEFAULT_PATH ") and prints\n"
        "                                 the rules psud would apply (no API)\n"
        "\n"
        "Exit codes: 0 OK, 1 warnings, 2 errors, 3 no API, 64 usage.\n");
    exit(EXIT_USAGE);
}

static void format_text(char *buffer, size_t size, const char *format, ...)
    __attribute__((format(printf, 3, 4)));

static void format_text(char *buffer, size_t size, const char *format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    (void)vsnprintf(buffer, size, format, arguments);
    va_end(arguments);
}

static const char *root_prefix(void)
{
    const char *root = getenv("PSUCTL_ROOT");

    return root != NULL ? root : "";
}

static void root_path(char *out, size_t size, const char *path)
{
    format_text(out, size, "%s%s", root_prefix(), path);
}

static bool file_exists(const char *path)
{
    struct stat info;

    return stat(path, &info) == 0;
}

static bool read_file(const char *path, buffer_t *out, size_t limit)
{
    FILE *file = fopen(path, "rb");
    char chunk[4096];
    size_t got;

    out->data = NULL;
    out->length = 0u;
    if (file == NULL) {
        return false;
    }
    while ((got = fread(chunk, 1u, sizeof(chunk), file)) > 0u) {
        char *grown;

        if (out->length + got > limit) {
            break;
        }
        grown = realloc(out->data, out->length + got + 1u);
        if (grown == NULL) {
            break;
        }
        out->data = grown;
        memcpy(out->data + out->length, chunk, got);
        out->length += got;
        out->data[out->length] = '\0';
    }
    (void)fclose(file);
    if (out->data == NULL) {
        out->data = calloc(1u, 1u);
    }
    return out->data != NULL;
}

static void add_check(check_list_t *list, const char *id, level_t level,
                      const char *title, const char *format, ...)
    __attribute__((format(printf, 5, 6)));

static void add_check(check_list_t *list, const char *id, level_t level,
                      const char *title, const char *format, ...)
{
    check_t *check;
    va_list arguments;

    if (list->count >= MAX_CHECKS) {
        return;
    }
    check = &list->items[list->count++];
    format_text(check->id, sizeof(check->id), "%s", id);
    check->level = level;
    format_text(check->title, sizeof(check->title), "%s", title);
    va_start(arguments, format);
    (void)vsnprintf(check->detail, sizeof(check->detail), format, arguments);
    va_end(arguments);
}

static level_t level_from_name(const char *name)
{
    size_t index;

    for (index = 0u; index < sizeof(level_names) / sizeof(level_names[0]); ++index) {
        if (name != NULL && strcmp(name, level_names[index]) == 0) {
            return (level_t)index;
        }
    }
    return LEVEL_WARNING;
}

static int exit_code_for(level_t level)
{
    if (level >= LEVEL_ERROR) {
        return EXIT_ERR;
    }
    return level == LEVEL_WARNING ? EXIT_WARN : 0;
}

/* Titles of the daemon-side checks (the detailed text comes from the API). */
static const char *daemon_check_title(const char *id, const char *fallback)
{
    static const struct {
        const char *id;
        const char *title;
    } titles[] = {
        {"usb.device", "USB device"},
        {"usb.permissions", "Device permissions"},
        {"usb.connection", "PSU connection"},
        {"usb.errors", "USB error counters"},
        {"data.freshness", "Latest sample"},
        {"data.quality", "Data quality"},
        {"db.api_connection", "Database (API read access)"},
        {"db.schema", "Database schema"},
        {"db.writes", "Database writes"},
        {"db.size", "Database size"},
        {"disk.free", "Free space"},
        {"config.listen", "API address"},
        {"config.host_check", "Host header check"},
        {"config.usb_options", "USB options"},
        {"config.capture", "Frame capture"},
        {"config.flush", "Flush interval"},
        {"daemon.source", "Data source"},
        {"sessions", "Measurement sessions"},
    };
    size_t index;

    for (index = 0u; index < sizeof(titles) / sizeof(titles[0]); ++index) {
        if (id != NULL && strcmp(id, titles[index].id) == 0) {
            return titles[index].title;
        }
    }
    return fallback;
}

static void format_local_time(int64_t utc, char *out, size_t size)
{
    time_t value = (time_t)utc;
    struct tm local;

    if (utc <= 0 || localtime_r(&value, &local) == NULL ||
        strftime(out, size, "%Y-%m-%d %H:%M:%S", &local) == 0u) {
        format_text(out, size, "-");
    }
}

static void format_duration(int64_t seconds, char *out, size_t size)
{
    if (seconds < 0) {
        format_text(out, size, "-");
    } else if (seconds < 120) {
        format_text(out, size, "%" PRId64 " s", seconds);
    } else if (seconds < 7200) {
        format_text(out, size, "%" PRId64 " min", seconds / 60);
    } else if (seconds < 172800) {
        format_text(out, size, "%" PRId64 " h %02" PRId64 " min", seconds / 3600,
                    (seconds % 3600) / 60);
    } else {
        format_text(out, size, "%" PRId64 " d %" PRId64 " h", seconds / 86400,
                    (seconds % 86400) / 3600);
    }
}

/* ------------------------------------------------------------------ */
/* HTTP                                                                */
/* ------------------------------------------------------------------ */

static int connect_api(void)
{
    struct sockaddr_in address;
    const char *host = strcmp(api_host, "localhost") == 0 ? "127.0.0.1" : api_host;
    struct pollfd poll_fd;
    int socket_fd;
    int result;
    int error = 0;
    socklen_t error_length = sizeof(error);

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons((uint16_t)api_port);
    if (inet_pton(AF_INET, host, &address.sin_addr) != 1) {
        errno = EINVAL;
        return -1;
    }
    socket_fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (socket_fd < 0) {
        return -1;
    }
    result = connect(socket_fd, (struct sockaddr *)&address, sizeof(address));
    if (result != 0 && errno != EINPROGRESS) {
        (void)close(socket_fd);
        return -1;
    }
    if (result != 0) {
        poll_fd.fd = socket_fd;
        poll_fd.events = POLLOUT;
        if (poll(&poll_fd, 1, timeout_ms) != 1 ||
            getsockopt(socket_fd, SOL_SOCKET, SO_ERROR, &error, &error_length) != 0 ||
            error != 0) {
            (void)close(socket_fd);
            errno = error != 0 ? error : ETIMEDOUT;
            return -1;
        }
    }
    return socket_fd;
}

/*
 * API request (GET, or POST with a JSON body). Returns the HTTP code
 * (>0) and the content in body ('\0'-terminated), or -1 when the API is
 * unreachable (errno set).
 */
static int http_request(const char *method, const char *target,
                        const char *payload, buffer_t *body)
{
    char request[4096];
    char *response = NULL;
    size_t used = 0u;
    size_t capacity = 0u;
    int socket_fd;
    int length;
    int status = 0;
    char *separator;
    int64_t deadline;
    struct timespec now;

    body->data = NULL;
    body->length = 0u;
    socket_fd = connect_api();
    if (socket_fd < 0) {
        return -1;
    }
    if (payload == NULL) {
        length = snprintf(request, sizeof(request),
                          "%s %s HTTP/1.1\r\nHost: %s:%u\r\nUser-Agent: psuctl/%s\r\n"
                          "Connection: close\r\n\r\n",
                          method, target, strcmp(api_host, "localhost") == 0 ? "127.0.0.1" :
                          api_host, api_port, PSUD_VERSION);
    } else {
        /* Session writes require X-PSU-Client and a JSON Content-Type. */
        length = snprintf(request, sizeof(request),
                          "%s %s HTTP/1.1\r\nHost: %s:%u\r\nUser-Agent: psuctl/%s\r\n"
                          "X-PSU-Client: psuctl\r\nContent-Type: application/json\r\n"
                          "Content-Length: %zu\r\nConnection: close\r\n\r\n%s",
                          method, target, strcmp(api_host, "localhost") == 0 ? "127.0.0.1" :
                          api_host, api_port, PSUD_VERSION, strlen(payload), payload);
    }
    if (length <= 0 || (size_t)length >= sizeof(request) ||
        send(socket_fd, request, (size_t)length, MSG_NOSIGNAL) != length) {
        (void)close(socket_fd);
        errno = EIO;
        return -1;
    }
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    deadline = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000 + timeout_ms * 10;
    for (;;) {
        struct pollfd poll_fd;
        ssize_t received;
        int64_t remaining;

        if (used + 65536u + 1u > capacity) {
            char *grown;

            if (capacity >= MAX_RESPONSE) {
                free(response);
                (void)close(socket_fd);
                errno = EFBIG;
                return -1;
            }
            capacity = capacity == 0u ? 65536u * 2u : capacity * 2u;
            grown = realloc(response, capacity);
            if (grown == NULL) {
                free(response);
                (void)close(socket_fd);
                errno = ENOMEM;
                return -1;
            }
            response = grown;
        }
        (void)clock_gettime(CLOCK_MONOTONIC, &now);
        remaining = deadline - ((int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
        poll_fd.fd = socket_fd;
        poll_fd.events = POLLIN;
        if (remaining <= 0 || poll(&poll_fd, 1, (int)remaining) != 1) {
            free(response);
            (void)close(socket_fd);
            errno = ETIMEDOUT;
            return -1;
        }
        received = recv(socket_fd, response + used, capacity - used - 1u, 0);
        if (received > 0) {
            used += (size_t)received;
            continue;
        }
        if (received < 0 && (errno == EINTR || errno == EAGAIN)) {
            continue;
        }
        break;
    }
    (void)close(socket_fd);
    if (response == NULL) {
        errno = EIO;
        return -1;
    }
    response[used] = '\0';
    if (sscanf(response, "HTTP/1.%*d %d", &status) != 1) {
        free(response);
        errno = EPROTO;
        return -1;
    }
    separator = strstr(response, "\r\n\r\n");
    if (separator == NULL) {
        free(response);
        errno = EPROTO;
        return -1;
    }
    separator += 4;
    body->length = used - (size_t)(separator - response);
    memmove(response, separator, body->length + 1u);
    body->data = response;
    return status;
}

static int http_get(const char *target, buffer_t *body)
{
    return http_request("GET", target, NULL, body);
}

/* GET + JSON parsing. Returns the HTTP code or -1; *root = NULL on error. */
static int fetch_json(const char *target, json_value_t **root, buffer_t *raw)
{
    buffer_t body;
    int status = http_get(target, &body);

    *root = NULL;
    if (raw != NULL) {
        raw->data = NULL;
        raw->length = 0u;
    }
    if (status < 0) {
        return status;
    }
    *root = json_parse(body.data, body.length, NULL, 0u);
    if (raw != NULL) {
        raw->data = body.data;
        raw->length = body.length;
    } else {
        free(body.data);
    }
    return status;
}

static void report_unreachable(void)
{
    (void)fprintf(stderr,
                  "psuctl: cannot connect to the psud API at %s:%u (%s).\n"
                  "Check: systemctl status psud.service\n",
                  api_host, api_port, strerror(errno));
}

/* ------------------------------------------------------------------ */
/* Running system commands (without a shell) */
/* ------------------------------------------------------------------ */

/* Runs a command and returns its exit code (or -1 when it cannot be
 * started). The first line of standard output goes to output. */
static int run_command_impl(const char *const argv[], char *output, size_t size,
                            bool first_line_only)
{
    int pipe_fd[2];
    pid_t child;
    int status = 0;
    size_t used = 0u;

    if (output != NULL && size > 0u) {
        output[0] = '\0';
    }
    if (pipe2(pipe_fd, O_CLOEXEC) != 0) {
        return -1;
    }
    child = fork();
    if (child < 0) {
        (void)close(pipe_fd[0]);
        (void)close(pipe_fd[1]);
        return -1;
    }
    if (child == 0) {
        int null_fd = open("/dev/null", O_RDWR | O_CLOEXEC);

        (void)dup2(pipe_fd[1], STDOUT_FILENO);
        if (null_fd >= 0) {
            (void)dup2(null_fd, STDERR_FILENO);
            (void)dup2(null_fd, STDIN_FILENO);
        }
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    (void)close(pipe_fd[1]);
    for (;;) {
        char chunk[512];
        ssize_t got = read(pipe_fd[0], chunk, sizeof(chunk));

        if (got > 0) {
            if (output != NULL && used + 1u < size) {
                size_t take = (size_t)got;

                if (take > size - used - 1u) {
                    take = size - used - 1u;
                }
                memcpy(output + used, chunk, take);
                used += take;
                output[used] = '\0';
            }
            continue;
        }
        if (got < 0 && errno == EINTR) {
            continue;
        }
        break;
    }
    (void)close(pipe_fd[0]);
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            return -1;
        }
    }
    if (output != NULL && first_line_only) {
        char *newline = strchr(output, '\n');

        if (newline != NULL) {
            *newline = '\0';
        }
    }
    if (!WIFEXITED(status)) {
        return -1;
    }
    return WEXITSTATUS(status) == 127 ? -1 : WEXITSTATUS(status);
}

static int run_command(const char *const argv[], char *output, size_t size)
{
    return run_command_impl(argv, output, size, true);
}

/* The whole standard output (up to size - 1 bytes). */
static int run_command_all(const char *const argv[], char *output, size_t size)
{
    return run_command_impl(argv, output, size, false);
}

static const char *command_name(const char *variable, const char *fallback)
{
    const char *value = getenv(variable);

    return value != NULL && value[0] != '\0' ? value : fallback;
}

/* ------------------------------------------------------------------ */
/* status / health / version                                           */
/* ------------------------------------------------------------------ */

static void print_value(const char *label, const json_value_t *value,
                        const char *unit)
{
    if (value != NULL && value->type == JSON_NUMBER) {
        (void)printf("%s %.6g%s", label, value->number, unit);
    } else {
        (void)printf("%s -", label);
    }
}

static int command_status(void)
{
    json_value_t *health = NULL;
    json_value_t *latest = NULL;
    const json_value_t *telemetry;
    const json_value_t *counters;
    char text[64];
    char when[32];
    const char *state;
    int status = fetch_json("/api/v1/health", &health, NULL);
    int result;

    if (status < 0) {
        report_unreachable();
        return EXIT_UNREACHABLE;
    }
    if (status == 404 || health == NULL) {
        json_free(health);
        (void)fprintf(stderr, "psuctl: psud has no /api/v1/health (version < 1.4.0?)\n");
        return EXIT_ERR;
    }
    (void)fetch_json("/api/v1/telemetry/latest", &latest, NULL);
    state = json_string(json_get(health, "status"), "?");
    (void)printf("State:            %s%s\n", state,
                 json_is_true(json_get(health, "connected")) ? " (PSU connected)" :
                 " (PSU not connected)");
    (void)printf("Data source:      %s\n", json_string(json_get(health, "source"), "?"));
    if (json_get(health, "reasons") != NULL && json_get(health, "reasons")->count > 0u) {
        const json_value_t *reasons = json_get(health, "reasons");
        size_t index;

        (void)printf("Reasons:          ");
        for (index = 0u; index < reasons->count; ++index) {
            (void)printf("%s%s", index > 0u ? "; " : "",
                         json_string(reasons->items[index], "?"));
        }
        (void)printf("\n");
    }
    telemetry = json_get(latest, "telemetry");
    if (json_get(health, "last_sample") != NULL &&
        json_get(health, "last_sample")->type == JSON_OBJECT) {
        format_duration((int64_t)json_number_or(json_path(health, "last_sample.age_seconds"), -1),
                        text, sizeof(text));
        format_local_time((int64_t)json_number_or(json_path(health, "last_sample.timestamp_utc"), 0),
                          when, sizeof(when));
        (void)printf("Latest sample:    %s ago (%s), quality %.0f\n", text, when,
                     json_number_or(json_path(health, "last_sample.quality"), 0));
    } else {
        (void)printf("Latest sample:    none\n");
    }
    if (telemetry != NULL && telemetry->type == JSON_OBJECT) {
        print_value("Power:           ", json_get(telemetry, "total_power_w"), " W");
        print_value("   Efficiency:", json_get(telemetry, "efficiency_percent"), " %");
        print_value("   Temperature:", json_get(telemetry, "temperature_c"), " °C\n");
        print_value("Rails:            12 V:", json_path(telemetry, "rails.12v.voltage_v"), " V");
        print_value(" /", json_path(telemetry, "rails.12v.current_a"), " A");
        print_value("   5 V:", json_path(telemetry, "rails.5v.voltage_v"), " V");
        print_value(" /", json_path(telemetry, "rails.5v.current_a"), " A");
        print_value("   3,3 V:", json_path(telemetry, "rails.3v3.voltage_v"), " V");
        print_value(" /", json_path(telemetry, "rails.3v3.current_a"), " A\n");
        print_value("Fan:              ", json_get(telemetry, "fan_rpm"), " rpm\n");
    }
    if (json_get(health, "last_error") != NULL &&
        json_get(health, "last_error")->type == JSON_OBJECT) {
        format_local_time((int64_t)json_number_or(json_path(health, "last_error.utc"), 0),
                          when, sizeof(when));
        (void)printf("Last USB error:   %s (%s), %s\n",
                     json_string(json_path(health, "last_error.name"), "?"),
                     json_string(json_path(health, "last_error.message"), "?"), when);
    }
    format_local_time((int64_t)json_number_or(json_path(health, "database.last_flush_utc"), 0),
                      when, sizeof(when));
    (void)printf("Database:         %s, schema %.0f, last write %s, %.0f samples in RAM\n",
                 strcmp(json_string(json_path(health, "database.api_connection"), ""),
                        "open") == 0 ? "open" : "UNAVAILABLE",
                 json_number_or(json_path(health, "database.schema_version"), -1),
                 when, json_number_or(json_path(health, "database.pending_samples"), 0));
    counters = json_get(health, "counters");
    (void)printf("USB errors:       timeouts %.0f, protocol %.0f, NAK %.0f, "
                 "disconnects %.0f, reconnects %.0f\n",
                 json_number_or(json_get(counters, "timeouts"), 0),
                 json_number_or(json_get(counters, "protocol_errors"), 0),
                 json_number_or(json_get(counters, "naks"), 0),
                 json_number_or(json_get(counters, "disconnects"), 0),
                 json_number_or(json_get(counters, "reconnects"), 0));
    format_duration((int64_t)json_number_or(json_get(health, "uptime_seconds"), -1),
                    text, sizeof(text));
    (void)printf("psud uptime:      %s\n", text);

    if (strcmp(state, "ok") == 0) {
        result = 0;
    } else if (strcmp(state, "degraded") == 0) {
        result = EXIT_WARN;
    } else {
        result = EXIT_ERR;
    }
    json_free(health);
    json_free(latest);
    return result;
}

static int command_raw(const char *target, bool json_output)
{
    json_value_t *root = NULL;
    buffer_t raw;
    int status = fetch_json(target, &root, &raw);
    int result = 0;

    if (status < 0) {
        report_unreachable();
        return EXIT_UNREACHABLE;
    }
    if (status != 200 || root == NULL) {
        (void)fprintf(stderr, "psuctl: %s: HTTP %d %s\n", target, status,
                      raw.data != NULL ? raw.data : "");
        json_free(root);
        free(raw.data);
        return EXIT_ERR;
    }
    if (json_output) {
        (void)fputs(raw.data, stdout);
    } else if (strcmp(target, "/api/v1/version") == 0) {
        (void)printf("psud:            %s\n", json_string(json_get(root, "daemon"), "?"));
        (void)printf("libpsu:          %s\n", json_string(json_get(root, "libpsu"), "?"));
        (void)printf("API:             %s, revision %.0f\n",
                     json_string(json_path(root, "api.path"), "?"),
                     json_number_or(json_path(root, "api.revision"), 0));
        (void)printf("Database schema: %.0f (supported %.0f)\n",
                     json_number_or(json_path(root, "database.schema_version"), -1),
                     json_number_or(json_path(root, "database.schema_supported"), -1));
        (void)printf("PSU model:       %s (%s:%s)\n",
                     json_string(json_path(root, "psu_model.name"), "?"),
                     json_string(json_path(root, "psu_model.vendor_id"), "?"),
                     json_string(json_path(root, "psu_model.product_id"), "?"));
        (void)printf("SQLite:          %s\n", json_string(json_get(root, "sqlite"), "?"));
        (void)printf("psuctl:          %s\n", PSUD_VERSION);
    } else {
        const char *state = json_string(json_get(root, "status"), "?");
        const json_value_t *reasons = json_get(root, "reasons");
        size_t index;

        (void)printf("%s\n", state);
        for (index = 0u; reasons != NULL && index < reasons->count; ++index) {
            (void)printf("  - %s\n", json_string(reasons->items[index], "?"));
        }
        result = strcmp(state, "ok") == 0 ? 0 :
                 strcmp(state, "degraded") == 0 ? EXIT_WARN : EXIT_ERR;
    }
    if (strcmp(target, "/api/v1/health") == 0 && json_output) {
        const char *state = json_string(json_get(root, "status"), "?");

        result = strcmp(state, "ok") == 0 ? 0 :
                 strcmp(state, "degraded") == 0 ? EXIT_WARN : EXIT_ERR;
    }
    json_free(root);
    free(raw.data);
    return result;
}

/* ------------------------------------------------------------------ */
/* diagnose: checks on the client side */
/* ------------------------------------------------------------------ */

static void check_systemd(check_list_t *list)
{
    const char *systemctl = command_name("PSUCTL_SYSTEMCTL", "systemctl");
    const char *active_argv[] = {systemctl, "is-active", "psud.service", NULL};
    const char *enabled_argv[] = {systemctl, "is-enabled", "psud.service", NULL};
    char output[128];
    int code = run_command(active_argv, output, sizeof(output));

    if (code < 0) {
        add_check(list, "client.systemd", LEVEL_INFO, "systemd service",
                  "cannot run %s (system without systemd?)", systemctl);
        return;
    }
    add_check(list, "client.systemd", code == 0 ? LEVEL_OK : LEVEL_ERROR,
              "systemd service", "psud.service: %s%s",
              output[0] != '\0' ? output : "state unknown (systemd not running?)",
              code == 0 ? "" : "; run: sudo systemctl enable --now psud.service");
    code = run_command(enabled_argv, output, sizeof(output));
    add_check(list, "client.systemd_enabled", code == 0 ? LEVEL_OK : LEVEL_WARNING,
              "Service autostart", "psud.service: %s",
              output[0] != '\0' ? output : "?");
}

static void check_udev_and_user(check_list_t *list)
{
    static const char *const rule_paths[] = {
        "/usr/lib/udev/rules.d/99-msi-psu.rules",
        "/etc/udev/rules.d/99-msi-psu.rules",
        "/usr/local/lib/udev/rules.d/99-msi-psu.rules",
    };
    char path[PATH_MAX];
    size_t index;
    bool found = false;

    for (index = 0u; index < sizeof(rule_paths) / sizeof(rule_paths[0]); ++index) {
        buffer_t content;

        root_path(path, sizeof(path), rule_paths[index]);
        if (!read_file(path, &content, 65536u)) {
            continue;
        }
        found = true;
        if (strstr(content.data, "0db0") != NULL &&
            strstr(content.data, "c9eb") != NULL &&
            strstr(content.data, "psud") != NULL) {
            add_check(list, "client.udev_rule", LEVEL_OK, "udev rule",
                      "%s (0db0:c9eb → group psud)", rule_paths[index]);
        } else {
            add_check(list, "client.udev_rule", LEVEL_WARNING, "udev rule",
                      "%s does not contain 0db0/c9eb/psud; check its content",
                      rule_paths[index]);
        }
        free(content.data);
        break;
    }
    if (!found) {
        add_check(list, "client.udev_rule", LEVEL_ERROR, "udev rule",
                  "99-msi-psu.rules missing; psud cannot open the USB device");
    }
    if (root_prefix()[0] != '\0') {
        add_check(list, "client.user_group", LEVEL_INFO, "psud user and group",
                  "skipped (PSUCTL_ROOT set)");
    } else if (getpwnam("psud") == NULL || getgrnam("psud") == NULL) {
        add_check(list, "client.user_group", LEVEL_ERROR, "psud user and group",
                  "psud user or group missing; run: sudo systemd-sysusers");
    } else {
        add_check(list, "client.user_group", LEVEL_OK, "psud user and group",
                  "present");
    }
}

static void check_files(check_list_t *list)
{
    static const char *const required[] = {
        "/usr/bin/psud", "/usr/lib/libpsu.so.1",
        "/usr/lib/systemd/system/psud.service", "/usr/lib/sysusers.d/psud.conf",
        "/etc/psud.conf",
    };
    char missing[400] = "";
    char path[PATH_MAX];
    size_t index;
    glob_t matches;

    for (index = 0u; index < sizeof(required) / sizeof(required[0]); ++index) {
        root_path(path, sizeof(path), required[index]);
        if (!file_exists(path)) {
            size_t used = strlen(missing);

            format_text(missing + used, sizeof(missing) - used, "%s%s",
                        used > 0u ? ", " : "", required[index]);
        }
    }
    if (missing[0] != '\0') {
        add_check(list, "client.files", LEVEL_ERROR, "Installed files",
                  "missing: %s", missing);
    } else {
        add_check(list, "client.files", LEVEL_OK, "Installed files",
                  "psud, libpsu.so.1, unit, sysusers and /etc/psud.conf are in place");
    }

    root_path(path, sizeof(path), "/usr/lib/libpsu.so.1.*");
    memset(&matches, 0, sizeof(matches));
    if (glob(path, 0, NULL, &matches) == 0 && matches.gl_pathc > 1u) {
        char names[400] = "";

        for (index = 0u; index < matches.gl_pathc; ++index) {
            const char *name = strrchr(matches.gl_pathv[index], '/');
            size_t used = strlen(names);

            format_text(names + used, sizeof(names) - used, "%s%s",
                        used > 0u ? ", " : "", name != NULL ? name + 1 : "?");
        }
        add_check(list, "client.stale_libs", LEVEL_INFO, "Old libpsu versions",
                  "/usr/lib has several libpsu.so.1.* files: %s (harmless; "
                  "the one libpsu.so.1 points to is used)", names);
    }
    globfree(&matches);
}

static void check_versions(check_list_t *list, const json_value_t *version)
{
    char path[PATH_MAX];
    char output[256];
    const char *psud_path;
    const char *running = json_string(json_get(version, "daemon"), NULL);
    char installed[64] = "";
    int code;

    root_path(path, sizeof(path), "/usr/bin/psud");
    psud_path = command_name("PSUCTL_PSUD", path);
    {
        const char *argv[] = {psud_path, "--version", NULL};

        code = run_command(argv, output, sizeof(output));
    }
    if (code < 0 || sscanf(output, "psud %63s", installed) != 1) {
        add_check(list, "client.versions", LEVEL_INFO, "Component versions",
                  "cannot read the version of %s (psud < 1.4.0 has no --version)%s%s",
                  psud_path, running != NULL ? "; running psud: " : "",
                  running != NULL ? running : "");
        return;
    }
    if (running == NULL) {
        add_check(list, "client.versions", LEVEL_INFO, "Component versions",
                  "installed psud %s; version of the running daemon unknown",
                  installed);
    } else if (strcmp(running, installed) != 0) {
        add_check(list, "client.versions", LEVEL_WARNING, "Component versions",
                  "installed psud %s, running %s; run: sudo systemctl "
                  "restart psud.service", installed, running);
    } else {
        add_check(list, "client.versions", LEVEL_OK, "Component versions",
                  "%s; psuctl %s", output, PSUD_VERSION);
    }
    /* All files from the same version (psud, libpsu.so.1, psuctl). */
    {
        char expected[96];

        format_text(expected, sizeof(expected), "(libpsu %s,", installed);
        if (strstr(output, expected) == NULL) {
            add_check(list, "client.file_versions", LEVEL_WARNING, "File versions",
                      "psud %s uses a different libpsu: %s; reinstall everything",
                      installed, output);
        } else if (strcmp(installed, PSUD_VERSION) != 0) {
            add_check(list, "client.file_versions", LEVEL_WARNING, "File versions",
                      "psuctl %s, psud %s - files from different versions; reinstall "
                      "everything", PSUD_VERSION, installed);
        } else {
            add_check(list, "client.file_versions", LEVEL_OK, "File versions",
                      "psud, libpsu and psuctl %s", installed);
        }
    }
}

static void check_desktop(check_list_t *list)
{
    static const char *const gui_paths[] = {"/usr/bin/msipsumonitor",
                                            "/usr/local/bin/msipsumonitor"};
    static const char *const desktop_paths[] = {
        "/usr/share/applications/io.github.pawel.msipsumonitor.desktop",
        "/usr/local/share/applications/io.github.pawel.msipsumonitor.desktop"};
    const char *xdg_mime = command_name("PSUCTL_XDG_MIME", "xdg-mime");
    const char *mime_argv[] = {xdg_mime, "query", "default",
                               "x-scheme-handler/msipsumonitor", NULL};
    char path[PATH_MAX];
    char output[256];
    const char *found = NULL;
    const char *home = getenv("HOME");
    size_t index;
    int code;

    for (index = 0u; index < 2u && found == NULL; ++index) {
        root_path(path, sizeof(path), gui_paths[index]);
        if (access(path, X_OK) == 0) {
            found = gui_paths[index];
        }
    }
    add_check(list, "client.gui", found != NULL ? LEVEL_OK : LEVEL_WARNING,
              "MsiPsuMonitor application", "%s",
              found != NULL ? found : "msipsumonitor not found in /usr/bin or /usr/local/bin");
    found = NULL;
    for (index = 0u; index < 2u && found == NULL; ++index) {
        root_path(path, sizeof(path), desktop_paths[index]);
        if (file_exists(path)) {
            found = desktop_paths[index];
        }
    }
    add_check(list, "client.desktop", found != NULL ? LEVEL_OK : LEVEL_WARNING,
              ".desktop file", "%s", found != NULL ? found : "missing io.github.pawel.msipsumonitor.desktop");

    code = run_command(mime_argv, output, sizeof(output));
    if (code < 0) {
        add_check(list, "client.url_handler", LEVEL_INFO, "msipsumonitor:// handler",
                  "cannot run %s (check in a graphical session)", xdg_mime);
    } else if (strcmp(output, "io.github.pawel.msipsumonitor.desktop") == 0) {
        add_check(list, "client.url_handler", LEVEL_OK, "msipsumonitor:// handler",
                  "%s", output);
    } else {
        add_check(list, "client.url_handler", LEVEL_WARNING, "msipsumonitor:// handler",
                  "registered: %s; run scripts/install-user-widget.sh",
                  output[0] != '\0' ? output : "none");
    }

    found = NULL;
    {
        char user_path[PATH_MAX];
        char system_path[PATH_MAX];
        buffer_t content;

        format_text(user_path, sizeof(user_path),
                    "%s/.local/share/plasma/plasmoids/io.github.pawel.msipsumonitor.power/metadata.json",
                    home != NULL ? home : "");
        root_path(system_path, sizeof(system_path),
                  "/usr/share/plasma/plasmoids/io.github.pawel.msipsumonitor.power/metadata.json");
        if (home != NULL && read_file(user_path, &content, 65536u)) {
            found = "~/.local/share/plasma/plasmoids";
        } else if (read_file(system_path, &content, 65536u)) {
            found = "/usr/share/plasma/plasmoids";
        }
        if (found != NULL) {
            json_value_t *metadata = json_parse(content.data, content.length, NULL, 0u);

            add_check(list, "client.widget", LEVEL_OK, "Plasma widget",
                      "version %s in %s",
                      json_string(json_path(metadata, "KPlugin.Version"), "?"), found);
            json_free(metadata);
            free(content.data);
        } else {
            add_check(list, "client.widget", LEVEL_WARNING, "Plasma widget",
                      "not installed for this user; run "
                      "scripts/install-user-widget.sh");
        }
    }
}

static void check_config_file(check_list_t *list)
{
    char path[PATH_MAX];
    buffer_t content;
    char *line;

    root_path(path, sizeof(path), "/etc/psud.conf");
    if (!read_file(path, &content, 65536u)) {
        add_check(list, "client.config", LEVEL_WARNING, "Configuration /etc/psud.conf",
                  "no file; psud runs with default settings");
        return;
    }
    line = content.data;
    while (line != NULL && *line != '\0') {
        char *next = strchr(line, '\n');

        if (next != NULL) {
            *next = '\0';
        }
        if (strncmp(line, "PSUD_OPTIONS=", 13u) == 0) {
            bool experimental = strstr(line, "--usb-") != NULL;
            bool capture = strstr(line, "--capture-raw-frames") != NULL &&
                           strstr(line, "--capture-raw-frames 0") == NULL;

            add_check(list, "client.config",
                      experimental || capture ? LEVEL_INFO : LEVEL_OK,
                      "Configuration /etc/psud.conf", "%s%s%s", line + 13,
                      experimental ? " (experimental USB options)" : "",
                      capture ? " (frame capture enabled)" : "");
            free(content.data);
            return;
        }
        line = next != NULL ? next + 1 : NULL;
    }
    add_check(list, "client.config", LEVEL_WARNING, "Configuration /etc/psud.conf",
              "no PSUD_OPTIONS= line; psud runs with default settings");
    free(content.data);
}

/* ------------------------------------------------------------------ */
/* diagnose: installation checks */
/* ------------------------------------------------------------------ */

/* psud itself checks /etc/psud.conf (--check-config), so psuctl
 * shows exactly what the service will see at start. */
static void check_config_with_psud(check_list_t *list, bool *handled)
{
    char path[PATH_MAX];
    char config_path[PATH_MAX];
    char output[8192];
    const char *psud_path;
    int code;
    char *line;
    char first_problem[300] = "";
    char timezone[96] = "";
    unsigned int problems = 0u;
    bool errors = false;

    *handled = false;
    root_path(path, sizeof(path), "/usr/bin/psud");
    psud_path = command_name("PSUCTL_PSUD", path);
    root_path(config_path, sizeof(config_path), "/etc/psud.conf");
    {
        const char *argv[] = {psud_path, "--config", config_path, "--check-config", NULL};

        code = run_command_all(argv, output, sizeof(output));
    }
    if (code < 0 || strstr(output, "configuration check") == NULL) {
        return;   /* psud < 1.9.0 or psud missing - the old check */
    }
    *handled = true;
    for (line = output; line != NULL && *line != '\0';) {
        char *next = strchr(line, '\n');

        if (next != NULL) {
            *next = '\0';
        }
        if (strncmp(line, "ERROR: ", 7u) == 0 || strncmp(line, "WARNING: ", 9u) == 0) {
            errors = errors || line[0] == 'E';
            if (problems++ == 0u) {
                format_text(first_problem, sizeof(first_problem), "%s", line);
            }
        } else if (strncmp(line, "  timezone ", 11u) == 0) {
            const char *value = line + 11;

            while (*value == ' ') {
                ++value;
            }
            format_text(timezone, sizeof(timezone), "%.*s", (int)strcspn(value, "["), value);
            {
                size_t length = strlen(timezone);

                while (length > 0u && timezone[length - 1u] == ' ') {
                    timezone[--length] = '\0';
                }
            }
        }
        line = next != NULL ? next + 1 : NULL;
    }
    if (code != 0 || errors) {
        add_check(list, "client.config", LEVEL_ERROR, "Configuration /etc/psud.conf",
                  "%s; check: psud --config /etc/psud.conf --check-config",
                  first_problem[0] != '\0' ? first_problem : "psud rejects the configuration");
    } else if (problems > 0u) {
        add_check(list, "client.config", LEVEL_WARNING, "Configuration /etc/psud.conf",
                  "%u warning(s), first: %s; time zone: %s", problems,
                  first_problem, timezone[0] != '\0' ? timezone : "?");
    } else {
        add_check(list, "client.config", LEVEL_OK, "Configuration /etc/psud.conf",
                  "valid (psud --check-config); time zone: %s",
                  timezone[0] != '\0' ? timezone : "?");
    }
}

static void check_unit(check_list_t *list)
{
    char path[PATH_MAX];
    buffer_t content;
    glob_t matches;
    char names[400] = "";
    size_t index;

    root_path(path, sizeof(path), "/etc/systemd/system/psud.service");
    if (file_exists(path)) {
        add_check(list, "client.unit_override", LEVEL_WARNING, "Unit copy in /etc",
                  "/etc/systemd/system/psud.service overrides the packaged unit - changes from "
                  "new versions (e.g. Type=notify, watchdog) do not apply; delete it "
                  "or move the changes to a drop-in (systemctl edit psud)");
    }
    root_path(path, sizeof(path), "/usr/lib/systemd/system/psud.service");
    if (read_file(path, &content, 65536u)) {
        bool notify = strstr(content.data, "Type=notify") != NULL;
        bool config = strstr(content.data, "--config /etc/psud.conf") != NULL;
        bool legacy_tz = strstr(content.data, "Environment=TZ=") != NULL;

        if (notify && config) {
            add_check(list, "client.unit", LEVEL_OK, "psud.service unit",
                      "current version (Type=notify, watchdog, --config /etc/psud.conf)");
        } else {
            add_check(list, "client.unit", LEVEL_INFO, "psud.service unit",
                      "unit from before psud 1.9.0 (%s%s); works, but without the watchdog - "
                      "reinstall with scripts/install-system-components.sh",
                      notify ? "Type=notify" : "Type=simple",
                      legacy_tz ? ", time zone from Environment=TZ" : "");
        }
        free(content.data);
    }
    root_path(path, sizeof(path), "/etc/systemd/system/psud.service.d/*.conf");
    memset(&matches, 0, sizeof(matches));
    if (glob(path, 0, NULL, &matches) == 0) {
        for (index = 0u; index < matches.gl_pathc; ++index) {
            const char *name = strrchr(matches.gl_pathv[index], '/');
            size_t used = strlen(names);

            format_text(names + used, sizeof(names) - used, "%s%s",
                        used > 0u ? ", " : "", name != NULL ? name + 1 : "?");
        }
        add_check(list, "client.unit_dropins", LEVEL_INFO, "psud.service drop-in",
                  "/etc/systemd/system/psud.service.d/: %s (local unit changes)", names);
    }
    globfree(&matches);
}

static void check_permissions(check_list_t *list)
{
    char path[PATH_MAX];
    struct stat info;
    char problems[400] = "";
    bool skip_owner = root_prefix()[0] != '\0';

    root_path(path, sizeof(path), "/etc/psud.conf");
    if (stat(path, &info) == 0) {
        if ((info.st_mode & S_IWOTH) != 0u || (!skip_owner && info.st_uid != 0u)) {
            size_t used = strlen(problems);

            format_text(problems + used, sizeof(problems) - used,
                        "%s/etc/psud.conf: owner %u, mode %03o (expected root, 644)",
                        used > 0u ? "; " : "", (unsigned int)info.st_uid,
                        (unsigned int)(info.st_mode & 0777u));
        }
    }
    root_path(path, sizeof(path), "/var/lib/psud");
    if (stat(path, &info) == 0) {
        struct passwd *user = skip_owner ? NULL : getpwnam("psud");

        if ((info.st_mode & 0007u) != 0u ||
            (user != NULL && info.st_uid != user->pw_uid)) {
            size_t used = strlen(problems);

            format_text(problems + used, sizeof(problems) - used,
                        "%s/var/lib/psud: owner %u, mode %03o (expected psud, 750)",
                        used > 0u ? "; " : "", (unsigned int)info.st_uid,
                        (unsigned int)(info.st_mode & 0777u));
        }
    }
    root_path(path, sizeof(path), "/usr/bin/psud");
    if (stat(path, &info) == 0 && (info.st_mode & (S_IWGRP | S_IWOTH)) != 0u) {
        size_t used = strlen(problems);

        format_text(problems + used, sizeof(problems) - used,
                    "%s/usr/bin/psud writable by group/others", used > 0u ? "; " : "");
    }
    if (problems[0] != '\0') {
        add_check(list, "client.permissions", LEVEL_WARNING, "File permissions", "%s",
                  problems);
    } else {
        add_check(list, "client.permissions", LEVEL_OK, "File permissions",
                  "/etc/psud.conf, /var/lib/psud, /usr/bin/psud look fine");
    }
}

/* Old files from manual installations in /usr/local that shadow the new ones. */
static void check_leftovers(check_list_t *list)
{
    static const char *const shadows[] = {
        "/usr/local/bin/psud", "/usr/local/bin/psuctl", "/usr/local/bin/msipsumonitor",
        "/usr/local/lib/libpsu.so.1",
    };
    char found[400] = "";
    char path[PATH_MAX];
    size_t index;

    for (index = 0u; index < sizeof(shadows) / sizeof(shadows[0]); ++index) {
        root_path(path, sizeof(path), shadows[index]);
        if (file_exists(path)) {
            size_t used = strlen(found);

            format_text(found + used, sizeof(found) - used, "%s%s",
                        used > 0u ? ", " : "", shadows[index]);
        }
    }
    if (found[0] != '\0') {
        add_check(list, "client.leftovers", LEVEL_WARNING, "Old files in /usr/local",
                  "%s - may shadow the version in /usr; delete them if not "
                  "needed (scripts/uninstall.sh --dry-run lists them)", found);
    }
}

static void check_gui_versions(check_list_t *list)
{
    char path[PATH_MAX];
    char output[256];
    const char *home = getenv("HOME");
    const char *gui = command_name("PSUCTL_GUI", NULL);
    int code;

    if (gui == NULL) {
        root_path(path, sizeof(path), "/usr/bin/msipsumonitor");
        gui = path;
    }
    if (access(gui, X_OK) == 0) {
        const char *argv[] = {gui, "--version", NULL};
        char version[64] = "";

        code = run_command(argv, output, sizeof(output));
        if (code == 0 && sscanf(output, "msipsumonitor %63s", version) == 1) {
            add_check(list, "client.gui_version", LEVEL_OK, "MsiPsuMonitor version",
                      "%s", version);
        } else {
            add_check(list, "client.gui_version", LEVEL_INFO, "MsiPsuMonitor version",
                      "cannot be read: %s", code < 0 ?
                      "the program does not start (missing libraries, e.g. glfw?)" :
                      "MsiPsuMonitor < 2.0 has no --version");
        }
    }
    if (home != NULL) {
        format_text(path, sizeof(path), "%s/.config/autostart/"
                    "io.github.pawel.msipsumonitor.desktop", home);
        {
            const char *config_home = getenv("XDG_CONFIG_HOME");

            if (config_home != NULL && config_home[0] == '/') {
                format_text(path, sizeof(path), "%s/autostart/"
                            "io.github.pawel.msipsumonitor.desktop", config_home);
            }
        }
        add_check(list, "client.autostart", LEVEL_INFO, "MsiPsuMonitor autostart",
                  "%s", file_exists(path) ? "enabled (starts at login)" :
                  "disabled (Settings → Start at login)");
    }
}

/* ------------------------------------------------------------------ */
/* diagnose: output */
/* ------------------------------------------------------------------ */

static void html_escape(FILE *out, const char *text)
{
    for (; text != NULL && *text != '\0'; ++text) {
        switch (*text) {
        case '&': (void)fputs("&amp;", out); break;
        case '<': (void)fputs("&lt;", out); break;
        case '>': (void)fputs("&gt;", out); break;
        case '"': (void)fputs("&quot;", out); break;
        case '\'': (void)fputs("&#39;", out); break;
        default: (void)fputc(*text, out); break;
        }
    }
}

static void json_escape(FILE *out, const char *text)
{
    (void)fputc('"', out);
    for (; text != NULL && *text != '\0'; ++text) {
        unsigned char c = (unsigned char)*text;

        if (c == '"' || c == '\\') {
            (void)fprintf(out, "\\%c", c);
        } else if (c < 0x20u) {
            (void)fprintf(out, "\\u%04x", c);
        } else {
            (void)fputc(c, out);
        }
    }
    (void)fputc('"', out);
}

static const char *trim_newline(char *text)
{
    size_t length = text != NULL ? strlen(text) : 0u;

    while (length > 0u && (text[length - 1u] == '\n' || text[length - 1u] == '\r')) {
        text[--length] = '\0';
    }
    return text;
}

typedef struct {
    json_value_t *diagnostics;
    json_value_t *health;
    json_value_t *version;
    buffer_t diagnostics_raw;
    buffer_t health_raw;
    buffer_t version_raw;
    bool reachable;
    bool has_endpoints;
    check_list_t client;
    level_t overall;
    int counts[LEVEL_CRITICAL + 1];
    int64_t generated_utc;
} diagnosis_t;

static void count_level(diagnosis_t *diagnosis, level_t level)
{
    ++diagnosis->counts[level];
    if (level > diagnosis->overall) {
        diagnosis->overall = level;
    }
}

static void print_text_report(const diagnosis_t *diagnosis)
{
    char when[32];
    const json_value_t *checks = json_get(diagnosis->diagnostics, "checks");
    size_t index;

    format_local_time(diagnosis->generated_utc, when, sizeof(when));
    (void)printf("MSI MEG Ai1600T diagnostic report (%s)\n", when);
    (void)printf("Overall result: %s\n\n", level_names[diagnosis->overall]);
    if (!diagnosis->reachable) {
        (void)printf("psud daemon: API unreachable at %s:%u\n\n", api_host, api_port);
    } else if (!diagnosis->has_endpoints) {
        (void)printf("psud daemon: the API works but has no /api/v1/diagnostics "
                     "(psud older than 1.4.0)\n\n");
    } else {
        (void)printf("psud daemon %s (state: %s, source: %s)\n",
                     json_string(json_get(diagnosis->diagnostics, "daemon"), "?"),
                     json_string(json_get(diagnosis->diagnostics, "health"), "?"),
                     json_string(json_get(diagnosis->diagnostics, "source"), "?"));
        for (index = 0u; checks != NULL && index < checks->count; ++index) {
            const json_value_t *check = checks->items[index];
            const char *id = json_string(json_get(check, "id"), "?");

            (void)printf("  [%-8s] %s: %s\n",
                         json_string(json_get(check, "level"), "?"),
                         daemon_check_title(id, json_string(json_get(check, "title"), id)),
                         json_string(json_get(check, "detail"), ""));
        }
        (void)printf("\n");
    }
    if (diagnosis->client.count > 0u) {
        (void)printf("This computer\n");
        for (index = 0u; index < diagnosis->client.count; ++index) {
            const check_t *check = &diagnosis->client.items[index];

            (void)printf("  [%-8s] %s: %s\n", level_names[check->level],
                         check->title, check->detail);
        }
        (void)printf("\n");
    }
    (void)printf("Summary: %d OK, %d INFO, %d WARNING, %d ERROR, %d CRITICAL\n",
                 diagnosis->counts[LEVEL_OK], diagnosis->counts[LEVEL_INFO],
                 diagnosis->counts[LEVEL_WARNING], diagnosis->counts[LEVEL_ERROR],
                 diagnosis->counts[LEVEL_CRITICAL]);
    if (diagnosis->overall >= LEVEL_WARNING) {
        (void)printf("Hints: docs/TROUBLESHOOTING.md and docs/DIAGNOSTICS.md\n");
    }
}

static void write_json_report(FILE *out, diagnosis_t *diagnosis)
{
    size_t index;

    (void)fprintf(out, "{\"generated_utc\":%" PRId64 ",\"overall\":\"%s\","
                  "\"psuctl\":", diagnosis->generated_utc,
                  level_names[diagnosis->overall]);
    json_escape(out, PSUD_VERSION);
    (void)fprintf(out, ",\"api\":{\"host\":");
    json_escape(out, api_host);
    (void)fprintf(out, ",\"port\":%u,\"reachable\":%s},", api_port,
                  diagnosis->reachable ? "true" : "false");
    (void)fprintf(out, "\"counts\":{\"OK\":%d,\"INFO\":%d,\"WARNING\":%d,"
                  "\"ERROR\":%d,\"CRITICAL\":%d},",
                  diagnosis->counts[LEVEL_OK], diagnosis->counts[LEVEL_INFO],
                  diagnosis->counts[LEVEL_WARNING], diagnosis->counts[LEVEL_ERROR],
                  diagnosis->counts[LEVEL_CRITICAL]);
    /* API responses are valid JSON: inserted unchanged. */
    (void)fprintf(out, "\"health\":%s,\"version\":%s,\"daemon\":%s,\"client_checks\":[",
                  diagnosis->health != NULL ? trim_newline(diagnosis->health_raw.data) : "null",
                  diagnosis->version != NULL ? trim_newline(diagnosis->version_raw.data) : "null",
                  diagnosis->diagnostics != NULL ?
                  trim_newline(diagnosis->diagnostics_raw.data) : "null");
    for (index = 0u; index < diagnosis->client.count; ++index) {
        const check_t *check = &diagnosis->client.items[index];

        (void)fprintf(out, "%s{\"id\":", index > 0u ? "," : "");
        json_escape(out, check->id);
        (void)fprintf(out, ",\"level\":\"%s\",\"title\":", level_names[check->level]);
        json_escape(out, check->title);
        (void)fprintf(out, ",\"detail\":");
        json_escape(out, check->detail);
        (void)fprintf(out, "}");
    }
    (void)fprintf(out, "]}\n");
}

static void html_row(FILE *out, const char *level, const char *title,
                     const char *detail)
{
    (void)fprintf(out, "<tr class=\"l-%s\"><td class=\"level\">", level);
    html_escape(out, level);
    (void)fputs("</td><td>", out);
    html_escape(out, title);
    (void)fputs("</td><td>", out);
    html_escape(out, detail);
    (void)fputs("</td></tr>\n", out);
}

static void write_html_report(FILE *out, const diagnosis_t *diagnosis)
{
    const json_value_t *checks = json_get(diagnosis->diagnostics, "checks");
    char when[32];
    char text[128];
    size_t index;

    format_local_time(diagnosis->generated_utc, when, sizeof(when));
    (void)fputs("<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
                "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
                "<title>MSI MEG Ai1600T diagnostic report</title>\n<style>\n"
                "body{font-family:system-ui,sans-serif;margin:2rem;max-width:72rem;"
                "color:#1d2433;background:#fff}\n"
                "h1{font-size:1.4rem}h2{font-size:1.1rem;margin-top:2rem}\n"
                "table{border-collapse:collapse;width:100%}\n"
                "td,th{border-bottom:1px solid #d8dde6;padding:.35rem .5rem;"
                "text-align:left;vertical-align:top}\n"
                "th{background:#f2f4f8}td.level{font-weight:600;white-space:nowrap}\n"
                ".l-OK td.level{color:#1a7f37}.l-INFO td.level{color:#3b5bdb}\n"
                ".l-WARNING td.level{color:#9a6700}.l-ERROR td.level{color:#cf222e}\n"
                ".l-CRITICAL td.level{color:#fff;background:#cf222e}\n"
                ".summary{font-size:1.1rem}.muted{color:#5b6475}\n"
                "@media (prefers-color-scheme:dark){body{color:#e6e9ef;background:#14171c}"
                "th{background:#222731}td,th{border-color:#333a46}.muted{color:#9aa3b2}"
                ".l-OK td.level{color:#4ac26b}.l-INFO td.level{color:#8ea8ff}"
                ".l-WARNING td.level{color:#e3b341}.l-ERROR td.level{color:#ff7b72}}\n"
                "</style>\n</head>\n<body>\n", out);
    (void)fputs("<h1>MSI MEG Ai1600T diagnostic report</h1>\n<p class=\"muted\">", out);
    html_escape(out, when);
    (void)fputs(" · psuctl ", out);
    html_escape(out, PSUD_VERSION);
    (void)fputs("</p>\n<p class=\"summary\">Overall result: <strong>", out);
    html_escape(out, level_names[diagnosis->overall]);
    (void)fprintf(out, "</strong> · %d OK, %d INFO, %d WARNING, %d ERROR, %d CRITICAL</p>\n",
                  diagnosis->counts[LEVEL_OK], diagnosis->counts[LEVEL_INFO],
                  diagnosis->counts[LEVEL_WARNING], diagnosis->counts[LEVEL_ERROR],
                  diagnosis->counts[LEVEL_CRITICAL]);

    (void)fputs("<h2>psud daemon</h2>\n", out);
    if (!diagnosis->reachable || !diagnosis->has_endpoints) {
        (void)fputs("<p>", out);
        format_text(text, sizeof(text), diagnosis->reachable ?
                    "The API works but has no /api/v1/diagnostics (psud < 1.4.0)." :
                    "API unreachable at %s:%u.", api_host, api_port);
        html_escape(out, text);
        (void)fputs("</p>\n", out);
    } else {
        (void)fputs("<p>psud ", out);
        html_escape(out, json_string(json_get(diagnosis->version, "daemon"), "?"));
        (void)fputs(" · libpsu ", out);
        html_escape(out, json_string(json_get(diagnosis->version, "libpsu"), "?"));
        (void)fputs(" · state: ", out);
        html_escape(out, json_string(json_get(diagnosis->health, "status"), "?"));
        (void)fputs(" · source: ", out);
        html_escape(out, json_string(json_get(diagnosis->health, "source"), "?"));
        (void)fputs("</p>\n<table>\n<tr><th>Level</th><th>Check</th><th>Details</th></tr>\n", out);
        for (index = 0u; checks != NULL && index < checks->count; ++index) {
            const json_value_t *check = checks->items[index];
            const char *id = json_string(json_get(check, "id"), "?");

            html_row(out, json_string(json_get(check, "level"), "?"),
                     daemon_check_title(id, json_string(json_get(check, "title"), id)),
                     json_string(json_get(check, "detail"), ""));
        }
        (void)fputs("</table>\n", out);
    }
    if (diagnosis->client.count > 0u) {
        (void)fputs("<h2>This computer</h2>\n<table>\n"
                    "<tr><th>Level</th><th>Check</th><th>Details</th></tr>\n", out);
        for (index = 0u; index < diagnosis->client.count; ++index) {
            const check_t *check = &diagnosis->client.items[index];

            html_row(out, level_names[check->level], check->title, check->detail);
        }
        (void)fputs("</table>\n", out);
    }
    (void)fputs("<p class=\"muted\">Description of the checks: docs/DIAGNOSTICS.md. "
                "The report contains no external resources and works offline.</p>\n"
                "</body>\n</html>\n", out);
}

static int command_diagnose(int argc, char **argv)
{
    diagnosis_t diagnosis;
    const char *html_path = NULL;
    bool json_output = false;
    bool client_checks = true;
    int index;
    int status;
    int result;

    for (index = 0; index < argc; ++index) {
        if (strcmp(argv[index], "--json") == 0) {
            json_output = true;
        } else if (strcmp(argv[index], "--html") == 0 && index + 1 < argc) {
            html_path = argv[++index];
        } else if (strcmp(argv[index], "--no-client-checks") == 0) {
            client_checks = false;
        } else {
            die_usage("unknown diagnose option");
        }
    }
    if (json_output && html_path != NULL) {
        die_usage("--json and --html are mutually exclusive");
    }
    memset(&diagnosis, 0, sizeof(diagnosis));
    diagnosis.generated_utc = (int64_t)time(NULL);

    status = fetch_json("/api/v1/diagnostics", &diagnosis.diagnostics,
                        &diagnosis.diagnostics_raw);
    diagnosis.reachable = status >= 0;
    diagnosis.has_endpoints = status == 200 && diagnosis.diagnostics != NULL;
    if (!diagnosis.has_endpoints) {
        json_free(diagnosis.diagnostics);
        diagnosis.diagnostics = NULL;
    }
    if (diagnosis.reachable) {
        if (fetch_json("/api/v1/health", &diagnosis.health, &diagnosis.health_raw) != 200) {
            json_free(diagnosis.health);
            diagnosis.health = NULL;
        }
        if (fetch_json("/api/v1/version", &diagnosis.version, &diagnosis.version_raw) != 200) {
            json_free(diagnosis.version);
            diagnosis.version = NULL;
        }
    }

    if (!diagnosis.reachable) {
        add_check(&diagnosis.client, "client.api", LEVEL_CRITICAL, "psud API",
                  "cannot connect to %s:%u (%s)", api_host, api_port, strerror(errno));
    } else if (!diagnosis.has_endpoints) {
        add_check(&diagnosis.client, "client.api", LEVEL_WARNING, "psud API",
                  "the API answers but without /api/v1/diagnostics (HTTP %d); "
                  "upgrade psud to 1.4.0", status);
    } else {
        add_check(&diagnosis.client, "client.api", LEVEL_OK, "psud API",
                  "http://%s:%u answers", api_host, api_port);
    }
    if (client_checks) {
        check_systemd(&diagnosis.client);
        check_udev_and_user(&diagnosis.client);
        check_files(&diagnosis.client);
        check_versions(&diagnosis.client, diagnosis.version);
        {
            bool handled = false;

            check_config_with_psud(&diagnosis.client, &handled);
            if (!handled) {
                check_config_file(&diagnosis.client);
            }
        }
        check_unit(&diagnosis.client);
        check_permissions(&diagnosis.client);
        check_leftovers(&diagnosis.client);
        check_desktop(&diagnosis.client);
        check_gui_versions(&diagnosis.client);
    }

    if (diagnosis.diagnostics != NULL) {
        const json_value_t *checks = json_get(diagnosis.diagnostics, "checks");
        size_t item;

        for (item = 0u; checks != NULL && item < checks->count; ++item) {
            count_level(&diagnosis,
                        level_from_name(json_string(json_get(checks->items[item], "level"),
                                                    "WARNING")));
        }
    }
    for (index = 0; index < (int)diagnosis.client.count; ++index) {
        count_level(&diagnosis, diagnosis.client.items[index].level);
    }

    if (json_output) {
        write_json_report(stdout, &diagnosis);
    } else if (html_path != NULL) {
        FILE *out = strcmp(html_path, "-") == 0 ? stdout : fopen(html_path, "w");

        if (out == NULL) {
            (void)fprintf(stderr, "psuctl: cannot write %s: %s\n", html_path,
                          strerror(errno));
            result = EXIT_ERR;
            goto done;
        }
        write_html_report(out, &diagnosis);
        if (out != stdout && fclose(out) != 0) {
            (void)fprintf(stderr, "psuctl: write error: %s\n", html_path);
            result = EXIT_ERR;
            goto done;
        }
        if (out != stdout) {
            (void)fprintf(stderr, "HTML report: %s (result: %s)\n", html_path,
                          level_names[diagnosis.overall]);
        }
    } else {
        print_text_report(&diagnosis);
    }
    result = !diagnosis.reachable ? EXIT_UNREACHABLE : exit_code_for(diagnosis.overall);

done:
    json_free(diagnosis.diagnostics);
    json_free(diagnosis.health);
    json_free(diagnosis.version);
    free(diagnosis.diagnostics_raw.data);
    free(diagnosis.health_raw.data);
    free(diagnosis.version_raw.data);
    return result;
}

/* ------------------------------------------------------------------ */
/* export                                                              */
/* ------------------------------------------------------------------ */

/* Accepts: epoch seconds, YYYY-MM-DD (local midnight), -Nh, -Nd, -Nm. */
static int parse_time(const char *text, int64_t now, int64_t *out)
{
    char *end = NULL;
    long long value;

    if (text == NULL || text[0] == '\0') {
        return -1;
    }
    if (text[0] == '-') {
        errno = 0;
        value = strtoll(text + 1, &end, 10);
        if (errno != 0 || end == text + 1 || value < 0) {
            return -1;
        }
        if (strcmp(end, "d") == 0) {
            value *= 86400;
        } else if (strcmp(end, "h") == 0) {
            value *= 3600;
        } else if (strcmp(end, "m") == 0) {
            value *= 60;
        } else if (*end != '\0') {
            return -1;
        }
        *out = now - value;
        return 0;
    }
    if (strlen(text) == 10u && text[4] == '-' && text[7] == '-') {
        struct tm local;

        memset(&local, 0, sizeof(local));
        if (sscanf(text, "%4d-%2d-%2d", &local.tm_year, &local.tm_mon,
                   &local.tm_mday) != 3) {
            return -1;
        }
        local.tm_year -= 1900;
        local.tm_mon -= 1;
        local.tm_isdst = -1;
        *out = (int64_t)mktime(&local);
        return *out < 0 ? -1 : 0;
    }
    errno = 0;
    value = strtoll(text, &end, 10);
    if (errno != 0 || *end != '\0' || value < 0) {
        return -1;
    }
    *out = (int64_t)value;
    return 0;
}

static const char *const export_fields[] = {
    "total_power_w", "efficiency_percent", "temperature_c", "voltage_12v",
    "current_12v", "voltage_5v", "current_5v", "voltage_3v3", "current_3v3",
    "fan_rpm", "quality"
};

static void write_number_text(FILE *out, const json_value_t *value)
{
    if (value != NULL && value->type == JSON_NUMBER) {
        (void)fputs(value->text, out);
    } else if (value != NULL && value->type == JSON_NULL) {
        /* the caller handles the empty CSV field / JSON null */
    }
}

/* Export through /telemetry/history (psud <= 1.4.0, no /api/v1/export). */
static int export_via_history(int64_t now, int64_t from, int64_t to,
                              const char *format, const char *output_path)
{
    int64_t cursor;
    int64_t window = 3600;
    FILE *out = stdout;
    uint64_t rows = 0u;
    int index;
    int result = 0;

    if (output_path != NULL && strcmp(output_path, "-") != 0) {
        out = fopen(output_path, "w");
        if (out == NULL) {
            (void)fprintf(stderr, "psuctl: cannot write %s: %s\n", output_path,
                          strerror(errno));
            return EXIT_ERR;
        }
    }
    if (strcmp(format, "csv") == 0) {
        (void)fputs("timestamp_utc,time_local", out);
        for (index = 0; index < (int)(sizeof(export_fields) / sizeof(export_fields[0])); ++index) {
            (void)fprintf(out, ",%s", export_fields[index]);
        }
        (void)fputc('\n', out);
    } else {
        (void)fprintf(out, "{\"exported_utc\":%" PRId64 ",\"from\":%" PRId64
                      ",\"to\":%" PRId64 ",\"telemetry\":[", now, from, to);
    }

    /*
     * /telemetry/history returns the newest `limit` records of a range, so
     * the export walks time windows from the oldest: a window that fills the
     * limit is halved; empty and sparse windows are widened.
     */
    cursor = from;
    while (cursor <= to) {
        char target[256];
        json_value_t *root = NULL;
        const json_value_t *records;
        int64_t window_end = cursor + window - 1 > to ? to : cursor + window - 1;
        int status;
        size_t item;

        format_text(target, sizeof(target),
                    "/api/v1/telemetry/history?from=%" PRId64 "&to=%" PRId64 "&limit=%d",
                    cursor, window_end, HISTORY_LIMIT);
        status = fetch_json(target, &root, NULL);
        if (status < 0) {
            report_unreachable();
            result = EXIT_UNREACHABLE;
            break;
        }
        records = json_get(root, "telemetry");
        if (status != 200 || records == NULL || records->type != JSON_ARRAY) {
            (void)fprintf(stderr, "psuctl: %s: HTTP %d\n", target, status);
            json_free(root);
            result = EXIT_ERR;
            break;
        }
        if (records->count >= (size_t)HISTORY_LIMIT && window > 1) {
            window /= 2;
            json_free(root);
            continue;
        }
        for (item = 0u; item < records->count; ++item) {
            const json_value_t *record = records->items[item];
            int64_t timestamp = (int64_t)json_number_or(json_get(record, "timestamp_utc"), 0);
            size_t field;

            if (strcmp(format, "csv") == 0) {
                char when[32];
                time_t value = (time_t)timestamp;
                struct tm local;

                if (localtime_r(&value, &local) == NULL ||
                    strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%S%z", &local) == 0u) {
                    when[0] = '\0';
                }
                (void)fprintf(out, "%" PRId64 ",%s", timestamp, when);
                for (field = 0u; field < sizeof(export_fields) / sizeof(export_fields[0]); ++field) {
                    (void)fputc(',', out);
                    write_number_text(out, json_get(record, export_fields[field]));
                }
                (void)fputc('\n', out);
            } else {
                (void)fprintf(out, "%s{\"timestamp_utc\":%" PRId64, rows > 0u ? "," : "",
                              timestamp);
                for (field = 0u; field < sizeof(export_fields) / sizeof(export_fields[0]); ++field) {
                    const json_value_t *value = json_get(record, export_fields[field]);

                    (void)fprintf(out, ",\"%s\":", export_fields[field]);
                    if (value != NULL && value->type == JSON_NUMBER) {
                        (void)fputs(value->text, out);
                    } else {
                        (void)fputs("null", out);
                    }
                }
                (void)fputc('}', out);
            }
            ++rows;
        }
        if (records->count < (size_t)HISTORY_LIMIT / 4u) {
            int64_t limit = records->count == 0u ? INT64_C(365) * 86400 : INT64_C(7) * 86400;

            window = window * 2 > limit ? (window > limit ? window : limit) : window * 2;
        }
        json_free(root);
        if (window_end >= to) {
            break;
        }
        cursor = window_end + 1;
    }
    if (strcmp(format, "json") == 0) {
        (void)fprintf(out, "],\"count\":%" PRIu64 "}\n", rows);
    }
    if (out != stdout && fclose(out) != 0) {
        (void)fprintf(stderr, "psuctl: write error: %s\n", output_path);
        return EXIT_ERR;
    }
    if (out != stdout || result != 0) {
        (void)fprintf(stderr, "Exported %" PRIu64 " samples.\n", rows);
    }
    return result;
}

/*
 * Streams /api/v1/export (Transfer-Encoding: chunked)
 * straight to a file without holding it in memory. Returns the HTTP code
 * (200 = complete stream ended by a zero chunk), -1 when the API is
 * unreachable, -2 when the stream broke off early (incomplete file).
 * For codes other than 200 the error body goes to error_body.
 */
typedef struct {
    int fd;
    char buffer[65536];
    size_t start;
    size_t end;
    int idle_timeout_ms;
} stream_reader_t;

static int reader_fill(stream_reader_t *reader)
{
    struct pollfd poll_fd;
    ssize_t received;

    if (reader->start > 0u) {
        memmove(reader->buffer, reader->buffer + reader->start,
                reader->end - reader->start);
        reader->end -= reader->start;
        reader->start = 0u;
    }
    if (reader->end >= sizeof(reader->buffer)) {
        return -1;
    }
    for (;;) {
        poll_fd.fd = reader->fd;
        poll_fd.events = POLLIN;
        if (poll(&poll_fd, 1, reader->idle_timeout_ms) != 1) {
            errno = ETIMEDOUT;
            return -1;
        }
        received = recv(reader->fd, reader->buffer + reader->end,
                        sizeof(reader->buffer) - reader->end, 0);
        if (received > 0) {
            reader->end += (size_t)received;
            return 1;
        }
        if (received < 0 && (errno == EINTR || errno == EAGAIN)) {
            continue;
        }
        return 0; /* end of the connection */
    }
}

/* A line ended by CRLF (without the CRLF) in line; 0 = OK. */
static int reader_line(stream_reader_t *reader, char *line, size_t size)
{
    for (;;) {
        char *found = memchr(reader->buffer + reader->start, '\n',
                             reader->end - reader->start);

        if (found != NULL) {
            size_t length = (size_t)(found - (reader->buffer + reader->start));

            if (length > 0u && found[-1] == '\r') {
                --length;
            }
            if (length >= size) {
                return -1;
            }
            memcpy(line, reader->buffer + reader->start, length);
            line[length] = '\0';
            reader->start = (size_t)(found - reader->buffer) + 1u;
            return 0;
        }
        if (reader_fill(reader) <= 0) {
            return -1;
        }
    }
}

static int stream_export(const char *target, FILE *out, uint64_t *lines,
                         char *tail, size_t tail_size, buffer_t *error_body)
{
    stream_reader_t *reader;
    char request[1024];
    char line[1024];
    int status = 0;
    bool chunked = false;
    int length;
    int result = -2;

    *lines = 0u;
    error_body->data = NULL;
    error_body->length = 0u;
    if (tail_size > 0u) {
        tail[0] = '\0';
    }
    reader = calloc(1u, sizeof(*reader));
    if (reader == NULL) {
        return -2;
    }
    reader->idle_timeout_ms = timeout_ms * 10;
    reader->fd = connect_api();
    if (reader->fd < 0) {
        free(reader);
        return -1;
    }
    length = snprintf(request, sizeof(request),
                      "GET %s HTTP/1.1\r\nHost: %s:%u\r\nUser-Agent: psuctl/%s\r\n"
                      "Connection: close\r\n\r\n",
                      target, strcmp(api_host, "localhost") == 0 ? "127.0.0.1" :
                      api_host, api_port, PSUD_VERSION);
    if (length <= 0 || (size_t)length >= sizeof(request) ||
        send(reader->fd, request, (size_t)length, MSG_NOSIGNAL) != length) {
        (void)close(reader->fd);
        free(reader);
        return -1;
    }
    if (reader_line(reader, line, sizeof(line)) != 0 ||
        sscanf(line, "HTTP/1.%*d %d", &status) != 1) {
        goto done;
    }
    for (;;) {
        if (reader_line(reader, line, sizeof(line)) != 0) {
            goto done;
        }
        if (line[0] == '\0') {
            break;
        }
        if (strncasecmp(line, "Transfer-Encoding:", 18) == 0 &&
            strstr(line + 18, "chunked") != NULL) {
            chunked = true;
        }
    }
    if (status != 200 || !chunked) {
        /* Short error response: the rest goes to the buffer. */
        size_t used = 0u;
        char *data = malloc(65536u);

        if (data != NULL) {
            for (;;) {
                size_t available = reader->end - reader->start;
                size_t copy = available < 65535u - used ? available : 65535u - used;

                memcpy(data + used, reader->buffer + reader->start, copy);
                used += copy;
                reader->start += copy;
                if (used >= 65535u || reader_fill(reader) <= 0) {
                    break;
                }
            }
            data[used] = '\0';
            error_body->data = data;
            error_body->length = used;
        }
        result = status != 200 ? status : -2;
        goto done;
    }
    for (;;) {
        unsigned long size;
        char *end = NULL;

        if (reader_line(reader, line, sizeof(line)) != 0) {
            goto done;
        }
        errno = 0;
        size = strtoul(line, &end, 16);
        if (errno != 0 || end == line) {
            goto done;
        }
        if (size == 0u) {
            result = 200; /* zero chunk: the stream is complete */
            break;
        }
        while (size > 0u) {
            size_t available = reader->end - reader->start;
            size_t take;
            size_t index;

            if (available == 0u) {
                if (reader_fill(reader) <= 0) {
                    goto done;
                }
                continue;
            }
            take = available < size ? available : (size_t)size;
            if (fwrite(reader->buffer + reader->start, 1u, take, out) != take) {
                goto done;
            }
            for (index = 0u; index < take; ++index) {
                if (reader->buffer[reader->start + index] == '\n') {
                    ++*lines;
                }
            }
            if (tail_size > 1u) {
                /* Last bytes (to read "count" from the JSON). */
                size_t keep = take < tail_size - 1u ? take : tail_size - 1u;
                size_t old = strlen(tail);
                size_t drop = old + keep > tail_size - 1u ? old + keep - (tail_size - 1u) : 0u;

                memmove(tail, tail + drop, old - drop);
                memcpy(tail + old - drop,
                       reader->buffer + reader->start + take - keep, keep);
                tail[old - drop + keep] = '\0';
            }
            reader->start += take;
            size -= take;
        }
        if (reader_line(reader, line, sizeof(line)) != 0 || line[0] != '\0') {
            goto done;
        }
    }
done:
    (void)close(reader->fd);
    free(reader);
    return result;
}

static int command_export(int argc, char **argv)
{
    int64_t now = (int64_t)time(NULL);
    int64_t from = now - 86400;
    int64_t to = now;
    const char *format = "csv";
    const char *output_path = NULL;
    const char *resolution = "raw";
    const char *fields = NULL;
    char target[512];
    char tail[64];
    buffer_t error_body;
    FILE *out = stdout;
    uint64_t lines = 0u;
    int index;
    int status;

    for (index = 0; index < argc; ++index) {
        if (strcmp(argv[index], "--from") == 0 && index + 1 < argc) {
            if (parse_time(argv[++index], now, &from) != 0) {
                die_usage("invalid --from format");
            }
        } else if (strcmp(argv[index], "--to") == 0 && index + 1 < argc) {
            if (parse_time(argv[++index], now, &to) != 0) {
                die_usage("invalid --to format");
            }
        } else if (strcmp(argv[index], "--format") == 0 && index + 1 < argc) {
            format = argv[++index];
            if (strcmp(format, "csv") != 0 && strcmp(format, "json") != 0) {
                die_usage("--format: csv or json");
            }
        } else if (strcmp(argv[index], "--resolution") == 0 && index + 1 < argc) {
            resolution = argv[++index];
            if (strcmp(resolution, "raw") != 0 && strcmp(resolution, "1m") != 0 &&
                strcmp(resolution, "1h") != 0) {
                die_usage("--resolution: raw, 1m or 1h");
            }
        } else if (strcmp(argv[index], "--fields") == 0 && index + 1 < argc) {
            const char *position;

            fields = argv[++index];
            for (position = fields; *position != '\0'; ++position) {
                if (!((*position >= 'a' && *position <= 'z') ||
                      (*position >= '0' && *position <= '9') ||
                      *position == '_' || *position == ',')) {
                    die_usage("--fields: comma-separated field names");
                }
            }
            if (fields[0] == '\0' || strlen(fields) > 200u) {
                die_usage("--fields: comma-separated field names");
            }
        } else if (strcmp(argv[index], "--output") == 0 && index + 1 < argc) {
            output_path = argv[++index];
        } else {
            die_usage("unknown export option");
        }
    }
    if (to < from) {
        die_usage("--to is earlier than --from");
    }
    format_text(target, sizeof(target),
                "/api/v1/export?format=%s&from=%" PRId64 "&to=%" PRId64
                "&resolution=%s%s%s", format, from, to, resolution,
                fields != NULL ? "&fields=" : "", fields != NULL ? fields : "");
    if (output_path != NULL && strcmp(output_path, "-") != 0) {
        out = fopen(output_path, "w");
        if (out == NULL) {
            (void)fprintf(stderr, "psuctl: cannot write %s: %s\n", output_path,
                          strerror(errno));
            return EXIT_ERR;
        }
    }
    status = stream_export(target, out, &lines, tail, sizeof(tail), &error_body);
    if (status == 404) {
        /* psud <= 1.4.0: export through /telemetry/history (raw only,
         * all fields). */
        free(error_body.data);
        if (out != stdout) {
            (void)fclose(out);
        }
        if (strcmp(resolution, "raw") != 0 || fields != NULL) {
            (void)fprintf(stderr, "psuctl: --resolution and --fields require psud 1.5.0 "
                          "(/api/v1/export)\n");
            return EXIT_ERR;
        }
        return export_via_history(now, from, to, format, output_path);
    }
    if (out != stdout && fclose(out) != 0) {
        (void)fprintf(stderr, "psuctl: write error: %s\n", output_path);
        free(error_body.data);
        return EXIT_ERR;
    }
    if (status == -1) {
        report_unreachable();
        return EXIT_UNREACHABLE;
    }
    if (status != 200) {
        if (status == -2) {
            (void)fprintf(stderr, "psuctl: export interrupted before the end; the file "
                          "is incomplete\n");
        } else {
            (void)fprintf(stderr, "psuctl: %s: HTTP %d %s\n", target, status,
                          error_body.data != NULL ? error_body.data : "");
        }
        free(error_body.data);
        return EXIT_ERR;
    }
    free(error_body.data);
    if (out != stdout) {
        if (strcmp(format, "csv") == 0) {
            (void)fprintf(stderr, "Exported %" PRIu64 " rows.\n",
                          lines > 0u ? lines - 1u : 0u);
        } else {
            const char *count = strstr(tail, "\"count\":");

            (void)fprintf(stderr, "Exported %s rows.\n",
                          count != NULL ? count + 8 : "?");
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* storage, retention preview */
/* ------------------------------------------------------------------ */

static const char *const storage_tables[] = {
    "telemetry", "agg_minute", "agg_hour", "diagnostics", "raw_frames"
};
static const char *const storage_titles[] = {
    "raw samples", "1 min aggregates", "1 h aggregates", "diagnostic reports",
    "raw frames"
};

static void format_mib(double bytes, char *out, size_t size)
{
    format_text(out, size, "%.1f MiB", bytes / (1024.0 * 1024.0));
}

static void format_day(const json_value_t *value, char *out, size_t size)
{
    if (value == NULL || value->type != JSON_NUMBER) {
        format_text(out, size, "—");
        return;
    }
    format_local_time((int64_t)value->number, out, size);
}

static int command_storage(int argc, char **argv)
{
    json_value_t *root = NULL;
    buffer_t raw;
    bool json_output = argc > 0 && strcmp(argv[0], "--json") == 0;
    int status;
    size_t index;
    char text[64];
    char oldest[64];
    char newest[64];
    const json_value_t *retention;

    if (argc > (json_output ? 1 : 0)) {
        die_usage("storage: only --json is allowed");
    }
    status = fetch_json("/api/v1/storage", &root, &raw);
    if (status < 0) {
        report_unreachable();
        return EXIT_UNREACHABLE;
    }
    if (status != 200 || root == NULL) {
        (void)fprintf(stderr, "psuctl: /api/v1/storage: HTTP %d %s%s\n", status,
                      raw.data != NULL ? raw.data : "",
                      status == 404 ? " (requires psud 1.5.0)" : "");
        json_free(root);
        free(raw.data);
        return EXIT_ERR;
    }
    if (json_output) {
        (void)fputs(raw.data, stdout);
        json_free(root);
        free(raw.data);
        return 0;
    }
    format_mib(json_number_or(json_path(root, "database.size_bytes"), 0), text, sizeof(text));
    (void)printf("Database:        %s\n", json_string(json_path(root, "database.path"), "?"));
    (void)printf("Size:            %s (WAL %.1f MiB, free pages %.0f, auto_vacuum %s)\n",
                 text, json_number_or(json_path(root, "database.wal_bytes"), 0) /
                 (1024.0 * 1024.0),
                 json_number_or(json_path(root, "database.freelist_pages"), 0),
                 json_string(json_path(root, "database.auto_vacuum"), "?"));
    (void)printf("Schema:          %.0f\n",
                 json_number_or(json_path(root, "database.schema_version"), -1));
    (void)printf("\n%-24s %12s  %-20s %-20s\n", "Tabela", "Rows", "Oldest",
                 "Newest");
    for (index = 0u; index < sizeof(storage_tables) / sizeof(storage_tables[0]); ++index) {
        const json_value_t *table = json_get(json_get(root, "tables"), storage_tables[index]);

        if (table == NULL) {
            continue;
        }
        format_day(json_get(table, "oldest_utc"), oldest, sizeof(oldest));
        format_day(json_get(table, "newest_utc"), newest, sizeof(newest));
        (void)printf("%-24s %11.0f%s  %-20s %-20s\n", storage_titles[index],
                     json_number_or(json_get(table, "rows"), 0),
                     json_is_true(json_get(table, "rows_exact")) ? " " : "~",
                     oldest, newest);
    }
    (void)printf("\nAggregates:      %s",
                 !json_is_true(json_path(root, "aggregates.available")) ? "unavailable" :
                 json_is_true(json_path(root, "aggregates.complete")) ? "up to date" :
                 "backfilling in the background");
    if (json_is_true(json_path(root, "aggregates.available")) &&
        !json_is_true(json_path(root, "aggregates.complete"))) {
        (void)printf(" (about %.0f samples left)",
                     json_number_or(json_path(root, "aggregates.pending_rows_estimate"), 0));
    }
    (void)printf("\n");
    retention = json_get(root, "retention");
    if (!json_is_true(json_get(retention, "enabled"))) {
        (void)printf("Retention:       disabled (data is never deleted)\n");
    } else {
        (void)printf("Retention:       raw %.0f d, 1 min %.0f d, 1 h %.0f d, "
                     "diagnostics %.0f d (0 = no limit)\n",
                     json_number_or(json_get(retention, "raw_days"), 0),
                     json_number_or(json_get(retention, "minute_days"), 0),
                     json_number_or(json_get(retention, "hour_days"), 0),
                     json_number_or(json_get(retention, "debug_days"), 0));
        format_day(json_get(retention, "last_run_utc"), oldest, sizeof(oldest));
        (void)printf("Last run:        %s, deleted %.0f raw samples\n", oldest,
                     json_number_or(json_path(retention, "last_deleted.telemetry"), 0));
    }
    if (json_get(retention, "last_error") != NULL &&
        json_get(retention, "last_error")->type == JSON_STRING) {
        (void)printf("Retention error: %s\n",
                     json_string(json_get(retention, "last_error"), "?"));
    }
    json_free(root);
    free(raw.data);
    return 0;
}

static int command_retention_preview(int argc, char **argv)
{
    static const char *const options[] = {
        "--raw-days", "--minute-days", "--hour-days", "--debug-days"
    };
    static const char *const parameters[] = {
        "raw_days", "minute_days", "hour_days", "debug_days"
    };
    char target[256] = "/api/v1/storage?preview=1";
    json_value_t *root = NULL;
    buffer_t raw;
    bool json_output = false;
    const json_value_t *preview;
    double total_rows = 0.0;
    int index;
    int status;
    size_t table;

    for (index = 0; index < argc; ++index) {
        size_t option;
        bool matched = false;

        if (strcmp(argv[index], "--json") == 0) {
            json_output = true;
            continue;
        }
        for (option = 0u; option < 4u; ++option) {
            if (strcmp(argv[index], options[option]) == 0 && index + 1 < argc) {
                char *end = NULL;
                unsigned long value = strtoul(argv[index + 1], &end, 10);
                size_t used = strlen(target);

                if (end == argv[index + 1] || *end != '\0' || value > 36500u) {
                    die_usage("number of days: 0..36500");
                }
                (void)snprintf(target + used, sizeof(target) - used, "&%s=%lu",
                               parameters[option], value);
                ++index;
                matched = true;
                break;
            }
        }
        if (!matched) {
            die_usage("unknown retention preview option");
        }
    }
    status = fetch_json(target, &root, &raw);
    if (status < 0) {
        report_unreachable();
        return EXIT_UNREACHABLE;
    }
    preview = json_get(root, "preview");
    if (status != 200 || preview == NULL) {
        (void)fprintf(stderr, "psuctl: %s: HTTP %d %s%s\n", target, status,
                      raw.data != NULL ? raw.data : "",
                      status == 404 ? " (requires psud 1.5.0)" : "");
        json_free(root);
        free(raw.data);
        return EXIT_ERR;
    }
    if (json_output) {
        (void)fputs(raw.data, stdout);
        json_free(root);
        free(raw.data);
        return 0;
    }
    (void)printf("Retention preview (nothing is deleted):\n");
    (void)printf("  raw %.0f d, 1 min %.0f d, 1 h %.0f d, diagnostics %.0f d "
                 "(0 = no limit)\n\n",
                 json_number_or(json_get(preview, "raw_days"), 0),
                 json_number_or(json_get(preview, "minute_days"), 0),
                 json_number_or(json_get(preview, "hour_days"), 0),
                 json_number_or(json_get(preview, "debug_days"), 0));
    (void)printf("%-24s %-20s %12s %12s\n", "Table", "Older than", "Rows", "~ MiB");
    for (table = 0u; table < sizeof(storage_tables) / sizeof(storage_tables[0]); ++table) {
        const json_value_t *entry = json_get(json_get(preview, "tables"),
                                             storage_tables[table]);
        char cutoff[64];

        if (entry == NULL) {
            continue;
        }
        format_day(json_get(entry, "cutoff_utc"), cutoff, sizeof(cutoff));
        total_rows += json_number_or(json_get(entry, "rows"), 0);
        (void)printf("%-24s %-20s %12.0f %12.1f\n", storage_titles[table],
                     json_get(entry, "cutoff_utc") != NULL &&
                     json_get(entry, "cutoff_utc")->type == JSON_NUMBER ? cutoff :
                     "no limit",
                     json_number_or(json_get(entry, "rows"), 0),
                     json_number_or(json_get(entry, "estimated_bytes"), 0) /
                     (1024.0 * 1024.0));
    }
    (void)printf("\nTotal: %.0f rows, about %.1f MiB.\n", total_rows,
                 json_number_or(json_get(preview, "total_estimated_bytes"), 0) /
                 (1024.0 * 1024.0));
    if (json_is_true(json_get(preview, "raw_limited_by_aggregates"))) {
        (void)printf("Note: aggregates are still being backfilled; raw samples without "
                     "aggregates will not be deleted.\n");
    }
    if (!json_is_true(json_get(preview, "file_shrinks"))) {
        (void)printf("The database file will not shrink (auto_vacuum=none): the freed "
                     "space will be used for new data.\n"
                     "Shrinking the file: docs/DATA_MANAGEMENT.md, section VACUUM.\n");
    }
    (void)printf("To enable: set the retention_*_days keys in /etc/psud.conf, "
                 "then restart psud.\nBefore enabling: sudo sh scripts/db-backup.sh\n");
    json_free(root);
    free(raw.data);
    return 0;
}

/* ------------------------------------------------------------------ */
/* capture                                                             */
/* ------------------------------------------------------------------ */

static bool hex_is_valid(const char *hex)
{
    size_t length = hex != NULL ? strlen(hex) : 0u;
    size_t index;

    if (length == 0u || length % 2u != 0u || length > 128u) {
        return false;
    }
    for (index = 0u; index < length; ++index) {
        char c = hex[index];

        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
              (c >= 'A' && c <= 'F'))) {
            return false;
        }
    }
    return true;
}

static int command_capture_dump(int argc, char **argv)
{
    const char *output_path = NULL;
    bool replay = false;
    json_value_t *root = NULL;
    buffer_t raw;
    FILE *out = stdout;
    int status;
    int index;
    size_t item;
    size_t written = 0u;

    for (index = 0; index < argc; ++index) {
        if (strcmp(argv[index], "--output") == 0 && index + 1 < argc) {
            output_path = argv[++index];
        } else if (strcmp(argv[index], "--replay") == 0) {
            replay = true;
        } else {
            die_usage("unknown capture dump option");
        }
    }
    status = fetch_json("/api/v1/debug/raw-frames", &root, &raw);
    if (status < 0) {
        report_unreachable();
        return EXIT_UNREACHABLE;
    }
    if (status == 404) {
        (void)fprintf(stderr, "psuctl: frame capture is disabled; "
                      "enable it: sudo psuctl capture on\n");
        json_free(root);
        free(raw.data);
        return EXIT_ERR;
    }
    if (status != 200 || root == NULL) {
        (void)fprintf(stderr, "psuctl: /api/v1/debug/raw-frames: HTTP %d\n", status);
        json_free(root);
        free(raw.data);
        return EXIT_ERR;
    }
    if (output_path != NULL && strcmp(output_path, "-") != 0) {
        out = fopen(output_path, "w");
        if (out == NULL) {
            (void)fprintf(stderr, "psuctl: cannot write %s: %s\n", output_path,
                          strerror(errno));
            json_free(root);
            free(raw.data);
            return EXIT_ERR;
        }
    }
    if (!replay) {
        (void)fputs(raw.data, out);
    } else {
        const json_value_t *handshake = json_get(root, "handshake");
        const json_value_t *frames = json_get(root, "frames");
        char when[32];

        format_local_time((int64_t)time(NULL), when, sizeof(when));
        (void)fprintf(out,
                      "# psud simulator file made from frames captured by psud.\n"
                      "# Created: %s (psuctl %s). Replay:\n"
                      "#   psud --simulate FILE --database /tmp/psud-replay.db --port 19187\n"
                      "# After the last frame the replay returns to the first. Data stored by a\n"
                      "# simulation is marked as \"simulated\".\n",
                      when, PSUD_VERSION);
        if (handshake != NULL && handshake->type == JSON_OBJECT &&
            hex_is_valid(json_string(json_get(handshake, "hex"), NULL))) {
            (void)fprintf(out, "handshake %s\n", json_string(json_get(handshake, "hex"), ""));
        }
        for (item = 0u; frames != NULL && item < frames->count; ++item) {
            const json_value_t *frame = frames->items[item];
            const char *hex = json_string(json_get(frame, "hex"), NULL);
            int code = (int)json_number_or(json_get(frame, "result_code"), 0);

            if (strcmp(json_string(json_get(frame, "kind"), ""), "telemetry") != 0) {
                continue;
            }
            if (hex_is_valid(hex)) {
                (void)fprintf(out, "frame %s\n", hex);
            } else if (code == -1005) { /* PSU_ERR_TIMEOUT */
                (void)fputs("timeout\n", out);
            } else {
                (void)fprintf(out, "# skipped a frame without data (result %d)\n", code);
                continue;
            }
            ++written;
        }
        if (written == 0u) {
            (void)fputs("# no telemetry frames to replay\n", out);
        }
    }
    if (out != stdout && fclose(out) != 0) {
        (void)fprintf(stderr, "psuctl: write error: %s\n", output_path);
        json_free(root);
        free(raw.data);
        return EXIT_ERR;
    }
    if (replay && out != stdout) {
        (void)fprintf(stderr, "Wrote %zu simulator steps to %s.\n", written,
                      output_path);
    }
    json_free(root);
    free(raw.data);
    return replay && written == 0u ? EXIT_WARN : 0;
}

/* Removes "--capture-raw-frames N" from the options and optionally appends a new value. */
static int rewrite_options(const char *line, unsigned int frames, char *out,
                           size_t size)
{
    const char *value = line + strlen("PSUD_OPTIONS=");
    char quote = '\0';
    char options[2048];
    char rebuilt[2048] = "";
    char *token;
    char *save = NULL;
    size_t length;

    if (*value == '"' || *value == '\'') {
        quote = *value++;
    }
    format_text(options, sizeof(options), "%s", value);
    length = strlen(options);
    while (length > 0u && (options[length - 1u] == '\n' || options[length - 1u] == '\r' ||
                           options[length - 1u] == ' ')) {
        options[--length] = '\0';
    }
    if (quote != '\0') {
        if (length == 0u || options[length - 1u] != quote) {
            return -1;
        }
        options[--length] = '\0';
    }
    for (token = strtok_r(options, " \t", &save); token != NULL;
         token = strtok_r(NULL, " \t", &save)) {
        size_t used = strlen(rebuilt);

        if (strcmp(token, "--capture-raw-frames") == 0) {
            (void)strtok_r(NULL, " \t", &save); /* the value */
            continue;
        }
        format_text(rebuilt + used, sizeof(rebuilt) - used, "%s%s",
                    used > 0u ? " " : "", token);
    }
    if (frames > 0u) {
        size_t used = strlen(rebuilt);

        format_text(rebuilt + used, sizeof(rebuilt) - used,
                    "%s--capture-raw-frames %u", used > 0u ? " " : "", frames);
    }
    format_text(out, size, "PSUD_OPTIONS=\"%s\"\n", rebuilt);
    return 0;
}

/* The "capture_raw_frames = N" key line (new /etc/psud.conf format). */
static bool is_capture_key_line(const char *line)
{
    while (*line == ' ' || *line == '\t') {
        ++line;
    }
    if (strncmp(line, "capture_raw_frames", 18u) != 0) {
        return false;
    }
    line += 18;
    while (*line == ' ' || *line == '\t') {
        ++line;
    }
    return *line == '=';
}

static int command_capture_toggle(bool enable, int argc, char **argv)
{
    const char *config_path = "/etc/psud.conf";
    bool restart = true;
    unsigned int frames = 600u;
    buffer_t content;
    char backup_path[PATH_MAX];
    char temporary_path[PATH_MAX];
    char replacement[2304];
    char stamp[32];
    time_t now = time(NULL);
    struct tm local;
    FILE *out;
    char *line;
    bool replaced = false;
    bool key_present = false;
    int index;

    for (index = 0; index < argc; ++index) {
        if (strcmp(argv[index], "--config") == 0 && index + 1 < argc) {
            config_path = argv[++index];
        } else if (strcmp(argv[index], "--no-restart") == 0) {
            restart = false;
        } else if (enable && argv[index][0] >= '0' && argv[index][0] <= '9') {
            char *end = NULL;
            unsigned long value = strtoul(argv[index], &end, 10);

            if (*end != '\0' || value < 1u || value > 3600u) {
                die_usage("N: 1..3600");
            }
            frames = (unsigned int)value;
        } else {
            die_usage("unknown option for capture on/off");
        }
    }
    if (!read_file(config_path, &content, 1024u * 1024u)) {
        (void)fprintf(stderr, "psuctl: cannot read %s: %s\n", config_path,
                      strerror(errno));
        return EXIT_ERR;
    }
    (void)localtime_r(&now, &local);
    (void)strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &local);
    format_text(backup_path, sizeof(backup_path), "%s.backup.%s", config_path, stamp);
    format_text(temporary_path, sizeof(temporary_path), "%s.psuctl.tmp", config_path);
    {
        FILE *backup = fopen(backup_path, "wx");

        if (backup == NULL ||
            fwrite(content.data, 1u, content.length, backup) != content.length ||
            fclose(backup) != 0) {
            (void)fprintf(stderr, "psuctl: cannot create the backup copy %s: %s "
                          "(run with sudo)\n", backup_path, strerror(errno));
            free(content.data);
            return EXIT_ERR;
        }
    }
    out = fopen(temporary_path, "w");
    if (out == NULL) {
        (void)fprintf(stderr, "psuctl: cannot write %s: %s\n", temporary_path,
                      strerror(errno));
        free(content.data);
        return EXIT_ERR;
    }
    /* When the file has a capture_raw_frames key, change the key and only
     * remove the old option from PSUD_OPTIONS (which takes precedence). */
    for (line = content.data; line != NULL && *line != '\0';) {
        char *next = strchr(line, '\n');

        if (is_capture_key_line(line)) {
            key_present = true;
        }
        line = next != NULL ? next + 1 : NULL;
    }
    line = content.data;
    while (line != NULL && *line != '\0') {
        char *next = strchr(line, '\n');
        size_t length = next != NULL ? (size_t)(next - line) + 1u : strlen(line);

        if (key_present && is_capture_key_line(line)) {
            (void)fprintf(out, "capture_raw_frames = %u\n", enable ? frames : 0u);
        } else if (!replaced && strncmp(line, "PSUD_OPTIONS=", 13u) == 0) {
            char original[2048];

            format_text(original, sizeof(original), "%.*s", (int)length, line);
            if (rewrite_options(original, enable && !key_present ? frames : 0u, replacement,
                                sizeof(replacement)) != 0) {
                (void)fprintf(stderr, "psuctl: cannot parse the PSUD_OPTIONS line in %s; "
                              "change it by hand\n", config_path);
                (void)fclose(out);
                (void)unlink(temporary_path);
                free(content.data);
                return EXIT_ERR;
            }
            (void)fputs(replacement, out);
            replaced = true;
        } else {
            (void)fwrite(line, 1u, length, out);
        }
        line = next != NULL ? next + 1 : NULL;
    }
    if (!replaced && !key_present) {
        /* Since 1.9.0: a new key instead of creating a PSUD_OPTIONS line. */
        if (content.length > 0u && content.data[content.length - 1u] != '\n') {
            (void)fputc('\n', out);
        }
        (void)fprintf(out, "capture_raw_frames = %u\n", enable ? frames : 0u);
    }
    free(content.data);
    if (fclose(out) != 0 || rename(temporary_path, config_path) != 0) {
        (void)fprintf(stderr, "psuctl: cannot write %s: %s\n", config_path,
                      strerror(errno));
        (void)unlink(temporary_path);
        return EXIT_ERR;
    }
    (void)printf("Wrote %s (backup: %s).\n", config_path, backup_path);
    (void)printf("Frame capture: %s.\n", enable ? "enabled" : "disabled");
    if (enable) {
        (void)printf("Note: the database grows by about 35 MB per day at 1 s sampling. "
                     "Disable it once the data is collected: sudo psuctl capture off\n");
    }
    if (restart) {
        const char *systemctl = command_name("PSUCTL_SYSTEMCTL", "systemctl");
        const char *argv_restart[] = {systemctl, "restart", "psud.service", NULL};

        if (run_command(argv_restart, NULL, 0u) != 0) {
            (void)fprintf(stderr, "psuctl: restarting psud.service failed; "
                          "run: sudo systemctl restart psud.service\n");
            return EXIT_ERR;
        }
        (void)printf("psud.service restarted.\n");
    } else {
        (void)printf("The change takes effect after: sudo systemctl restart psud.service\n");
    }
    return 0;
}

/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* events, rules check */
/* ------------------------------------------------------------------ */

static const char *level_pl(const char *level)
{
    if (strcmp(level, "critical") == 0) {
        return "KRYTYCZNY";
    }
    if (strcmp(level, "warning") == 0) {
        return "WARNING";
    }
    if (strcmp(level, "info") == 0) {
        return "INFO";
    }
    return level;
}

static int events_parse_range(int argc, char **argv, int *index, char *target,
                              size_t size)
{
    int64_t now = (int64_t)time(NULL);
    int64_t value;
    char part[64];

    if (strcmp(argv[*index], "--from") == 0 || strcmp(argv[*index], "--to") == 0) {
        if (*index + 1 >= argc || parse_time(argv[*index + 1], now, &value) != 0) {
            die_usage("events: --from/--to: epoch seconds, YYYY-MM-DD, -24h, -7d");
        }
        format_text(part, sizeof(part), "%s%s=%" PRId64,
                    strchr(target, '?') != NULL ? "&" : "?",
                    strcmp(argv[*index], "--from") == 0 ? "from" : "to", value);
        if (strlen(target) + strlen(part) >= size) {
            die_usage("events: query too long");
        }
        (void)strcat(target, part);
        ++*index;
        return 1;
    }
    return 0;
}

static void events_append(char *target, size_t size, const char *name,
                          const char *value)
{
    char part[160];

    format_text(part, sizeof(part), "%s%s=%s", strchr(target, '?') != NULL ? "&" : "?",
                name, value);
    if (strlen(target) + strlen(part) >= size) {
        die_usage("events: query too long");
    }
    (void)strcat(target, part);
}

static int events_fetch(const char *target, json_value_t **root, buffer_t *raw)
{
    int status = fetch_json(target, root, raw);

    if (status < 0) {
        report_unreachable();
        return EXIT_UNREACHABLE;
    }
    if (status != 200 || *root == NULL) {
        (void)fprintf(stderr, "psuctl: %s: HTTP %d %s%s\n", target, status,
                      raw->data != NULL ? raw->data : "",
                      status == 404 ? " (requires psud 1.7.0)" : "");
        json_free(*root);
        *root = NULL;
        free(raw->data);
        raw->data = NULL;
        return EXIT_ERR;
    }
    return 0;
}

static int command_events_summary(int argc, char **argv)
{
    char target[512] = "/api/v1/events/summary";
    json_value_t *root = NULL;
    buffer_t raw;
    bool json_output = false;
    const json_value_t *list;
    char from_text[64];
    char to_text[64];
    int index;
    int status;
    size_t item;

    for (index = 0; index < argc; ++index) {
        if (events_parse_range(argc, argv, &index, target, sizeof(target))) {
            continue;
        }
        if (strcmp(argv[index], "--json") == 0) {
            json_output = true;
        } else {
            die_usage("events summary: unknown option");
        }
    }
    status = events_fetch(target, &root, &raw);
    if (status != 0) {
        return status;
    }
    if (json_output) {
        (void)fputs(raw.data, stdout);
        json_free(root);
        free(raw.data);
        return 0;
    }
    format_local_time((int64_t)json_number_or(json_get(root, "from"), 0), from_text,
                      sizeof(from_text));
    format_local_time((int64_t)json_number_or(json_get(root, "to"), 0), to_text,
                      sizeof(to_text));
    (void)printf("Range:      %s – %s\n", from_text, to_text);
    (void)printf("Events:     %.0f (info %.0f, warnings %.0f, critical %.0f)\n",
                 json_number_or(json_get(root, "total"), 0),
                 json_number_or(json_path(root, "by_level.info"), 0),
                 json_number_or(json_path(root, "by_level.warning"), 0),
                 json_number_or(json_path(root, "by_level.critical"), 0));
    (void)printf("Active:     %.0f (critical %.0f, warnings %.0f)\n",
                 json_number_or(json_path(root, "active.count"), 0),
                 json_number_or(json_path(root, "active.critical"), 0),
                 json_number_or(json_path(root, "active.warning"), 0));
    (void)printf("Types:      thresholds %.0f, unusual changes %.0f, communication %.0f, "
                 "reading anomalies %.0f, gaps %.0f, service %.0f\n",
                 json_number_or(json_path(root, "by_type.threshold"), 0),
                 json_number_or(json_path(root, "by_type.statistical"), 0),
                 json_number_or(json_path(root, "by_type.communication"), 0),
                 json_number_or(json_path(root, "by_type.invalid_reading"), 0),
                 json_number_or(json_path(root, "by_type.no_data"), 0),
                 json_number_or(json_path(root, "by_type.service"), 0));
    (void)printf("Rules:      %s (%s)%s%s\n",
                 json_string(json_path(root, "rules.source"), "?"),
                 json_string(json_path(root, "rules.path"), "?"),
                 json_is_true(json_path(root, "rules.detection")) ? "" :
                 " - detection is NOT running",
                 json_get(json_get(root, "rules"), "error") != NULL &&
                 json_get(json_get(root, "rules"), "error")->type == JSON_STRING ?
                 " - rules file has an error" : "");
    list = json_get(root, "by_rule");
    if (list != NULL && list->type == JSON_ARRAY && list->count > 0u) {
        (void)printf("\n%-22s %-16s %8s %10s  %s\n", "Rule", "Type", "Events",
                     "Time [s]", "Highest level");
        for (item = 0u; item < list->count; ++item) {
            const json_value_t *entry = list->items[item];

            (void)printf("%-22s %-16s %8.0f %10.0f  %s\n",
                         json_string(json_get(entry, "rule"), "?"),
                         json_string(json_get(entry, "type"), "?"),
                         json_number_or(json_get(entry, "count"), 0),
                         json_number_or(json_get(entry, "duration_seconds"), 0),
                         level_pl(json_string(json_get(entry, "max_level"), "?")));
        }
    }
    json_free(root);
    free(raw.data);
    return 0;
}

static int command_events(int argc, char **argv)
{
    char target[512] = "/api/v1/events";
    json_value_t *root = NULL;
    buffer_t raw;
    bool json_output = false;
    const json_value_t *list;
    int index;
    int status;
    size_t item;

    if (argc > 0 && strcmp(argv[0], "summary") == 0) {
        return command_events_summary(argc - 1, argv + 1);
    }
    for (index = 0; index < argc; ++index) {
        if (events_parse_range(argc, argv, &index, target, sizeof(target))) {
            continue;
        }
        if (strcmp(argv[index], "--json") == 0) {
            json_output = true;
        } else if (strcmp(argv[index], "--active") == 0) {
            events_append(target, sizeof(target), "active", "1");
        } else if ((strcmp(argv[index], "--type") == 0 ||
                    strcmp(argv[index], "--level") == 0 ||
                    strcmp(argv[index], "--limit") == 0) && index + 1 < argc) {
            const char *value = argv[index + 1];
            size_t position;

            for (position = 0u; value[position] != '\0'; ++position) {
                char c = value[position];

                if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
                      c == ',')) {
                    die_usage("events: --type/--level/--limit: only a-z, 0-9, _ and ,");
                }
            }
            events_append(target, sizeof(target), argv[index] + 2, value);
            ++index;
        } else {
            die_usage("events: unknown option");
        }
    }
    status = events_fetch(target, &root, &raw);
    if (status != 0) {
        return status;
    }
    if (json_output) {
        (void)fputs(raw.data, stdout);
        json_free(root);
        free(raw.data);
        return 0;
    }
    list = json_get(root, "events");
    if (list == NULL || list->type != JSON_ARRAY || list->count == 0u) {
        (void)printf("No events in the selected range.\n");
        json_free(root);
        free(raw.data);
        return 0;
    }
    (void)printf("%-6s %-19s %-19s %-12s %-15s %-20s %s\n", "ID", "Start", "End",
                 "Level", "Type", "Rule", "Description");
    for (item = 0u; item < list->count; ++item) {
        const json_value_t *entry = list->items[item];
        char start[64];
        char end[64];

        format_local_time((int64_t)json_number_or(json_get(entry, "start_utc"), 0),
                          start, sizeof(start));
        if (json_is_true(json_get(entry, "active"))) {
            format_text(end, sizeof(end), "active (%.0f s)",
                        json_number_or(json_get(entry, "duration_seconds"), 0));
        } else {
            format_local_time((int64_t)json_number_or(json_get(entry, "end_utc"), 0),
                              end, sizeof(end));
        }
        (void)printf("%-6.0f %-19s %-19s %-12s %-15s %-20s %s",
                     json_number_or(json_get(entry, "id"), 0), start, end,
                     level_pl(json_string(json_get(entry, "level"), "?")),
                     json_string(json_get(entry, "type"), "?"),
                     json_string(json_get(entry, "rule"), "?"),
                     json_string(json_get(entry, "description"), ""));
        if (json_number_or(json_get(entry, "occurrences"), 1) > 1.0) {
            (void)printf(" [occurrences: %.0f]",
                         json_number_or(json_get(entry, "occurrences"), 1));
        }
        (void)printf("\n");
    }
    if (json_is_true(json_get(root, "truncated"))) {
        (void)printf("(showing the newest %.0f; use --limit or --from/--to)\n",
                     json_number_or(json_get(root, "count"), 0));
    }
    json_free(root);
    free(raw.data);
    return 0;
}

/* ------------------------------------------------------------------ */
/* session, sessions */
/* ------------------------------------------------------------------ */

static const char *profile_pl(const char *profile)
{
    if (strcmp(profile, "idle") == 0) {
        return "Idle";
    }
    if (strcmp(profile, "gaming") == 0) {
        return "Gaming";
    }
    if (strcmp(profile, "high_load") == 0) {
        return "High load";
    }
    if (strcmp(profile, "benchmark") == 0) {
        return "Benchmark";
    }
    if (strcmp(profile, "custom") == 0) {
        return "Custom";
    }
    return profile;
}

/* Appends text as a JSON literal (UTF-8 unchanged, control characters \uXXXX). */
static bool json_put_string(char *out, size_t size, const char *text)
{
    size_t used = strlen(out);
    const unsigned char *p = (const unsigned char *)text;

    if (used + 2u >= size) {
        return false;
    }
    out[used++] = '"';
    for (; *p != 0u; ++p) {
        char escaped[8];
        size_t length;

        if (*p == '"' || *p == '\\') {
            escaped[0] = '\\';
            escaped[1] = (char)*p;
            escaped[2] = '\0';
        } else if (*p == '\n') {
            (void)strcpy(escaped, "\\n");
        } else if (*p == '\t') {
            (void)strcpy(escaped, "\\t");
        } else if (*p < 0x20u) {
            (void)snprintf(escaped, sizeof(escaped), "\\u%04x", (unsigned int)*p);
        } else {
            escaped[0] = (char)*p;
            escaped[1] = '\0';
        }
        length = strlen(escaped);
        if (used + length + 2u >= size) {
            return false;
        }
        memcpy(out + used, escaped, length);
        used += length;
    }
    out[used++] = '"';
    out[used] = '\0';
    return true;
}

static void print_session_line(const json_value_t *session)
{
    char start[64];
    char end[64];
    char duration[64];
    const char *name = json_string(json_get(session, "name"), "");

    format_local_time((int64_t)json_number_or(json_get(session, "start_utc"), 0), start,
                      sizeof(start));
    if (json_is_true(json_get(session, "active"))) {
        format_text(end, sizeof(end), "running");
    } else {
        format_local_time((int64_t)json_number_or(json_get(session, "stop_utc"), 0), end,
                          sizeof(end));
    }
    format_duration((int64_t)json_number_or(json_get(session, "duration_seconds"), 0),
                    duration, sizeof(duration));
    (void)printf("%-5.0f %-19s %-19s %-14s %-16s %s\n",
                 json_number_or(json_get(session, "id"), 0), start, end, duration,
                 profile_pl(json_string(json_get(session, "profile"), "?")),
                 name[0] != '\0' ? name : "–");
}

static void print_session_details(const json_value_t *session)
{
    char start[64];
    char end[64];
    char duration[64];
    const char *note = json_string(json_get(session, "note"), "");

    format_local_time((int64_t)json_number_or(json_get(session, "start_utc"), 0), start,
                      sizeof(start));
    format_duration((int64_t)json_number_or(json_get(session, "duration_seconds"), 0),
                    duration, sizeof(duration));
    (void)printf("Session:    #%.0f %s\n", json_number_or(json_get(session, "id"), 0),
                 json_string(json_get(session, "name"), ""));
    (void)printf("Profile:    %s (%s)\n",
                 profile_pl(json_string(json_get(session, "profile"), "?")),
                 json_string(json_get(session, "profile"), "?"));
    (void)printf("Start:      %s (client: %s)\n", start,
                 json_string(json_get(session, "start_client"), "?"));
    if (json_is_true(json_get(session, "active"))) {
        (void)printf("End:        running (%s)\n", duration);
    } else {
        format_local_time((int64_t)json_number_or(json_get(session, "stop_utc"), 0), end,
                          sizeof(end));
        (void)printf("End:        %s (client: %s), duration %s\n", end,
                     json_string(json_get(session, "stop_client"), "?"), duration);
    }
    (void)printf("Source:     %s\n", json_string(json_get(session, "source"), "?"));
    if (note[0] != '\0') {
        (void)printf("Note:       %s\n", note);
    }
}

static void print_stat_row(const json_value_t *stats, const char *field, const char *label,
                           const char *unit, int decimals)
{
    const json_value_t *entry = json_get(json_get(stats, "fields"), field);
    const json_value_t *avg = json_get(entry, "avg");

    if (avg == NULL || avg->type != JSON_NUMBER) {
        (void)printf("  %-16s no data\n", label);
        return;
    }
    (void)printf("  %-16s avg %.*f %s  (min %.*f, max %.*f)\n", label, decimals,
                 avg->number, unit, decimals,
                 json_number_or(json_get(entry, "min"), NAN), decimals,
                 json_number_or(json_get(entry, "max"), NAN));
}

static void print_stats(const json_value_t *stats)
{
    const json_value_t *energy = json_get(stats, "energy_wh");
    const json_value_t *events = json_get(stats, "events");

    (void)printf("Data:       %.0f samples (%s), coverage %.1f %%%s\n",
                 json_number_or(json_get(stats, "valid_samples"), 0),
                 strcmp(json_string(json_get(stats, "resolution"), "raw"), "raw") == 0 ?
                 "raw" : "1 min aggregates",
                 json_number_or(json_get(stats, "coverage_percent"), 0),
                 json_number_or(json_get(stats, "flagged_samples"), 0) > 0 ?
                 " (some samples with a quality flag skipped)" : "");
    if (energy != NULL && energy->type == JSON_NUMBER) {
        (void)printf("Energy:     %.1f Wh (reported output power)\n", energy->number);
    } else {
        (void)printf("Energy:     no data\n");
    }
    print_stat_row(stats, "total_power_w", "Power", "W", 1);
    print_stat_row(stats, "efficiency_percent", "Efficiency", "%", 1);
    print_stat_row(stats, "temperature_c", "Temperature", "°C", 1);
    print_stat_row(stats, "fan_rpm", "Fan", "RPM", 0);
    print_stat_row(stats, "voltage_12v", "12 V voltage", "V", 3);
    print_stat_row(stats, "voltage_5v", "5 V voltage", "V", 3);
    print_stat_row(stats, "voltage_3v3", "3.3 V voltage", "V", 3);
    if (events != NULL && events->type == JSON_OBJECT) {
        (void)printf("Events:     %.0f (warnings %.0f, critical %.0f)\n",
                     json_number_or(json_get(events, "total"), 0),
                     json_number_or(json_get(events, "warning"), 0),
                     json_number_or(json_get(events, "critical"), 0));
    }
}

/* Common response handling: 0 = OK (root set), otherwise the exit code. */
static int session_response(int status, buffer_t *raw, json_value_t **root,
                            const char *what)
{
    *root = NULL;
    if (status < 0) {
        report_unreachable();
        return EXIT_UNREACHABLE;
    }
    *root = json_parse(raw->data, raw->length, NULL, 0u);
    if (status != 200 || *root == NULL) {
        const char *error = json_string(json_get(*root, "error"), raw->data != NULL ?
                                        raw->data : "");

        (void)fprintf(stderr, "psuctl: %s: HTTP %d: %s%s\n", what, status, error,
                      status == 404 && strstr(error, "endpoint") != NULL ?
                      " (requires psud 1.8.0)" : "");
        if (status == 409 && json_get(*root, "active_session_id") != NULL) {
            (void)fprintf(stderr, "Session #%.0f is running; stop it: psuctl session stop\n",
                          json_number_or(json_get(*root, "active_session_id"), 0));
        }
        json_free(*root);
        *root = NULL;
        free(raw->data);
        raw->data = NULL;
        return EXIT_ERR;
    }
    return 0;
}

static int session_write(bool start, int argc, char **argv)
{
    char payload[3072] = "{";
    bool json_output = false;
    bool first = true;
    json_value_t *root = NULL;
    buffer_t raw;
    int index;
    int status;

    for (index = 0; index < argc; ++index) {
        const char *key = NULL;

        if (strcmp(argv[index], "--json") == 0) {
            json_output = true;
            continue;
        }
        if (index + 1 >= argc) {
            die_usage(start ? "session start: unknown option or missing value"
                            : "session stop: unknown option or missing value");
        }
        if (start && strcmp(argv[index], "--profile") == 0) {
            key = "profile";
        } else if (start && strcmp(argv[index], "--name") == 0) {
            key = "name";
        } else if (strcmp(argv[index], "--note") == 0) {
            key = "note";
        } else if (!start && strcmp(argv[index], "--id") == 0) {
            char *end = NULL;
            unsigned long long id = strtoull(argv[index + 1], &end, 10);

            if (end == argv[index + 1] || *end != '\0' || id == 0u) {
                die_usage("session stop --id: a number > 0");
            }
            format_text(payload + strlen(payload), sizeof(payload) - strlen(payload),
                        "%s\"id\":%llu", first ? "" : ",", id);
            first = false;
            ++index;
            continue;
        } else {
            die_usage(start ? "session start: unknown option" : "session stop: unknown option");
        }
        format_text(payload + strlen(payload), sizeof(payload) - strlen(payload),
                    "%s\"%s\":", first ? "" : ",", key);
        if (!json_put_string(payload, sizeof(payload) - 2u, argv[index + 1])) {
            die_usage("text too long (name up to 80 bytes, note up to 1000)");
        }
        first = false;
        ++index;
    }
    (void)strcat(payload, "}");
    status = http_request("POST", start ? "/api/v1/sessions/start" : "/api/v1/sessions/stop",
                          payload, &raw);
    status = session_response(status, &raw, &root, start ? "session start" : "session stop");
    if (status != 0) {
        return status;
    }
    if (json_output) {
        (void)fputs(raw.data, stdout);
    } else {
        (void)printf(start ? "Session started.\n" : "Session stopped.\n");
        print_session_details(json_get(root, "session"));
    }
    json_free(root);
    free(raw.data);
    return 0;
}

static int session_show(const char *target, bool json_output, const char *what)
{
    json_value_t *root = NULL;
    buffer_t raw;
    int status = session_response(http_get(target, &raw), &raw, &root, what);

    if (status != 0) {
        return status;
    }
    if (json_output) {
        (void)fputs(raw.data, stdout);
    } else if (json_get(root, "stats") != NULL) {
        print_session_details(json_get(root, "session"));
        print_stats(json_get(root, "stats"));
    } else {
        const json_value_t *session = json_get(root, "session");

        if (session == NULL || session->type != JSON_OBJECT) {
            (void)printf("No active session. Writing through the API: %s.\n",
                         json_is_true(json_get(root, "writable")) ? "enabled" :
                         "disabled (psud --api-read-only)");
        } else {
            print_session_details(session);
        }
    }
    json_free(root);
    free(raw.data);
    return 0;
}

static int session_compare(int argc, char **argv)
{
    char target[256] = "/api/v1/sessions/compare?ids=";
    bool json_output = false;
    json_value_t *root = NULL;
    const json_value_t *list;
    buffer_t raw;
    int count = 0;
    int index;
    int status;
    size_t item;
    static const struct {
        const char *field;
        const char *label;
        const char *kind;
        int decimals;
    } rows[] = {
        {"total_power_w", "Power avg [W]", "avg", 1},
        {"total_power_w", "Power max [W]", "max", 1},
        {"temperature_c", "Temp. avg [°C]", "avg", 1},
        {"temperature_c", "Temp. max [°C]", "max", 1},
        {"fan_rpm", "Fan avg [RPM]", "avg", 0},
        {"fan_rpm", "Fan max [RPM]", "max", 0},
        {"efficiency_percent", "Efficiency avg [%]", "avg", 1},
        {"voltage_12v", "12 V min [V]", "min", 3},
        {"voltage_12v", "12 V avg [V]", "avg", 3},
        {"voltage_12v", "12 V max [V]", "max", 3},
    };

    for (index = 0; index < argc; ++index) {
        if (strcmp(argv[index], "--json") == 0) {
            json_output = true;
        } else {
            char *end = NULL;
            unsigned long long id = strtoull(argv[index], &end, 10);

            if (end == argv[index] || *end != '\0' || id == 0u || count >= 4) {
                die_usage("session compare ID ID [ID [ID]]");
            }
            format_text(target + strlen(target), sizeof(target) - strlen(target), "%s%llu",
                        count == 0 ? "" : ",", id);
            ++count;
        }
    }
    if (count < 2) {
        die_usage("session compare: give 2-4 session ids");
    }
    status = session_response(http_get(target, &raw), &raw, &root, "session compare");
    if (status != 0) {
        return status;
    }
    if (json_output) {
        (void)fputs(raw.data, stdout);
        json_free(root);
        free(raw.data);
        return 0;
    }
    list = json_get(root, "sessions");
    (void)printf("%-20s", "");
    for (item = 0u; list != NULL && item < list->count; ++item) {
        char label[32];

        format_text(label, sizeof(label), "#%.0f %s",
                    json_number_or(json_path(list->items[item], "session.id"), 0),
                    profile_pl(json_string(json_path(list->items[item], "session.profile"),
                                           "?")));
        (void)printf(" %18.18s", label);
    }
    (void)printf("\n%-20s", "Duration");
    for (item = 0u; list != NULL && item < list->count; ++item) {
        char duration[64];

        format_duration((int64_t)json_number_or(json_path(list->items[item],
                                                          "stats.duration_seconds"), 0),
                        duration, sizeof(duration));
        (void)printf(" %18s", duration);
    }
    (void)printf("\n%-20s", "Energy [Wh]");
    for (item = 0u; list != NULL && item < list->count; ++item) {
        double value = json_number_or(json_path(list->items[item], "stats.energy_wh"), NAN);

        if (isfinite(value)) {
            (void)printf(" %18.1f", value);
        } else {
            (void)printf(" %18s", "–");
        }
    }
    for (index = 0; index < (int)(sizeof(rows) / sizeof(rows[0])); ++index) {
        (void)printf("\n%-20s", rows[index].label);
        for (item = 0u; list != NULL && item < list->count; ++item) {
            const json_value_t *entry = json_get(json_get(json_get(list->items[item], "stats"),
                                                          "fields"), rows[index].field);

            double value = json_number_or(json_get(entry, rows[index].kind), NAN);

            if (isfinite(value)) {
                (void)printf(" %18.*f", rows[index].decimals, value);
            } else {
                (void)printf(" %18s", "–");
            }
        }
    }
    (void)printf("\n%-20s", "Events");
    for (item = 0u; list != NULL && item < list->count; ++item) {
        (void)printf(" %18.0f", json_number_or(json_path(list->items[item],
                                                         "stats.events.total"), NAN));
    }
    (void)printf("\n");
    json_free(root);
    free(raw.data);
    return 0;
}

static int command_sessions_list(int argc, char **argv)
{
    char target[512] = "/api/v1/sessions";
    json_value_t *root = NULL;
    const json_value_t *list;
    buffer_t raw;
    bool json_output = false;
    int index;
    int status;
    size_t item;

    for (index = 0; index < argc; ++index) {
        if (events_parse_range(argc, argv, &index, target, sizeof(target))) {
            continue;
        }
        if (strcmp(argv[index], "--json") == 0) {
            json_output = true;
        } else if (strcmp(argv[index], "--active") == 0) {
            events_append(target, sizeof(target), "active", "1");
        } else if ((strcmp(argv[index], "--profile") == 0 ||
                    strcmp(argv[index], "--limit") == 0) && index + 1 < argc) {
            const char *value = argv[index + 1];
            size_t position;

            for (position = 0u; value[position] != '\0'; ++position) {
                char c = value[position];

                if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
                      c == '-')) {
                    die_usage("sessions: --profile/--limit: only a-z, 0-9, _ and -");
                }
            }
            events_append(target, sizeof(target), argv[index] + 2, value);
            ++index;
        } else {
            die_usage("sessions: unknown option");
        }
    }
    status = session_response(http_get(target, &raw), &raw, &root, "sessions");
    if (status != 0) {
        return status;
    }
    if (json_output) {
        (void)fputs(raw.data, stdout);
        json_free(root);
        free(raw.data);
        return 0;
    }
    list = json_get(root, "sessions");
    if (list == NULL || list->type != JSON_ARRAY || list->count == 0u) {
        (void)printf("No sessions in the selected range.\n");
    } else {
        (void)printf("%-5s %-19s %-19s %-14s %-16s %s\n", "ID", "Start", "End", "Duration",
                     "Profile", "Name");
        for (item = 0u; item < list->count; ++item) {
            print_session_line(list->items[item]);
        }
        if (json_is_true(json_get(root, "truncated"))) {
            (void)printf("(showing the newest %.0f; use --limit or --from/--to)\n",
                         json_number_or(json_get(root, "count"), 0));
        }
    }
    json_free(root);
    free(raw.data);
    return 0;
}

static int command_session(int argc, char **argv)
{
    bool json_output = argc > 1 && strcmp(argv[argc - 1], "--json") == 0;

    if (argc == 0 || strcmp(argv[0], "status") == 0 || strcmp(argv[0], "--json") == 0) {
        return session_show("/api/v1/sessions/current",
                            argc > 0 && strcmp(argv[argc - 1], "--json") == 0, "session");
    }
    if (strcmp(argv[0], "start") == 0) {
        return session_write(true, argc - 1, argv + 1);
    }
    if (strcmp(argv[0], "stop") == 0) {
        return session_write(false, argc - 1, argv + 1);
    }
    if (strcmp(argv[0], "compare") == 0) {
        return session_compare(argc - 1, argv + 1);
    }
    if (strcmp(argv[0], "show") == 0 && argc >= 2) {
        char target[96];
        char *end = NULL;
        unsigned long long id = strtoull(argv[1], &end, 10);

        if (end == argv[1] || *end != '\0' || id == 0u ||
            argc > (json_output ? 3 : 2)) {
            die_usage("session show ID [--json]");
        }
        format_text(target, sizeof(target), "/api/v1/sessions/%llu", id);
        return session_show(target, json_output, "session show");
    }
    die_usage("session: status | start | stop | show ID | compare ID ID…");
    return EXIT_USAGE;
}

static int command_rules_check(int argc, char **argv)
{
    rules_config_t *rules;
    char error[256];
    const char *path = RULES_DEFAULT_PATH;
    int result;
    size_t index;

    if (argc > 1) {
        die_usage("rules check: give at most one file");
    }
    if (argc == 1) {
        path = argv[0];
    }
    rules = malloc(sizeof(*rules));
    if (rules == NULL) {
        (void)fprintf(stderr, "psuctl: out of memory\n");
        return EXIT_ERR;
    }
    result = rules_load_file(rules, path, error, sizeof(error));
    if (result == RULES_INVALID) {
        (void)printf("ERROR: %s\n", error);
        (void)printf("psud will reject the whole file and use the default rules.\n");
        free(rules);
        return EXIT_ERR;
    }
    if (result == RULES_FILE_MISSING) {
        (void)printf("No file %s - psud uses the default rules:\n\n", path);
    } else {
        (void)printf("OK: %s is valid. Rules psud will apply:\n\n", path);
    }
    (void)printf("Event detection: %s\n\n", rules->enabled ? "enabled" : "DISABLED");
    (void)printf("Thresholds:\n");
    for (index = 0u; index < rules->threshold_count; ++index) {
        const threshold_rule_t *rule = &rules->threshold[index];
        char critical[48];

        if (rule->has_critical) {
            format_text(critical, sizeof(critical), "%g", rule->critical);
        } else {
            format_text(critical, sizeof(critical), "none");
        }
        (void)printf("  %-3s %-20s %-14s %s warn. %g, crit. %s, hysteresis %g %s, "
                     "min. %u s, cooldown %u s%s\n",
                     rule->enabled ? "[x]" : "[ ]", rule->name,
                     rule_parameter_name(rule->parameter), rule->above ? ">=" : "<=",
                     rule->warning, critical, rule->hysteresis,
                     rule_parameter_unit(rule->parameter), rule->min_duration_s,
                     rule->cooldown_s, rule->is_default ? "" : " (from file)");
    }
    (void)printf("Unusual changes (|x - median| > max(k·MAD, min_delta)):\n");
    for (index = 0u; index < rules->statistical_count; ++index) {
        const statistical_rule_t *rule = &rules->statistical[index];

        (void)printf("  %-3s %-20s %-14s window %u s, k %g, min_delta %g %s, "
                     "%u samples, level %s, cooldown %u s%s\n",
                     rule->enabled ? "[x]" : "[ ]", rule->name,
                     rule_parameter_name(rule->parameter), rule->window_s, rule->k,
                     rule->min_delta, rule_parameter_unit(rule->parameter),
                     rule->min_samples, event_level_name(rule->level), rule->cooldown_s,
                     rule->is_default ? "" : " (from file)");
    }
    (void)printf("Communication:    %s, level %s, cooldown %u s\n",
                 rules->communication.enabled ? "yes" : "no",
                 event_level_name(rules->communication.level),
                 rules->communication.cooldown_s);
    (void)printf("Reading anomalies: %s, level %s, ends after %u s, cooldown %u s\n",
                 rules->invalid_reading.enabled ? "yes" : "no",
                 event_level_name(rules->invalid_reading.level), rules->invalid_clear_s,
                 rules->invalid_reading.cooldown_s);
    (void)printf("Data gaps: %s, level %s, > %u × interval (min. %u s), "
                 "cooldown %u s\n",
                 rules->no_data.enabled ? "yes" : "no",
                 event_level_name(rules->no_data.level), rules->no_data_gap_factor,
                 rules->no_data_min_gap_s, rules->no_data.cooldown_s);
    (void)printf("Service start/stop: %s\n", rules->service_enabled ? "yes" : "no");
    if (result == RULES_LOADED) {
        (void)printf("\nChanges take effect after a restart: sudo systemctl restart psud\n");
    }
    free(rules);
    return 0;
}

int main(int argc, char **argv)
{
    int index = 1;

    while (index < argc && strncmp(argv[index], "--", 2u) == 0) {
        if (strcmp(argv[index], "--help") == 0 || strcmp(argv[index], "-h") == 0) {
            die_usage(NULL);
        } else if (strcmp(argv[index], "--version") == 0) {
            (void)printf("psuctl %s\n", PSUD_VERSION);
            return 0;
        } else if (strcmp(argv[index], "--host") == 0 && index + 1 < argc) {
            api_host = argv[index + 1];
            index += 2;
        } else if (strcmp(argv[index], "--port") == 0 && index + 1 < argc) {
            char *end = NULL;
            unsigned long value = strtoul(argv[index + 1], &end, 10);

            if (*end != '\0' || value == 0u || value > 65535u) {
                die_usage("--port: 1..65535");
            }
            api_port = (unsigned int)value;
            index += 2;
        } else if (strcmp(argv[index], "--timeout") == 0 && index + 1 < argc) {
            char *end = NULL;
            unsigned long value = strtoul(argv[index + 1], &end, 10);

            if (*end != '\0' || value == 0u || value > 120u) {
                die_usage("--timeout: 1..120 s");
            }
            timeout_ms = (int)value * 1000;
            index += 2;
        } else {
            die_usage("unknown option");
        }
    }
    if (index >= argc) {
        die_usage(NULL);
    }
    if (strcmp(argv[index], "status") == 0) {
        return command_status();
    }
    if (strcmp(argv[index], "health") == 0) {
        return command_raw("/api/v1/health",
                           index + 1 < argc && strcmp(argv[index + 1], "--json") == 0);
    }
    if (strcmp(argv[index], "version") == 0) {
        return command_raw("/api/v1/version",
                           index + 1 < argc && strcmp(argv[index + 1], "--json") == 0);
    }
    if (strcmp(argv[index], "diagnose") == 0) {
        return command_diagnose(argc - index - 1, argv + index + 1);
    }
    if (strcmp(argv[index], "export") == 0) {
        return command_export(argc - index - 1, argv + index + 1);
    }
    if (strcmp(argv[index], "storage") == 0) {
        return command_storage(argc - index - 1, argv + index + 1);
    }
    if (strcmp(argv[index], "retention") == 0 && index + 1 < argc &&
        strcmp(argv[index + 1], "preview") == 0) {
        return command_retention_preview(argc - index - 2, argv + index + 2);
    }
    if (strcmp(argv[index], "capture") == 0 && index + 1 < argc) {
        if (strcmp(argv[index + 1], "dump") == 0) {
            return command_capture_dump(argc - index - 2, argv + index + 2);
        }
        if (strcmp(argv[index + 1], "on") == 0) {
            return command_capture_toggle(true, argc - index - 2, argv + index + 2);
        }
        if (strcmp(argv[index + 1], "off") == 0) {
            return command_capture_toggle(false, argc - index - 2, argv + index + 2);
        }
    }
    if (strcmp(argv[index], "events") == 0) {
        return command_events(argc - index - 1, argv + index + 1);
    }
    if (strcmp(argv[index], "session") == 0) {
        return command_session(argc - index - 1, argv + index + 1);
    }
    if (strcmp(argv[index], "sessions") == 0) {
        return command_sessions_list(argc - index - 1, argv + index + 1);
    }
    if (strcmp(argv[index], "rules") == 0 && index + 1 < argc &&
        strcmp(argv[index + 1], "check") == 0) {
        return command_rules_check(argc - index - 2, argv + index + 2);
    }
    die_usage("unknown command");
    return EXIT_USAGE;
}
