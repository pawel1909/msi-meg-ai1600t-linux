/*
 * Event and anomaly engine. Behaviour is described in events.h and
 * docs/EVENTS_AND_ANOMALIES.md. Descriptions use neutral wording:
 * "threshold exceeded", "reading anomaly", never "failure".
 */
#define _POSIX_C_SOURCE 200809L

#include "events.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* MAD scale for a normal distribution (MAD*1.4826 ~ standard deviation). */
#define MAD_SCALE 1.4826
/* Fewest samples in the window needed to compute a median. */
#define WINDOW_MIN_SAMPLES 30u

typedef struct {
    event_record_t rec;
    bool has_event;     /* rec describes an event (active or finished) */
    bool minor_dirty;   /* change to be written periodically */
    int64_t closed_ms;  /* end time, for the cooldown */
} slot_t;

typedef enum {
    TH_IDLE = 0,
    TH_PENDING,
    TH_ACTIVE,
    TH_CLEARING
} threshold_phase_t;

typedef struct {
    threshold_rule_t rule;
    slot_t slot;
    threshold_phase_t phase;
    int64_t pending_since;
    int64_t critical_since;  /* -1 = not beyond the critical threshold */
    int64_t clear_since;
} threshold_state_t;

typedef struct {
    int64_t ms;
    double value;
} window_sample_t;

typedef struct {
    statistical_rule_t rule;
    slot_t slot;
    window_sample_t *window;
    size_t head;            /* najstarszy element */
    size_t count;
    bool baseline_valid;
    double median;
    double mad;             /* already scaled (*1.4826) */
    int64_t baseline_ms;
    unsigned int out_run;
    unsigned int in_run;
    int64_t out_since;
    int64_t in_since;
    double worst_value;
    double worst_deviation;
    double worst_limit;
    double worst_median;
} statistical_state_t;

struct events_engine {
    rules_config_t rules;
    unsigned int sample_ms;
    int64_t next_id;
    int64_t gap_ms;
    threshold_state_t threshold[RULES_MAX_THRESHOLD];
    size_t threshold_count;
    statistical_state_t statistical[RULES_MAX_STATISTICAL];
    size_t statistical_count;
    slot_t communication;
    char last_error[48];
    slot_t invalid;
    int64_t last_invalid_ms;
    uint32_t invalid_fields;
    slot_t no_data;
    int64_t last_data_ms;
    event_record_t outbox[EVENTS_OUTBOX_CAPACITY];
    size_t outbox_count;
    size_t taken;
    uint64_t dropped;
    double *scratch;
};

static const char *const type_names[EVENT_TYPE_COUNT] = {
    "threshold", "statistical", "communication", "invalid_reading", "no_data",
    "service"
};

const char *event_type_name(event_type_t type)
{
    return (int)type >= 0 && type < EVENT_TYPE_COUNT ? type_names[type] : "unknown";
}

int event_type_from_name(const char *name)
{
    int index;

    for (index = 0; index < EVENT_TYPE_COUNT; ++index) {
        if (name != NULL && strcmp(name, type_names[index]) == 0) {
            return index;
        }
    }
    return -1;
}

/* vsnprintf instead of snprintf: truncating a long description is fine
 * and must not break a -Werror build (format-truncation). */
static void format_text(char *buffer, size_t size, const char *format, ...)
    __attribute__((format(printf, 3, 4)));

static void format_text(char *buffer, size_t size, const char *format, ...)
{
    va_list arguments;

    va_start(arguments, format);
    (void)vsnprintf(buffer, size, format, arguments);
    va_end(arguments);
}

static int64_t to_seconds(int64_t ms)
{
    return ms >= 0 ? ms / 1000 : -((-ms + 999) / 1000);
}

/* ------------------------------------------------------------------ */
/* Kolejka zapisu                                                      */
/* ------------------------------------------------------------------ */

