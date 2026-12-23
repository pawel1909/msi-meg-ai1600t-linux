#define _GNU_SOURCE

#include "http.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define HTTP_POLL_INTERVAL_MS 500
#define HTTP_MAX_EVENTS 64

static const char busy_response[] =
    "HTTP/1.1 503 Service Unavailable\r\n"
    "Content-Type: application/json\r\n"
    "Cache-Control: no-store\r\n"
    "Connection: close\r\n"
    "Content-Length: 24\r\n\r\n"
    "{\"error\":\"server busy\"}\n";

/* HTTP layer responses for requests with a body (POST). */
static const char bad_length_response[] =
    "HTTP/1.1 400 Bad Request\r\n"
    "Content-Type: application/json\r\n"
    "Cache-Control: no-store\r\n"
    "Connection: close\r\n"
    "Content-Length: 40\r\n\r\n"
    "{\"error\":\"invalid Content-Length body\"}\n";

static const char too_large_response[] =
    "HTTP/1.1 413 Payload Too Large\r\n"
    "Content-Type: application/json\r\n"
    "Cache-Control: no-store\r\n"
    "Connection: close\r\n"
    "Content-Length: 30\r\n\r\n"
    "{\"error\":\"request too large\"}\n";

typedef enum {
    CONNECTION_FREE = 0,
    CONNECTION_READING,
    CONNECTION_WRITING
} connection_state_t;

typedef struct {
    connection_state_t state;
    int fd;
    int64_t deadline_ms;
    char request[HTTP_REQUEST_SIZE];
    size_t request_length;
    strbuf_t response;
    size_t written;
    http_stream_t stream;   /* stream.next != NULL = streaming response */
} connection_t;

typedef struct {
    const http_config_t *config;
    int epoll_fd;
    connection_t *connections;
    size_t pending_output;
} server_t;

static int64_t now_ms(void)
{
    struct timespec current;

    if (clock_gettime(CLOCK_MONOTONIC, &current) != 0) {
        return 0;
    }
    return (int64_t)current.tv_sec * 1000 + current.tv_nsec / 1000000;
}

static void close_connection(server_t *server, connection_t *connection)
{
    if (connection->state == CONNECTION_FREE) {
        return;
    }
    (void)epoll_ctl(server->epoll_fd, EPOLL_CTL_DEL, connection->fd, NULL);
    (void)close(connection->fd);
    if (connection->state == CONNECTION_WRITING) {
        server->pending_output -= connection->response.length;
    }
    strbuf_free(&connection->response);
    if (connection->stream.release != NULL) {
        connection->stream.release(connection->stream.state);
    }
    memset(&connection->stream, 0, sizeof(connection->stream));
    connection->state = CONNECTION_FREE;
    connection->fd = -1;
    connection->request_length = 0u;
    connection->written = 0u;
}

/* Returns 1 when everything was sent, 0 when the socket is full, -1 on error. */
static int flush_response(connection_t *connection)
{
    while (connection->written < connection->response.length) {
        ssize_t sent = send(connection->fd,
                            connection->response.data + connection->written,
                            connection->response.length - connection->written,
                            MSG_NOSIGNAL | MSG_DONTWAIT);

        if (sent > 0) {
            connection->written += (size_t)sent;
            continue;
        }
        if (sent < 0 && errno == EINTR) {
            continue;
        }
        if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return 0;
        }
        return -1;
    }
    return 1;
}

/*
 * Sends the buffer and, for a streaming response, appends further chunks.
 * Returns 1 when the response is complete (connection to be closed),
 * 0 when it must wait for the socket, -1 on error.
 */
static int pump_response(server_t *server, connection_t *connection)
{
    unsigned int chunks = 0u;

    for (;;) {
        int result = flush_response(connection);
        int produced;

        if (result <= 0) {
            return result;
        }
        if (connection->stream.next == NULL) {
            return 1;
        }
        if (chunks >= HTTP_STREAM_CHUNKS_PER_EVENT) {
            /* The socket is still writable: epoll will report it again, and other
             * connections get served in the meantime. */
            return 0;
        }
        server->pending_output -= connection->response.length;
        strbuf_reset(&connection->response);
        connection->written = 0u;
        produced = connection->stream.next(connection->stream.state,
                                           &connection->response);
        server->pending_output += connection->response.length;
        connection->deadline_ms = now_ms() + (int64_t)server->config->write_timeout_ms;
        ++chunks;
        if (produced < 0 || connection->response.failed) {
            return -1;
        }
        if (produced == 0) {
            if (connection->stream.release != NULL) {
                connection->stream.release(connection->stream.state);
            }
            memset(&connection->stream, 0, sizeof(connection->stream));
        }
    }
}

