#include "json_out.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void strbuf_init(strbuf_t *buffer, size_t limit)
{
    memset(buffer, 0, sizeof(*buffer));
    buffer->limit = limit == 0u ? STRBUF_DEFAULT_LIMIT : limit;
}

void strbuf_free(strbuf_t *buffer)
{
    free(buffer->data);
    buffer->data = NULL;
    buffer->length = 0u;
    buffer->capacity = 0u;
}

void strbuf_reset(strbuf_t *buffer)
{
    buffer->length = 0u;
    buffer->failed = 0;
    if (buffer->data != NULL) {
        buffer->data[0] = '\0';
    }
}

static int strbuf_reserve(strbuf_t *buffer, size_t extra)
{
    size_t needed;
    size_t capacity;
    char *grown;

    if (buffer->failed) {
        return -1;
    }
    if (extra > buffer->limit || buffer->length > buffer->limit - extra) {
        buffer->failed = 1;
        return -1;
    }
    needed = buffer->length + extra + 1u;
    if (needed <= buffer->capacity) {
        return 0;
    }
    capacity = buffer->capacity == 0u ? 4096u : buffer->capacity;
    while (capacity < needed) {
        capacity *= 2u;
    }
    grown = realloc(buffer->data, capacity);
    if (grown == NULL) {
        buffer->failed = 1;
        return -1;
    }
    buffer->data = grown;
    buffer->capacity = capacity;
    return 0;
}

int strbuf_append(strbuf_t *buffer, const char *data, size_t length)
{
    if (strbuf_reserve(buffer, length) != 0) {
        return -1;
    }
    memcpy(buffer->data + buffer->length, data, length);
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
    return 0;
}

int strbuf_appendf(strbuf_t *buffer, const char *format, ...)
{
    va_list arguments;
    int length;

    va_start(arguments, format);
    length = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    if (length < 0 || strbuf_reserve(buffer, (size_t)length) != 0) {
        buffer->failed = 1;
        return -1;
    }
    va_start(arguments, format);
    (void)vsnprintf(buffer->data + buffer->length, (size_t)length + 1u,
                    format, arguments);
    va_end(arguments);
    buffer->length += (size_t)length;
    return 0;
}

const char *json_number(char *output, size_t capacity, double value,
                        int precision)
{
    if (!isfinite(value)) {
        (void)snprintf(output, capacity, "null");
    } else {
        (void)snprintf(output, capacity, "%.*g", precision, value);
    }
    return output;
}

int json_append_string(strbuf_t *buffer, const char *text)
{
    const unsigned char *cursor = (const unsigned char *)text;

    if (text == NULL) {
        return strbuf_append(buffer, "null", 4u);
    }
    if (strbuf_append(buffer, "\"", 1u) != 0) {
        return -1;
    }
    for (; *cursor != '\0'; ++cursor) {
        int result;

        switch (*cursor) {
        case '"':
            result = strbuf_append(buffer, "\\\"", 2u);
            break;
        case '\\':
            result = strbuf_append(buffer, "\\\\", 2u);
            break;
        case '\n':
            result = strbuf_append(buffer, "\\n", 2u);
            break;
        case '\r':
            result = strbuf_append(buffer, "\\r", 2u);
            break;
        case '\t':
            result = strbuf_append(buffer, "\\t", 2u);
            break;
        default:
            if (*cursor < 0x20u || *cursor == 0x7fu) {
                result = strbuf_appendf(buffer, "\\u%04x", (unsigned int)*cursor);
            } else {
                result = strbuf_append(buffer, (const char *)cursor, 1u);
            }
            break;
        }
        if (result != 0) {
            return -1;
        }
    }
    return strbuf_append(buffer, "\"", 1u);
}
