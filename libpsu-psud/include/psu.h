#ifndef LIBPSU_PSU_H
#define LIBPSU_PSU_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PSU_DEFAULT_VID 0x0db0u
#define PSU_DEFAULT_PID 0xc9ebu

typedef struct psu_device psu_device_t;

typedef struct {
    uint16_t vendor_id;
    uint16_t product_id;
    unsigned int timeout_ms;
} psu_config_t;

typedef struct {
    int64_t timestamp_utc;
    double total_power_w;
    double efficiency_percent;
    double temperature_c;
    double voltage_12v;
    double current_12v;
    double voltage_5v;
    double current_5v;
    double voltage_3v3;
    double current_3v3;
    double fan_rpm;
} psu_telemetry_t;

enum {
    PSU_OK = 0,
    PSU_ERR_INVALID_ARGUMENT = -1000,
    PSU_ERR_NO_MEMORY = -1001,
    PSU_ERR_NOT_FOUND = -1002,
    PSU_ERR_ACCESS = -1003,
    PSU_ERR_BUSY = -1004,
    PSU_ERR_TIMEOUT = -1005,
    PSU_ERR_DISCONNECTED = -1006,
    PSU_ERR_PARTIAL_TRANSFER = -1007,
    PSU_ERR_PROTOCOL = -1008,
    PSU_ERR_IO = -1009,
    /* Since 1.3.0: returned only by the *_ex functions; psu_read() never returns them. */
    PSU_ERR_NAK = -1010
};

/*
 * 1.3.0 extensions. All types and functions below are new;
 * psu_telemetry_t, psu_config_t and the 1.2.0 functions kept their layout and
 * behaviour. The SONAME stays libpsu.so.1.
 */

#define PSU_FRAME_LENGTH 64u

/*
 * The quality field (uint32_t):
 *   bits 0..7   PSU_QUALITY_* flags;
 *   bits 8..17  fields with a hard error (PSU_FIELD_* << PSU_QUALITY_FIELD_SHIFT);
 *   bits 20..29 fields with a warning (PSU_FIELD_* << PSU_QUALITY_WARN_FIELD_SHIFT).
 * 0 means a sample without reservations.
 */
#define PSU_QUALITY_OK 0u
#define PSU_QUALITY_OUT_OF_RANGE 0x0001u  /* field outside the physical range of the device */
#define PSU_QUALITY_NON_FINITE 0x0002u    /* NaN or infinity */
#define PSU_QUALITY_IMPLAUSIBLE 0x0004u   /* consistency check (warning) */
#define PSU_QUALITY_PROTOCOL_ERROR 0x0008u /* frame rejected (capture only) */
/* Flags that exclude a sample from energy integration and charts. */
#define PSU_QUALITY_HARD_MASK (PSU_QUALITY_OUT_OF_RANGE | PSU_QUALITY_NON_FINITE | \
                               PSU_QUALITY_PROTOCOL_ERROR)

#define PSU_QUALITY_FLAGS_MASK 0xffu
#define PSU_QUALITY_FIELD_SHIFT 8u
#define PSU_QUALITY_WARN_FIELD_SHIFT 20u
enum {
    PSU_FIELD_TOTAL_POWER = 1 << 0,
    PSU_FIELD_EFFICIENCY = 1 << 1,
    PSU_FIELD_TEMPERATURE = 1 << 2,
    PSU_FIELD_VOLTAGE_12V = 1 << 3,
    PSU_FIELD_CURRENT_12V = 1 << 4,
    PSU_FIELD_VOLTAGE_5V = 1 << 5,
    PSU_FIELD_CURRENT_5V = 1 << 6,
    PSU_FIELD_VOLTAGE_3V3 = 1 << 7,
    PSU_FIELD_CURRENT_3V3 = 1 << 8,
    PSU_FIELD_FAN = 1 << 9
};

/* USB transport options (psu_options_t.flags). Off by default:
 * without them the traffic on the wire is identical to 1.2.0. */
#define PSU_OPT_DRAIN_STALE_INPUT 0x0001u /* read stale IN frames before a request */
#define PSU_OPT_RETRY_ONCE 0x0002u        /* one retry after timeout/bad frame/NAK */

typedef struct psu_replay psu_replay_t;

typedef struct {
    unsigned int struct_size;     /* sizeof(psu_options_t) */
    unsigned int flags;           /* PSU_OPT_* */
    psu_replay_t *replay;         /* != NULL: transport symulacyjny zamiast USB */
} psu_options_t;

typedef struct {
    psu_telemetry_t telemetry;
    uint32_t quality;              /* see the description of the quality field above */
    uint8_t frame[PSU_FRAME_LENGTH]; /* raw 51 E0 response */
    unsigned int frame_length;     /* 0 when the transfer failed */
    unsigned int attempts;         /* 1, or 2 after a retry */
    unsigned int drained_frames;   /* number of stale frames discarded */
} psu_reading_t;

/* Physical range of a field for a given model. */
typedef struct {
    double minimum;
    double maximum;
} psu_range_t;

typedef struct {
    uint16_t vendor_id;
    uint16_t product_id;
    const char *name;
    psu_range_t total_power_w;
    psu_range_t efficiency_percent;
    psu_range_t temperature_c;
    psu_range_t voltage_12v;
    psu_range_t current_12v;
    psu_range_t voltage_5v;
    psu_range_t current_5v;
    psu_range_t voltage_3v3;
    psu_range_t current_3v3;
    psu_range_t fan_rpm;
} psu_model_t;

psu_options_t psu_default_options(void);
int psu_init_ex(psu_device_t **out_device, const psu_config_t *config,
                const psu_options_t *options);
/* Validated read. PSU_OK means a well-formed frame; the quality of the values
 * is in out_reading->quality. On error, frame_length > 0 means that
 * a raw frame was received (e.g. NAK or a bad frame). */
int psu_read_ex(psu_device_t *device, psu_reading_t *out_reading);
/* Copy of the FA 51 handshake response from the last psu_init*. */
int psu_get_handshake_frame(const psu_device_t *device,
                            uint8_t out_frame[PSU_FRAME_LENGTH]);

/* Model and validation (no hardware access). */
const psu_model_t *psu_model_find(uint16_t vendor_id, uint16_t product_id);
const psu_model_t *psu_model_default(void);
uint32_t psu_validate(const psu_model_t *model, const psu_telemetry_t *telemetry);
int psu_decode_frame(const uint8_t *frame, size_t length,
                     psu_telemetry_t *out_telemetry);
int psu_frame_is_nak(const uint8_t *frame, size_t length);
const char *psu_quality_name(uint32_t flag);

/* Simulation transport (replays frames and scenarios from a file). */
int psu_replay_open(psu_replay_t **out_replay, const char *path,
                    char *error_buffer, size_t error_buffer_size);
void psu_replay_close(psu_replay_t *replay);

psu_config_t psu_default_config(void);
int psu_init(psu_device_t **out_device, const psu_config_t *config);
int psu_read(psu_device_t *device, psu_telemetry_t *out_telemetry);
void psu_close(psu_device_t *device);
const char *psu_strerror(int error_code);

/* Since 1.4.0: library version, e.g. "1.4.0" (diagnostics). */
const char *psu_library_version(void);

#ifdef __cplusplus
}
#endif

#endif