static void start_response(server_t *server, connection_t *connection)
{
    const http_config_t *config = server->config;
    struct epoll_event event;
    int result;

    strbuf_init(&connection->response, 0u);
    memset(&connection->stream, 0, sizeof(connection->stream));
    if (server->pending_output >= config->max_pending_output) {
        (void)strbuf_append(&connection->response, busy_response,
                            sizeof(busy_response) - 1u);
    } else if (config->stream_handler != NULL) {
        config->stream_handler(config->user, connection->request,
                               connection->request_length, &connection->response,
                               &connection->stream);
    } else {
        config->handler(config->user, connection->request,
                        connection->request_length, &connection->response);
    }
    connection->state = CONNECTION_WRITING;
    connection->written = 0u;
    connection->deadline_ms = now_ms() + (int64_t)config->write_timeout_ms;
    server->pending_output += connection->response.length;

    result = pump_response(server, connection);
    if (result != 0) {
        close_connection(server, connection);
        return;
    }
    memset(&event, 0, sizeof(event));
    event.events = EPOLLOUT;
    event.data.ptr = connection;
    if (epoll_ctl(server->epoll_fd, EPOLL_CTL_MOD, connection->fd, &event) != 0) {
        close_connection(server, connection);
    }
}

/* Case-insensitive comparison of the beginning of a text. */
static int starts_with_nocase(const char *text, const char *prefix)
{
    for (; *prefix != '\0'; ++text, ++prefix) {
        char a = *text;
        char b = *prefix;

        if (a >= 'A' && a <= 'Z') {
            a = (char)(a - 'A' + 'a');
        }
        if (a != b) {
            return 0;
        }
    }
    return 1;
}

/*
 * Is the request complete? The headers must have been received in
 * full; with Content-Length, also a body of that length (requests without
 * a body - all existing GETs - behave as before).
 * Returns 1 = complete, 0 = wait for more bytes, -1 = invalid length
 * header or Transfer-Encoding (400), -2 = the body does not fit
 * in the request buffer (413).
 */
static int request_state(const connection_t *connection)
{
    const char *request = connection->request;
    const char *crlf = strstr(request, "\r\n\r\n");
    const char *lf = strstr(request, "\n\n");
    const char *end;
    const char *line;
    size_t header_length;
    unsigned long long content_length = 0u;
    bool has_length = false;

    if (crlf == NULL && lf == NULL) {
        return 0;
    }
    if (crlf != NULL && (lf == NULL || crlf < lf)) {
        end = crlf + 4;
    } else {
        end = lf + 2;
    }
    header_length = (size_t)(end - request);
    for (line = strchr(request, '\n'); line != NULL && line + 1 < end;
         line = strchr(line + 1, '\n')) {
        const char *value = line + 1;

        if (starts_with_nocase(value, "transfer-encoding:")) {
            return -1;
        }
        if (starts_with_nocase(value, "content-length:")) {
            char *number_end = NULL;

            if (has_length) {
                return -1;
            }
            value += 15;
            while (*value == ' ' || *value == '\t') {
                ++value;
            }
            if (*value < '0' || *value > '9') {
                return -1;
            }
            errno = 0;
            content_length = strtoull(value, &number_end, 10);
            while (number_end != NULL && (*number_end == ' ' || *number_end == '\t')) {
                ++number_end;
            }
            if (errno != 0 || number_end == NULL ||
                (*number_end != '\r' && *number_end != '\n')) {
                return -1;
            }
            has_length = true;
        }
    }
    if (!has_length || content_length == 0u) {
        return 1;
    }
    if (content_length > (unsigned long long)(sizeof(connection->request) - 1u -
                                              header_length)) {
        return -2;
    }
    return connection->request_length >= header_length + (size_t)content_length ? 1 : 0;
}

static void reject_request(server_t *server, connection_t *connection,
                           const char *response, size_t length)
{
    (void)send(connection->fd, response, length, MSG_NOSIGNAL | MSG_DONTWAIT);
    close_connection(server, connection);
}

static void handle_readable(server_t *server, connection_t *connection)
{
    for (;;) {
        size_t room = sizeof(connection->request) - connection->request_length - 1u;
        ssize_t received;

        if (room == 0u) {
            /* Request larger than the buffer: as in 1.2.0, close without a response. */
            close_connection(server, connection);
            return;
        }
        received = recv(connection->fd,
                        connection->request + connection->request_length,
                        room, MSG_DONTWAIT);
        if (received > 0) {
            connection->request_length += (size_t)received;
            connection->request[connection->request_length] = '\0';
            switch (request_state(connection)) {
            case 1:
                start_response(server, connection);
                return;
            case -1:
                reject_request(server, connection, bad_length_response,
                               sizeof(bad_length_response) - 1u);
                return;
            case -2:
                reject_request(server, connection, too_large_response,
                               sizeof(too_large_response) - 1u);
                return;
            default:
                break;
            }
            continue;
        }
        if (received < 0 && errno == EINTR) {
            continue;
        }
        if (received < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return;
        }
        close_connection(server, connection);
        return;
    }
}

