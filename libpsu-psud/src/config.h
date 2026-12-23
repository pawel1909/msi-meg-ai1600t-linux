#ifndef PSUD_CONFIG_H
#define PSUD_CONFIG_H

/*
 * psud configuration file: /etc/psud.conf in key = value format.
 *
 * Compatibility: the older file (a systemd EnvironmentFile) with a single
 * PSUD_OPTIONS="--option value ..." line still works. The PSUD_OPTIONS value
 * is split into words on whitespace - exactly as systemd did
 * for "$PSUD_OPTIONS" in ExecStart - and treated like command line options.
 *
 * Syntax:
 *   # comment (whole line, also ';'; at the end of a line after a space)
 *   key = value              (any spacing around '=')
 *   key = "value"            (quotes "..." or '...' are optional)
 *   PSUD_OPTIONS="..."
 * Lower-case keys must be known (a typo is an error). Unknown
 * UPPER-CASE names (environment variables from old files) are
 * skipped with a warning. A key may appear only once.
 *
 * The module is pure (no syslog, no global state), so it can be
 * unit tested; psud.c merges it with the options.
 */

#include <stdbool.h>
#include <stddef.h>

#define PSUD_CONFIG_DEFAULT_PATH "/etc/psud.conf"
#define CONFIG_MAX_FILE_BYTES 65536u
#define CONFIG_MAX_LINE 1024u
#define CONFIG_MAX_ENTRIES 64u
#define CONFIG_MAX_TOKENS 64u
#define CONFIG_MAX_WARNINGS 8u
#define CONFIG_MESSAGE_SIZE 256u

enum {
    CONFIG_LOADED = 0,
    CONFIG_FILE_MISSING = 1,
    CONFIG_INVALID = 2
};

typedef enum {
    CONFIG_KIND_VALUE = 0,   /* --option VALUE */
    CONFIG_KIND_FLAG = 1     /* --option, value yes/no */
} config_kind_t;

typedef struct {
    const char *key;         /* np. "sample_ms" */
    const char *option;      /* np. "--sample-ms" */
    config_kind_t kind;
    const char *since;       /* psud version that introduced the option */
} config_key_t;

typedef struct {
    char key[32];
    char value[CONFIG_MAX_LINE];
    unsigned int line;
    const config_key_t *definition;
} config_entry_t;

typedef struct {
    bool file_found;
    char path[512];
    config_entry_t entries[CONFIG_MAX_ENTRIES];
    size_t entry_count;
    /* PSUD_OPTIONS: words (pointers into options_storage). */
    bool has_options;
    unsigned int options_line;
    char options_storage[CONFIG_MAX_LINE];
    char *option_tokens[CONFIG_MAX_TOKENS];
    size_t option_count;
    /* Warnings (e.g. a skipped environment variable). */
    char warnings[CONFIG_MAX_WARNINGS][CONFIG_MESSAGE_SIZE];
    size_t warning_count;
} config_file_t;

/* Table of known keys (terminated by an element with key == NULL). */
const config_key_t *config_keys(void);
const config_key_t *config_find_key(const char *key);
const config_key_t *config_find_option(const char *option);

/* Parses the file text; returns CONFIG_LOADED or CONFIG_INVALID (message
 * "line N: ..." in error). */
int config_parse_text(config_file_t *config, const char *text, size_t length,
                      char *error, size_t error_size);
/* Loads a file; a missing file = CONFIG_FILE_MISSING (empty config). */
int config_load_file(config_file_t *config, const char *path, char *error,
                     size_t error_size);

/* Boolean value: yes/no, true/false, on/off, 1/0 (case-insensitive). */
int config_parse_bool(const char *text, bool *out);

/* Splits text into words on spaces and tabs (like systemd for
 * "$VARIABLE"); returns the word count or -1 on overflow. */
int config_split_words(char *text, char **tokens, size_t max_tokens);

/*
 * Time zone:
 *  - config_timezone_name_valid: only A-Za-z0-9/_+- characters, no "..",
 *    no leading '/', <= 64 characters;
 *  - config_timezone_exists: the file <zoneinfo_dir>/<name> exists
 *    (zoneinfo_dir == NULL -> $TZDIR or /usr/share/zoneinfo);
 *  - config_system_timezone: name of the system zone from the symlink
 *    /etc/localtime (localtime_path == NULL -> /etc/localtime), e.g.
 *    "Europe/Warsaw"; if it cannot be determined -> "system-local".
 */
bool config_timezone_name_valid(const char *name);
bool config_timezone_exists(const char *name, const char *zoneinfo_dir);
void config_system_timezone(const char *localtime_path, char *out, size_t size);

#endif
