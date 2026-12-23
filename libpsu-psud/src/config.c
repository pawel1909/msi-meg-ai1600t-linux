#define _GNU_SOURCE

#include "config.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static const config_key_t known_keys[] = {
    {"database", "--database", CONFIG_KIND_VALUE, "1.0"},
    {"sample_ms", "--sample-ms", CONFIG_KIND_VALUE, "1.0"},
    {"flush_seconds", "--flush-seconds", CONFIG_KIND_VALUE, "1.0"},
    {"listen", "--listen", CONFIG_KIND_VALUE, "1.0"},
    {"port", "--port", CONFIG_KIND_VALUE, "1.0"},
    {"allow_non_loopback", "--allow-non-loopback", CONFIG_KIND_FLAG, "1.4.0"},
    {"capture_raw_frames", "--capture-raw-frames", CONFIG_KIND_VALUE, "1.3.0"},
    {"usb_drain", "--usb-drain", CONFIG_KIND_FLAG, "1.3.0"},
    {"usb_retry", "--usb-retry", CONFIG_KIND_FLAG, "1.3.0"},
    {"retention_raw_days", "--retention-raw-days", CONFIG_KIND_VALUE, "1.5.0"},
    {"retention_minute_days", "--retention-minute-days", CONFIG_KIND_VALUE, "1.5.0"},
    {"retention_hour_days", "--retention-hour-days", CONFIG_KIND_VALUE, "1.5.0"},
    {"retention_debug_days", "--retention-debug-days", CONFIG_KIND_VALUE, "1.5.0"},
    {"rules", "--rules", CONFIG_KIND_VALUE, "1.7.0"},
    {"api_read_only", "--api-read-only", CONFIG_KIND_FLAG, "1.8.0"},
    {"timezone", "--timezone", CONFIG_KIND_VALUE, "1.9.0"},
    {NULL, NULL, CONFIG_KIND_VALUE, NULL}
};

static void set_message(char *out, size_t size, const char *format, ...)
    __attribute__((format(printf, 3, 4)));

static void set_message(char *out, size_t size, const char *format, ...)
{
    va_list arguments;

    if (out == NULL || size == 0u) {
        return;
    }
    va_start(arguments, format);
    (void)vsnprintf(out, size, format, arguments);
    va_end(arguments);
}

const config_key_t *config_keys(void)
{
    return known_keys;
}

const config_key_t *config_find_key(const char *key)
{
    const config_key_t *item;

    for (item = known_keys; key != NULL && item->key != NULL; ++item) {
        if (strcmp(item->key, key) == 0) {
            return item;
        }
    }
    return NULL;
}

const config_key_t *config_find_option(const char *option)
{
    const config_key_t *item;

    for (item = known_keys; option != NULL && item->key != NULL; ++item) {
        if (strcmp(item->option, option) == 0) {
            return item;
        }
    }
    return NULL;
}

int config_parse_bool(const char *text, bool *out)
{
    static const char *const truthy[] = {"yes", "true", "on", "1"};
    static const char *const falsy[] = {"no", "false", "off", "0"};
    size_t index;

    if (text == NULL || out == NULL) {
        return -1;
    }
    for (index = 0u; index < sizeof(truthy) / sizeof(truthy[0]); ++index) {
        if (strcasecmp(text, truthy[index]) == 0) {
            *out = true;
            return 0;
        }
        if (strcasecmp(text, falsy[index]) == 0) {
            *out = false;
            return 0;
        }
    }
    return -1;
}

int config_split_words(char *text, char **tokens, size_t max_tokens)
{
    size_t count = 0u;
    char *position = text;

    while (position != NULL && *position != '\0') {
        while (*position == ' ' || *position == '\t') {
            ++position;
        }
        if (*position == '\0') {
            break;
        }
        if (count >= max_tokens) {
            return -1;
        }
        tokens[count++] = position;
        while (*position != '\0' && *position != ' ' && *position != '\t') {
            ++position;
        }
        if (*position != '\0') {
            *position++ = '\0';
        }
    }
    return (int)count;
}

