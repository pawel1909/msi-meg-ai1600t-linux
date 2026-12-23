/* Frame capture buffer and the JSON format of the debug endpoint. */
#include "capture.h"
#include "test_harness.h"

#include <stdio.h>
#include <string.h>

static capture_record_t make(int64_t timestamp, capture_kind_t kind)
{
    capture_record_t record;

    memset(&record, 0, sizeof(record));
    record.timestamp_utc = timestamp;
    record.kind = kind;
    record.frame_length = PSU_FRAME_LENGTH;
    record.frame[0] = kind == CAPTURE_HANDSHAKE ? 0xfau : 0x51u;
    record.frame[1] = kind == CAPTURE_HANDSHAKE ? 0x51u : 0xe0u;
    return record;
}

int main(void)
{
    capture_t *capture = NULL;
    capture_record_t record;
    capture_record_t taken[8];
    strbuf_t json;
    int index;

    TEST_CHECK(capture_create(&capture, 0u) != 0);
    TEST_CHECK(capture_create(&capture, CAPTURE_MAX_FRAMES + 1u) != 0);
    TEST_CHECK(capture_create(&capture, 3u) == 0);
    TEST_CHECK(capture_limit(capture) == 3u);

    strbuf_init(&json, 0u);
    TEST_CHECK(capture_format_json(capture, &json) == 0);
    TEST_CHECK(strcmp(json.data, "{\"capture_limit\":3,\"total_frames\":0,"
                                 "\"dropped_unsaved\":0,\"handshake\":null,"
                                 "\"frames\":[]}\n") == 0);

    record = make(100, CAPTURE_HANDSHAKE);
    capture_add(capture, &record);
    for (index = 0; index < 5; ++index) {
        record = make(101 + index, CAPTURE_TELEMETRY);
        capture_add(capture, &record);
    }
    /* The last 3 telemetry frames in RAM; all 6 wait to be written. */
    strbuf_reset(&json);
    TEST_CHECK(capture_format_json(capture, &json) == 0);
    TEST_CHECK(strstr(json.data, "\"total_frames\":6") != NULL);
    TEST_CHECK(strstr(json.data, "\"timestamp_utc\":102") == NULL);
    TEST_CHECK(strstr(json.data, "\"timestamp_utc\":103") != NULL);
    TEST_CHECK(strstr(json.data, "\"timestamp_utc\":105") != NULL);
    TEST_CHECK(strstr(json.data, "\"kind\":\"handshake\"") != NULL);
    TEST_CHECK(strstr(json.data, "\"hex\":\"fa51") != NULL);
    TEST_CHECK(strstr(json.data, "\"decoded\":{\"layout\":\"A\"") != NULL);
    TEST_CHECK(strstr(json.data, "\"dropped_unsaved\":0") != NULL);

    TEST_CHECK(capture_take_pending(capture, taken, 2u) == 2u);
    TEST_CHECK(taken[0].kind == CAPTURE_HANDSHAKE && taken[1].timestamp_utc == 101);
    capture_return_pending(capture, taken, 2u);
    TEST_CHECK(capture_take_pending(capture, taken, 8u) == 6u);
    TEST_CHECK(taken[0].timestamp_utc == 100 && taken[5].timestamp_utc == 105);
    TEST_CHECK(capture_take_pending(capture, taken, 8u) == 0u);

    strbuf_free(&json);
    capture_destroy(capture);
    (void)puts("test_capture: OK");
    return 0;
}
