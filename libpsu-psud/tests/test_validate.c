/* Sample validation, NAK detection, LINEAR11 (encoding and limits). */
#include "psu.h"
#include "psu_internal.h"
#include "test_harness.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static psu_telemetry_t typical(void)
{
    psu_telemetry_t t;

    memset(&t, 0, sizeof(t));
    t.timestamp_utc = 1700000000;
    t.total_power_w = 412.0;
    t.efficiency_percent = 92.0;
    t.temperature_c = 40.0;
    t.voltage_12v = 12.05;
    t.current_12v = 30.0;
    t.voltage_5v = 5.02;
    t.current_5v = 2.0;
    t.voltage_3v3 = 3.31;
    t.current_3v3 = 1.5;
    t.fan_rpm = 800.0;
    return t;
}

static uint32_t hard_fields(uint32_t quality)
{
    return (quality >> PSU_QUALITY_FIELD_SHIFT) & 0x3ffu;
}

static uint32_t warn_fields(uint32_t quality)
{
    return (quality >> PSU_QUALITY_WARN_FIELD_SHIFT) & 0x3ffu;
}

static void test_validate(void)
{
    const psu_model_t *model = psu_model_find(PSU_DEFAULT_VID, PSU_DEFAULT_PID);
    psu_telemetry_t t;
    uint32_t q;

    TEST_CHECK(model != NULL);
    TEST_CHECK(model == psu_model_default());
    TEST_CHECK(psu_model_find(0x1234u, 0x5678u) == NULL);

    t = typical();
    TEST_CHECK(psu_validate(model, &t) == PSU_QUALITY_OK);
    TEST_CHECK(psu_validate(NULL, &t) == PSU_QUALITY_OK);

    /* Idle: power 0 W, fan stopped (Zero RPM mode). */
    t.total_power_w = 0.0;
    t.efficiency_percent = 0.0;
    t.fan_rpm = 0.0;
    TEST_CHECK(psu_validate(model, &t) == PSU_QUALITY_OK);

    /* Hard error: physically impossible power. */
    t = typical();
    t.total_power_w = 5000.0;
    q = psu_validate(model, &t);
    TEST_CHECK((q & PSU_QUALITY_OUT_OF_RANGE) != 0u);
    TEST_CHECK((q & PSU_QUALITY_HARD_MASK) != 0u);
    TEST_CHECK(hard_fields(q) == PSU_FIELD_TOTAL_POWER);

    /* NaN and infinity. */
    t = typical();
    t.temperature_c = NAN;
    t.fan_rpm = INFINITY;
    q = psu_validate(model, &t);
    TEST_CHECK((q & PSU_QUALITY_NON_FINITE) != 0u);
    TEST_CHECK(hard_fields(q) == (PSU_FIELD_TEMPERATURE | PSU_FIELD_FAN));

    /* 12 V = 0: hard error (the device powers the USB host, so it is running). */
    t = typical();
    t.voltage_12v = 0.0;
    q = psu_validate(model, &t);
    TEST_CHECK(hard_fields(q) == PSU_FIELD_VOLTAGE_12V);
    TEST_CHECK(warn_fields(q) == 0u);

    /* Warning: 12 V outside the ATX tolerance but physically possible. */
    t = typical();
    t.voltage_12v = 11.2;
    q = psu_validate(model, &t);
    TEST_CHECK(q != PSU_QUALITY_OK);
    TEST_CHECK((q & PSU_QUALITY_HARD_MASK) == 0u);
    TEST_CHECK((q & PSU_QUALITY_IMPLAUSIBLE) != 0u);
    TEST_CHECK(warn_fields(q) == PSU_FIELD_VOLTAGE_12V);

    /* Warning: efficiency > 100%, temperature below 10 C. */
    t = typical();
    t.efficiency_percent = 101.0;
    t.temperature_c = 5.0;
    q = psu_validate(model, &t);
    TEST_CHECK((q & PSU_QUALITY_HARD_MASK) == 0u);
    TEST_CHECK(warn_fields(q) == (PSU_FIELD_EFFICIENCY | PSU_FIELD_TEMPERATURE));

    /* Range limits are inclusive. */
    t = typical();
    t.total_power_w = model->total_power_w.maximum;
    t.fan_rpm = model->fan_rpm.maximum;
    TEST_CHECK((psu_validate(model, &t) & PSU_QUALITY_HARD_MASK) == 0u);
    t.total_power_w = nextafter(model->total_power_w.maximum, 1e9);
    TEST_CHECK((psu_validate(model, &t) & PSU_QUALITY_OUT_OF_RANGE) != 0u);

    TEST_CHECK(psu_validate(model, NULL) == PSU_QUALITY_PROTOCOL_ERROR);
    TEST_CHECK(strcmp(psu_quality_name(PSU_QUALITY_OUT_OF_RANGE), "out_of_range") == 0);
}

