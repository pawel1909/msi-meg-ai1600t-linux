#ifndef PSUD_DB_MIGRATE_H
#define PSUD_DB_MIGRATE_H

/*
 * SQLite schema migrations. Strictly additive, numbered with
 * PRAGMA user_version. The telemetry table is never rewritten.
 *
 *   0 -> 1: telemetry.quality INTEGER NOT NULL DEFAULT 0 (ALTER TABLE ADD
 *          COLUMN: no data rewrite), tables psud_meta and raw_frames.
 *   1 -> 2: diagnostics table with /api/v1/diagnostics reports.
 *   2 -> 3: agg_minute and agg_hour tables (min/sum/max aggregates).
 *          Created empty; psud fills them in the background in batches
 *          (aggregate.h), progress marker in psud_meta.agg_upto_id. Existing
 *          tables and data unchanged.
 *   3 -> 4: events table (events and anomalies, db_events.h)
 *          with indexes by start and by active events. Existing tables
 *          and data unchanged; an older psud ignores the new table.
 *   4 -> 5: sessions table (measurement sessions: profile, name,
 *          note, start, stop, data source, client) with an index by
 *          start and a partial unique index that allows at most
 *          one active session (stop_utc IS NULL). Metadata only;
 *          existing tables and data unchanged, an older psud ignores the table.
 */

#include <sqlite3.h>
#include <stddef.h>

#define DB_SCHEMA_VERSION 5

int db_migrate(sqlite3 *connection, char *error_buffer, size_t error_size);
int db_schema_version(sqlite3 *connection, int *out_version);
/* 1 when the table has the column; 0 when not; -1 on error. */
int db_column_exists(sqlite3 *connection, const char *table,
                     const char *column);

#endif