static char *trim(char *text)
{
    size_t length;

    while (*text == ' ' || *text == '\t') {
        ++text;
    }
    length = strlen(text);
    while (length > 0u && (text[length - 1u] == ' ' || text[length - 1u] == '\t' ||
                           text[length - 1u] == '\r')) {
        text[--length] = '\0';
    }
    return text;
}

static bool is_env_name(const char *name)
{
    const unsigned char *position = (const unsigned char *)name;

    if (*position == '\0' || isdigit(*position)) {
        return false;
    }
    for (; *position != '\0'; ++position) {
        if (!(isupper(*position) || isdigit(*position) || *position == '_')) {
            return false;
        }
    }
    return true;
}

static bool is_key_name(const char *name)
{
    const unsigned char *position = (const unsigned char *)name;

    if (*position == '\0') {
        return false;
    }
    for (; *position != '\0'; ++position) {
        if (!(islower(*position) || isdigit(*position) || *position == '_')) {
            return false;
        }
    }
    return true;
}

/*
 * Value: optional quotes "..." or '...' (inside "..." \" and \\ work as in a
 * systemd EnvironmentFile), then an optional comment. A comment at the end
 * of a line starts with '#' preceded by a space or a tab.
 */
static int parse_value(char *value, char *error, size_t error_size, unsigned int line)
{
    size_t length = strlen(value);
    char quote;
    size_t read_index;
    size_t write_index = 0u;
    bool closed = false;

    if (length == 0u || (value[0] != '"' && value[0] != '\'')) {
        char *comment = value;

        while ((comment = strchr(comment, '#')) != NULL) {
            if (comment > value && (comment[-1] == ' ' || comment[-1] == '\t')) {
                *comment = '\0';
                break;
            }
            ++comment;
        }
        (void)trim(value);
        length = strlen(value);
        while (length > 0u && (value[length - 1u] == ' ' || value[length - 1u] == '\t')) {
            value[--length] = '\0';
        }
        return 0;
    }
    quote = value[0];
    for (read_index = 1u; read_index < length; ++read_index) {
        char current = value[read_index];

        if (quote == '"' && current == '\\' && read_index + 1u < length &&
            (value[read_index + 1u] == '"' || value[read_index + 1u] == '\\')) {
            current = value[++read_index];
        } else if (current == quote) {
            closed = true;
            ++read_index;
            break;
        }
        value[write_index++] = current;
    }
    if (!closed) {
        set_message(error, error_size, "line %u: unterminated quote", line);
        return -1;
    }
    while (read_index < length && (value[read_index] == ' ' || value[read_index] == '\t')) {
        ++read_index;
    }
    if (read_index < length && value[read_index] != '#') {
        set_message(error, error_size, "line %u: text after the closing quote", line);
        return -1;
    }
    value[write_index] = '\0';
    return 0;
}

