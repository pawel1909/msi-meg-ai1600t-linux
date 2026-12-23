#define _POSIX_C_SOURCE 200809L

/*
 * Event rules: default values and the rules.conf parser.
 * Format description: rules.h and docs/CONFIGURATION.md.
 *
 * The defaults are conservative and informational. The official
 * Ai1600T limits are unknown; the thresholds should be tuned
 * after about 2 weeks of data from real hardware.
 */

#include "rules.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const level_names[EVENT_LEVEL_COUNT] = {
    "info", "warning", "critical"
};

static const char *const parameter_names[RULE_PARAM_COUNT] = {
    "total_power_w", "efficiency_percent", "temperature_c", "voltage_12v",
    "current_12v", "voltage_5v", "current_5v", "voltage_3v3", "current_3v3",
    "fan_rpm"
};

static const char *const parameter_units[RULE_PARAM_COUNT] = {
    "W", "%", "C", "V", "A", "V", "A", "V", "A", "rpm"
};

static const unsigned int parameter_fields[RULE_PARAM_COUNT] = {
    PSU_FIELD_TOTAL_POWER, PSU_FIELD_EFFICIENCY, PSU_FIELD_TEMPERATURE,
    PSU_FIELD_VOLTAGE_12V, PSU_FIELD_CURRENT_12V, PSU_FIELD_VOLTAGE_5V,
    PSU_FIELD_CURRENT_5V, PSU_FIELD_VOLTAGE_3V3, PSU_FIELD_CURRENT_3V3,
    PSU_FIELD_FAN
};

const char *event_level_name(event_level_t level)
{
    return (int)level >= 0 && level < EVENT_LEVEL_COUNT ? level_names[level] : "unknown";
}

int event_level_from_name(const char *name)
{
    int index;

    for (index = 0; index < EVENT_LEVEL_COUNT; ++index) {
        if (name != NULL && strcmp(name, level_names[index]) == 0) {
            return index;
        }
    }
    return -1;
}

const char *rule_parameter_name(int parameter)
{
    return parameter >= 0 && parameter < RULE_PARAM_COUNT ?
           parameter_names[parameter] : "unknown";
}

const char *rule_parameter_unit(int parameter)
{
    return parameter >= 0 && parameter < RULE_PARAM_COUNT ?
           parameter_units[parameter] : "";
}

int rule_parameter_from_name(const char *name)
{
    int index;

    for (index = 0; index < RULE_PARAM_COUNT; ++index) {
        if (name != NULL && strcmp(name, parameter_names[index]) == 0) {
            return index;
        }
    }
    return -1;
}

unsigned int rule_parameter_field(int parameter)
{
    return parameter >= 0 && parameter < RULE_PARAM_COUNT ?
           parameter_fields[parameter] : 0u;
}

double rule_parameter_value(int parameter, const psu_telemetry_t *t)
{
    switch (parameter) {
    case RULE_PARAM_TOTAL_POWER:
        return t->total_power_w;
    case RULE_PARAM_EFFICIENCY:
        return t->efficiency_percent;
    case RULE_PARAM_TEMPERATURE:
        return t->temperature_c;
    case RULE_PARAM_VOLTAGE_12V:
        return t->voltage_12v;
    case RULE_PARAM_CURRENT_12V:
        return t->current_12v;
    case RULE_PARAM_VOLTAGE_5V:
        return t->voltage_5v;
    case RULE_PARAM_CURRENT_5V:
        return t->current_5v;
    case RULE_PARAM_VOLTAGE_3V3:
        return t->voltage_3v3;
    case RULE_PARAM_CURRENT_3V3:
        return t->current_3v3;
    case RULE_PARAM_FAN:
        return t->fan_rpm;
    default:
        return NAN;
    }
}

