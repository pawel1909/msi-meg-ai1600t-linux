#include "json_reader.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JSON_MAX_DEPTH 64

typedef struct {
    const char *text;
    size_t length;
    size_t position;
    char *error;
    size_t error_size;
    int depth;
} parser_t;

static void fail(parser_t *parser, const char *message)
{
    if (parser->error != NULL && parser->error_size > 0u &&
        parser->error[0] == '\0') {
        (void)snprintf(parser->error, parser->error_size, "%s at offset %zu",
                       message, parser->position);
    }
}

static void skip_space(parser_t *parser)
{
    while (parser->position < parser->length) {
        char c = parser->text[parser->position];

        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            break;
        }
        ++parser->position;
    }
}

static int peek(const parser_t *parser)
{
    return parser->position < parser->length ?
           (unsigned char)parser->text[parser->position] : -1;
}

static json_value_t *new_value(json_type_t type)
{
    json_value_t *value = calloc(1u, sizeof(*value));

    if (value != NULL) {
        value->type = type;
    }
    return value;
}

static int append_item(json_value_t *container, json_value_t *item)
{
    json_value_t **grown;

    grown = realloc(container->items, (container->count + 1u) * sizeof(*grown));
    if (grown == NULL) {
        return -1;
    }
    container->items = grown;
    container->items[container->count++] = item;
    return 0;
}

static int append_utf8(char **buffer, size_t *length, size_t *capacity,
                       unsigned long code)
{
    unsigned char bytes[4];
    size_t count;
    size_t index;

    if (code < 0x80u) {
        bytes[0] = (unsigned char)code;
        count = 1u;
    } else if (code < 0x800u) {
        bytes[0] = (unsigned char)(0xc0u | (code >> 6));
        bytes[1] = (unsigned char)(0x80u | (code & 0x3fu));
        count = 2u;
    } else if (code < 0x10000u) {
        bytes[0] = (unsigned char)(0xe0u | (code >> 12));
        bytes[1] = (unsigned char)(0x80u | ((code >> 6) & 0x3fu));
        bytes[2] = (unsigned char)(0x80u | (code & 0x3fu));
        count = 3u;
    } else {
        bytes[0] = (unsigned char)(0xf0u | (code >> 18));
        bytes[1] = (unsigned char)(0x80u | ((code >> 12) & 0x3fu));
        bytes[2] = (unsigned char)(0x80u | ((code >> 6) & 0x3fu));
        bytes[3] = (unsigned char)(0x80u | (code & 0x3fu));
        count = 4u;
    }
    if (*length + count + 1u > *capacity) {
        size_t new_capacity = (*capacity == 0u ? 32u : *capacity * 2u) + count;
        char *grown = realloc(*buffer, new_capacity);

        if (grown == NULL) {
            return -1;
        }
        *buffer = grown;
        *capacity = new_capacity;
    }
    for (index = 0u; index < count; ++index) {
        (*buffer)[(*length)++] = (char)bytes[index];
    }
    (*buffer)[*length] = '\0';
    return 0;
}

static int parse_hex4(parser_t *parser, unsigned long *out)
{
    unsigned long value = 0u;
    int index;

    if (parser->position + 4u > parser->length) {
        return -1;
    }
    for (index = 0; index < 4; ++index) {
        char c = parser->text[parser->position++];

        value <<= 4;
        if (c >= '0' && c <= '9') {
            value |= (unsigned long)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            value |= (unsigned long)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            value |= (unsigned long)(c - 'A' + 10);
        } else {
            return -1;
        }
    }
    *out = value;
    return 0;
}