static void outbox_put(events_engine_t *engine, const event_record_t *record)
{
    size_t index;

    engine->taken = 0u;
    for (index = 0u; index < engine->outbox_count; ++index) {
        if (engine->outbox[index].id == record->id) {
            engine->outbox[index] = *record;
            return;
        }
    }
    if (engine->outbox_count == EVENTS_OUTBOX_CAPACITY) {
        memmove(&engine->outbox[0], &engine->outbox[1],
                (EVENTS_OUTBOX_CAPACITY - 1u) * sizeof(engine->outbox[0]));
        --engine->outbox_count;
        ++engine->dropped;
    }
    engine->outbox[engine->outbox_count++] = *record;
}

static void slot_major(events_engine_t *engine, slot_t *slot, int64_t now_ms)
{
    slot->rec.updated_utc = to_seconds(now_ms);
    slot->minor_dirty = false;
    outbox_put(engine, &slot->rec);
}

static void slot_minor(slot_t *slot, int64_t now_ms)
{
    slot->rec.updated_utc = to_seconds(now_ms);
    slot->minor_dirty = true;
}

/*
 * Opens an event or resumes a finished one if the new start falls within
 * cooldown of its end (deduplication). Returns true when resumed.
 */
static bool slot_open(events_engine_t *engine, slot_t *slot, int64_t start_ms,
                      event_type_t type, const char *rule, const char *parameter,
                      event_level_t level, unsigned int cooldown_s)
{
    if (slot->has_event && !slot->rec.active && cooldown_s > 0u &&
        start_ms - slot->closed_ms <= (int64_t)cooldown_s * 1000) {
        slot->rec.active = true;
        slot->rec.end_utc = 0;
        ++slot->rec.occurrences;
        if (level > slot->rec.level) {
            slot->rec.level = level;
        }
        return true;
    }
    memset(&slot->rec, 0, sizeof(slot->rec));
    slot->rec.id = engine->next_id++;
    slot->rec.type = type;
    slot->rec.level = level;
    format_text(slot->rec.rule, sizeof(slot->rec.rule), "%s", rule);
    format_text(slot->rec.parameter, sizeof(slot->rec.parameter), "%s",
                   parameter != NULL ? parameter : "");
    slot->rec.start_utc = to_seconds(start_ms);
    slot->rec.active = true;
    slot->rec.occurrences = 1;
    slot->has_event = true;
    return false;
}

static void slot_close(slot_t *slot, int64_t end_ms)
{
    int64_t end = to_seconds(end_ms);

    slot->rec.active = false;
    slot->rec.end_utc = end < slot->rec.start_utc ? slot->rec.start_utc : end;
    slot->closed_ms = end_ms;
}

/* ------------------------------------------------------------------ */
/* Opisy                                                               */
/* ------------------------------------------------------------------ */

static void describe_threshold(threshold_state_t *state)
{
    const threshold_rule_t *rule = &state->rule;
    event_record_t *rec = &state->slot.rec;
    const char *unit = rule_parameter_unit(rule->parameter);

    format_text(rec->description, sizeof(rec->description),
                   "Threshold exceeded: %s %s %g %s (%s) for at least %u s; "
                   "%s %g %s",
                   rule_parameter_name(rule->parameter),
                   rule->above ? "above" : "below", rec->threshold, unit,
                   event_level_name(rec->level), rule->min_duration_s,
                   rule->above ? "peak" : "lowest", rec->value, unit);
}

static void describe_statistical(statistical_state_t *state)
{
    const statistical_rule_t *rule = &state->rule;
    event_record_t *rec = &state->slot.rec;
    const char *unit = rule_parameter_unit(rule->parameter);

    format_text(rec->description, sizeof(rec->description),
                   "Unusual change: %s %.4g %s differs by %.3g %s from the %u s "
                   "median %.4g %s (limit %.3g %s)",
                   rule_parameter_name(rule->parameter), state->worst_value, unit,
                   state->worst_deviation, unit, rule->window_s,
                   state->worst_median, unit, state->worst_limit, unit);
}

static void describe_communication(events_engine_t *engine)
{
    event_record_t *rec = &engine->communication.rec;

    format_text(rec->description, sizeof(rec->description),
                   "Communication error with the PSU (USB): %.0f failed "
                   "attempt(s), last error: %s", rec->value, engine->last_error);
}

