#define _POSIX_C_SOURCE 200809L

/*
 * libusb transport. Code moved from psu.c 1.2.0 without changing the
 * transfer logic: the same endpoints, lengths, timeouts and call order
 * (find the device, detach usbhid, claim, OUT then IN).
 * Only drain() is new, called solely with the
 * PSU_OPT_DRAIN_STALE_INPUT option (off by default).
 */

#include "psu_transport.h"

#include <libusb-1.0/libusb.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#define PSU_INTERFACE 0
#define PSU_ENDPOINT_OUT 0x02u
#define PSU_ENDPOINT_IN 0x81u
#define PSU_PACKET_LENGTH 64
#define PSU_DRAIN_TIMEOUT_MS 5u

typedef struct {
    psu_transport_t base;
    libusb_context *usb_context;
    libusb_device_handle *usb_handle;
    unsigned int timeout_ms;
    bool kernel_driver_detached;
    bool interface_claimed;
} usb_transport_t;

static int map_libusb_error(int error_code)
{
    switch (error_code) {
    case LIBUSB_ERROR_NO_DEVICE:
        return PSU_ERR_DISCONNECTED;
    case LIBUSB_ERROR_NOT_FOUND:
        return PSU_ERR_NOT_FOUND;
    case LIBUSB_ERROR_ACCESS:
        return PSU_ERR_ACCESS;
    case LIBUSB_ERROR_BUSY:
        return PSU_ERR_BUSY;
    case LIBUSB_ERROR_TIMEOUT:
        return PSU_ERR_TIMEOUT;
    default:
        return PSU_ERR_IO;
    }
}

static int open_matching_device(usb_transport_t *device, uint16_t vendor_id,
                                uint16_t product_id)
{
    libusb_device **device_list = NULL;
    ssize_t device_count;
    ssize_t index;
    int open_result = LIBUSB_ERROR_NOT_FOUND;

    device_count = libusb_get_device_list(device->usb_context, &device_list);
    if (device_count < 0) {
        return map_libusb_error((int)device_count);
    }
    for (index = 0; index < device_count; ++index) {
        struct libusb_device_descriptor descriptor;
        int descriptor_result = libusb_get_device_descriptor(device_list[index],
                                                              &descriptor);

        if (descriptor_result != LIBUSB_SUCCESS) {
            continue;
        }
        if (descriptor.idVendor == vendor_id && descriptor.idProduct == product_id) {
            open_result = libusb_open(device_list[index], &device->usb_handle);
            break;
        }
    }
    libusb_free_device_list(device_list, 1);
    return open_result == LIBUSB_SUCCESS ? PSU_OK : map_libusb_error(open_result);
}

static int usb_exchange(psu_transport_t *transport, const uint8_t *transmit,
                        uint8_t *receive)
{
    usb_transport_t *device = (usb_transport_t *)transport;
    int transferred = 0;
    int result;

    result = libusb_interrupt_transfer(device->usb_handle, PSU_ENDPOINT_OUT,
                                       (unsigned char *)(uintptr_t)transmit,
                                       PSU_PACKET_LENGTH, &transferred,
                                       device->timeout_ms);
    if (result != LIBUSB_SUCCESS) {
        return map_libusb_error(result);
    }
    if (transferred != PSU_PACKET_LENGTH) {
        return PSU_ERR_PARTIAL_TRANSFER;
    }

    memset(receive, 0, PSU_PACKET_LENGTH);
    transferred = 0;
    result = libusb_interrupt_transfer(device->usb_handle, PSU_ENDPOINT_IN,
                                       receive, PSU_PACKET_LENGTH, &transferred,
                                       device->timeout_ms);
    if (result != LIBUSB_SUCCESS) {
        return map_libusb_error(result);
    }
    if (transferred != PSU_PACKET_LENGTH) {
        return PSU_ERR_PARTIAL_TRANSFER;
    }
    return PSU_OK;
}

static int usb_drain(psu_transport_t *transport, unsigned int max_frames)
{
    usb_transport_t *device = (usb_transport_t *)transport;
    uint8_t discard[PSU_PACKET_LENGTH];
    unsigned int drained = 0u;

    while (drained < max_frames) {
        int transferred = 0;
        int result = libusb_interrupt_transfer(device->usb_handle,
                                               PSU_ENDPOINT_IN, discard,
                                               PSU_PACKET_LENGTH, &transferred,
                                               PSU_DRAIN_TIMEOUT_MS);

        if (result == LIBUSB_ERROR_TIMEOUT) {
            break;
        }
        if (result != LIBUSB_SUCCESS) {
            return map_libusb_error(result);
        }
        ++drained;
    }
    return (int)drained;
}

static void usb_close(psu_transport_t *transport)
{
    usb_transport_t *device = (usb_transport_t *)transport;

    if (device == NULL) {
        return;
    }
    if (device->usb_handle != NULL) {
        if (device->interface_claimed) {
            (void)libusb_release_interface(device->usb_handle, PSU_INTERFACE);
        }
        if (device->kernel_driver_detached) {
            (void)libusb_attach_kernel_driver(device->usb_handle,
                                               PSU_INTERFACE);
        }
        libusb_close(device->usb_handle);
    }
    if (device->usb_context != NULL) {
        libusb_exit(device->usb_context);
    }
    free(device);
}

static const psu_transport_ops_t usb_ops = {
    "usb", usb_exchange, usb_drain, usb_close
};

int psu_transport_usb_open(psu_transport_t **out_transport,
                           const psu_config_t *config)
{
    usb_transport_t *device;
    int result;

    *out_transport = NULL;
    device = calloc(1u, sizeof(*device));
    if (device == NULL) {
        return PSU_ERR_NO_MEMORY;
    }
    device->base.ops = &usb_ops;
    device->timeout_ms = config->timeout_ms;

    result = libusb_init(&device->usb_context);
    if (result != LIBUSB_SUCCESS) {
        free(device);
        return map_libusb_error(result);
    }
    result = open_matching_device(device, config->vendor_id,
                                  config->product_id);
    if (result != PSU_OK) {
        usb_close(&device->base);
        return result;
    }

    result = libusb_kernel_driver_active(device->usb_handle, PSU_INTERFACE);
    if (result == 1) {
        result = libusb_detach_kernel_driver(device->usb_handle, PSU_INTERFACE);
        if (result != LIBUSB_SUCCESS) {
            usb_close(&device->base);
            return map_libusb_error(result);
        }
        device->kernel_driver_detached = true;
    } else if (result < 0 && result != LIBUSB_ERROR_NOT_SUPPORTED) {
        usb_close(&device->base);
        return map_libusb_error(result);
    }

    result = libusb_claim_interface(device->usb_handle, PSU_INTERFACE);
    if (result != LIBUSB_SUCCESS) {
        usb_close(&device->base);
        return map_libusb_error(result);
    }
    device->interface_claimed = true;
    *out_transport = &device->base;
    return PSU_OK;
}
