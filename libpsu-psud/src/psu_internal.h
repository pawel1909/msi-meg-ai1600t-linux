#ifndef LIBPSU_PSU_INTERNAL_H
#define LIBPSU_PSU_INTERNAL_H

#include "psu.h"

#include <stddef.h>
#include <stdint.h>

/* Decoder of the 51 E0 frame in the current layout (hypothesis A, docs/PROTOCOL_AI1600T.md). */
int psu_decode_e0_packet(const uint8_t *packet, size_t length,
                         psu_telemetry_t *out_telemetry);

/* Encodes a value as LINEAR11 (used by the simulator and tests). */
int psu_encode_linear11(double value, int signed_mantissa, uint16_t *out);

#endif