static void add_warning(config_file_t *config, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static void add_warning(config_file_t *config, const char *format, ...)
{
    va_list arguments;

    if (config->warning_count >= CONFIG_MAX_WARNINGS) {
        return;
    }
    va_start(arguments, format);
    (void)vsnprintf(config->warnings[config->warning_count],
                    sizeof(config->warnings[0]), format, arguments);
    va_end(arguments);
    ++config->warning_count;
}

static int parse_line(config_file_t *config, char *raw, unsigned int line,
                      char *error, size_t error_size)
{
    char *text = trim(raw);
    char *equals;
    char *key;
    char *value;
    size_t index;

    if (text[0] == '\0' || text[0] == '#' || text[0] == ';') {
        return 0;
    }
    equals = strchr(text, '=');
    if (equals == NULL) {
        set_message(error, error_size, "line %u: expected 'key = value'", line);
        return -1;
    }
    *equals = '\0';
    key = trim(text);
    value = trim(equals + 1);
    if (strlen(key) >= sizeof(config->entries[0].key)) {
        set_message(error, error_size, "line %u: key too long", line);
        return -1;
    }
    if (parse_value(value, error, error_size, line) != 0) {
        return -1;
    }

    if (strcmp(key, "PSUD_OPTIONS") == 0) {
        int count;

        if (config->has_options) {
            set_message(error, error_size,
                        "line %u: PSUD_OPTIONS repeated (first on line %u)", line,
                        config->options_line);
            return -1;
        }
        config->has_options = true;
        config->options_line = line;
        (void)snprintf(config->options_storage, sizeof(config->options_storage), "%s",
                       value);
        count = config_split_words(config->options_storage, config->option_tokens,
                                   CONFIG_MAX_TOKENS);
        if (count < 0) {
            set_message(error, error_size, "line %u: too many words in PSUD_OPTIONS",
                        line);
            return -1;
        }
        config->option_count = (size_t)count;
        return 0;
    }
    if (is_env_name(key)) {
        add_warning(config, "line %u: %s is not a psud setting; ignored", line, key);
        return 0;
    }
    if (!is_key_name(key)) {
        set_message(error, error_size, "line %u: invalid key '%s'", line, key);
        return -1;
    }
    if (config_find_key(key) == NULL) {
        set_message(error, error_size, "line %u: unknown key '%s'", line, key);
        return -1;
    }
    for (index = 0u; index < config->entry_count; ++index) {
        if (strcmp(config->entries[index].key, key) == 0) {
            set_message(error, error_size,
                        "line %u: key '%s' repeated (first on line %u)", line, key,
                        config->entries[index].line);
            return -1;
        }
    }
    if (config->entry_count >= CONFIG_MAX_ENTRIES) {
        set_message(error, error_size, "line %u: too many keys", line);
        return -1;
    }
    if (value[0] == '\0') {
        set_message(error, error_size, "line %u: empty value for '%s'", line, key);
        return -1;
    }
    {
        config_entry_t *entry = &config->entries[config->entry_count++];

        (void)snprintf(entry->key, sizeof(entry->key), "%s", key);
        (void)snprintf(entry->value, sizeof(entry->value), "%s", value);
        entry->line = line;
        entry->definition = config_find_key(key);
        if (entry->definition->kind == CONFIG_KIND_FLAG) {
            bool flag;

            if (config_parse_bool(value, &flag) != 0) {
                set_message(error, error_size,
                            "line %u: '%s' must be yes or no (got '%s')", line, key,
                            value);
                return -1;
            }
        }
    }
    return 0;
}

int config_parse_text(config_file_t *config, const char *text, size_t length,
                      char *error, size_t error_size)
{
    size_t position = 0u;
    unsigned int line = 0u;
    char path[sizeof(config->path)];

    (void)snprintf(path, sizeof(path), "%s", config->path);
    memset(config, 0, sizeof(*config));
    (void)snprintf(config->path, sizeof(config->path), "%s", path);
    set_message(error, error_size, "%s", "");
    if (text == NULL) {
        return CONFIG_LOADED;
    }
    if (length > CONFIG_MAX_FILE_BYTES) {
        set_message(error, error_size, "file larger than %u bytes", CONFIG_MAX_FILE_BYTES);
        return CONFIG_INVALID;
    }
    while (position < length) {
        char buffer[CONFIG_MAX_LINE + 2u];
        size_t end = position;
        size_t line_length;

        while (end < length && text[end] != '\n') {
            ++end;
        }
        ++line;
        line_length = end - position;
        if (line_length > CONFIG_MAX_LINE) {
            set_message(error, error_size, "line %u: longer than %u characters", line,
                        CONFIG_MAX_LINE);
            return CONFIG_INVALID;
        }
        if (memchr(text + position, '\0', line_length) != NULL) {
            set_message(error, error_size, "line %u: NUL byte", line);
            return CONFIG_INVALID;
        }
        memcpy(buffer, text + position, line_length);
        buffer[line_length] = '\0';
        if (parse_line(config, buffer, line, error, error_size) != 0) {
            return CONFIG_INVALID;
        }
        position = end + 1u;
    }
    return CONFIG_LOADED;
}

int config_load_file(config_file_t *config, const char *path, char *error,
                     size_t error_size)
{
    FILE *file;
    char *text;
    size_t length;
    int result;

    memset(config, 0, sizeof(*config));
    set_message(error, error_size, "%s", "");
    if (path == NULL || path[0] == '\0') {
        return CONFIG_FILE_MISSING;
    }
    (void)snprintf(config->path, sizeof(config->path), "%s", path);
    file = fopen(path, "rb");
    if (file == NULL) {
        if (errno == ENOENT) {
            return CONFIG_FILE_MISSING;
        }
        set_message(error, error_size, "cannot read %s: %s", path, strerror(errno));
        return CONFIG_INVALID;
    }
    text = malloc((size_t)CONFIG_MAX_FILE_BYTES + 1u);
    if (text == NULL) {
        (void)fclose(file);
        set_message(error, error_size, "out of memory");
        return CONFIG_INVALID;
    }
    length = fread(text, 1u, (size_t)CONFIG_MAX_FILE_BYTES + 1u, file);
    if (ferror(file)) {
        (void)fclose(file);
        free(text);
        set_message(error, error_size, "cannot read %s", path);
        return CONFIG_INVALID;
    }
    (void)fclose(file);
    result = config_parse_text(config, text, length, error, error_size);
    free(text);
    config->file_found = true;
    return result;
}

bool config_timezone_name_valid(const char *name)
{
    const unsigned char *position = (const unsigned char *)name;
    size_t length;

    if (name == NULL || name[0] == '\0' || name[0] == '/' || name[0] == '-') {
        return false;
    }
    length = strlen(name);
    if (length > 64u || strstr(name, "..") != NULL || strstr(name, "//") != NULL ||
        name[length - 1u] == '/') {
        return false;
    }
    for (; *position != '\0'; ++position) {
        if (!(isalnum(*position) || *position == '/' || *position == '_' ||
              *position == '-' || *position == '+')) {
            return false;
        }
    }
    return true;
}

bool config_timezone_exists(const char *name, const char *zoneinfo_dir)
{
    char path[PATH_MAX];
    struct stat info;
    const char *directory = zoneinfo_dir;

    if (!config_timezone_name_valid(name)) {
        return false;
    }
    if (directory == NULL) {
        directory = getenv("TZDIR");
    }
    if (directory == NULL || directory[0] == '\0') {
        directory = "/usr/share/zoneinfo";
    }
    if ((size_t)snprintf(path, sizeof(path), "%s/%s", directory, name) >= sizeof(path)) {
        return false;
    }
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

void config_system_timezone(const char *localtime_path, char *out, size_t size)
{
    char target[PATH_MAX];
    const char *path = localtime_path != NULL ? localtime_path : "/etc/localtime";
    ssize_t length;
    const char *marker;

    if (out == NULL || size == 0u) {
        return;
    }
    (void)snprintf(out, size, "%s", "system-local");
    length = readlink(path, target, sizeof(target) - 1u);
    if (length <= 0) {
        return;
    }
    target[length] = '\0';
    marker = strstr(target, "zoneinfo/");
    if (marker == NULL) {
        return;
    }
    marker += strlen("zoneinfo/");
    /* Debian/Ubuntu: zoneinfo/posix/... and zoneinfo/right/... are the same zones. */
    if (strncmp(marker, "posix/", 6u) == 0) {
        marker += 6;
    }
    if (config_timezone_name_valid(marker) && strlen(marker) < size) {
        (void)snprintf(out, size, "%s", marker);
    }
}
