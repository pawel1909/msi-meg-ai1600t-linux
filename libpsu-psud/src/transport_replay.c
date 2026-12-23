#define _POSIX_C_SOURCE 200809L

/*
 * Simulation transport: replays frames and scenarios from a text
 * file instead of talking to USB. The file format is described in
 * docs/TESTING.md, section "Simulator". In short:
 *
 *   # comment
 *   handshake <hex>         response to FA 51 (synthetic by default)
 *   frame <hex>             raw response to 51 E0 (up to 64 B)
 *   values P=412 EFF=92 ... synthetic frame in the current layout (hypothesis A)
 *   repeat <n>              repeat the previous step n more times
 *   timeout                 the request ends with a timeout
 *   late                    timeout, the response arrives later (stays in the IN queue)
 *   nak                     NAK response: 51 E0 FE, the rest zeros
 *   garbage                 response with a wrong echo
 *   disconnect <ms>         the device disappears for the given time
 *
 * After the last step the replay returns to the first. The state (position,
 * IN queue, disconnect time) belongs to psu_replay_t and survives
 * psu_close/psu_init, just as a physical device survives reopening a handle.
 */

#include "psu_internal.h"
#include "psu_transport.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define REPLAY_MAX_STEPS 200000u
#define REPLAY_QUEUE 8u
#define REPLAY_LINE 1024

typedef enum {
    STEP_FRAME,
    STEP_TIMEOUT,
    STEP_LATE,
    STEP_NAK,
    STEP_GARBAGE,
    STEP_DISCONNECT
} step_kind_t;

typedef struct {
    step_kind_t kind;
    unsigned int milliseconds;
    uint8_t frame[PSU_FRAME_LENGTH];
} replay_step_t;

struct psu_replay {
    replay_step_t *steps;
    size_t step_count;
    size_t position;
    uint8_t handshake[PSU_FRAME_LENGTH];
    uint8_t queue[REPLAY_QUEUE][PSU_FRAME_LENGTH];
    size_t queue_count;
    uint8_t last_frame[PSU_FRAME_LENGTH];
    int last_frame_valid;
    struct timespec disconnected_until;
    int open_transports;
};

typedef struct {
    psu_transport_t base;
    psu_replay_t *replay;
} replay_transport_t;

static void set_error(char *buffer, size_t size, unsigned int line,
                      const char *message)
{
    if (buffer != NULL && size > 0u) {
        if (line > 0u) {
            (void)snprintf(buffer, size, "line %u: %s", line, message);
        } else {
            (void)snprintf(buffer, size, "%s", message);
        }
    }
}

static int parse_hex(const char *text, uint8_t *out, size_t capacity,
                     size_t *out_length)
{
    size_t length = 0u;

    while (*text != '\0') {
        int high;
        int low;

        if (isspace((unsigned char)*text) || *text == ':' || *text == ',') {
            ++text;
            continue;
        }
        if (!isxdigit((unsigned char)text[0]) ||
            !isxdigit((unsigned char)text[1]) || length >= capacity) {
            return -1;
        }
        high = isdigit((unsigned char)text[0]) ? text[0] - '0' :
               (tolower((unsigned char)text[0]) - 'a' + 10);
        low = isdigit((unsigned char)text[1]) ? text[1] - '0' :
              (tolower((unsigned char)text[1]) - 'a' + 10);
        out[length++] = (uint8_t)((high << 4) | low);
        text += 2;
    }
    *out_length = length;
    return 0;
}

static void write_le16(uint8_t *output, uint16_t value)
{
    output[0] = (uint8_t)(value & 0xffu);
    output[1] = (uint8_t)(value >> 8u);
}

int psu_encode_linear11(double value, int signed_mantissa, uint16_t *out)
{
    int exponent;
    long minimum = signed_mantissa ? -1024L : 0L;
    long maximum = signed_mantissa ? 1023L : 2047L;

    if (!isfinite(value) || out == NULL || (!signed_mantissa && value < 0.0)) {
        return -1;
    }
    for (exponent = -16; exponent <= 15; ++exponent) {
        double scaled = ldexp(value, -exponent);
        long mantissa = lround(scaled);

        if (mantissa >= minimum && mantissa <= maximum) {
            uint16_t encoded = (uint16_t)(((unsigned int)exponent & 0x1fu) << 11u);

            encoded |= (uint16_t)((unsigned long)mantissa & 0x07ffu);
            *out = encoded;
            return 0;
        }
    }
    return -1;
}