static char *parse_string_text(parser_t *parser)
{
    char *buffer = NULL;
    size_t length = 0u;
    size_t capacity = 0u;

    if (peek(parser) != '"') {
        fail(parser, "expected string");
        return NULL;
    }
    ++parser->position;
    if (append_utf8(&buffer, &length, &capacity, 0u) != 0) {
        return NULL;
    }
    length = 0u; /* buffer with just '\0' */
    for (;;) {
        int c = peek(parser);
        unsigned long code;

        if (c < 0) {
            fail(parser, "unterminated string");
            free(buffer);
            return NULL;
        }
        ++parser->position;
        if (c == '"') {
            return buffer;
        }
        if (c < 0x20) {
            fail(parser, "control character in string");
            free(buffer);
            return NULL;
        }
        if (c != '\\') {
            code = (unsigned long)c; /* UTF-8 bytes copied unchanged */
            if (length + 2u > capacity) {
                char *grown = realloc(buffer, capacity * 2u + 2u);

                if (grown == NULL) {
                    free(buffer);
                    return NULL;
                }
                buffer = grown;
                capacity = capacity * 2u + 2u;
            }
            buffer[length++] = (char)code;
            buffer[length] = '\0';
            continue;
        }
        c = peek(parser);
        ++parser->position;
        switch (c) {
        case '"': code = '"'; break;
        case '\\': code = '\\'; break;
        case '/': code = '/'; break;
        case 'b': code = '\b'; break;
        case 'f': code = '\f'; break;
        case 'n': code = '\n'; break;
        case 'r': code = '\r'; break;
        case 't': code = '\t'; break;
        case 'u':
            if (parse_hex4(parser, &code) != 0) {
                fail(parser, "bad \\u escape");
                free(buffer);
                return NULL;
            }
            if (code >= 0xd800u && code <= 0xdbffu) {
                unsigned long low;

                if (parser->position + 2u <= parser->length &&
                    parser->text[parser->position] == '\\' &&
                    parser->text[parser->position + 1u] == 'u') {
                    parser->position += 2u;
                    if (parse_hex4(parser, &low) != 0 || low < 0xdc00u ||
                        low > 0xdfffu) {
                        fail(parser, "bad surrogate pair");
                        free(buffer);
                        return NULL;
                    }
                    code = 0x10000u + ((code - 0xd800u) << 10) + (low - 0xdc00u);
                } else {
                    code = 0xfffdu;
                }
            } else if (code >= 0xdc00u && code <= 0xdfffu) {
                code = 0xfffdu;
            }
            if (code == 0u) {
                code = 0xfffdu; /* no '\0' in the middle of a C string */
            }
            break;
        default:
            fail(parser, "bad escape");
            free(buffer);
            return NULL;
        }
        if (append_utf8(&buffer, &length, &capacity, code) != 0) {
            free(buffer);
            return NULL;
        }
    }
}

static json_value_t *parse_value(parser_t *parser);

static json_value_t *parse_number(parser_t *parser)
{
    size_t start = parser->position;
    json_value_t *value;
    char *end = NULL;

    if (peek(parser) == '-') {
        ++parser->position;
    }
    if (peek(parser) == '0') {
        ++parser->position;
    } else if (peek(parser) >= '1' && peek(parser) <= '9') {
        while (peek(parser) >= '0' && peek(parser) <= '9') {
            ++parser->position;
        }
    } else {
        fail(parser, "bad number");
        return NULL;
    }
    if (peek(parser) == '.') {
        ++parser->position;
        if (!(peek(parser) >= '0' && peek(parser) <= '9')) {
            fail(parser, "bad fraction");
            return NULL;
        }
        while (peek(parser) >= '0' && peek(parser) <= '9') {
            ++parser->position;
        }
    }
    if (peek(parser) == 'e' || peek(parser) == 'E') {
        ++parser->position;
        if (peek(parser) == '+' || peek(parser) == '-') {
            ++parser->position;
        }
        if (!(peek(parser) >= '0' && peek(parser) <= '9')) {
            fail(parser, "bad exponent");
            return NULL;
        }
        while (peek(parser) >= '0' && peek(parser) <= '9') {
            ++parser->position;
        }
    }
    value = new_value(JSON_NUMBER);
    if (value == NULL) {
        return NULL;
    }
    value->text = malloc(parser->position - start + 1u);
    if (value->text == NULL) {
        free(value);
        return NULL;
    }
    memcpy(value->text, parser->text + start, parser->position - start);
    value->text[parser->position - start] = '\0';
    errno = 0;
    value->number = strtod(value->text, &end);
    return value;
}

static int match_word(parser_t *parser, const char *word)
{
    size_t length = strlen(word);

    if (parser->position + length <= parser->length &&
        memcmp(parser->text + parser->position, word, length) == 0) {
        parser->position += length;
        return 1;
    }
    return 0;
}

