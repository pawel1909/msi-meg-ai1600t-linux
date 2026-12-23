#ifndef PSUD_DB_RETENTION_H
#define PSUD_DB_RETENTION_H

/*
 * Data retention. DISABLED by default: every limit of 0 means
 * "never delete", so without the options psud behaves like 1.2.0-1.4.0.
 *
 *   raw_days     raw samples (telemetry) older than N days; only rows
 *                already included in the aggregates are deleted (id <= agg_upto_id);
 *   minute_days  minute aggregates (agg_minute);
 *   hour_days    hour aggregates (agg_hour);
 *   debug_days   diagnostics reports and raw frames (raw_frames).
 *
 * The energy tables (energy_minute, energy_total) are never pruned.
 * Deletion runs in batches (each batch = a separate short transaction), so
 * it does not block sampling and may be interrupted at any moment.
 */

#include <sqlite3.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RETENTION_MAX_DAYS 36500u
#define RETENTION_CHUNK_ROWS 10000
/* Pages freed by one PRAGMA incremental_vacuum (4 KiB x 2048 = 8 MiB). */
#define RETENTION_VACUUM_PAGES 2048

typedef struct {
    unsigned int raw_days;
    unsigned int minute_days;
    unsigned int hour_days;
    unsigned int debug_days;
} retention_config_t;

typedef enum {
    RET_TELEMETRY = 0,
    RET_AGG_MINUTE,
    RET_AGG_HOUR,
    RET_DIAGNOSTICS,
    RET_RAW_FRAMES,
    RET_TABLE_COUNT
} retention_table_t;

typedef struct {
    int64_t rows[RET_TABLE_COUNT];
} retention_counts_t;

extern const char *const retention_table_names[RET_TABLE_COUNT];

/* true when any limit is set. */
bool retention_enabled(const retention_config_t *config);

/* Time limit for a table: rows with time < limit are to be deleted;
 * 0 = no retention for the table. */
int64_t retention_cutoff(const retention_config_t *config, retention_table_t table,
                         int64_t now_utc);

/*
 * Counts the rows retention would delete with the given configuration
 * (preview, changes nothing). agg_upto_id limits raw samples as in deletion.
 * For telemetry the result is an estimate from the id range (fast even with
 * tens of millions of rows), for the other tables it is exact.
 */
int retention_preview(sqlite3 *connection, const retention_config_t *config,
                      int64_t now_utc, retention_counts_t *out);

/*
 * Deletes at most max_rows rows (in total over all tables) in one
 * transaction. *more = there are still rows to delete.
 */
int retention_step(sqlite3 *connection, const retention_config_t *config,
                   int64_t now_utc, int64_t max_rows, retention_counts_t *deleted,
                   bool *more, char *error_buffer, size_t error_size);

/* PRAGMA auto_vacuum: 0 none, 1 full, 2 incremental; -1 on error. */
int retention_auto_vacuum_mode(sqlite3 *connection);

/* With auto_vacuum=INCREMENTAL frees up to `pages` free pages;
 * *more = free pages remain. Does nothing in the other modes. */
int retention_vacuum_step(sqlite3 *connection, int pages, bool *more);

#endif