static void put_le16(uint8_t *destination, uint16_t value)
{
    destination[0] = (uint8_t)(value & 0xffu);
    destination[1] = (uint8_t)(value >> 8u);
}

static void test_nak(void)
{
    uint8_t frame[PSU_FRAME_LENGTH];
    uint16_t encoded;
    psu_telemetry_t t;

    /* Strict NAK: 51 E0 FE and zeros. */
    memset(frame, 0, sizeof(frame));
    frame[0] = 0x51u;
    frame[1] = 0xe0u;
    frame[2] = 0xfeu;
    TEST_CHECK(psu_frame_is_nak(frame, sizeof(frame)) == 1);
    TEST_CHECK(psu_frame_is_nak(frame, 10u) == 0);

    /* A valid frame where 12 V = 11.96875 V encodes as FE D2:
     * byte 2 = FE, but this is not a NAK. */
    TEST_CHECK(psu_encode_linear11(11.96875, 1, &encoded) == 0);
    TEST_CHECK((encoded & 0xffu) == 0xfeu);
    put_le16(&frame[2], encoded);
    put_le16(&frame[14], 0x0190u); /* power != 0 */
    TEST_CHECK(psu_frame_is_nak(frame, sizeof(frame)) == 0);
    TEST_CHECK(psu_decode_frame(frame, sizeof(frame), &t) == PSU_OK);
    TEST_CHECK(fabs(t.voltage_12v - 11.96875) < 1e-9);

    /* A wrong echo is not a NAK. */
    frame[0] = 0x50u;
    TEST_CHECK(psu_frame_is_nak(frame, sizeof(frame)) == 0);
}

static void test_linear11(void)
{
    static const double values[] = {
        0.0, 0.25, 1.0, 3.3, 5.0, 11.4, 12.0, 12.6, 133.0, 412.0, 1600.0,
        3200.0, -1.5, -10.0, 0.001
    };
    size_t index;
    uint8_t frame[PSU_FRAME_LENGTH];
    psu_telemetry_t t;
    uint16_t encoded;

    for (index = 0u; index < sizeof(values) / sizeof(values[0]); ++index) {
        double tolerance = fabs(values[index]) / 1000.0 + 0.001;

        memset(frame, 0, sizeof(frame));
        frame[0] = 0x51u;
        frame[1] = 0xe0u;
        TEST_CHECK(psu_encode_linear11(values[index], 1, &encoded) == 0);
        put_le16(&frame[14], encoded);
        TEST_CHECK(psu_decode_frame(frame, sizeof(frame), &t) == PSU_OK);
        TEST_CHECK(fabs(t.total_power_w - values[index]) <= tolerance);
    }
    /* Format limits: signed mantissa -1024..1023, exponent -16..15. */
    memset(frame, 0, sizeof(frame));
    frame[0] = 0x51u;
    frame[1] = 0xe0u;
    put_le16(&frame[14], (uint16_t)((0x0fu << 11u) | 0x03ffu)); /* 1023 * 2^15 */
    put_le16(&frame[16], (uint16_t)((0x10u << 11u) | 0x0400u)); /* -1024 * 2^-16 */
    put_le16(&frame[20], (uint16_t)((0x0fu << 11u) | 0x07ffu)); /* fan: 2047 * 2^15 */
    TEST_CHECK(psu_decode_frame(frame, sizeof(frame), &t) == PSU_OK);
    TEST_CHECK(t.total_power_w == 1023.0 * 32768.0);
    TEST_CHECK(t.efficiency_percent == -1024.0 / 65536.0);
    TEST_CHECK(t.fan_rpm == 2047.0 * 32768.0);
    /* Validation rejects such values as physically impossible. */
    TEST_CHECK((psu_validate(NULL, &t) & PSU_QUALITY_OUT_OF_RANGE) != 0u);
    /* Values that cannot be encoded. */
    TEST_CHECK(psu_encode_linear11(NAN, 1, &encoded) != 0);
    TEST_CHECK(psu_encode_linear11(1e12, 1, &encoded) != 0);
    TEST_CHECK(psu_encode_linear11(-1.0, 0, &encoded) != 0);
}

int main(void)
{
    test_validate();
    test_nak();
    test_linear11();
    (void)puts("test_validate: OK");
    return 0;
}