static json_value_t *parse_container(parser_t *parser, int is_object)
{
    json_value_t *container = new_value(is_object ? JSON_OBJECT : JSON_ARRAY);
    char close = is_object ? '}' : ']';

    if (container == NULL) {
        return NULL;
    }
    if (++parser->depth > JSON_MAX_DEPTH) {
        fail(parser, "nesting too deep");
        json_free(container);
        return NULL;
    }
    ++parser->position;
    skip_space(parser);
    if (peek(parser) == close) {
        ++parser->position;
        --parser->depth;
        return container;
    }
    for (;;) {
        char *key = NULL;
        json_value_t *item;

        skip_space(parser);
        if (is_object) {
            key = parse_string_text(parser);
            if (key == NULL) {
                json_free(container);
                return NULL;
            }
            skip_space(parser);
            if (peek(parser) != ':') {
                fail(parser, "expected ':'");
                free(key);
                json_free(container);
                return NULL;
            }
            ++parser->position;
        }
        item = parse_value(parser);
        if (item == NULL) {
            free(key);
            json_free(container);
            return NULL;
        }
        item->key = key;
        if (append_item(container, item) != 0) {
            json_free(item);
            json_free(container);
            return NULL;
        }
        skip_space(parser);
        if (peek(parser) == ',') {
            ++parser->position;
            continue;
        }
        if (peek(parser) == close) {
            ++parser->position;
            --parser->depth;
            return container;
        }
        fail(parser, is_object ? "expected ',' or '}'" : "expected ',' or ']'");
        json_free(container);
        return NULL;
    }
}

static json_value_t *parse_value(parser_t *parser)
{
    json_value_t *value;
    int c;

    skip_space(parser);
    c = peek(parser);
    if (c == '{' || c == '[') {
        return parse_container(parser, c == '{');
    }
    if (c == '"') {
        value = new_value(JSON_STRING);
        if (value == NULL) {
            return NULL;
        }
        value->text = parse_string_text(parser);
        if (value->text == NULL) {
            free(value);
            return NULL;
        }
        return value;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        return parse_number(parser);
    }
    if (match_word(parser, "true") || match_word(parser, "false")) {
        value = new_value(JSON_BOOL);
        if (value != NULL) {
            value->boolean = parser->text[parser->position - 1u] == 'e' &&
                             parser->text[parser->position - 2u] == 'u';
        }
        return value;
    }
    if (match_word(parser, "null")) {
        return new_value(JSON_NULL);
    }
    fail(parser, "unexpected character");
    return NULL;
}

json_value_t *json_parse(const char *text, size_t length, char *error,
                         size_t error_size)
{
    parser_t parser;
    json_value_t *root;

    if (error != NULL && error_size > 0u) {
        error[0] = '\0';
    }
    if (text == NULL) {
        return NULL;
    }
    memset(&parser, 0, sizeof(parser));
    parser.text = text;
    parser.length = length;
    parser.error = error;
    parser.error_size = error_size;
    root = parse_value(&parser);
    if (root == NULL) {
        fail(&parser, "invalid JSON");
        return NULL;
    }
    skip_space(&parser);
    if (parser.position != parser.length) {
        fail(&parser, "trailing data");
        json_free(root);
        return NULL;
    }
    return root;
}

void json_free(json_value_t *value)
{
    size_t index;

    if (value == NULL) {
        return;
    }
    for (index = 0u; index < value->count; ++index) {
        json_free(value->items[index]);
    }
    free(value->items);
    free(value->text);
    free(value->key);
    free(value);
}

const json_value_t *json_get(const json_value_t *object, const char *key)
{
    size_t index;

    if (object == NULL || object->type != JSON_OBJECT || key == NULL) {
        return NULL;
    }
    for (index = 0u; index < object->count; ++index) {
        if (strcmp(object->items[index]->key, key) == 0) {
            return object->items[index];
        }
    }
    return NULL;
}

const json_value_t *json_path(const json_value_t *root, const char *path)
{
    char part[128];
    const char *cursor = path;
    const json_value_t *current = root;

    while (current != NULL && cursor != NULL && *cursor != '\0') {
        const char *dot = strchr(cursor, '.');
        size_t length = dot != NULL ? (size_t)(dot - cursor) : strlen(cursor);

        if (length == 0u || length >= sizeof(part)) {
            return NULL;
        }
        memcpy(part, cursor, length);
        part[length] = '\0';
        current = json_get(current, part);
        cursor = dot != NULL ? dot + 1 : NULL;
    }
    return current;
}

const char *json_string(const json_value_t *value, const char *fallback)
{
    if (value == NULL || value->type != JSON_STRING) {
        return fallback;
    }
    return value->text;
}

double json_number_or(const json_value_t *value, double fallback)
{
    if (value == NULL || value->type != JSON_NUMBER) {
        return fallback;
    }
    return value->number;
}

int json_is_true(const json_value_t *value)
{
    return value != NULL && value->type == JSON_BOOL && value->boolean;
}
