#ifndef PSUD_EVENTS_H
#define PSUD_EVENTS_H

/*
 * Event and anomaly engine. Runs in the main psud thread, without
 * SQLite and without a clock: every call receives UTC time in ms, so tests
 * replay arbitrary scenarios (even 24 h) in a fraction of a second.
 *
 * Types (causes are kept separate):
 *   threshold        threshold exceeded, with hysteresis and minimum duration;
 *   statistical      unusual change: |x - median(window)| > max(k*MAD, min_delta)
 *                    for >= min_samples consecutive samples;
 *   communication    USB communication error (timeout, bad frame, NAK, missing
 *                    device); one event per episode;
 *   invalid_reading  sample rejected by validation (hard flag
 *                    PSU_QUALITY_HARD_MASK);
 *   no_data          data gap > gap_factor x interval (at least min_gap);
 *   service          psud start/stop, previous run not closed cleanly.
 *
 * Deduplication: every rule has at most one active event. A recurrence
 * within `cooldown` of the end resumes the same event
 * (occurrences + 1) instead of creating a series.
 *
 * Storage: the engine does not write to the database. Changes go to a queue
 * (opening, closing, level change - immediately; new peak and counters -
 * with the periodic flush). psud takes them with events_take(), writes them
 * and confirms with events_commit(); on a write error they stay queued.
 * The engine assigns ids (next_id from the database at start), because psud
 * is the only database writer.
 */

#include "rules.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    EVENT_THRESHOLD = 0,
    EVENT_STATISTICAL,
    EVENT_COMMUNICATION,
    EVENT_INVALID_READING,
    EVENT_NO_DATA,
    EVENT_SERVICE,
    EVENT_TYPE_COUNT
} event_type_t;

#define EVENT_DESCRIPTION_SIZE 200
#define EVENT_PARAMETER_SIZE 24
/* Most changes waiting to be written; overflow drops the oldest. */
#define EVENTS_OUTBOX_CAPACITY 256u
/* Capacity of a statistical rule's median window (samples). */
#define EVENTS_WINDOW_CAPACITY 4096u

typedef struct {
    int64_t id;
    event_type_t type;
    event_level_t level;               /* highest level reached */
    char rule[RULES_NAME_SIZE];
    char parameter[EVENT_PARAMETER_SIZE]; /* "" = none */
    int64_t start_utc;
    int64_t end_utc;                   /* valid when !active */
    bool active;
    bool has_value;
    double value;
    bool has_threshold;
    double threshold;
    int64_t occurrences;
    char description[EVENT_DESCRIPTION_SIZE];
    int64_t updated_utc;
} event_record_t;

typedef struct events_engine events_engine_t;

const char *event_type_name(event_type_t type);
/* -1 when the name is unknown. */
int event_type_from_name(const char *name);

/* now_ms: start time (from which the data gap is measured). */
int events_create(events_engine_t **out, const rules_config_t *rules,
                  unsigned int sample_ms, int64_t next_id, int64_t now_ms);
void events_destroy(events_engine_t *engine);

/* A correctly received sample (also one with a quality flag). */
void events_sample(events_engine_t *engine, int64_t now_ms,
                   const psu_telemetry_t *telemetry, uint32_t quality);
/* A failed read or a failed device open. */
void events_read_error(events_engine_t *engine, int64_t now_ms,
                       const char *error_name);
/* Called on every tick: detects a data gap and the end of a bad reading
 * episode. */
void events_tick(events_engine_t *engine, int64_t now_ms);
/* Service event (start = end). */
void events_service(events_engine_t *engine, int64_t at_ms, const char *rule,
                    event_level_t level, const char *description);
/* A closed data gap from before the start (psud was not running). */
void events_offline_gap(events_engine_t *engine, int64_t start_ms, int64_t end_ms,
                        const char *description);
/* Closes all active events (psud stopping). */
void events_shutdown(events_engine_t *engine, int64_t now_ms);

/* Takes changes to be written (include_minor: also peak values
 * and counters of active events). Returns the number of records in out. */
size_t events_take(events_engine_t *engine, event_record_t *out, size_t capacity,
                   bool include_minor);
/* Confirms that the first count records of the last events_take were written. */
void events_commit(events_engine_t *engine, size_t count);
/* Number of changes waiting to be written. */
size_t events_pending(const events_engine_t *engine);
/* Number of active events (by level when level >= 0; -1 = all). */
size_t events_active_count(const events_engine_t *engine, int level);
/* Number of changes dropped from an overflowing queue. */
uint64_t events_dropped(const events_engine_t *engine);

#endif
