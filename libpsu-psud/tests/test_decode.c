#include "psu.h"
#include "psu_internal.h"
#include "test_harness.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PACKET_SIZE 64u

static uint16_t encode_linear11(int exponent, int mantissa)
{
    uint16_t exponent_bits = (uint16_t)exponent & 0x1fu;
    uint16_t mantissa_bits = (uint16_t)mantissa & 0x07ffu;

    return (uint16_t)((exponent_bits << 11u) | mantissa_bits);
}

static void put_le16(uint8_t *destination, uint16_t value)
{
    destination[0] = (uint8_t)(value & 0xffu);
    destination[1] = (uint8_t)(value >> 8u);
}

static bool near(double actual, double expected, double tolerance)
{
    return fabs(actual - expected) <= tolerance;
}

int main(void)
{
    uint8_t packet[PACKET_SIZE];
    psu_telemetry_t telemetry;

    memset(packet, 0, sizeof(packet));
    packet[0] = 0x51u;
    packet[1] = 0xe0u;
    put_le16(&packet[2], encode_linear11(-6, 768));
    put_le16(&packet[4], encode_linear11(-6, 640));
    put_le16(&packet[6], encode_linear11(-7, 640));
    put_le16(&packet[8], encode_linear11(-6, 64));
    put_le16(&packet[10], encode_linear11(-8, 845));
    put_le16(&packet[12], encode_linear11(-6, 64));
    put_le16(&packet[14], encode_linear11(0, 500));
    put_le16(&packet[16], encode_linear11(-3, 736));
    put_le16(&packet[18], encode_linear11(-2, 160));
    put_le16(&packet[20], encode_linear11(1, 600));

    TEST_CHECK(psu_decode_e0_packet(packet, sizeof(packet), &telemetry) == PSU_OK);
    TEST_CHECK(near(telemetry.voltage_12v, 12.0, 0.001));
    TEST_CHECK(near(telemetry.current_12v, 10.0, 0.001));
    TEST_CHECK(near(telemetry.voltage_5v, 5.0, 0.001));
    TEST_CHECK(near(telemetry.current_5v, 1.0, 0.001));
    TEST_CHECK(near(telemetry.voltage_3v3, 3.30078125, 0.001));
    TEST_CHECK(near(telemetry.current_3v3, 1.0, 0.001));
    TEST_CHECK(near(telemetry.total_power_w, 500.0, 0.001));
    TEST_CHECK(near(telemetry.efficiency_percent, 92.0, 0.001));
    TEST_CHECK(near(telemetry.temperature_c, 40.0, 0.001));
    TEST_CHECK(near(telemetry.fan_rpm, 1200.0, 0.001));

    packet[0] = 0x50u;
    TEST_CHECK(psu_decode_e0_packet(packet, sizeof(packet), &telemetry) ==
           PSU_ERR_PROTOCOL);
    TEST_CHECK(psu_decode_e0_packet(packet, 10u, &telemetry) ==
           PSU_ERR_PARTIAL_TRANSFER);
    (void)puts("test_decode: OK");
    return 0;
}