static int parse_values(char *arguments, uint8_t *frame)
{
    static const struct {
        const char *key;
        unsigned int offset;
        int is_signed;
    } fields[] = {
        {"V12", 2u, 1}, {"I12", 4u, 1}, {"V5", 6u, 1}, {"I5", 8u, 1},
        {"V33", 10u, 1}, {"I33", 12u, 1}, {"P", 14u, 1}, {"EFF", 16u, 1},
        {"T", 18u, 1}, {"FAN", 20u, 0}
    };
    /* Defaults: a typical idle state. */
    double values[10] = {12.0, 5.0, 5.0, 1.0, 3.3, 1.0, 60.0, 88.0, 35.0, 0.0};
    char *token;
    char *save = NULL;
    size_t index;

    for (token = strtok_r(arguments, " \t", &save); token != NULL;
         token = strtok_r(NULL, " \t", &save)) {
        char *equals = strchr(token, '=');
        char *end = NULL;
        double value;
        int found = 0;

        if (equals == NULL) {
            return -1;
        }
        *equals = '\0';
        errno = 0;
        value = strtod(equals + 1, &end);
        if (errno != 0 || end == equals + 1 || *end != '\0') {
            return -1;
        }
        for (index = 0u; index < sizeof(fields) / sizeof(fields[0]); ++index) {
            if (strcmp(token, fields[index].key) == 0) {
                values[index] = value;
                found = 1;
            }
        }
        if (!found) {
            return -1;
        }
    }
    memset(frame, 0, PSU_FRAME_LENGTH);
    frame[0] = 0x51u;
    frame[1] = 0xe0u;
    for (index = 0u; index < sizeof(fields) / sizeof(fields[0]); ++index) {
        uint16_t encoded;

        if (psu_encode_linear11(values[index], fields[index].is_signed,
                                &encoded) != 0) {
            return -1;
        }
        write_le16(&frame[fields[index].offset], encoded);
    }
    return 0;
}

static int append_step(psu_replay_t *replay, size_t *capacity,
                       const replay_step_t *step)
{
    if (replay->step_count >= REPLAY_MAX_STEPS) {
        return -1;
    }
    if (replay->step_count == *capacity) {
        size_t new_capacity = *capacity == 0u ? 64u : *capacity * 2u;
        replay_step_t *grown = realloc(replay->steps,
                                       new_capacity * sizeof(*grown));

        if (grown == NULL) {
            return -1;
        }
        replay->steps = grown;
        *capacity = new_capacity;
    }
    replay->steps[replay->step_count++] = *step;
    return 0;
}

static char *trim(char *text)
{
    char *end;

    while (isspace((unsigned char)*text)) {
        ++text;
    }
    end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1])) {
        --end;
    }
    *end = '\0';
    return text;
}

