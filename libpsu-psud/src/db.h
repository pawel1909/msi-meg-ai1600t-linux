#ifndef PSUD_DB_H
#define PSUD_DB_H

#include "capture.h"
#include "db_events.h"
#include "db_retention.h"
#include "psu.h"
#include "ring.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct psu_db psu_db_t;

int db_open(psu_db_t **out_db, const char *database_path,
            unsigned int maximum_gap_seconds,
            char *error_buffer, size_t error_buffer_size);
/* data_source is "hardware" or "simulated". A database marked with
 * one source refuses to work with the other (simulation never mixes with
 * real data). db_open() = db_open_ex(..., "hardware", ...). */
int db_open_ex(psu_db_t **out_db, const char *database_path,
               unsigned int maximum_gap_seconds, const char *data_source,
               char *error_buffer, size_t error_buffer_size);
/* Compatibility with 1.2.0: writes samples without quality flags (quality = 0). */
int db_insert_ring(psu_db_t *db, const psu_telemetry_t *records,
                   size_t capacity, size_t head, size_t count);
/* Writes samples with quality flags. Samples with a hard flag
 * (PSU_QUALITY_HARD_MASK) are stored but do not count towards energy. */
int db_insert_samples(psu_db_t *db, const psud_sample_t *records,
                      size_t capacity, size_t head, size_t count);
int db_insert_raw_frames(psu_db_t *db, const capture_record_t *records,
                         size_t count);
/* Report from /api/v1/diagnostics (diagnostics table, schema v2). */
int db_insert_diagnostic(psu_db_t *db, int64_t timestamp_utc,
                         const char *overall, const char *report_json);
/*
 * Aggregates and retention (main psud thread, the only database writer).
 * db_insert_samples() aggregates the written batch in the same transaction;
 * db_aggregate_step() processes outstanding rows (backfill of existing
 * history after migration v3), at most max_rows at a time.
 */
int db_aggregate_step(psu_db_t *db, int64_t max_rows, int64_t *processed,
                      bool *more);
int db_aggregate_status(psu_db_t *db, int64_t *upto_id, int64_t *max_id);
/* Last aggregation error or NULL. */
const char *db_aggregate_error(const psu_db_t *db);
int db_retention_step(psu_db_t *db, const retention_config_t *config,
                      int64_t now_utc, int64_t max_rows,
                      retention_counts_t *deleted, bool *more);
int db_vacuum_step(psu_db_t *db, bool *more);
/* Events (db_events.h). */
int db_events_prepare(psu_db_t *db, int64_t now_utc, events_startup_t *out);
int db_events_write(psu_db_t *db, const event_record_t *records, size_t count);
const char *db_error(const psu_db_t *db);
void db_close(psu_db_t *db);

#endif
