#ifndef PSUD_JSON_OUT_H
#define PSUD_JSON_OUT_H

/*
 * HTTP response output buffer and safe JSON number formatting.
 * Finite numbers are formatted as in 1.2.0
 * ("%.6g"/"%.9g"); NaN and infinities give "null" instead of
 * invalid JSON ("nan", "inf").
 */

#include <stdarg.h>
#include <stddef.h>

#define STRBUF_DEFAULT_LIMIT (8u * 1024u * 1024u)

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
    size_t limit;
    int failed;
} strbuf_t;

void strbuf_init(strbuf_t *buffer, size_t limit);
void strbuf_free(strbuf_t *buffer);
void strbuf_reset(strbuf_t *buffer);
int strbuf_append(strbuf_t *buffer, const char *data, size_t length);
int strbuf_appendf(strbuf_t *buffer, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

/* Writes a number in "%.<precision>g" format or "null"; returns output. */
const char *json_number(char *output, size_t capacity, double value,
                        int precision);

/* Appends text as a quoted JSON literal (escaping control characters,
 * '"' and '\\'); NULL gives null. Bytes >= 0x80 are
 * copied unchanged (UTF-8 input). */
int json_append_string(strbuf_t *buffer, const char *text);

#endif
