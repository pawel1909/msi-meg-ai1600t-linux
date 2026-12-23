# The `libpsu` library

Header: `libpsu-psud/include/psu.h` (installed as `/usr/include/psu.h`).
SONAME: `libpsu.so.1`. Plain C17, depends only on libusb-1.0.

```c
psu_config_t psu_default_config(void);
int psu_init(psu_device_t **out_device, const psu_config_t *config);
int psu_read(psu_device_t *device, psu_telemetry_t *out_telemetry);
void psu_close(psu_device_t *device);
const char *psu_strerror(int error_code);
const char *psu_library_version(void);

/* extended interface */
psu_options_t psu_default_options(void);
int psu_init_ex(psu_device_t **out_device, const psu_config_t *config,
                const psu_options_t *options);
int psu_read_ex(psu_device_t *device, psu_reading_t *out_reading);
int psu_get_handshake_frame(const psu_device_t *device,
                            uint8_t out_frame[PSU_FRAME_LENGTH]);
const psu_model_t *psu_model_find(uint16_t vendor_id, uint16_t product_id);
const psu_model_t *psu_model_default(void);
uint32_t psu_validate(const psu_model_t *model, const psu_telemetry_t *t);
int psu_decode_frame(const uint8_t *frame, size_t length, psu_telemetry_t *t);
int psu_frame_is_nak(const uint8_t *frame, size_t length);
const char *psu_quality_name(uint32_t flag);
int psu_replay_open(psu_replay_t **out_replay, const char *path,
                    char *error_buffer, size_t error_buffer_size);
void psu_replay_close(psu_replay_t *replay);
```

`psu_device_t` is opaque. Every handle has its own libusb context; there is no
global state. `psu_default_config()` sets VID `0x0db0`, PID `0xc9eb` and a
1000 ms timeout; passing `NULL` to `psu_init` selects the same values.

## Example

```c
#include <psu.h>
#include <stdio.h>

int main(void)
{
    psu_device_t *device = NULL;
    psu_telemetry_t sample;
    int result = psu_init(&device, NULL);

    if (result != PSU_OK) {
        fprintf(stderr, "psu_init: %s\n", psu_strerror(result));
        return 1;
    }
    result = psu_read(device, &sample);
    if (result == PSU_OK) {
        printf("%lld %.2f W %.2f C\n", (long long)sample.timestamp_utc,
               sample.total_power_w, sample.temperature_c);
    } else {
        fprintf(stderr, "psu_read: %s\n", psu_strerror(result));
    }
    psu_close(device);
    return result == PSU_OK ? 0 : 1;
}
```

```bash
cc -std=c17 -Wall -Wextra example.c -lpsu -o example
```

Do not run such a program while `psud.service` is running: the HID interface has
one owner and you would get `PSU_ERR_BUSY`. Ordinary applications should use the
[HTTP API](HTTP_API.md) instead.

## Extended options (`psu_init_ex`)

Start from `psu_default_options()` (it sets `struct_size`).

| Flag | Default | Effect |
|---|---|---|
| `PSU_OPT_DRAIN_STALE_INPUT` | off | reads up to 4 stale IN frames before a request (5 ms timeout) |
| `PSU_OPT_RETRY_ONCE` | off | repeats the same `51 E0` command once after a timeout, bad/short frame or NAK |

Both are experimental and not verified on hardware. `replay != NULL` replaces
USB with the simulator (scenario format: [TESTING.md](TESTING.md)).

## Quality of a reading (`psu_read_ex`)

`psu_reading_t` holds `telemetry`, `quality`, the raw `frame`, `attempts` and
`drained_frames`. `quality` is a bit mask, 0 = good:

| Bits | Meaning |
|---|---|
| `PSU_QUALITY_OUT_OF_RANGE` (1) | value outside the physical range of the model |
| `PSU_QUALITY_NON_FINITE` (2) | NaN or infinity |
| `PSU_QUALITY_IMPLAUSIBLE` (4) | warning: possible but unusual (e.g. 12 V outside ±5 %) |
| `PSU_QUALITY_PROTOCOL_ERROR` (8) | frame does not match the protocol |
| 8–17 (`PSU_QUALITY_FIELD_SHIFT`) | which fields have a hard error (`PSU_FIELD_*`) |
| 20–29 (`PSU_QUALITY_WARN_FIELD_SHIFT`) | which fields have only a warning |

`PSU_QUALITY_HARD_MASK` (1 | 2 | 8 = 11) marks a bad sample: psud stores it but
leaves it out of energy, aggregates and events. Ranges are in
`src/psu_model.c`, warning thresholds in `src/psu_validate.c`.

## Error codes

| Code | Meaning |
|---|---|
| `PSU_OK` | success |
| `PSU_ERR_INVALID_ARGUMENT` | bad pointer or configuration |
| `PSU_ERR_NO_MEMORY` | out of memory while creating the handle |
| `PSU_ERR_NOT_FOUND` | no such device |
| `PSU_ERR_ACCESS` | no permission to open the USB device |
| `PSU_ERR_BUSY` | the interface is used by another process |
| `PSU_ERR_TIMEOUT` | transfer timeout |
| `PSU_ERR_DISCONNECTED` | device unplugged |
| `PSU_ERR_PARTIAL_TRANSFER` | fewer than 64 bytes transferred |
| `PSU_ERR_PROTOCOL` | response header does not match the request |
| `PSU_ERR_IO` | other I/O error |
| `PSU_ERR_NAK` | NAK response (`psu_read_ex` only) |

After a failed `psu_init` the output pointer stays `NULL`; `psu_close(NULL)` is
safe. After a failed read the daemon closes the handle and reconnects rather
than assuming the interface is still in a good state.

## Threads and ABI

Do not call one handle from several threads at once. New versions only add
symbols; the layout of `psu_telemetry_t` and the SONAME stay unchanged.
`src/psu_internal.h` exposes the decoder to tests only and is not part of the
ABI.