static void add_threshold(rules_config_t *rules, const char *name, bool enabled,
                          int parameter, bool above, double warning,
                          bool has_critical, double critical, double hysteresis,
                          unsigned int min_duration_s)
{
    threshold_rule_t *rule = &rules->threshold[rules->threshold_count++];

    memset(rule, 0, sizeof(*rule));
    (void)snprintf(rule->name, sizeof(rule->name), "%s", name);
    rule->enabled = enabled;
    rule->parameter = parameter;
    rule->above = above;
    rule->warning = warning;
    rule->has_critical = has_critical;
    rule->critical = critical;
    rule->hysteresis = hysteresis;
    rule->min_duration_s = min_duration_s;
    rule->cooldown_s = 300u;
    rule->is_default = true;
}

static void add_statistical(rules_config_t *rules, const char *name, int parameter,
                            double k, double min_delta)
{
    statistical_rule_t *rule = &rules->statistical[rules->statistical_count++];

    memset(rule, 0, sizeof(*rule));
    (void)snprintf(rule->name, sizeof(rule->name), "%s", name);
    rule->enabled = true;
    rule->parameter = parameter;
    rule->window_s = 300u;
    rule->k = k;
    rule->min_delta = min_delta;
    rule->min_samples = 3u;
    rule->level = EVENT_LEVEL_INFO;
    rule->cooldown_s = 300u;
    rule->is_default = true;
}

void rules_defaults(rules_config_t *rules)
{
    memset(rules, 0, sizeof(*rules));
    rules->enabled = true;
    rules->communication = (simple_rule_t){true, EVENT_LEVEL_WARNING, 60u};
    rules->invalid_reading = (simple_rule_t){true, EVENT_LEVEL_WARNING, 60u};
    rules->invalid_clear_s = 10u;
    rules->no_data = (simple_rule_t){true, EVENT_LEVEL_WARNING, 60u};
    rules->no_data_gap_factor = 3u;
    rules->no_data_min_gap_s = 3u;
    rules->service_enabled = true;

    /* Thresholds (to be confirmed on hardware). */
    add_threshold(rules, "temperature_high", true, RULE_PARAM_TEMPERATURE, true,
                  70.0, true, 85.0, 3.0, 10u);
    /* 12 V: ATX band +-5 % (11.40-12.60 V), warning only. */
    add_threshold(rules, "voltage_12v_low", true, RULE_PARAM_VOLTAGE_12V, false,
                  11.40, false, 0.0, 0.05, 5u);
    add_threshold(rules, "voltage_12v_high", true, RULE_PARAM_VOLTAGE_12V, true,
                  12.60, false, 0.0, 0.05, 5u);
    /* Power: rated 1600 W, informational. */
    add_threshold(rules, "power_high", true, RULE_PARAM_TOTAL_POWER, true,
                  1600.0, false, 0.0, 50.0, 5u);
    /* 5 V and 3.3 V: disabled until the E0 frame mapping for these rails is
     * confirmed on hardware; can be enabled in rules.conf. */
    add_threshold(rules, "voltage_5v_low", false, RULE_PARAM_VOLTAGE_5V, false,
                  4.75, false, 0.0, 0.03, 5u);
    add_threshold(rules, "voltage_5v_high", false, RULE_PARAM_VOLTAGE_5V, true,
                  5.25, false, 0.0, 0.03, 5u);
    add_threshold(rules, "voltage_3v3_low", false, RULE_PARAM_VOLTAGE_3V3, false,
                  3.135, false, 0.0, 0.02, 5u);
    add_threshold(rules, "voltage_3v3_high", false, RULE_PARAM_VOLTAGE_3V3, true,
                  3.465, false, 0.0, 0.02, 5u);

    /* Unusual changes: only parameters that normally change
     * slowly. Power and fan speed change in steps during ordinary use. */
    /* min_delta 10 C: in a 24-hour test of "normal" data (thermal inertia
     * of about 5 min) 8 C still produced 0 events, but 6 C already 4 -
     * this leaves a margin until calibration on hardware. */
    add_statistical(rules, "temperature_jump", RULE_PARAM_TEMPERATURE, 8.0, 10.0);
    add_statistical(rules, "voltage_12v_jump", RULE_PARAM_VOLTAGE_12V, 8.0, 0.25);
}

