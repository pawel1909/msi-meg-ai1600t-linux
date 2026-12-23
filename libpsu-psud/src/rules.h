#ifndef PSUD_RULES_H
#define PSUD_RULES_H

/*
 * Event and anomaly rules: types, defaults and the parser of
 * /etc/psud.d/rules.conf. The module depends on neither SQLite nor HTTP, so
 * both psud and psuctl (`psuctl rules check`) link it.
 *
 * File format (details: docs/CONFIGURATION.md):
 *
 *   # comment
 *   [general]                 enabled = yes|no
 *   [threshold NAME]          enabled, parameter, direction = above|below,
 *                             warning, critical (number or none),
 *                             hysteresis, min_duration, cooldown
 *   [statistical NAME]        enabled, parameter, window, k, min_delta,
 *                             min_samples, level, cooldown
 *   [communication]           enabled, level, cooldown
 *   [invalid_reading]         enabled, level, clear_after, cooldown
 *   [no_data]                 enabled, level, gap_factor, min_gap, cooldown
 *   [service]                 enabled
 *
 * The file modifies the defaults rather than replacing them: a section named
 * after a default rule changes the given keys, a new name adds a rule,
 * `enabled = no` disables it. No file = defaults. A file with an error
 * is rejected as a whole (psud then runs on the defaults
 * and reports the error in the journal, /api/v1/events/rules and diagnostics).
 */

#include "psu.h"

#include <stdbool.h>
#include <stddef.h>

#define RULES_DEFAULT_PATH "/etc/psud.d/rules.conf"
#define RULES_MAX_THRESHOLD 32
#define RULES_MAX_STATISTICAL 16
#define RULES_NAME_SIZE 32
#define RULES_MAX_FILE_BYTES (64 * 1024)
#define RULES_MAX_DURATION_SECONDS 3600u
#define RULES_MAX_COOLDOWN_SECONDS 86400u
#define RULES_MIN_WINDOW_SECONDS 60u
#define RULES_MAX_WINDOW_SECONDS 3600u

typedef enum {
    EVENT_LEVEL_INFO = 0,
    EVENT_LEVEL_WARNING,
    EVENT_LEVEL_CRITICAL,
    EVENT_LEVEL_COUNT
} event_level_t;

/* Telemetry parameters that rules can refer to (order as in
 * psu_telemetry_t). */
typedef enum {
    RULE_PARAM_TOTAL_POWER = 0,
    RULE_PARAM_EFFICIENCY,
    RULE_PARAM_TEMPERATURE,
    RULE_PARAM_VOLTAGE_12V,
    RULE_PARAM_CURRENT_12V,
    RULE_PARAM_VOLTAGE_5V,
    RULE_PARAM_CURRENT_5V,
    RULE_PARAM_VOLTAGE_3V3,
    RULE_PARAM_CURRENT_3V3,
    RULE_PARAM_FAN,
    RULE_PARAM_COUNT
} rule_parameter_t;

typedef struct {
    char name[RULES_NAME_SIZE];
    bool enabled;
    int parameter;               /* rule_parameter_t; -1 = not set */
    bool above;                  /* true: value > threshold; false: < threshold */
    double warning;
    bool has_critical;
    double critical;
    double hysteresis;           /* >= 0, w jednostkach parametru */
    unsigned int min_duration_s; /* minimum duration (entry and exit) */
    unsigned int cooldown_s;     /* recurrence within this time = the same event */
    bool is_default;             /* built-in rule (for descriptions in the API/psuctl) */
} threshold_rule_t;

typedef struct {
    char name[RULES_NAME_SIZE];
    bool enabled;
    int parameter;               /* rule_parameter_t; -1 = not set */
    unsigned int window_s;       /* median window, default 300 s */
    double k;                    /* multiple of the MAD (scaled by 1.4826) */
    double min_delta;            /* smallest absolute deviation */
    unsigned int min_samples;    /* consecutive samples out of range (entry and exit) */
    event_level_t level;
    unsigned int cooldown_s;
    bool is_default;
} statistical_rule_t;

typedef struct {
    bool enabled;
    event_level_t level;
    unsigned int cooldown_s;
} simple_rule_t;

typedef struct {
    bool enabled;                /* [general] enabled */
    simple_rule_t communication;
    simple_rule_t invalid_reading;
    unsigned int invalid_clear_s;    /* ends after this many s without a bad sample */
    simple_rule_t no_data;
    unsigned int no_data_gap_factor; /* gap > factor x sampling interval */
    unsigned int no_data_min_gap_s;  /* ... and at least this many seconds */
    bool service_enabled;
    threshold_rule_t threshold[RULES_MAX_THRESHOLD];
    size_t threshold_count;
    statistical_rule_t statistical[RULES_MAX_STATISTICAL];
    size_t statistical_count;
} rules_config_t;

/* Wyniki rules_load_file. */
#define RULES_LOADED 0          /* file loaded and valid */
#define RULES_FILE_MISSING 1    /* no file: defaults */
#define RULES_INVALID (-1)      /* error: defaults, description in error */

void rules_defaults(rules_config_t *rules);
/* Applies the file text on top of the defaults. 0 = OK; -1 = error (a
 * "line N: ..." description in error), *rules then holds just the defaults. */
int rules_parse_text(rules_config_t *rules, const char *text, char *error,
                     size_t error_size);
int rules_load_file(rules_config_t *rules, const char *path, char *error,
                    size_t error_size);

const char *event_level_name(event_level_t level);
/* -1 when the name is unknown. */
int event_level_from_name(const char *name);
const char *rule_parameter_name(int parameter);
/* Unit for descriptions ("W", "%", "C", "V", "A", "rpm"). */
const char *rule_parameter_unit(int parameter);
int rule_parameter_from_name(const char *name);
double rule_parameter_value(int parameter, const psu_telemetry_t *telemetry);
/* PSU_FIELD_* bit of the parameter (for checking field quality flags). */
unsigned int rule_parameter_field(int parameter);

#endif