static void describe_invalid(events_engine_t *engine)
{
    event_record_t *rec = &engine->invalid.rec;
    char fields[120];
    size_t used = 0u;
    int parameter;

    fields[0] = '\0';
    for (parameter = 0; parameter < RULE_PARAM_COUNT; ++parameter) {
        if ((engine->invalid_fields & rule_parameter_field(parameter)) != 0u) {
            int written = snprintf(fields + used, sizeof(fields) - used, "%s%s",
                                   used > 0u ? ", " : "",
                                   rule_parameter_name(parameter));

            if (written < 0 || (size_t)written >= sizeof(fields) - used) {
                break;
            }
            used += (size_t)written;
        }
    }
    format_text(rec->description, sizeof(rec->description),
                   "Reading anomaly: %.0f sample(s) rejected by validation "
                   "(physically impossible or non-finite value; fields: %s)",
                   rec->value, used > 0u ? fields : "unknown");
}

static void describe_no_data(events_engine_t *engine)
{
    event_record_t *rec = &engine->no_data.rec;

    format_text(rec->description, sizeof(rec->description),
                   "No data from the PSU for %.0f s (expected a sample every %u ms)",
                   rec->value, engine->sample_ms);
}

/* ------------------------------------------------------------------ */
/* Tworzenie                                                           */
/* ------------------------------------------------------------------ */

int events_create(events_engine_t **out, const rules_config_t *rules,
                  unsigned int sample_ms, int64_t next_id, int64_t now_ms)
{
    events_engine_t *engine;
    size_t index;
    int64_t gap;

    if (out == NULL || rules == NULL || sample_ms == 0u) {
        return -1;
    }
    *out = NULL;
    engine = calloc(1u, sizeof(*engine));
    if (engine == NULL) {
        return -1;
    }
    engine->rules = *rules;
    engine->sample_ms = sample_ms;
    engine->next_id = next_id > 0 ? next_id : 1;
    gap = (int64_t)rules->no_data_gap_factor * (int64_t)sample_ms;
    if (gap < (int64_t)rules->no_data_min_gap_s * 1000) {
        gap = (int64_t)rules->no_data_min_gap_s * 1000;
    }
    engine->gap_ms = gap;
    engine->last_data_ms = now_ms;
    format_text(engine->last_error, sizeof(engine->last_error), "none");
    for (index = 0u; index < rules->threshold_count; ++index) {
        if (rules->threshold[index].enabled) {
            threshold_state_t *state = &engine->threshold[engine->threshold_count++];

            state->rule = rules->threshold[index];
            state->critical_since = -1;
        }
    }
    for (index = 0u; index < rules->statistical_count; ++index) {
        if (rules->statistical[index].enabled) {
            statistical_state_t *state =
                &engine->statistical[engine->statistical_count++];

            state->rule = rules->statistical[index];
            state->window = calloc(EVENTS_WINDOW_CAPACITY, sizeof(*state->window));
            if (state->window == NULL) {
                events_destroy(engine);
                return -1;
            }
        }
    }
    if (engine->statistical_count > 0u) {
        engine->scratch = calloc(EVENTS_WINDOW_CAPACITY, sizeof(*engine->scratch));
        if (engine->scratch == NULL) {
            events_destroy(engine);
            return -1;
        }
    }
    *out = engine;
    return 0;
}

void events_destroy(events_engine_t *engine)
{
    size_t index;

    if (engine == NULL) {
        return;
    }
    for (index = 0u; index < engine->statistical_count; ++index) {
        free(engine->statistical[index].window);
    }
    free(engine->scratch);
    free(engine);
}

/* ------------------------------------------------------------------ */
/* Progi                                                               */
/* ------------------------------------------------------------------ */

static bool beyond(const threshold_rule_t *rule, double value, double limit)
{
    return rule->above ? value >= limit : value <= limit;
}

/* The value left the hysteresis zone (on the safe side of the threshold). */
static bool cleared(const threshold_rule_t *rule, double value, double limit)
{
    return rule->above ? value < limit - rule->hysteresis :
                         value > limit + rule->hysteresis;
}

