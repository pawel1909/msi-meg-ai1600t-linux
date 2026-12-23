#ifndef PSUCTL_JSON_READER_H
#define PSUCTL_JSON_READER_H

/*
 * Minimal JSON reader for psuctl. Builds a tree from psud API
 * responses. No external dependencies; supports the full JSON syntax
 * (RFC 8259) with a nesting limit of 64. Numbers are kept as double and
 * as the original text (so rewriting them does not lose formatting).
 */

#include <stddef.h>

typedef enum {
    JSON_NULL = 0,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
} json_type_t;

typedef struct json_value json_value_t;

struct json_value {
    json_type_t type;
    int boolean;
    double number;
    char *text;            /* JSON_STRING: UTF-8 text; JSON_NUMBER: literal */
    char *key;             /* key, when a member of an object */
    json_value_t **items;  /* members of an array or object */
    size_t count;
};

/* Returns a tree or NULL (error description in error, if given). */
json_value_t *json_parse(const char *text, size_t length, char *error,
                         size_t error_size);
void json_free(json_value_t *value);

/* Helpers; all accept NULL and return NULL/a default value. */
const json_value_t *json_get(const json_value_t *object, const char *key);
/* Dotted path, e.g. "database.schema_version". */
const json_value_t *json_path(const json_value_t *root, const char *path);
const char *json_string(const json_value_t *value, const char *fallback);
double json_number_or(const json_value_t *value, double fallback);
int json_is_true(const json_value_t *value);

#endif
