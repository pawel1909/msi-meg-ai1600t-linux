#define _POSIX_C_SOURCE 200809L

/*
 * libpsu: the MSI Ai1600T protocol over a replaceable transport.
 *
 * Since 1.3.0 USB transfers live in transport_usb.c (code moved without
 * logic changes); this file builds the FA 51 / 51 E0 requests, checks the
 * echo, decodes the frame and validates values. The commands did not change.
 */

#include "psu.h"
#include "psu_internal.h"
#include "psu_transport.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PSU_PACKET_LENGTH 64
#define PSU_COMMAND_HANDSHAKE 0xfau
#define PSU_HANDSHAKE_REGISTER 0x51u
#define PSU_COMMAND_READ 0x51u
#define PSU_TELEMETRY_REGISTER 0xe0u
#define PSU_NAK_MARKER 0xfeu
#define PSU_DRAIN_MAX_FRAMES 4u

struct psu_device {
    psu_transport_t *transport;
    const psu_model_t *model;
    unsigned int flags;
    uint8_t handshake[PSU_PACKET_LENGTH];
};

static uint16_t read_le16(const uint8_t *input)
{
    return (uint16_t)input[0] | ((uint16_t)input[1] << 8u);
}

static double integer_power_of_two(int exponent)
{
    double value = 1.0;

    while (exponent > 0) {
        value *= 2.0;
        --exponent;
    }
    while (exponent < 0) {
        value /= 2.0;
        ++exponent;
    }
    return value;
}

static double decode_linear11(uint16_t encoded, bool signed_mantissa)
{
    int16_t exponent = (int16_t)encoded >> 11;
    int32_t mantissa;

    if (signed_mantissa) {
        mantissa = (int16_t)((encoded & 0x07ffu) << 5u) >> 5;
    } else {
        mantissa = (int32_t)(encoded & 0x07ffu);
    }
    return (double)mantissa * integer_power_of_two((int)exponent);
}


static int exchange_checked(psu_device_t *device, uint8_t command, uint8_t reg,
                            uint8_t *response)
{
    uint8_t request[PSU_PACKET_LENGTH] = {0};
    int result;

    request[0] = command;
    request[1] = reg;
    result = device->transport->ops->exchange(device->transport, request,
                                              response);
    if (result != PSU_OK) {
        return result;
    }
    if (response[0] != command || response[1] != reg) {
        return PSU_ERR_PROTOCOL;
    }
    return PSU_OK;
}

psu_config_t psu_default_config(void)
{
    psu_config_t config;

    config.vendor_id = PSU_DEFAULT_VID;
    config.product_id = PSU_DEFAULT_PID;
    config.timeout_ms = 1000u;
    return config;
}

psu_options_t psu_default_options(void)
{
    psu_options_t options;

    memset(&options, 0, sizeof(options));
    options.struct_size = (unsigned int)sizeof(options);
    return options;
}

int psu_init(psu_device_t **out_device, const psu_config_t *config)
{
    return psu_init_ex(out_device, config, NULL);
}

int psu_init_ex(psu_device_t **out_device, const psu_config_t *config,
                const psu_options_t *options)
{
    psu_config_t effective_config;
    psu_options_t effective_options = psu_default_options();
    psu_device_t *device;
    uint8_t response[PSU_PACKET_LENGTH];
    int result;

    if (out_device == NULL) {
        return PSU_ERR_INVALID_ARGUMENT;
    }
    *out_device = NULL;
    effective_config = config != NULL ? *config : psu_default_config();
    if (effective_config.vendor_id == 0u || effective_config.product_id == 0u ||
        effective_config.timeout_ms == 0u) {
        return PSU_ERR_INVALID_ARGUMENT;
    }
    if (options != NULL) {
        if (options->struct_size < sizeof(psu_options_t)) {
            return PSU_ERR_INVALID_ARGUMENT;
        }
        effective_options = *options;
    }

    device = calloc(1u, sizeof(*device));
    if (device == NULL) {
        return PSU_ERR_NO_MEMORY;
    }
    device->flags = effective_options.flags;
    device->model = psu_model_find(effective_config.vendor_id,
                                   effective_config.product_id);
    if (device->model == NULL) {
        device->model = psu_model_default();
    }

    if (effective_options.replay != NULL) {
        result = psu_transport_replay_open(&device->transport,
                                           effective_options.replay);
    } else {
        result = psu_transport_usb_open(&device->transport, &effective_config);
    }
    if (result != PSU_OK) {
        free(device);
        return result;
    }

    result = exchange_checked(device, PSU_COMMAND_HANDSHAKE,
                              PSU_HANDSHAKE_REGISTER, response);
    if (result != PSU_OK) {
        psu_close(device);
        return result;
    }
    memcpy(device->handshake, response, sizeof(device->handshake));

    *out_device = device;
    return PSU_OK;
}