static void evaluate_threshold(events_engine_t *engine, threshold_state_t *state,
                               int64_t now_ms, double value)
{
    const threshold_rule_t *rule = &state->rule;
    slot_t *slot = &state->slot;
    int64_t min_ms = (int64_t)rule->min_duration_s * 1000;

    /* Tracks the critical threshold (with the same hysteresis). */
    if (rule->has_critical) {
        if (beyond(rule, value, rule->critical)) {
            if (state->critical_since < 0) {
                state->critical_since = now_ms;
            }
        } else if (cleared(rule, value, rule->critical)) {
            state->critical_since = -1;
        }
    }

    if (state->phase == TH_IDLE) {
        if (!beyond(rule, value, rule->warning)) {
            return;
        }
        state->phase = TH_PENDING;
        state->pending_since = now_ms;
    }
    if (state->phase == TH_PENDING) {
        if (cleared(rule, value, rule->warning)) {
            state->phase = TH_IDLE;
            return;
        }
        /* Opening: the condition holds for min_duration (the hysteresis zone does
         * not reset the countdown) and the current value is beyond the threshold. */
        if (now_ms - state->pending_since < min_ms ||
            !beyond(rule, value, rule->warning)) {
            return;
        }
        (void)slot_open(engine, slot, state->pending_since, EVENT_THRESHOLD,
                        rule->name, rule_parameter_name(rule->parameter),
                        EVENT_LEVEL_WARNING, rule->cooldown_s);
        if (slot->rec.occurrences == 1 || !slot->rec.has_value ||
            (rule->above ? value > slot->rec.value : value < slot->rec.value)) {
            slot->rec.value = value;
        }
        slot->rec.has_value = true;
        if (!slot->rec.has_threshold || slot->rec.level == EVENT_LEVEL_WARNING) {
            slot->rec.threshold = rule->warning;
        }
        slot->rec.has_threshold = true;
        state->phase = TH_ACTIVE;
        describe_threshold(state);
        slot_major(engine, slot, now_ms);
    }

    /* TH_ACTIVE or TH_CLEARING. */
    if (rule->above ? value > slot->rec.value : value < slot->rec.value) {
        slot->rec.value = value;
        describe_threshold(state);
        slot_minor(slot, now_ms);
    }
    if (rule->has_critical && slot->rec.level < EVENT_LEVEL_CRITICAL &&
        state->critical_since >= 0 && now_ms - state->critical_since >= min_ms &&
        beyond(rule, value, rule->critical)) {
        slot->rec.level = EVENT_LEVEL_CRITICAL;
        slot->rec.threshold = rule->critical;
        describe_threshold(state);
        slot_major(engine, slot, now_ms);
    }
    if (cleared(rule, value, rule->warning)) {
        if (state->phase == TH_ACTIVE) {
            state->phase = TH_CLEARING;
            state->clear_since = now_ms;
        }
        if (now_ms - state->clear_since >= min_ms) {
            slot_close(slot, state->clear_since);
            describe_threshold(state);
            slot_major(engine, slot, now_ms);
            state->phase = TH_IDLE;
            state->critical_since = -1;
        }
    } else {
        state->phase = TH_ACTIVE;
    }
}

/* ------------------------------------------------------------------ */
/* Unusual changes (median and MAD) */
/* ------------------------------------------------------------------ */

static void swap_double(double *a, double *b)
{
    double t = *a;

    *a = *b;
    *b = t;
}

/* k-th smallest element (Wirth's algorithm, O(n) on average); reorders
 * so that elements [0, k) are <= values[k]. */
static double select_kth(double *values, size_t count, size_t k)
{
    long left = 0;
    long right = (long)count - 1;
    long target = (long)k;

    while (left < right) {
        double pivot = values[target];
        long i = left;
        long j = right;

        do {
            while (values[i] < pivot) {
                ++i;
            }
            while (pivot < values[j]) {
                --j;
            }
            if (i <= j) {
                swap_double(&values[i], &values[j]);
                ++i;
                --j;
            }
        } while (i <= j);
        if (j < target) {
            left = i;
        }
        if (target < i) {
            right = j;
        }
    }
    return values[target];
}

