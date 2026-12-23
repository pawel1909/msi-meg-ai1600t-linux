/*
 * rules.conf parser and default event rule values.
 * Run from the tests/ directory (make test).
 */
#define _POSIX_C_SOURCE 200809L

#include "rules.h"
#include "test_harness.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static rules_config_t rules;
static rules_config_t defaults;
static char error[256];

static const threshold_rule_t *find_threshold(const char *name)
{
    size_t index;

    for (index = 0u; index < rules.threshold_count; ++index) {
        if (strcmp(rules.threshold[index].name, name) == 0) {
            return &rules.threshold[index];
        }
    }
    return NULL;
}

static const statistical_rule_t *find_statistical(const char *name)
{
    size_t index;

    for (index = 0u; index < rules.statistical_count; ++index) {
        if (strcmp(rules.statistical[index].name, name) == 0) {
            return &rules.statistical[index];
        }
    }
    return NULL;
}

/* The text must be rejected with a message containing the fragment. */
static void expect_error(const char *text, const char *fragment)
{
    if (rules_parse_text(&rules, text, error, sizeof(error)) != -1 ||
        strstr(error, fragment) == NULL) {
        (void)fprintf(stderr, "expected error containing '%s' for:\n%s\ngot: '%s'\n",
                      fragment, text, error);
        exit(EXIT_FAILURE);
    }
    /* A file with an error is not applied partially. */
    TEST_CHECK(memcmp(&rules, &defaults, sizeof(rules)) == 0);
}

static void test_defaults(void)
{
    const threshold_rule_t *temperature;

    rules_defaults(&defaults);
    rules = defaults;
    TEST_CHECK(rules.enabled);
    TEST_CHECK(rules.threshold_count == 8u);
    TEST_CHECK(rules.statistical_count == 2u);
    temperature = find_threshold("temperature_high");
    TEST_CHECK(temperature != NULL && temperature->enabled && temperature->above);
    TEST_CHECK(temperature->warning == 70.0 && temperature->has_critical &&
               temperature->critical == 85.0);
    TEST_CHECK(find_threshold("voltage_12v_low")->warning == 11.40);
    TEST_CHECK(!find_threshold("voltage_12v_low")->above);
    TEST_CHECK(find_threshold("voltage_12v_high")->warning == 12.60);
    TEST_CHECK(!find_threshold("voltage_5v_low")->enabled);
    TEST_CHECK(!find_threshold("voltage_3v3_high")->enabled);
    TEST_CHECK(find_statistical("temperature_jump")->window_s == 300u);
    TEST_CHECK(rules.no_data_gap_factor == 3u);
    TEST_CHECK(rules.communication.level == EVENT_LEVEL_WARNING);
    TEST_CHECK(strcmp(event_level_name(EVENT_LEVEL_CRITICAL), "critical") == 0);
    TEST_CHECK(event_level_from_name("warning") == EVENT_LEVEL_WARNING);
    TEST_CHECK(event_level_from_name("awaria") == -1);
    TEST_CHECK(rule_parameter_from_name("fan_rpm") == RULE_PARAM_FAN);
    TEST_CHECK(rule_parameter_from_name("x") == -1);
    TEST_CHECK(strcmp(rule_parameter_unit(RULE_PARAM_TEMPERATURE), "C") == 0);
}

