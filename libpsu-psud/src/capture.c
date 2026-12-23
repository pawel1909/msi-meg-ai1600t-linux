#include "capture.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct capture {
    pthread_mutex_t mutex;
    unsigned int limit;
    capture_record_t *recent;   /* ring buffer of the most recent frames */
    size_t recent_head;
    size_t recent_count;
    capture_record_t *pending;  /* queue to be written to the database */
    size_t pending_count;
    size_t pending_capacity;
    capture_record_t handshake;
    int handshake_valid;
    uint64_t total_frames;
    uint64_t dropped_pending;
};

int capture_create(capture_t **out_capture, unsigned int limit)
{
    capture_t *capture;

    if (out_capture == NULL || limit == 0u || limit > CAPTURE_MAX_FRAMES) {
        return -1;
    }
    *out_capture = NULL;
    capture = calloc(1u, sizeof(*capture));
    if (capture == NULL) {
        return -1;
    }
    capture->limit = limit;
    capture->recent = calloc(limit, sizeof(*capture->recent));
    capture->pending_capacity = CAPTURE_PENDING_CAPACITY;
    capture->pending = calloc(capture->pending_capacity, sizeof(*capture->pending));
    if (capture->recent == NULL || capture->pending == NULL ||
        pthread_mutex_init(&capture->mutex, NULL) != 0) {
        free(capture->recent);
        free(capture->pending);
        free(capture);
        return -1;
    }
    *out_capture = capture;
    return 0;
}

void capture_destroy(capture_t *capture)
{
    if (capture == NULL) {
        return;
    }
    (void)pthread_mutex_destroy(&capture->mutex);
    free(capture->recent);
    free(capture->pending);
    free(capture);
}

unsigned int capture_limit(const capture_t *capture)
{
    return capture != NULL ? capture->limit : 0u;
}

void capture_add(capture_t *capture, const capture_record_t *record)
{
    if (capture == NULL || record == NULL) {
        return;
    }
    (void)pthread_mutex_lock(&capture->mutex);
    ++capture->total_frames;
    if (record->kind == CAPTURE_HANDSHAKE) {
        capture->handshake = *record;
        capture->handshake_valid = 1;
    } else if (capture->recent_count < capture->limit) {
        capture->recent[(capture->recent_head + capture->recent_count) %
                        capture->limit] = *record;
        ++capture->recent_count;
    } else {
        capture->recent[capture->recent_head] = *record;
        capture->recent_head = (capture->recent_head + 1u) % capture->limit;
    }
    if (capture->pending_count < capture->pending_capacity) {
        capture->pending[capture->pending_count++] = *record;
    } else {
        /* Database unavailable for too long: the oldest unsaved records are lost. */
        memmove(&capture->pending[0], &capture->pending[1],
                (capture->pending_capacity - 1u) * sizeof(*capture->pending));
        capture->pending[capture->pending_capacity - 1u] = *record;
        ++capture->dropped_pending;
    }
    (void)pthread_mutex_unlock(&capture->mutex);
}

size_t capture_take_pending(capture_t *capture, capture_record_t *out,
                            size_t max)
{
    size_t count;

    if (capture == NULL || out == NULL || max == 0u) {
        return 0u;
    }
    (void)pthread_mutex_lock(&capture->mutex);
    count = capture->pending_count < max ? capture->pending_count : max;
    memcpy(out, capture->pending, count * sizeof(*out));
    memmove(&capture->pending[0], &capture->pending[count],
            (capture->pending_count - count) * sizeof(*capture->pending));
    capture->pending_count -= count;
    (void)pthread_mutex_unlock(&capture->mutex);
    return count;
}

void capture_return_pending(capture_t *capture, const capture_record_t *records,
                            size_t count)
{
    size_t room;
    size_t keep;

    if (capture == NULL || records == NULL || count == 0u) {
        return;
    }
    (void)pthread_mutex_lock(&capture->mutex);
    room = capture->pending_capacity - capture->pending_count;
    keep = count < room ? count : room;
    /* If space runs out, keep the newest of the returned records. */
    memmove(&capture->pending[keep], &capture->pending[0],
            capture->pending_count * sizeof(*capture->pending));
    memcpy(&capture->pending[0], &records[count - keep],
           keep * sizeof(*records));
    capture->pending_count += keep;
    capture->dropped_pending += count - keep;
    (void)pthread_mutex_unlock(&capture->mutex);
}