/* Median (for an even count: mean of the two middle values). */
static double median_of(double *values, size_t count)
{
    double upper = select_kth(values, count, count / 2u);

    if (count % 2u == 1u) {
        return upper;
    }
    {
        double lower = values[0];
        size_t index;

        /* After quickselect elements [0, count/2) are <= upper; the largest of
         * them is the lower middle value. */
        for (index = 1u; index < count / 2u; ++index) {
            if (values[index] > lower) {
                lower = values[index];
            }
        }
        return (lower + upper) / 2.0;
    }
}

static void window_push(statistical_state_t *state, int64_t now_ms, double value)
{
    int64_t window_ms = (int64_t)state->rule.window_s * 1000;
    size_t tail;

    while (state->count > 0u &&
           state->window[state->head].ms < now_ms - window_ms) {
        state->head = (state->head + 1u) % EVENTS_WINDOW_CAPACITY;
        --state->count;
    }
    if (state->count == EVENTS_WINDOW_CAPACITY) {
        state->head = (state->head + 1u) % EVENTS_WINDOW_CAPACITY;
        --state->count;
    }
    tail = (state->head + state->count) % EVENTS_WINDOW_CAPACITY;
    state->window[tail].ms = now_ms;
    state->window[tail].value = value;
    ++state->count;
}

static void update_baseline(events_engine_t *engine, statistical_state_t *state,
                            int64_t now_ms)
{
    int64_t window_ms = (int64_t)state->rule.window_s * 1000;
    int64_t refresh_ms = window_ms / 60 > 1000 ? window_ms / 60 : 1000;
    size_t index;
    double median;

    if (state->baseline_valid && now_ms - state->baseline_ms < refresh_ms) {
        return;
    }
    state->baseline_ms = now_ms;
    /* Warm-up: the window must cover at least half of its length. */
    if (state->count < WINDOW_MIN_SAMPLES ||
        now_ms - state->window[state->head].ms < window_ms / 2) {
        state->baseline_valid = false;
        return;
    }
    for (index = 0u; index < state->count; ++index) {
        engine->scratch[index] =
            state->window[(state->head + index) % EVENTS_WINDOW_CAPACITY].value;
    }
    median = median_of(engine->scratch, state->count);
    for (index = 0u; index < state->count; ++index) {
        engine->scratch[index] = fabs(
            state->window[(state->head + index) % EVENTS_WINDOW_CAPACITY].value - median);
    }
    state->median = median;
    state->mad = median_of(engine->scratch, state->count) * MAD_SCALE;
    state->baseline_valid = true;
}

static void evaluate_statistical(events_engine_t *engine, statistical_state_t *state,
                                 int64_t now_ms, double value)
{
    const statistical_rule_t *rule = &state->rule;
    slot_t *slot = &state->slot;
    double deviation;
    double limit;
    bool outside;

    window_push(state, now_ms, value);
    update_baseline(engine, state, now_ms);
    if (!state->baseline_valid) {
        return;
    }
    deviation = fabs(value - state->median);
    limit = rule->k * state->mad;
    if (limit < rule->min_delta) {
        limit = rule->min_delta;
    }
    outside = deviation > limit;

    if (!slot->has_event || !slot->rec.active) {
        if (!outside) {
            state->out_run = 0u;
            return;
        }
        if (state->out_run == 0u) {
            state->out_since = now_ms;
            state->worst_deviation = -1.0;
        }
        ++state->out_run;
        if (deviation > state->worst_deviation) {
            state->worst_deviation = deviation;
            state->worst_value = value;
            state->worst_limit = limit;
            state->worst_median = state->median;
        }
        if (state->out_run < rule->min_samples) {
            return;
        }
        (void)slot_open(engine, slot, state->out_since, EVENT_STATISTICAL, rule->name,
                        rule_parameter_name(rule->parameter), rule->level,
                        rule->cooldown_s);
        slot->rec.has_value = true;
        slot->rec.value = state->worst_value;
        slot->rec.has_threshold = true;
        slot->rec.threshold = state->worst_median;
        state->in_run = 0u;
        describe_statistical(state);
        slot_major(engine, slot, now_ms);
        return;
    }
    if (outside) {
        state->in_run = 0u;
        if (deviation > state->worst_deviation) {
            state->worst_deviation = deviation;
            state->worst_value = value;
            state->worst_limit = limit;
            state->worst_median = state->median;
            slot->rec.value = value;
            slot->rec.threshold = state->median;
            describe_statistical(state);
            slot_minor(slot, now_ms);
        }
        return;
    }
    if (state->in_run == 0u) {
        state->in_since = now_ms;
    }
    ++state->in_run;
    if (state->in_run >= rule->min_samples) {
        slot_close(slot, state->in_since);
        describe_statistical(state);
        slot_major(engine, slot, now_ms);
        state->out_run = 0u;
        state->in_run = 0u;
    }
}