int psu_replay_open(psu_replay_t **out_replay, const char *path,
                    char *error_buffer, size_t error_buffer_size)
{
    static const char default_handshake[] = "MSI MEG Ai1600T (SIMULATED)";
    psu_replay_t *replay;
    FILE *input;
    char line[REPLAY_LINE];
    unsigned int line_number = 0u;
    size_t capacity = 0u;

    if (out_replay == NULL || path == NULL) {
        set_error(error_buffer, error_buffer_size, 0u, "invalid argument");
        return PSU_ERR_INVALID_ARGUMENT;
    }
    *out_replay = NULL;
    replay = calloc(1u, sizeof(*replay));
    if (replay == NULL) {
        set_error(error_buffer, error_buffer_size, 0u, "out of memory");
        return PSU_ERR_NO_MEMORY;
    }
    replay->handshake[0] = 0xfau;
    replay->handshake[1] = 0x51u;
    memcpy(&replay->handshake[2], default_handshake, sizeof(default_handshake) - 1u);

    input = fopen(path, "r");
    if (input == NULL) {
        set_error(error_buffer, error_buffer_size, 0u, strerror(errno));
        free(replay);
        return PSU_ERR_IO;
    }
    while (fgets(line, sizeof(line), input) != NULL) {
        replay_step_t step;
        char *text;
        char *arguments;
        size_t length = 0u;

        ++line_number;
        if (strchr(line, '\n') == NULL && !feof(input)) {
            set_error(error_buffer, error_buffer_size, line_number, "line too long");
            goto fail;
        }
        text = trim(line);
        if (text[0] == '\0' || text[0] == '#') {
            continue;
        }
        arguments = text;
        while (*arguments != '\0' && !isspace((unsigned char)*arguments)) {
            ++arguments;
        }
        if (*arguments != '\0') {
            *arguments++ = '\0';
        }
        arguments = trim(arguments);
        memset(&step, 0, sizeof(step));

        if (strcmp(text, "handshake") == 0) {
            memset(replay->handshake, 0, sizeof(replay->handshake));
            if (parse_hex(arguments, replay->handshake, PSU_FRAME_LENGTH,
                          &length) != 0 || length < 2u) {
                set_error(error_buffer, error_buffer_size, line_number, "invalid handshake hex");
                goto fail;
            }
            continue;
        }
        if (strcmp(text, "repeat") == 0) {
            char *end = NULL;
            unsigned long count;

            errno = 0;
            count = strtoul(arguments, &end, 10);
            if (errno != 0 || end == arguments || *end != '\0' ||
                replay->step_count == 0u || count > REPLAY_MAX_STEPS) {
                set_error(error_buffer, error_buffer_size, line_number, "invalid repeat");
                goto fail;
            }
            step = replay->steps[replay->step_count - 1u];
            while (count-- > 0u) {
                if (append_step(replay, &capacity, &step) != 0) {
                    set_error(error_buffer, error_buffer_size, line_number, "too many steps");
                    goto fail;
                }
            }
            continue;
        }
        if (strcmp(text, "frame") == 0) {
            step.kind = STEP_FRAME;
            if (parse_hex(arguments, step.frame, PSU_FRAME_LENGTH, &length) != 0 ||
                length == 0u) {
                set_error(error_buffer, error_buffer_size, line_number, "invalid frame hex");
                goto fail;
            }
        } else if (strcmp(text, "values") == 0) {
            step.kind = STEP_FRAME;
            if (parse_values(arguments, step.frame) != 0) {
                set_error(error_buffer, error_buffer_size, line_number, "invalid values");
                goto fail;
            }
        } else if (strcmp(text, "timeout") == 0 && arguments[0] == '\0') {
            step.kind = STEP_TIMEOUT;
        } else if (strcmp(text, "late") == 0 && arguments[0] == '\0') {
            step.kind = STEP_LATE;
        } else if (strcmp(text, "nak") == 0 && arguments[0] == '\0') {
            step.kind = STEP_NAK;
        } else if (strcmp(text, "garbage") == 0 && arguments[0] == '\0') {
            step.kind = STEP_GARBAGE;
        } else if (strcmp(text, "disconnect") == 0) {
            char *end = NULL;
            unsigned long milliseconds;

            errno = 0;
            milliseconds = strtoul(arguments, &end, 10);
            if (errno != 0 || end == arguments || *end != '\0' ||
                milliseconds == 0u || milliseconds > 3600000u) {
                set_error(error_buffer, error_buffer_size, line_number, "invalid disconnect time");
                goto fail;
            }
            step.kind = STEP_DISCONNECT;
            step.milliseconds = (unsigned int)milliseconds;
        } else {
            set_error(error_buffer, error_buffer_size, line_number, "unknown directive");
            goto fail;
        }
        if (append_step(replay, &capacity, &step) != 0) {
            set_error(error_buffer, error_buffer_size, line_number, "too many steps");
            goto fail;
        }
    }
    if (ferror(input)) {
        set_error(error_buffer, error_buffer_size, 0u, "read error");
        goto fail;
    }
    (void)fclose(input);
    if (replay->step_count == 0u) {
        set_error(error_buffer, error_buffer_size, 0u, "scenario has no frames");
        psu_replay_close(replay);
        return PSU_ERR_INVALID_ARGUMENT;
    }
    *out_replay = replay;
    return PSU_OK;

fail:
    (void)fclose(input);
    psu_replay_close(replay);
    return PSU_ERR_INVALID_ARGUMENT;
}

void psu_replay_close(psu_replay_t *replay)
{
    if (replay == NULL) {
        return;
    }
    free(replay->steps);
    free(replay);
}

static int replay_disconnected(const psu_replay_t *replay)
{
    struct timespec now;

    if (replay->disconnected_until.tv_sec == 0 &&
        replay->disconnected_until.tv_nsec == 0) {
        return 0;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return 0;
    }
    if (now.tv_sec != replay->disconnected_until.tv_sec) {
        return now.tv_sec < replay->disconnected_until.tv_sec;
    }
    return now.tv_nsec < replay->disconnected_until.tv_nsec;
}

static void queue_push(psu_replay_t *replay, const uint8_t *frame)
{
    if (replay->queue_count == REPLAY_QUEUE) {
        memmove(replay->queue[0], replay->queue[1],
                (REPLAY_QUEUE - 1u) * PSU_FRAME_LENGTH);
        --replay->queue_count;
    }
    memcpy(replay->queue[replay->queue_count++], frame, PSU_FRAME_LENGTH);
}

static void queue_pop(psu_replay_t *replay, uint8_t *frame)
{
    memcpy(frame, replay->queue[0], PSU_FRAME_LENGTH);
    --replay->queue_count;
    memmove(replay->queue[0], replay->queue[1],
            replay->queue_count * PSU_FRAME_LENGTH);
}

