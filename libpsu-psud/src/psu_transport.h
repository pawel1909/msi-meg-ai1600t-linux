#ifndef LIBPSU_PSU_TRANSPORT_H
#define LIBPSU_PSU_TRANSPORT_H

/*
 * Internal libpsu transport interface.
 *
 * A transport sends one 64 B frame and receives one 64 B frame. It knows
 * nothing about commands: building requests, echo checks and decoding are in
 * psu.c. Available implementations:
 *   - transport_usb.c    - libusb, interrupt OUT 0x02 / IN 0x81 (1.2.0 code);
 *   - transport_replay.c - replays frames and scenarios from a file.
 */

#include "psu.h"

#include <stdint.h>

typedef struct psu_transport psu_transport_t;

typedef struct {
    const char *name;
    /* Sends 64 B and receives 64 B; returns PSU_OK or a PSU_ERR_* code. */
    int (*exchange)(psu_transport_t *transport, const uint8_t *transmit,
                    uint8_t *receive);
    /* Reads stale IN frames with a short timeout; returns their number
     * (>= 0) or a PSU_ERR_* error code. */
    int (*drain)(psu_transport_t *transport, unsigned int max_frames);
    void (*close)(psu_transport_t *transport);
} psu_transport_ops_t;

struct psu_transport {
    const psu_transport_ops_t *ops;
};

int psu_transport_usb_open(psu_transport_t **out_transport,
                           const psu_config_t *config);
int psu_transport_replay_open(psu_transport_t **out_transport,
                              psu_replay_t *replay);

#endif