/* ------------------------------------------------------------------ */
/* Inputs */
/* ------------------------------------------------------------------ */

static void close_invalid_if_quiet(events_engine_t *engine, int64_t now_ms)
{
    slot_t *slot = &engine->invalid;

    if (slot->has_event && slot->rec.active &&
        now_ms - engine->last_invalid_ms >= (int64_t)engine->rules.invalid_clear_s * 1000) {
        slot_close(slot, engine->last_invalid_ms);
        describe_invalid(engine);
        slot_major(engine, slot, now_ms);
    }
}

void events_sample(events_engine_t *engine, int64_t now_ms,
                   const psu_telemetry_t *telemetry, uint32_t quality)
{
    uint32_t hard_fields;
    bool after_gap;
    size_t index;

    if (engine == NULL || telemetry == NULL || !engine->rules.enabled) {
        return;
    }
    after_gap = now_ms - engine->last_data_ms > engine->gap_ms;

    /* End of a data gap and of a communication error episode. */
    if (engine->no_data.has_event && engine->no_data.rec.active) {
        double gap = (double)(now_ms - engine->last_data_ms) / 1000.0;

        if (gap > engine->no_data.rec.value) {
            engine->no_data.rec.value = gap;
        }
        slot_close(&engine->no_data, now_ms);
        describe_no_data(engine);
        slot_major(engine, &engine->no_data, now_ms);
    }
    engine->last_data_ms = now_ms;
    if (engine->communication.has_event && engine->communication.rec.active) {
        slot_close(&engine->communication, now_ms);
        describe_communication(engine);
        slot_major(engine, &engine->communication, now_ms);
    }

    /* Sample rejected by validation: invalid_reading only. */
    hard_fields = (quality & PSU_QUALITY_HARD_MASK) != 0u ?
                  (quality >> PSU_QUALITY_FIELD_SHIFT) & 0x3ffu : 0u;
    if ((quality & PSU_QUALITY_HARD_MASK) != 0u) {
        if (engine->rules.invalid_reading.enabled) {
            slot_t *slot = &engine->invalid;

            engine->last_invalid_ms = now_ms;
            if (slot->has_event && slot->rec.active) {
                slot->rec.value += 1.0;
                engine->invalid_fields |= hard_fields;
                describe_invalid(engine);
                slot_minor(slot, now_ms);
            } else {
                bool reopened = slot_open(engine, slot, now_ms, EVENT_INVALID_READING,
                                          "invalid_reading", NULL,
                                          engine->rules.invalid_reading.level,
                                          engine->rules.invalid_reading.cooldown_s);

                if (!reopened) {
                    engine->invalid_fields = 0u;
                    slot->rec.value = 0.0;
                }
                slot->rec.has_value = true;
                slot->rec.value += 1.0;
                engine->invalid_fields |= hard_fields;
                describe_invalid(engine);
                slot_major(engine, slot, now_ms);
            }
        }
    } else {
        close_invalid_if_quiet(engine, now_ms);
    }

    for (index = 0u; index < engine->threshold_count; ++index) {
        threshold_state_t *state = &engine->threshold[index];
        double value = rule_parameter_value(state->rule.parameter, telemetry);

        if (after_gap && state->phase == TH_PENDING) {
            /* The min_duration countdown does not include a data gap. */
            state->phase = TH_IDLE;
        }
        if (!isfinite(value) ||
            (hard_fields & rule_parameter_field(state->rule.parameter)) != 0u) {
            continue;
        }
        evaluate_threshold(engine, state, now_ms, value);
    }
    for (index = 0u; index < engine->statistical_count; ++index) {
        statistical_state_t *state = &engine->statistical[index];
        double value = rule_parameter_value(state->rule.parameter, telemetry);

        if (after_gap) {
            state->out_run = 0u;
        }
        if (!isfinite(value) ||
            (hard_fields & rule_parameter_field(state->rule.parameter)) != 0u) {
            continue;
        }
        evaluate_statistical(engine, state, now_ms, value);
    }
}

