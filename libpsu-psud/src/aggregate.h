#ifndef PSUD_AGGREGATE_H
#define PSUD_AGGREGATE_H

/*
 * Minute and hour telemetry aggregates (schema v3).
 *
 * The agg_minute and agg_hour tables have one row per UTC time bucket
 * (bucket_start_utc = start of the minute/hour) and, for each of the 10
 * telemetry fields, three columns: <field>_min, <field>_sum, <field>_max. The
 * mean is <field>_sum / (sample_count - flagged_count). Sums (not means) let
 * consecutive batches of samples from the same bucket be added in any
 * order, so live writes and the background backfill of old data need
 * no coordination.
 *
 *   sample_count   all samples in the bucket;
 *   flagged_count  samples with a hard flag (PSU_QUALITY_HARD_MASK): counted,
 *                  but excluded from min/sum/max (as in energy);
 *   warning_count  samples with a warning (PSU_QUALITY_IMPLAUSIBLE).
 *
 * Progress is stored in the psud_meta.agg_upto_id marker: every telemetry
 * row with id <= marker is already in the aggregates. Each batch (rows with
 * id in (marker; new marker]) and the marker update share one transaction,
 * so an interruption (restart, power loss) neither duplicates nor loses
 * anything and work resumes from the marker.
 */

#include <sqlite3.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AGG_FIELD_COUNT 10
/* Rows processed in one background backfill batch (plan: 10,000). */
#define AGG_BACKFILL_CHUNK_ROWS 10000
/* Most rows aggregated inside the sample write transaction. */
#define AGG_FLUSH_MAX_ROWS 4096
#define AGG_MINUTE_SECONDS 60
#define AGG_HOUR_SECONDS 3600
#define AGG_META_KEY "agg_upto_id"

/* Field names as in the API (/telemetry/history) and telemetry columns. */
extern const char *const agg_field_names[AGG_FIELD_COUNT];

/* Field index by name or -1. */
int agg_field_index(const char *name, size_t length);

/* SQL creating the aggregate tables (migration v3). */
extern const char *const agg_schema_sql;

/* Progress marker (0 when missing). 0 = success. */
int agg_watermark(sqlite3 *connection, int64_t *upto_id);

/*
 * Aggregates at most max_rows consecutive telemetry rows above the marker
 * and moves the marker. Does NOT open a transaction: the caller must be in
 * one (BEGIN or SAVEPOINT) so the batch and the marker are atomic.
 * *processed = number of rows processed, *more = whether more remain.
 * Returns 0 or -1 (message in error_buffer).
 */
int agg_catch_up(sqlite3 *connection, int64_t max_rows, int64_t *processed,
                 bool *more, char *error_buffer, size_t error_size);

/* Largest id in telemetry (0 for an empty table). */
int agg_max_telemetry_id(sqlite3 *connection, int64_t *max_id);

#endif