static void accept_connections(server_t *server)
{
    const http_config_t *config = server->config;

    for (;;) {
        connection_t *slot = NULL;
        struct epoll_event event;
        size_t index;
        int client_fd = accept4(config->listen_fd, NULL, NULL,
                                SOCK_CLOEXEC | SOCK_NONBLOCK);

        if (client_fd < 0) {
            if (errno == EINTR || errno == ECONNABORTED) {
                continue;
            }
            return;
        }
        for (index = 0u; index < config->max_connections; ++index) {
            if (server->connections[index].state == CONNECTION_FREE) {
                slot = &server->connections[index];
                break;
            }
        }
        if (slot == NULL) {
            /* Connection limit: a short refusal instead of an endless queue. */
            (void)send(client_fd, busy_response, sizeof(busy_response) - 1u,
                       MSG_NOSIGNAL | MSG_DONTWAIT);
            (void)close(client_fd);
            continue;
        }
        memset(&event, 0, sizeof(event));
        event.events = EPOLLIN | EPOLLRDHUP;
        event.data.ptr = slot;
        if (epoll_ctl(server->epoll_fd, EPOLL_CTL_ADD, client_fd, &event) != 0) {
            (void)close(client_fd);
            continue;
        }
        slot->state = CONNECTION_READING;
        slot->fd = client_fd;
        slot->request_length = 0u;
        slot->request[0] = '\0';
        slot->written = 0u;
        slot->deadline_ms = now_ms() + (int64_t)config->request_timeout_ms;
    }
}

static void expire_connections(server_t *server, int64_t current_ms)
{
    size_t index;

    for (index = 0u; index < server->config->max_connections; ++index) {
        connection_t *connection = &server->connections[index];

        if (connection->state != CONNECTION_FREE &&
            current_ms >= connection->deadline_ms) {
            close_connection(server, connection);
        }
    }
}

static int next_timeout(const server_t *server, int64_t current_ms)
{
    int64_t timeout = HTTP_POLL_INTERVAL_MS;
    size_t index;

    for (index = 0u; index < server->config->max_connections; ++index) {
        const connection_t *connection = &server->connections[index];

        if (connection->state != CONNECTION_FREE) {
            int64_t remaining = connection->deadline_ms - current_ms;

            if (remaining < 0) {
                remaining = 0;
            }
            if (remaining < timeout) {
                timeout = remaining;
            }
        }
    }
    return (int)timeout;
}

int http_serve(const http_config_t *config)
{
    server_t server;
    struct epoll_event event;
    struct epoll_event events[HTTP_MAX_EVENTS];
    static int listen_marker;
    size_t index;
    int status = 0;

    if (config == NULL ||
        (config->handler == NULL && config->stream_handler == NULL) ||
        config->stopping == NULL ||
        config->max_connections == 0u) {
        return -1;
    }
    memset(&server, 0, sizeof(server));
    server.config = config;
    server.connections = calloc(config->max_connections,
                                sizeof(*server.connections));
    server.epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (server.connections == NULL || server.epoll_fd < 0) {
        free(server.connections);
        if (server.epoll_fd >= 0) {
            (void)close(server.epoll_fd);
        }
        return -1;
    }
    for (index = 0u; index < config->max_connections; ++index) {
        server.connections[index].fd = -1;
    }
    memset(&event, 0, sizeof(event));
    event.events = EPOLLIN;
    event.data.ptr = &listen_marker;
    if (epoll_ctl(server.epoll_fd, EPOLL_CTL_ADD, config->listen_fd, &event) != 0) {
        free(server.connections);
        (void)close(server.epoll_fd);
        return -1;
    }

    while (!atomic_load_explicit(config->stopping, memory_order_relaxed)) {
        int64_t current = now_ms();
        int count = epoll_wait(server.epoll_fd, events, HTTP_MAX_EVENTS,
                               next_timeout(&server, current));
        int event_index;

        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            status = -1;
            break;
        }
        for (event_index = 0; event_index < count; ++event_index) {
            connection_t *connection;

            if (events[event_index].data.ptr == &listen_marker) {
                accept_connections(&server);
                continue;
            }
            connection = events[event_index].data.ptr;
            if (connection->state == CONNECTION_READING) {
                handle_readable(&server, connection);
            } else if (connection->state == CONNECTION_WRITING) {
                if ((events[event_index].events & (EPOLLERR | EPOLLHUP)) != 0u ||
                    pump_response(&server, connection) != 0) {
                    close_connection(&server, connection);
                }
            }
        }
        expire_connections(&server, now_ms());
    }

    for (index = 0u; index < config->max_connections; ++index) {
        close_connection(&server, &server.connections[index]);
    }
    free(server.connections);
    (void)close(server.epoll_fd);
    return status;
}