/* ------------------------------------------------------------------ */
/* Parser                                                              */
/* ------------------------------------------------------------------ */

typedef enum {
    SECTION_NONE = 0,
    SECTION_GENERAL,
    SECTION_THRESHOLD,
    SECTION_STATISTICAL,
    SECTION_COMMUNICATION,
    SECTION_INVALID,
    SECTION_NO_DATA,
    SECTION_SERVICE
} section_kind_t;

#define MAX_KEYS 16

typedef struct {
    rules_config_t *rules;
    char *error;
    size_t error_size;
    unsigned int line;
    section_kind_t kind;
    threshold_rule_t *threshold;
    statistical_rule_t *statistical;
    bool new_rule;
    unsigned int new_rule_line;
    char seen_keys[MAX_KEYS][24];
    size_t seen_count;
    /* Sections already used (duplicate detection). */
    char seen_sections[RULES_MAX_THRESHOLD + RULES_MAX_STATISTICAL + 8][48];
    size_t section_count;
} parser_t;

static int fail(parser_t *parser, const char *format, ...)
    __attribute__((format(printf, 2, 3)));

static int fail(parser_t *parser, const char *format, ...)
{
    char message[200];
    va_list arguments;

    va_start(arguments, format);
    (void)vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);
    if (parser->error != NULL && parser->error_size > 0u) {
        if (parser->line > 0u) {
            (void)snprintf(parser->error, parser->error_size, "line %u: %s",
                           parser->line, message);
        } else {
            (void)snprintf(parser->error, parser->error_size, "%s", message);
        }
    }
    return -1;
}

static char *trim(char *text)
{
    char *end;

    while (*text != '\0' && isspace((unsigned char)*text)) {
        ++text;
    }
    end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1])) {
        --end;
    }
    *end = '\0';
    return text;
}