void events_read_error(events_engine_t *engine, int64_t now_ms,
                       const char *error_name)
{
    slot_t *slot;

    if (engine == NULL || !engine->rules.enabled ||
        !engine->rules.communication.enabled) {
        return;
    }
    slot = &engine->communication;
    format_text(engine->last_error, sizeof(engine->last_error), "%s",
                   error_name != NULL ? error_name : "unknown");
    if (slot->has_event && slot->rec.active) {
        slot->rec.value += 1.0;
        describe_communication(engine);
        slot_minor(slot, now_ms);
        return;
    }
    if (!slot_open(engine, slot, now_ms, EVENT_COMMUNICATION, "communication", NULL,
                   engine->rules.communication.level,
                   engine->rules.communication.cooldown_s)) {
        slot->rec.value = 0.0;
    }
    slot->rec.has_value = true;
    slot->rec.value += 1.0;
    describe_communication(engine);
    slot_major(engine, slot, now_ms);
}

void events_tick(events_engine_t *engine, int64_t now_ms)
{
    slot_t *slot;

    if (engine == NULL || !engine->rules.enabled) {
        return;
    }
    close_invalid_if_quiet(engine, now_ms);
    if (!engine->rules.no_data.enabled) {
        return;
    }
    slot = &engine->no_data;
    if (slot->has_event && slot->rec.active) {
        double gap = (double)(now_ms - engine->last_data_ms) / 1000.0;

        if (gap > slot->rec.value + 0.5) {
            slot->rec.value = floor(gap);
            describe_no_data(engine);
            slot_minor(slot, now_ms);
        }
        return;
    }
    if (now_ms - engine->last_data_ms <= engine->gap_ms) {
        return;
    }
    if (!slot_open(engine, slot, engine->last_data_ms, EVENT_NO_DATA, "no_data", NULL,
                   engine->rules.no_data.level, engine->rules.no_data.cooldown_s)) {
        slot->rec.value = 0.0;
    }
    slot->rec.has_value = true;
    if ((double)(now_ms - engine->last_data_ms) / 1000.0 > slot->rec.value) {
        slot->rec.value = floor((double)(now_ms - engine->last_data_ms) / 1000.0);
    }
    describe_no_data(engine);
    slot_major(engine, slot, now_ms);
}

static void put_instant(events_engine_t *engine, event_type_t type, int64_t start_ms,
                        int64_t end_ms, const char *rule, event_level_t level,
                        const char *description, bool has_value, double value)
{
    event_record_t record;

    memset(&record, 0, sizeof(record));
    record.id = engine->next_id++;
    record.type = type;
    record.level = level;
    format_text(record.rule, sizeof(record.rule), "%s", rule);
    record.start_utc = to_seconds(start_ms);
    record.end_utc = to_seconds(end_ms) < record.start_utc ? record.start_utc :
                     to_seconds(end_ms);
    record.active = false;
    record.has_value = has_value;
    record.value = value;
    record.occurrences = 1;
    format_text(record.description, sizeof(record.description), "%s",
                   description != NULL ? description : "");
    record.updated_utc = to_seconds(end_ms);
    outbox_put(engine, &record);
}

void events_service(events_engine_t *engine, int64_t at_ms, const char *rule,
                    event_level_t level, const char *description)
{
    if (engine == NULL || !engine->rules.enabled || !engine->rules.service_enabled ||
        rule == NULL) {
        return;
    }
    put_instant(engine, EVENT_SERVICE, at_ms, at_ms, rule, level, description,
                false, 0.0);
}

