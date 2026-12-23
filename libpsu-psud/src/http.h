#ifndef PSUD_HTTP_H
#define PSUD_HTTP_H

/*
 * Minimal HTTP/1.1 server for the psud API.
 *
 * One thread, epoll, non-blocking sockets. Every connection has a hard
 * time limit for receiving the request and another for sending the response,
 * so a slow or hung client does not block the others. The response is
 * built entirely in memory (strbuf_t) and sent without blocking.
 * Every response closes the connection (Connection: close), as in 1.2.0.
 */

#include "json_out.h"

#include <stdatomic.h>
#include <stddef.h>

#define HTTP_REQUEST_SIZE 4096u
#define HTTP_DEFAULT_MAX_CONNECTIONS 32u
#define HTTP_DEFAULT_REQUEST_TIMEOUT_MS 1000u
#define HTTP_DEFAULT_WRITE_TIMEOUT_MS 10000u
#define HTTP_DEFAULT_MAX_PENDING_OUTPUT (16u * 1024u * 1024u)

/* Builds a complete HTTP response (headers and body) from the text
 * of a request terminated by '\0'. */
typedef void (*http_handler_t)(void *user, char *request, size_t length,
                               strbuf_t *response);

/*
 * Streaming response (e.g. export). The handler fills response with the
 * headers and the first chunk and sets next() in *stream: the server
 * calls it after sending the previous chunk, when the socket accepts data.
 * next() appends the next chunk to an empty buffer and returns 1 (more to
 * come), 0 (that was the last one) or -1 (error: the connection is closed).
 * release() is always called at the end (also after a dropped connection).
 * Memory per connection is limited to one chunk, and the write time limit
 * counts from the last chunk (a slow client does not hold the server,
 * a fast one does not starve others: at most HTTP_STREAM_CHUNKS_PER_EVENT
 * chunks per socket event).
 */
typedef struct {
    int (*next)(void *state, strbuf_t *out);
    void (*release)(void *state);
    void *state;
} http_stream_t;

typedef void (*http_stream_handler_t)(void *user, char *request, size_t length,
                                      strbuf_t *response, http_stream_t *stream);

#define HTTP_STREAM_CHUNKS_PER_EVENT 4u

typedef struct {
    int listen_fd;
    unsigned int max_connections;
    unsigned int request_timeout_ms;
    unsigned int write_timeout_ms;
    size_t max_pending_output;
    http_handler_t handler;
    /* When set, used instead of handler (may return a stream). */
    http_stream_handler_t stream_handler;
    void *user;
    atomic_bool *stopping;
} http_config_t;

/* Serves connections until *stopping is set; returns 0 or -1. */
int http_serve(const http_config_t *config);

#endif