static const replay_step_t *next_step(psu_replay_t *replay)
{
    const replay_step_t *step = &replay->steps[replay->position];

    replay->position = (replay->position + 1u) % replay->step_count;
    return step;
}

/* The next data frame for the "late" step: the next frame from the step
 * list or the last known one. Does not move the position. */
static void peek_data_frame(const psu_replay_t *replay, uint8_t *frame)
{
    size_t index;

    for (index = 0u; index < replay->step_count; ++index) {
        const replay_step_t *step =
            &replay->steps[(replay->position + index) % replay->step_count];

        if (step->kind == STEP_FRAME) {
            memcpy(frame, step->frame, PSU_FRAME_LENGTH);
            return;
        }
    }
    memcpy(frame, replay->last_frame, PSU_FRAME_LENGTH);
}

static int replay_exchange(psu_transport_t *transport, const uint8_t *transmit,
                           uint8_t *receive)
{
    psu_replay_t *replay = ((replay_transport_t *)transport)->replay;
    uint8_t response[PSU_FRAME_LENGTH];
    const replay_step_t *step;

    if (replay_disconnected(replay)) {
        return PSU_ERR_DISCONNECTED;
    }
    memset(receive, 0, PSU_FRAME_LENGTH);

    if (transmit[0] == 0xfau) {
        memcpy(response, replay->handshake, PSU_FRAME_LENGTH);
    } else if (transmit[0] == 0x51u && transmit[1] == 0xe0u) {
        step = next_step(replay);
        switch (step->kind) {
        case STEP_FRAME:
            memcpy(response, step->frame, PSU_FRAME_LENGTH);
            memcpy(replay->last_frame, step->frame, PSU_FRAME_LENGTH);
            replay->last_frame_valid = 1;
            break;
        case STEP_TIMEOUT:
            return PSU_ERR_TIMEOUT;
        case STEP_LATE:
            peek_data_frame(replay, response);
            queue_push(replay, response);
            return PSU_ERR_TIMEOUT;
        case STEP_NAK:
            memset(response, 0, sizeof(response));
            response[0] = 0x51u;
            response[1] = 0xe0u;
            response[2] = 0xfeu;
            break;
        case STEP_GARBAGE:
            memset(response, 0xa5, sizeof(response));
            break;
        case STEP_DISCONNECT:
        default:
            if (clock_gettime(CLOCK_MONOTONIC, &replay->disconnected_until) == 0) {
                replay->disconnected_until.tv_sec += (time_t)(step->milliseconds / 1000u);
                replay->disconnected_until.tv_nsec +=
                    (long)(step->milliseconds % 1000u) * 1000000L;
                if (replay->disconnected_until.tv_nsec >= 1000000000L) {
                    replay->disconnected_until.tv_nsec -= 1000000000L;
                    ++replay->disconnected_until.tv_sec;
                }
            }
            replay->queue_count = 0u;
            return PSU_ERR_DISCONNECTED;
        }
    } else {
        /* The simulation transport knows only the commands libpsu uses. */
        return PSU_ERR_PROTOCOL;
    }

    if (replay->queue_count > 0u) {
        /* A late response to an earlier request arrives first. */
        queue_pop(replay, receive);
        queue_push(replay, response);
    } else {
        memcpy(receive, response, PSU_FRAME_LENGTH);
    }
    return PSU_OK;
}

static int replay_drain(psu_transport_t *transport, unsigned int max_frames)
{
    psu_replay_t *replay = ((replay_transport_t *)transport)->replay;
    unsigned int drained = 0u;

    while (replay->queue_count > 0u && drained < max_frames) {
        uint8_t discard[PSU_FRAME_LENGTH];

        queue_pop(replay, discard);
        ++drained;
    }
    return (int)drained;
}

static void replay_transport_close(psu_transport_t *transport)
{
    replay_transport_t *self = (replay_transport_t *)transport;

    if (self == NULL) {
        return;
    }
    --self->replay->open_transports;
    free(self);
}

static const psu_transport_ops_t replay_ops = {
    "replay", replay_exchange, replay_drain, replay_transport_close
};

int psu_transport_replay_open(psu_transport_t **out_transport,
                              psu_replay_t *replay)
{
    replay_transport_t *self;

    *out_transport = NULL;
    if (replay == NULL) {
        return PSU_ERR_INVALID_ARGUMENT;
    }
    if (replay_disconnected(replay)) {
        return PSU_ERR_NOT_FOUND;
    }
    self = calloc(1u, sizeof(*self));
    if (self == NULL) {
        return PSU_ERR_NO_MEMORY;
    }
    self->base.ops = &replay_ops;
    self->replay = replay;
    ++replay->open_transports;
    *out_transport = &self->base;
    return PSU_OK;
}
