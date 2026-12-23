#ifndef PSUD_CAPTURE_H
#define PSUD_CAPTURE_H

/*
 * Raw frame capture (verification of the E0 frame layout).
 *
 * Stores the responses to commands psud sends anyway (FA 51 on connect,
 * 51 E0 for every sample). It sends no additional
 * commands. Off by default (--capture-raw-frames 0).
 *
 * The RAM buffer keeps the last N frames for /api/v1/debug/raw-frames.
 * All frames received while the option is on also go to the raw_frames table
 * (a separate queue, flushed with the sample buffer). API thread access is protected by a mutex.
 */

#include "json_out.h"
#include "psu.h"

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#define CAPTURE_MAX_FRAMES 3600u
/* Capacity of the write queue (independent of N): enough for 4096 samples
 * between flushes, the same number as the psud sample buffer. */
#define CAPTURE_PENDING_CAPACITY 4096u

typedef enum {
    CAPTURE_HANDSHAKE = 0,
    CAPTURE_TELEMETRY = 1
} capture_kind_t;

typedef struct {
    int64_t timestamp_utc;
    capture_kind_t kind;
    int result;
    uint32_t quality;
    unsigned int frame_length;
    uint8_t frame[PSU_FRAME_LENGTH];
} capture_record_t;

typedef struct capture capture_t;

int capture_create(capture_t **out_capture, unsigned int limit);
void capture_destroy(capture_t *capture);
void capture_add(capture_t *capture, const capture_record_t *record);
/* Moves at most max records waiting for the database into out. */
size_t capture_take_pending(capture_t *capture, capture_record_t *out,
                            size_t max);
/* Returns records to the (front of the) queue after a failed write. */
void capture_return_pending(capture_t *capture, const capture_record_t *records,
                            size_t count);
unsigned int capture_limit(const capture_t *capture);
/* Formats the debug endpoint JSON (without HTTP headers). */
int capture_format_json(capture_t *capture, strbuf_t *out);
/* Helpers (also for db.c): frame hex and decoded values as JSON. */
void capture_frame_hex(const capture_record_t *record, char *out,
                       size_t capacity);
int capture_decoded_json(const capture_record_t *record, strbuf_t *out);

#endif