void events_offline_gap(events_engine_t *engine, int64_t start_ms, int64_t end_ms,
                        const char *description)
{
    if (engine == NULL || !engine->rules.enabled || !engine->rules.no_data.enabled ||
        end_ms - start_ms <= engine->gap_ms) {
        return;
    }
    put_instant(engine, EVENT_NO_DATA, start_ms, end_ms, "no_data", EVENT_LEVEL_INFO,
                description, true, floor((double)(end_ms - start_ms) / 1000.0));
}

static void shutdown_slot(events_engine_t *engine, slot_t *slot, int64_t now_ms)
{
    size_t length;

    if (!slot->has_event || !slot->rec.active) {
        return;
    }
    slot_close(slot, now_ms);
    length = strlen(slot->rec.description);
    format_text(slot->rec.description + length,
                   sizeof(slot->rec.description) - length, " [ended by psud stop]");
    slot_major(engine, slot, now_ms);
}

void events_shutdown(events_engine_t *engine, int64_t now_ms)
{
    size_t index;

    if (engine == NULL) {
        return;
    }
    for (index = 0u; index < engine->threshold_count; ++index) {
        shutdown_slot(engine, &engine->threshold[index].slot, now_ms);
        engine->threshold[index].phase = TH_IDLE;
    }
    for (index = 0u; index < engine->statistical_count; ++index) {
        shutdown_slot(engine, &engine->statistical[index].slot, now_ms);
    }
    shutdown_slot(engine, &engine->communication, now_ms);
    shutdown_slot(engine, &engine->invalid, now_ms);
    shutdown_slot(engine, &engine->no_data, now_ms);
}

/* ------------------------------------------------------------------ */
/* Zapis                                                               */
/* ------------------------------------------------------------------ */

static void flush_minor(events_engine_t *engine, slot_t *slot)
{
    if (slot->has_event && slot->minor_dirty) {
        slot->minor_dirty = false;
        outbox_put(engine, &slot->rec);
    }
}

size_t events_take(events_engine_t *engine, event_record_t *out, size_t capacity,
                   bool include_minor)
{
    size_t count;
    size_t index;

    if (engine == NULL || out == NULL) {
        return 0u;
    }
    if (include_minor) {
        for (index = 0u; index < engine->threshold_count; ++index) {
            flush_minor(engine, &engine->threshold[index].slot);
        }
        for (index = 0u; index < engine->statistical_count; ++index) {
            flush_minor(engine, &engine->statistical[index].slot);
        }
        flush_minor(engine, &engine->communication);
        flush_minor(engine, &engine->invalid);
        flush_minor(engine, &engine->no_data);
    }
    count = engine->outbox_count < capacity ? engine->outbox_count : capacity;
    memcpy(out, engine->outbox, count * sizeof(*out));
    engine->taken = count;
    return count;
}

void events_commit(events_engine_t *engine, size_t count)
{
    if (engine == NULL) {
        return;
    }
    if (count > engine->taken) {
        count = engine->taken;
    }
    if (count > 0u) {
        memmove(&engine->outbox[0], &engine->outbox[count],
                (engine->outbox_count - count) * sizeof(engine->outbox[0]));
        engine->outbox_count -= count;
    }
    engine->taken = 0u;
}

size_t events_pending(const events_engine_t *engine)
{
    return engine != NULL ? engine->outbox_count : 0u;
}

static size_t count_slot(const slot_t *slot, int level)
{
    return slot->has_event && slot->rec.active &&
           (level < 0 || (int)slot->rec.level == level) ? 1u : 0u;
}

size_t events_active_count(const events_engine_t *engine, int level)
{
    size_t total = 0u;
    size_t index;

    if (engine == NULL) {
        return 0u;
    }
    for (index = 0u; index < engine->threshold_count; ++index) {
        total += count_slot(&engine->threshold[index].slot, level);
    }
    for (index = 0u; index < engine->statistical_count; ++index) {
        total += count_slot(&engine->statistical[index].slot, level);
    }
    total += count_slot(&engine->communication, level);
    total += count_slot(&engine->invalid, level);
    total += count_slot(&engine->no_data, level);
    return total;
}

uint64_t events_dropped(const events_engine_t *engine)
{
    return engine != NULL ? engine->dropped : 0u;
}