static bool valid_name(const char *name)
{
    size_t length = strlen(name);
    size_t index;

    if (length == 0u || length >= RULES_NAME_SIZE) {
        return false;
    }
    for (index = 0u; index < length; ++index) {
        char c = name[index];

        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return true;
}

static int parse_bool(parser_t *parser, const char *key, const char *value, bool *out)
{
    if (strcmp(value, "yes") == 0 || strcmp(value, "true") == 0 ||
        strcmp(value, "on") == 0 || strcmp(value, "1") == 0) {
        *out = true;
        return 0;
    }
    if (strcmp(value, "no") == 0 || strcmp(value, "false") == 0 ||
        strcmp(value, "off") == 0 || strcmp(value, "0") == 0) {
        *out = false;
        return 0;
    }
    return fail(parser, "%s: expected yes or no, got '%s'", key, value);
}

static int parse_double(parser_t *parser, const char *key, const char *value,
                        double *out)
{
    char *end = NULL;
    double parsed;

    errno = 0;
    parsed = strtod(value, &end);
    if (errno != 0 || end == value || *end != '\0' || !isfinite(parsed)) {
        return fail(parser, "%s: expected a number, got '%s'", key, value);
    }
    *out = parsed;
    return 0;
}

static int parse_uint(parser_t *parser, const char *key, const char *value,
                      unsigned int minimum, unsigned int maximum, unsigned int *out)
{
    char *end = NULL;
    unsigned long parsed;

    errno = 0;
    if (value[0] == '-' || value[0] == '+') {
        return fail(parser, "%s: expected a whole number %u..%u, got '%s'", key,
                    minimum, maximum, value);
    }
    parsed = strtoul(value, &end, 10);
    if (errno != 0 || end == value || *end != '\0' || parsed < minimum ||
        parsed > maximum) {
        return fail(parser, "%s: expected a whole number %u..%u, got '%s'", key,
                    minimum, maximum, value);
    }
    *out = (unsigned int)parsed;
    return 0;
}

static int parse_level(parser_t *parser, const char *key, const char *value,
                       event_level_t *out)
{
    int level = event_level_from_name(value);

    if (level < 0) {
        return fail(parser, "%s: expected info, warning or critical, got '%s'",
                    key, value);
    }
    *out = (event_level_t)level;
    return 0;
}

static int parse_parameter(parser_t *parser, const char *key, const char *value,
                           int *out)
{
    int parameter = rule_parameter_from_name(value);

    if (parameter < 0) {
        return fail(parser, "%s: unknown parameter '%s' (expected one of "
                    "total_power_w, efficiency_percent, temperature_c, voltage_12v, "
                    "current_12v, voltage_5v, current_5v, voltage_3v3, current_3v3, "
                    "fan_rpm)", key, value);
    }
    *out = parameter;
    return 0;
}

static int unknown_key(parser_t *parser, const char *key, const char *allowed)
{
    return fail(parser, "unknown key '%s' (allowed: %s)", key, allowed);
}

static int apply_simple(parser_t *parser, simple_rule_t *rule, const char *key,
                        const char *value, const char *allowed)
{
    if (strcmp(key, "enabled") == 0) {
        return parse_bool(parser, key, value, &rule->enabled);
    }
    if (strcmp(key, "level") == 0) {
        return parse_level(parser, key, value, &rule->level);
    }
    if (strcmp(key, "cooldown") == 0) {
        return parse_uint(parser, key, value, 0u, RULES_MAX_COOLDOWN_SECONDS,
                          &rule->cooldown_s);
    }
    return unknown_key(parser, key, allowed);
}

static int apply_key(parser_t *parser, const char *key, const char *value)
{
    rules_config_t *rules = parser->rules;

    switch (parser->kind) {
    case SECTION_GENERAL:
        if (strcmp(key, "enabled") == 0) {
            return parse_bool(parser, key, value, &rules->enabled);
        }
        return unknown_key(parser, key, "enabled");
    case SECTION_SERVICE:
        if (strcmp(key, "enabled") == 0) {
            return parse_bool(parser, key, value, &rules->service_enabled);
        }
        return unknown_key(parser, key, "enabled");
    case SECTION_COMMUNICATION:
        return apply_simple(parser, &rules->communication, key, value,
                            "enabled, level, cooldown");
    case SECTION_INVALID:
        if (strcmp(key, "clear_after") == 0) {
            return parse_uint(parser, key, value, 1u, RULES_MAX_DURATION_SECONDS,
                              &rules->invalid_clear_s);
        }
        return apply_simple(parser, &rules->invalid_reading, key, value,
                            "enabled, level, clear_after, cooldown");
    case SECTION_NO_DATA:
        if (strcmp(key, "gap_factor") == 0) {
            return parse_uint(parser, key, value, 2u, 100u, &rules->no_data_gap_factor);
        }
        if (strcmp(key, "min_gap") == 0) {
            return parse_uint(parser, key, value, 1u, RULES_MAX_DURATION_SECONDS,
                              &rules->no_data_min_gap_s);
        }
        return apply_simple(parser, &rules->no_data, key, value,
                            "enabled, level, gap_factor, min_gap, cooldown");
    case SECTION_THRESHOLD: {
        threshold_rule_t *rule = parser->threshold;

        if (strcmp(key, "enabled") == 0) {
            return parse_bool(parser, key, value, &rule->enabled);
        }
        if (strcmp(key, "parameter") == 0) {
            return parse_parameter(parser, key, value, &rule->parameter);
        }
        if (strcmp(key, "direction") == 0) {
            if (strcmp(value, "above") == 0) {
                rule->above = true;
            } else if (strcmp(value, "below") == 0) {
                rule->above = false;
            } else {
                return fail(parser, "direction: expected above or below, got '%s'", value);
            }
            return 0;
        }
        if (strcmp(key, "warning") == 0) {
            return parse_double(parser, key, value, &rule->warning);
        }
        if (strcmp(key, "critical") == 0) {
            if (strcmp(value, "none") == 0) {
                rule->has_critical = false;
                return 0;
            }
            rule->has_critical = true;
            return parse_double(parser, key, value, &rule->critical);
        }
        if (strcmp(key, "hysteresis") == 0) {
            return parse_double(parser, key, value, &rule->hysteresis);
        }
        if (strcmp(key, "min_duration") == 0) {
            return parse_uint(parser, key, value, 0u, RULES_MAX_DURATION_SECONDS,
                              &rule->min_duration_s);
        }
        if (strcmp(key, "cooldown") == 0) {
            return parse_uint(parser, key, value, 0u, RULES_MAX_COOLDOWN_SECONDS,
                              &rule->cooldown_s);
        }
        return unknown_key(parser, key, "enabled, parameter, direction, warning, "
                           "critical, hysteresis, min_duration, cooldown");
    }
    case SECTION_STATISTICAL: {
        statistical_rule_t *rule = parser->statistical;

        if (strcmp(key, "enabled") == 0) {
            return parse_bool(parser, key, value, &rule->enabled);
        }
        if (strcmp(key, "parameter") == 0) {
            return parse_parameter(parser, key, value, &rule->parameter);
        }
        if (strcmp(key, "window") == 0) {
            return parse_uint(parser, key, value, RULES_MIN_WINDOW_SECONDS,
                              RULES_MAX_WINDOW_SECONDS, &rule->window_s);
        }
        if (strcmp(key, "k") == 0) {
            if (parse_double(parser, key, value, &rule->k) != 0) {
                return -1;
            }
            if (rule->k < 1.0 || rule->k > 100.0) {
                return fail(parser, "k: expected 1..100, got '%s'", value);
            }
            return 0;
        }
        if (strcmp(key, "min_delta") == 0) {
            if (parse_double(parser, key, value, &rule->min_delta) != 0) {
                return -1;
            }
            if (rule->min_delta < 0.0) {
                return fail(parser, "min_delta: must not be negative");
            }
            return 0;
        }
        if (strcmp(key, "min_samples") == 0) {
            return parse_uint(parser, key, value, 1u, 600u, &rule->min_samples);
        }
        if (strcmp(key, "level") == 0) {
            return parse_level(parser, key, value, &rule->level);
        }
        if (strcmp(key, "cooldown") == 0) {
            return parse_uint(parser, key, value, 0u, RULES_MAX_COOLDOWN_SECONDS,
                              &rule->cooldown_s);
        }
        return unknown_key(parser, key, "enabled, parameter, window, k, min_delta, "
                           "min_samples, level, cooldown");
    }
    default:
        return fail(parser, "key '%s' outside of a section", key);
    }
}

static int check_threshold(parser_t *parser, const threshold_rule_t *rule)
{
    if (rule->parameter < 0) {
        return fail(parser, "[threshold %s]: missing 'parameter'", rule->name);
    }
    if (isnan(rule->warning)) {
        return fail(parser, "[threshold %s]: missing 'warning'", rule->name);
    }
    if (rule->has_critical &&
        ((rule->above && !(rule->critical > rule->warning)) ||
         (!rule->above && !(rule->critical < rule->warning)))) {
        return fail(parser, "[threshold %s]: critical (%g) must be %s warning (%g)",
                    rule->name, rule->critical, rule->above ? "above" : "below",
                    rule->warning);
    }
    if (rule->hysteresis < 0.0) {
        return fail(parser, "[threshold %s]: hysteresis must not be negative",
                    rule->name);
    }
    if (rule->has_critical &&
        rule->hysteresis >= fabs(rule->critical - rule->warning)) {
        return fail(parser, "[threshold %s]: hysteresis (%g) must be smaller than "
                    "the distance between warning and critical (%g)", rule->name,
                    rule->hysteresis, fabs(rule->critical - rule->warning));
    }
    return 0;
}

static int check_statistical(parser_t *parser, const statistical_rule_t *rule)
{
    if (rule->parameter < 0) {
        return fail(parser, "[statistical %s]: missing 'parameter'", rule->name);
    }
    return 0;
}

/* Ends a section: validates a new rule (missing keys). */
static int finish_section(parser_t *parser)
{
    unsigned int line = parser->line;
    int result = 0;

    parser->line = parser->new_rule_line;
    if (parser->kind == SECTION_THRESHOLD) {
        result = check_threshold(parser, parser->threshold);
    } else if (parser->kind == SECTION_STATISTICAL) {
        result = check_statistical(parser, parser->statistical);
    }
    parser->line = line;
    return result;
}

static int begin_section(parser_t *parser, char *header)
{
    char *name = NULL;
    char *space;
    char section_id[48];
    size_t index;
    rules_config_t *rules = parser->rules;

    header = trim(header);
    space = header;
    while (*space != '\0' && !isspace((unsigned char)*space)) {
        ++space;
    }
    if (*space != '\0') {
        *space = '\0';
        name = trim(space + 1);
        if (*name == '\0') {
            name = NULL;
        }
    }
    parser->seen_count = 0u;
    parser->threshold = NULL;
    parser->statistical = NULL;
    parser->new_rule = false;
    parser->new_rule_line = parser->line;

    if (strcmp(header, "threshold") == 0 || strcmp(header, "statistical") == 0) {
        if (name == NULL) {
            return fail(parser, "[%s] needs a rule name, e.g. [%s my_rule]", header,
                        header);
        }
        if (!valid_name(name)) {
            return fail(parser, "invalid rule name '%s' (use a-z, 0-9, _; at most %d "
                        "characters)", name, RULES_NAME_SIZE - 1);
        }
    } else if (name != NULL) {
        return fail(parser, "[%s] does not take a name", header);
    }
    (void)snprintf(section_id, sizeof(section_id), "%s %s", header,
                   name != NULL ? name : "");
    for (index = 0u; index < parser->section_count; ++index) {
        if (strcmp(parser->seen_sections[index], section_id) == 0) {
            return fail(parser, "section [%s%s%s] appears twice", header,
                        name != NULL ? " " : "", name != NULL ? name : "");
        }
    }
    if (parser->section_count <
        sizeof(parser->seen_sections) / sizeof(parser->seen_sections[0])) {
        (void)snprintf(parser->seen_sections[parser->section_count++],
                       sizeof(parser->seen_sections[0]), "%s", section_id);
    } else {
        return fail(parser, "too many sections");
    }

    if (strcmp(header, "general") == 0) {
        parser->kind = SECTION_GENERAL;
    } else if (strcmp(header, "communication") == 0) {
        parser->kind = SECTION_COMMUNICATION;
    } else if (strcmp(header, "invalid_reading") == 0) {
        parser->kind = SECTION_INVALID;
    } else if (strcmp(header, "no_data") == 0) {
        parser->kind = SECTION_NO_DATA;
    } else if (strcmp(header, "service") == 0) {
        parser->kind = SECTION_SERVICE;
    } else if (strcmp(header, "threshold") == 0) {
        parser->kind = SECTION_THRESHOLD;
        for (index = 0u; index < rules->threshold_count; ++index) {
            if (strcmp(rules->threshold[index].name, name) == 0) {
                parser->threshold = &rules->threshold[index];
            }
        }
        for (index = 0u; index < rules->statistical_count; ++index) {
            if (strcmp(rules->statistical[index].name, name) == 0) {
                return fail(parser, "rule name '%s' is already used by a statistical "
                            "rule", name);
            }
        }
        if (parser->threshold == NULL) {
            if (rules->threshold_count >= RULES_MAX_THRESHOLD) {
                return fail(parser, "too many threshold rules (at most %d)",
                            RULES_MAX_THRESHOLD);
            }
            parser->threshold = &rules->threshold[rules->threshold_count++];
            memset(parser->threshold, 0, sizeof(*parser->threshold));
            (void)snprintf(parser->threshold->name, sizeof(parser->threshold->name),
                           "%s", name);
            parser->threshold->enabled = true;
            parser->threshold->parameter = -1;
            parser->threshold->above = true;
            parser->threshold->warning = NAN;
            parser->threshold->min_duration_s = 10u;
            parser->threshold->cooldown_s = 300u;
            parser->new_rule = true;
        }
    } else if (strcmp(header, "statistical") == 0) {
        parser->kind = SECTION_STATISTICAL;
        for (index = 0u; index < rules->statistical_count; ++index) {
            if (strcmp(rules->statistical[index].name, name) == 0) {
                parser->statistical = &rules->statistical[index];
            }
        }
        for (index = 0u; index < rules->threshold_count; ++index) {
            if (strcmp(rules->threshold[index].name, name) == 0) {
                return fail(parser, "rule name '%s' is already used by a threshold "
                            "rule", name);
            }
        }
        if (parser->statistical == NULL) {
            if (rules->statistical_count >= RULES_MAX_STATISTICAL) {
                return fail(parser, "too many statistical rules (at most %d)",
                            RULES_MAX_STATISTICAL);
            }
            parser->statistical = &rules->statistical[rules->statistical_count++];
            memset(parser->statistical, 0, sizeof(*parser->statistical));
            (void)snprintf(parser->statistical->name,
                           sizeof(parser->statistical->name), "%s", name);
            parser->statistical->enabled = true;
            parser->statistical->parameter = -1;
            parser->statistical->window_s = 300u;
            parser->statistical->k = 8.0;
            parser->statistical->min_delta = 0.0;
            parser->statistical->min_samples = 3u;
            parser->statistical->level = EVENT_LEVEL_INFO;
            parser->statistical->cooldown_s = 300u;
            parser->new_rule = true;
        }
    } else {
        return fail(parser, "unknown section [%s] (expected general, threshold, "
                    "statistical, communication, invalid_reading, no_data, service)",
                    header);
    }
    return 0;
}

static int parse_line(parser_t *parser, char *line)
{
    char *comment = strchr(line, '#');
    char *equals;
    char *key;
    char *value;
    size_t index;

    if (comment != NULL) {
        *comment = '\0';
    }
    line = trim(line);
    if (*line == '\0') {
        return 0;
    }
    if (*line == '[') {
        char *close = strchr(line, ']');

        if (close == NULL || trim(close + 1)[0] != '\0') {
            return fail(parser, "malformed section header");
        }
        *close = '\0';
        if (parser->kind != SECTION_NONE && finish_section(parser) != 0) {
            return -1;
        }
        return begin_section(parser, line + 1);
    }
    equals = strchr(line, '=');
    if (equals == NULL) {
        return fail(parser, "expected 'key = value' or '[section]'");
    }
    *equals = '\0';
    key = trim(line);
    value = trim(equals + 1);
    if (*key == '\0' || *value == '\0') {
        return fail(parser, "expected 'key = value'");
    }
    if (parser->kind == SECTION_NONE) {
        return fail(parser, "key '%s' outside of a section", key);
    }
    for (index = 0u; index < parser->seen_count; ++index) {
        if (strcmp(parser->seen_keys[index], key) == 0) {
            return fail(parser, "key '%s' appears twice in this section", key);
        }
    }
    if (parser->seen_count < MAX_KEYS && strlen(key) < sizeof(parser->seen_keys[0])) {
        (void)snprintf(parser->seen_keys[parser->seen_count++],
                       sizeof(parser->seen_keys[0]), "%s", key);
    }
    return apply_key(parser, key, value);
}

int rules_parse_text(rules_config_t *rules, const char *text, char *error,
                     size_t error_size)
{
    parser_t *parser;
    char *copy;
    char *position;
    int result = 0;
    size_t index;

    rules_defaults(rules);
    if (error != NULL && error_size > 0u) {
        error[0] = '\0';
    }
    if (text == NULL) {
        return 0;
    }
    parser = calloc(1u, sizeof(*parser));
    copy = strdup(text);
    if (parser == NULL || copy == NULL) {
        free(parser);
        free(copy);
        if (error != NULL && error_size > 0u) {
            (void)snprintf(error, error_size, "out of memory");
        }
        return -1;
    }
    parser->rules = rules;
    parser->error = error;
    parser->error_size = error_size;
    position = copy;
    while (position != NULL && result == 0) {
        char *next = strchr(position, '\n');

        if (next != NULL) {
            *next++ = '\0';
        }
        ++parser->line;
        if (strchr(position, '\r') != NULL) {
            *strchr(position, '\r') = '\0';
        }
        result = parse_line(parser, position);
        position = next;
    }
    if (result == 0 && parser->kind != SECTION_NONE) {
        result = finish_section(parser);
    }
    /* Final check of all rules (including modified defaults). */
    parser->line = 0u;
    for (index = 0u; result == 0 && index < rules->threshold_count; ++index) {
        result = check_threshold(parser, &rules->threshold[index]);
    }
    for (index = 0u; result == 0 && index < rules->statistical_count; ++index) {
        result = check_statistical(parser, &rules->statistical[index]);
    }
    free(copy);
    free(parser);
    if (result != 0) {
        /* A file with an error is never applied partially. */
        rules_defaults(rules);
        return -1;
    }
    return 0;
}

int rules_load_file(rules_config_t *rules, const char *path, char *error,
                    size_t error_size)
{
    FILE *file;
    char *text;
    size_t length;
    int result;

    rules_defaults(rules);
    if (error != NULL && error_size > 0u) {
        error[0] = '\0';
    }
    if (path == NULL || path[0] == '\0') {
        return RULES_FILE_MISSING;
    }
    file = fopen(path, "rb");
    if (file == NULL) {
        if (errno == ENOENT) {
            return RULES_FILE_MISSING;
        }
        if (error != NULL && error_size > 0u) {
            (void)snprintf(error, error_size, "cannot read %s: %s", path,
                           strerror(errno));
        }
        return RULES_INVALID;
    }
    text = malloc((size_t)RULES_MAX_FILE_BYTES + 1u);
    if (text == NULL) {
        (void)fclose(file);
        if (error != NULL && error_size > 0u) {
            (void)snprintf(error, error_size, "out of memory");
        }
        return RULES_INVALID;
    }
    length = fread(text, 1u, (size_t)RULES_MAX_FILE_BYTES + 1u, file);
    if (ferror(file) || length > (size_t)RULES_MAX_FILE_BYTES) {
        (void)fclose(file);
        free(text);
        if (error != NULL && error_size > 0u) {
            (void)snprintf(error, error_size, "%s: %s", path,
                           length > (size_t)RULES_MAX_FILE_BYTES ?
                           "file larger than 64 KiB" : "read error");
        }
        return RULES_INVALID;
    }
    (void)fclose(file);
    text[length] = '\0';
    if (memchr(text, '\0', length) != NULL) {
        free(text);
        if (error != NULL && error_size > 0u) {
            (void)snprintf(error, error_size, "%s: not a text file", path);
        }
        return RULES_INVALID;
    }
    result = rules_parse_text(rules, text, error, error_size);
    free(text);
    return result == 0 ? RULES_LOADED : RULES_INVALID;
}