int psu_get_handshake_frame(const psu_device_t *device,
                            uint8_t out_frame[PSU_FRAME_LENGTH])
{
    if (device == NULL || out_frame == NULL) {
        return PSU_ERR_INVALID_ARGUMENT;
    }
    memcpy(out_frame, device->handshake, PSU_FRAME_LENGTH);
    return PSU_OK;
}

int psu_decode_e0_packet(const uint8_t *packet, size_t length,
                         psu_telemetry_t *out_telemetry)
{
    if (packet == NULL || out_telemetry == NULL) {
        return PSU_ERR_INVALID_ARGUMENT;
    }
    if (length < PSU_PACKET_LENGTH) {
        return PSU_ERR_PARTIAL_TRANSFER;
    }
    if (packet[0] != PSU_COMMAND_READ ||
        packet[1] != PSU_TELEMETRY_REGISTER) {
        return PSU_ERR_PROTOCOL;
    }

    memset(out_telemetry, 0, sizeof(*out_telemetry));
    out_telemetry->voltage_12v = decode_linear11(read_le16(&packet[2]), true);
    out_telemetry->current_12v = decode_linear11(read_le16(&packet[4]), true);
    out_telemetry->voltage_5v = decode_linear11(read_le16(&packet[6]), true);
    out_telemetry->current_5v = decode_linear11(read_le16(&packet[8]), true);
    out_telemetry->voltage_3v3 = decode_linear11(read_le16(&packet[10]), true);
    out_telemetry->current_3v3 = decode_linear11(read_le16(&packet[12]), true);
    out_telemetry->total_power_w = decode_linear11(read_le16(&packet[14]), true);
    out_telemetry->efficiency_percent =
        decode_linear11(read_le16(&packet[16]), true);
    out_telemetry->temperature_c =
        decode_linear11(read_le16(&packet[18]), true);
    out_telemetry->fan_rpm = decode_linear11(read_le16(&packet[20]), false);
    return PSU_OK;
}

int psu_decode_frame(const uint8_t *frame, size_t length,
                     psu_telemetry_t *out_telemetry)
{
    return psu_decode_e0_packet(frame, length, out_telemetry);
}

/*
 * A NAK is recognised only by a strict pattern: 51 E0 echo, byte 2 = FE and
 * zero bytes 3..21 (no data at all). The kernel driver for the
 * Ai1300P checks byte 2 only, but in the current frame layout byte 2 is
 * the low byte of the 12 V voltage (e.g. 11.97 V encodes as FE D2), so byte
 * 2 alone would produce false NAKs for valid frames.
 */
int psu_frame_is_nak(const uint8_t *frame, size_t length)
{
    size_t index;

    if (frame == NULL || length < 22u || frame[0] != PSU_COMMAND_READ ||
        frame[1] != PSU_TELEMETRY_REGISTER || frame[2] != PSU_NAK_MARKER) {
        return 0;
    }
    for (index = 3u; index < 22u; ++index) {
        if (frame[index] != 0u) {
            return 0;
        }
    }
    return 1;
}

static int retry_allowed(int result)
{
    return result == PSU_ERR_TIMEOUT || result == PSU_ERR_PROTOCOL ||
           result == PSU_ERR_NAK || result == PSU_ERR_PARTIAL_TRANSFER;
}