static void test_valid_texts(void)
{
    static const char override[] =
        "# komentarz\r\n"
        "[threshold temperature_high]   # threshold change\r\n"
        "warning = 65\r\n"
        "\n"
        "[threshold voltage_5v_low]\n"
        "enabled = yes\n"
        "[threshold my_fan]\n"
        "parameter = fan_rpm\n"
        "direction = below\n"
        "warning = 100\n"
        "critical = 20\n"
        "hysteresis = 10\n"
        "min_duration = 60\n"
        "[statistical temperature_jump]\n"
        "enabled = no\n"
        "[statistical power_jump]\n"
        "parameter = total_power_w\n"
        "k = 20\n"
        "min_delta = 400\n"
        "level = warning\n"
        "[communication]\n"
        "level = critical\n"
        "cooldown = 0\n"
        "[invalid_reading]\n"
        "clear_after = 30\n"
        "[no_data]\n"
        "gap_factor = 5\n"
        "min_gap = 10\n"
        "[service]\n"
        "enabled = off\n"
        "[general]\n"
        "enabled = true\n";
    const threshold_rule_t *threshold;
    const statistical_rule_t *statistical;

    TEST_CHECK(rules_parse_text(&rules, override, error, sizeof(error)) == 0);
    threshold = find_threshold("temperature_high");
    TEST_CHECK(threshold->warning == 65.0 && threshold->critical == 85.0);
    TEST_CHECK(threshold->min_duration_s == 10u && threshold->is_default);
    TEST_CHECK(find_threshold("voltage_5v_low")->enabled);
    threshold = find_threshold("my_fan");
    TEST_CHECK(threshold != NULL && !threshold->is_default && !threshold->above);
    TEST_CHECK(threshold->parameter == RULE_PARAM_FAN && threshold->critical == 20.0);
    TEST_CHECK(threshold->min_duration_s == 60u && threshold->cooldown_s == 300u);
    TEST_CHECK(rules.threshold_count == 9u);
    TEST_CHECK(!find_statistical("temperature_jump")->enabled);
    statistical = find_statistical("power_jump");
    TEST_CHECK(statistical != NULL && statistical->k == 20.0 &&
               statistical->level == EVENT_LEVEL_WARNING &&
               statistical->window_s == 300u && statistical->min_samples == 3u);
    TEST_CHECK(rules.communication.level == EVENT_LEVEL_CRITICAL &&
               rules.communication.cooldown_s == 0u);
    TEST_CHECK(rules.invalid_clear_s == 30u);
    TEST_CHECK(rules.no_data_gap_factor == 5u && rules.no_data_min_gap_s == 10u);
    TEST_CHECK(!rules.service_enabled && rules.enabled);

    /* critical = none removes the critical threshold. */
    TEST_CHECK(rules_parse_text(&rules, "[threshold temperature_high]\ncritical = none\n",
                                error, sizeof(error)) == 0);
    TEST_CHECK(!find_threshold("temperature_high")->has_critical);

    /* Empty text = default values. */
    TEST_CHECK(rules_parse_text(&rules, "", error, sizeof(error)) == 0);
    TEST_CHECK(memcmp(&rules, &defaults, sizeof(rules)) == 0);
}

static void test_errors(void)
{
    expect_error("[threshold temperature_high]\nwarnign = 60\n", "line 2: unknown key 'warnign'");
    expect_error("[threshold temperature_high]\nwarning = 6O\n", "line 2: warning: expected a number");
    expect_error("[threshold temperature_high]\nwarning = 60\nwarning = 61\n",
                 "line 3: key 'warning' appears twice");
    expect_error("[no_data]\n[no_data]\n", "line 2: section [no_data] appears twice");
    expect_error("[threshold x]\nparameter = temperature_c\n", "line 1: [threshold x]: missing 'warning'");
    expect_error("[threshold x]\nwarning = 3\n[general]\n", "line 1: [threshold x]: missing 'parameter'");
    expect_error("[threshold temperature_high]\ncritical = 60\n",
                 "critical (60) must be above warning (70)");
    expect_error("[threshold voltage_12v_low]\ncritical = 11.5\n",
                 "critical (11.5) must be below warning (11.4)");
    expect_error("[threshold temperature_high]\nhysteresis = 20\n",
                 "hysteresis (20) must be smaller");
    expect_error("[threshold temperature_high]\nhysteresis = -1\n", "must not be negative");
    expect_error("[threshold t]\nparameter = temp\n", "unknown parameter 'temp'");
    expect_error("[threshold t]\ndirection = up\n", "direction: expected above or below");
    expect_error("[threshold Temp]\n", "invalid rule name 'Temp'");
    expect_error("[threshold]\n", "needs a rule name");
    expect_error("[general extra]\n", "does not take a name");
    expect_error("[alarms]\n", "unknown section [alarms]");
    expect_error("enabled = yes\n", "line 1: key 'enabled' outside of a section");
    expect_error("[general]\nenabled = maybe\n", "expected yes or no");
    expect_error("[general]\nenabled\n", "expected 'key = value'");
    expect_error("[general\n", "malformed section header");
    expect_error("[statistical temperature_jump]\nk = 0.5\n", "k: expected 1..100");
    expect_error("[statistical temperature_jump]\nwindow = 10\n", "window: expected a whole number 60..3600");
    expect_error("[statistical temperature_jump]\nlevel = alarm\n",
                 "level: expected info, warning or critical");
    expect_error("[statistical temperature_jump]\nmin_delta = -1\n", "min_delta: must not be negative");
    expect_error("[statistical temperature_high]\n", "already used by a threshold rule");
    expect_error("[threshold temperature_jump]\n", "already used by a statistical rule");
    expect_error("[threshold temperature_high]\nmin_duration = -5\n", "expected a whole number 0..3600");
    expect_error("[no_data]\ngap_factor = 1\n", "gap_factor: expected a whole number 2..100");
}

