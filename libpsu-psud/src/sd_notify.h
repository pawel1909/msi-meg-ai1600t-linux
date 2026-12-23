#ifndef PSUD_SD_NOTIFY_H
#define PSUD_SD_NOTIFY_H

/*
 * Minimal implementation of the sd_notify protocol without depending on
 * libsystemd: one AF_UNIX datagram to the $NOTIFY_SOCKET socket
 * (a path or an abstract socket "@...").
 *
 * Without systemd (no $NOTIFY_SOCKET) all functions do nothing, so
 * psud started by hand or by an old unit (Type=simple) works as
 * before.
 */

#include <stdint.h>

/* Sends a message, e.g. "READY=1\nSTATUS=...". Returns 1 - sent,
 * 0 - no $NOTIFY_SOCKET, -1 - error. */
int notify_send(const char *message);

/* Watchdog period in microseconds from $WATCHDOG_USEC (0 = disabled or
 * $WATCHDOG_PID names another process). */
uint64_t notify_watchdog_usec(void);

#endif