void capture_frame_hex(const capture_record_t *record, char *out,
                       size_t capacity)
{
    static const char digits[] = "0123456789abcdef";
    size_t index;
    size_t position = 0u;

    if (capacity == 0u) {
        return;
    }
    for (index = 0u; index < record->frame_length &&
                     position + 2u < capacity; ++index) {
        out[position++] = digits[record->frame[index] >> 4u];
        out[position++] = digits[record->frame[index] & 0x0fu];
    }
    out[position] = '\0';
}

int capture_decoded_json(const capture_record_t *record, strbuf_t *out)
{
    psu_telemetry_t telemetry;
    char n[10][32];

    if (record->kind != CAPTURE_TELEMETRY || record->frame_length == 0u ||
        psu_decode_frame(record->frame, record->frame_length,
                         &telemetry) != PSU_OK) {
        return strbuf_append(out, "null", 4u);
    }
    return strbuf_appendf(
        out,
        "{\"layout\":\"A\",\"total_power_w\":%s,\"efficiency_percent\":%s,"
        "\"temperature_c\":%s,\"voltage_12v\":%s,\"current_12v\":%s,"
        "\"voltage_5v\":%s,\"current_5v\":%s,\"voltage_3v3\":%s,"
        "\"current_3v3\":%s,\"fan_rpm\":%s}",
        json_number(n[0], sizeof(n[0]), telemetry.total_power_w, 6),
        json_number(n[1], sizeof(n[1]), telemetry.efficiency_percent, 6),
        json_number(n[2], sizeof(n[2]), telemetry.temperature_c, 6),
        json_number(n[3], sizeof(n[3]), telemetry.voltage_12v, 6),
        json_number(n[4], sizeof(n[4]), telemetry.current_12v, 6),
        json_number(n[5], sizeof(n[5]), telemetry.voltage_5v, 6),
        json_number(n[6], sizeof(n[6]), telemetry.current_5v, 6),
        json_number(n[7], sizeof(n[7]), telemetry.voltage_3v3, 6),
        json_number(n[8], sizeof(n[8]), telemetry.current_3v3, 6),
        json_number(n[9], sizeof(n[9]), telemetry.fan_rpm, 6));
}

static int format_record(const capture_record_t *record, strbuf_t *out,
                         int first)
{
    char hex[PSU_FRAME_LENGTH * 2u + 1u];

    capture_frame_hex(record, hex, sizeof(hex));
    if (strbuf_appendf(out,
                       "%s{\"timestamp_utc\":%" PRId64 ",\"kind\":\"%s\","
                       "\"result_code\":%d,\"result\":\"%s\",\"quality\":%" PRIu32 ","
                       "\"hex\":\"%s\",\"decoded\":",
                       first ? "" : ",", record->timestamp_utc,
                       record->kind == CAPTURE_HANDSHAKE ? "handshake" : "telemetry",
                       record->result, psu_strerror(record->result),
                       record->quality, hex) != 0 ||
        capture_decoded_json(record, out) != 0) {
        return -1;
    }
    return strbuf_append(out, "}", 1u);
}

int capture_format_json(capture_t *capture, strbuf_t *out)
{
    size_t index;
    int result;

    (void)pthread_mutex_lock(&capture->mutex);
    result = strbuf_appendf(out,
                            "{\"capture_limit\":%u,\"total_frames\":%" PRIu64 ","
                            "\"dropped_unsaved\":%" PRIu64 ",\"handshake\":",
                            capture->limit, capture->total_frames,
                            capture->dropped_pending);
    if (result == 0) {
        result = capture->handshake_valid ?
                 format_record(&capture->handshake, out, 1) :
                 strbuf_append(out, "null", 4u);
    }
    if (result == 0) {
        result = strbuf_append(out, ",\"frames\":[", 11u);
    }
    for (index = 0u; result == 0 && index < capture->recent_count; ++index) {
        result = format_record(
            &capture->recent[(capture->recent_head + index) % capture->limit],
            out, index == 0u);
    }
    (void)pthread_mutex_unlock(&capture->mutex);
    if (result == 0) {
        result = strbuf_append(out, "]}\n", 3u);
    }
    return result;
}