static void test_files(void)
{
    char path[] = "/tmp/psud-test-rules-XXXXXX";
    FILE *file;
    int descriptor;
    char *text;
    char *uncommented;
    long length;
    size_t in;
    size_t out;
    bool line_start = true;

    TEST_CHECK(rules_load_file(&rules, "/nonexistent/rules.conf", error,
                               sizeof(error)) == RULES_FILE_MISSING);
    TEST_CHECK(memcmp(&rules, &defaults, sizeof(rules)) == 0);

    descriptor = mkstemp(path);
    TEST_CHECK(descriptor >= 0);
    file = fdopen(descriptor, "w");
    TEST_CHECK(file != NULL);
    (void)fputs("[threshold temperature_high]\nwarning = abc\n", file);
    TEST_CHECK(fclose(file) == 0);
    TEST_CHECK(rules_load_file(&rules, path, error, sizeof(error)) == RULES_INVALID);
    TEST_CHECK(strstr(error, "line 2") != NULL);
    TEST_CHECK(memcmp(&rules, &defaults, sizeof(rules)) == 0);

    /* The shipped config/rules.conf (comments only) = default values. */
    TEST_CHECK(rules_load_file(&rules, "../config/rules.conf", error,
                               sizeof(error)) == RULES_LOADED);
    TEST_CHECK(memcmp(&rules, &defaults, sizeof(rules)) == 0);

    /* With all sections and keys uncommented the file is valid too
     * (the documented examples are consistent with the parser). */
    file = fopen("../config/rules.conf", "rb");
    TEST_CHECK(file != NULL);
    TEST_CHECK(fseek(file, 0, SEEK_END) == 0);
    length = ftell(file);
    TEST_CHECK(length > 0);
    rewind(file);
    text = calloc((size_t)length + 1u, 1u);
    uncommented = calloc((size_t)length + 1u, 1u);
    TEST_CHECK(text != NULL && uncommented != NULL);
    TEST_CHECK(fread(text, 1u, (size_t)length, file) == (size_t)length);
    (void)fclose(file);
    for (in = 0u, out = 0u; in < (size_t)length; ++in) {
        if (line_start && text[in] == '#' &&
            (text[in + 1] == '[' || (text[in + 1] >= 'a' && text[in + 1] <= 'z'))) {
            line_start = false;
            continue;
        }
        line_start = text[in] == '\n';
        uncommented[out++] = text[in];
    }
    TEST_CHECK(rules_parse_text(&rules, uncommented, error, sizeof(error)) == 0);
    TEST_CHECK(find_threshold("voltage_5v_low")->enabled);
    TEST_CHECK(find_threshold("power_sustained") != NULL);
    TEST_CHECK(find_threshold("temperature_high")->warning == 70.0);
    free(text);
    free(uncommented);
    (void)unlink(path);
}

int main(void)
{
    test_defaults();
    test_valid_texts();
    test_errors();
    test_files();
    (void)printf("test_rules: OK\n");
    return 0;
}
