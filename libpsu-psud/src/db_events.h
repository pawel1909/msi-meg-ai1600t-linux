#ifndef PSUD_DB_EVENTS_H
#define PSUD_DB_EVENTS_H

/*
 * events table (schema v4): stores events from the engine (events.h)
 * and prepares them after psud starts. Written only by the main psud thread
 * (the only database writer); the API reads the table over a separate
 * read-only connection. Events are not subject to retention (never deleted).
 */

#include "events.h"

#include <sqlite3.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int64_t next_id;           /* MAX(id) + 1 */
    bool has_last_sample;
    int64_t last_sample_utc;   /* last stored sample (previous run) */
    bool previous_unclean;     /* the last service event is a start without a stop */
    int64_t stale_closed;      /* active events left by the previous run */
} events_startup_t;

/*
 * After start: determines next_id, the time of the last sample and whether
 * the previous run ended with a stop; closes events left active by an
 * interrupted run (end = last sample, but not earlier than the start).
 * A single transaction.
 */
int events_db_prepare(sqlite3 *connection, int64_t now_utc, events_startup_t *out,
                      char *error, size_t error_size);
/* Write (insert or update by id) in one transaction. The
 * acknowledged_utc field is not changed. */
int events_db_write(sqlite3 *connection, const event_record_t *records,
                    size_t count, char *error, size_t error_size);

#endif