static int read_telemetry_frame(psu_device_t *device, bool detect_nak,
                                psu_reading_t *reading)
{
    int result = PSU_ERR_IO;
    unsigned int max_attempts = (device->flags & PSU_OPT_RETRY_ONCE) != 0u ? 2u : 1u;

    reading->attempts = 0u;
    reading->drained_frames = 0u;
    reading->frame_length = 0u;
    while (reading->attempts < max_attempts) {
        uint8_t request[PSU_PACKET_LENGTH] = {0};

        ++reading->attempts;
        if ((device->flags & PSU_OPT_DRAIN_STALE_INPUT) != 0u) {
            int drained = device->transport->ops->drain(device->transport,
                                                        PSU_DRAIN_MAX_FRAMES);

            if (drained < 0) {
                return drained;
            }
            reading->drained_frames += (unsigned int)drained;
        }
        request[0] = PSU_COMMAND_READ;
        request[1] = PSU_TELEMETRY_REGISTER;
        reading->frame_length = 0u;
        result = device->transport->ops->exchange(device->transport, request,
                                                  reading->frame);
        if (result == PSU_OK) {
            reading->frame_length = PSU_PACKET_LENGTH;
            if (reading->frame[0] != PSU_COMMAND_READ ||
                reading->frame[1] != PSU_TELEMETRY_REGISTER) {
                result = PSU_ERR_PROTOCOL;
            } else if (detect_nak &&
                       psu_frame_is_nak(reading->frame, PSU_PACKET_LENGTH)) {
                result = PSU_ERR_NAK;
            }
        }
        if (result == PSU_OK || !retry_allowed(result)) {
            break;
        }
    }
    return result;
}

static int finish_reading(psu_telemetry_t *telemetry, const uint8_t *frame)
{
    struct timespec timestamp;
    int result = psu_decode_e0_packet(frame, PSU_PACKET_LENGTH, telemetry);

    if (result != PSU_OK) {
        return result;
    }
    if (clock_gettime(CLOCK_REALTIME, &timestamp) != 0) {
        return PSU_ERR_IO;
    }
    telemetry->timestamp_utc = (int64_t)timestamp.tv_sec;
    return PSU_OK;
}

int psu_read(psu_device_t *device, psu_telemetry_t *out_telemetry)
{
    psu_reading_t reading;
    int result;

    if (device == NULL || out_telemetry == NULL ||
        device->transport == NULL) {
        return PSU_ERR_INVALID_ARGUMENT;
    }
    /* 1.2.0 behaviour: no NAK detection and no validation. */
    result = read_telemetry_frame(device, false, &reading);
    if (result != PSU_OK) {
        return result;
    }
    return finish_reading(out_telemetry, reading.frame);
}

int psu_read_ex(psu_device_t *device, psu_reading_t *out_reading)
{
    int result;

    if (device == NULL || out_reading == NULL || device->transport == NULL) {
        return PSU_ERR_INVALID_ARGUMENT;
    }
    memset(out_reading, 0, sizeof(*out_reading));
    result = read_telemetry_frame(device, true, out_reading);
    if (result != PSU_OK) {
        out_reading->quality = PSU_QUALITY_PROTOCOL_ERROR;
        return result;
    }
    result = finish_reading(&out_reading->telemetry, out_reading->frame);
    if (result != PSU_OK) {
        out_reading->quality = PSU_QUALITY_PROTOCOL_ERROR;
        return result;
    }
    out_reading->quality = psu_validate(device->model, &out_reading->telemetry);
    return PSU_OK;
}

void psu_close(psu_device_t *device)
{
    if (device == NULL) {
        return;
    }
    if (device->transport != NULL) {
        device->transport->ops->close(device->transport);
    }
    free(device);
}

const char *psu_strerror(int error_code)
{
    switch (error_code) {
    case PSU_OK:
        return "success";
    case PSU_ERR_INVALID_ARGUMENT:
        return "invalid argument";
    case PSU_ERR_NO_MEMORY:
        return "out of memory";
    case PSU_ERR_NOT_FOUND:
        return "PSU not found";
    case PSU_ERR_ACCESS:
        return "permission denied";
    case PSU_ERR_BUSY:
        return "USB interface busy";
    case PSU_ERR_TIMEOUT:
        return "USB transfer timed out";
    case PSU_ERR_DISCONNECTED:
        return "PSU disconnected";
    case PSU_ERR_PARTIAL_TRANSFER:
        return "partial USB transfer";
    case PSU_ERR_PROTOCOL:
        return "invalid PSU response frame";
    case PSU_ERR_IO:
        return "I/O error";
    case PSU_ERR_NAK:
        return "PSU rejected the request (NAK)";
    default:
        return "unknown libpsu error";
    }
}

#ifndef LIBPSU_VERSION
#define LIBPSU_VERSION "unknown"
#endif

const char *psu_library_version(void)
{
    return LIBPSU_VERSION;
}
