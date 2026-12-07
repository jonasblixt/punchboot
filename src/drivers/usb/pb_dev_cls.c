/**
 * Punch BOOT
 *
 * Copyright (C) 2023 Jonas Blixt <jonas@blxt.se>
 *
 * SPDX-License-Identifier: BSD-3-Clause
 *
 */

#include <drivers/usb/pb_dev_cls.h>
#include <drivers/usb/usbd.h>
#include <pb/cm.h>
#include <pb/device_uuid.h>
#include <pb/pb.h>
#include <stdint.h>
#include <string.h>
#include <uuid.h>

#ifndef PB_USB_VID
#define PB_USB_VID 0x1209
#endif

#ifndef PB_USB_PID
#define PB_USB_PID 0x2019
#endif

/**
 *
 *  Endpoint 0 <--> USB Configuration endpoint
 *  Endpoint 1 <--> BULK IN, Data from device to host
 *  Endpoint 2 <--> BULK OUT, Data from host to device
 *
 */

static const struct usbd_descriptors descriptors =
{
    .language = {
        .bLength = 0x04,              // Length of descriptor
        .bDescriptorType = USB_DESC_TYPE_STRING, // Language descriptor
        .wLang = USB_LANG_EN_US,
    },
    .qualifier = {
        .bLength = 0x0A,              // USB_DEV_QUALIFIER_DESC_LEN,
        .bDescriptorType = USB_DESC_TYPE_QUALIFIER,
        .bcdUSB = USB_BCD_USB_2_0,
        .bDeviceClass = 0x00,         // USB_DEV_DESC_DEV_CLASS,
        .bDeviceSubClass = 0x00,      // USB_DEV_DESC_DEV_SUBCLASS,
        .bDeviceProtocol = 0x00,      // USB_DEV_DESC_DEV_PROTOCOL,
        .bMaxPacketSize0 = 0x40,      // USB_DEV_DESC_EP0_MAXPACKETSIZE,
        .bNumConfigurations = 0x01,   // USB_DEV_DESC_NUM_OT_SPEED_CONF,
        .bReserved = 0                // USB_DEV_DESC_RESERVED
    },
    .device = {
        .bLength = 0x12,              // length of this descriptor
        .bDescriptorType = USB_DESC_TYPE_DEVICE,
        .bcdUSB = USB_BCD_USB_2_0,
        .bDeviceClass = 0x00,         // Device class (specified in interface descriptor)
        .bDeviceSubClass = 0x00,      // Device Subclass (specified in interface descriptor)
        .bDeviceProtocol = 0x00,      // Device Protocol (specified in interface descriptor)
        .bMaxPacketSize = 0x40,       // Max packet size for control endpoint
        .idVendor = PB_USB_VID,
        .idProduct = PB_USB_PID,
        .bcdDevice = 0x0000,          // Device revsion
        .iManufacturer = 0x01,        // Index of  Manufacturer string descriptor
        .iProduct = 0x01,             // Index of Product string descriptor
        .iSerialNumber = 0x02,        // Index of serial number string descriptor
        .bNumConfigurations = 0x01,   // Number of configurations
    },
    .config = {
        .bLength = 0x09,
        .bDescriptorType = USB_DESC_TYPE_CONFIG,
        .wTotalLength = 0x20,         // len = sizeof(config) + sizeof(interface) + no_eps * sizeof(endpoint)
        .bNumInterfaces = 0x01,       // Number of interfaces
        .bConfigurationValue = 0x01,  // Number to select for this configuration
        .iConfiguration = 0x00,       // No string descriptor
        .bmAttributes = USB_CONFIG_ATTR_ONE, // Bus powered, no remote wakeup
        .MaxPower = USB_MAX_POWER_500MA
    },
    .interface = {
        .bLength = 0x09,
        .bDescriptorType = USB_DESC_TYPE_INTERFACE,
        .bInterfaceNumber = 0x00,     // This interface = #0
        .bAlternateSetting = 0x00,    // Alternate setting
        .bNumEndpoints = 0x02,        // Number of endpoints for this interface
        .bInterfaceClass = USB_CLASS_VENDOR,
        .bInterfaceSubClass = USB_CLASS_VENDOR,
        .bInterfaceProtocol = USB_CLASS_VENDOR,
        .iInterface = 0,              // No string descriptor
    },
    .eps = {
        {
            .bLength = 0x07,
            .bDescriptorType = USB_DESC_TYPE_ENDPOINT,
            .bEndpointAddress = USB_EP_ADDR_IN | 1, // EP1_IN (PB -> HOST)
            .bmAttributes = USB_EP_ATTR_BULK,
            .wMaxPacketSize = 0x0200,
            .bInterval = 0x00,
        },
        {
            .bLength = 0x07,
            .bDescriptorType = USB_DESC_TYPE_ENDPOINT,
            .bEndpointAddress = 2, // EP2_OUT (HOST -> PB)
            .bmAttributes = USB_EP_ATTR_BULK,
            .wMaxPacketSize = 0x0200,
            .bInterval = 0x00,
        },
    }
};

static void usb_string(struct usb_string_descriptor *desc, const char *str)
{
    memset(desc, 0, sizeof(*desc));
    desc->bLength = strlen(str) * 2 + 2;
    desc->bDescriptorType = USB_DESC_TYPE_STRING;

    for (unsigned int i = 0; i < strlen(str); i++)
        desc->unicode[i] = str[i];
}

static struct usb_string_descriptor *get_string_descriptor(uint8_t idx)
{
    static struct usb_string_descriptor usb_str_desc;
    uuid_t device_uu;
    char device_uu_str[37];

    if (idx == 1) {
        usb_string(&usb_str_desc, "Punchboot");
    } else if (idx == 2) {
        /* A device whose identity can't be read has the nil UUID. Command
         * mode isn't set up on one (command-mode.md 2.1): this is for a
         * stack that runs without it */
        if (device_uuid(device_uu) != PB_OK)
            uuid_clear(device_uu);

        uuid_unparse(device_uu, device_uu_str);
        usb_string(&usb_str_desc, device_uu_str);
    } else {
        /* An index the class doesn't have: stalled (D-073) */
        return NULL;
    }

    return &usb_str_desc;
}

int pb_dev_cls_init(void)
{
    static const struct usbd_cls_config cls_config = {
        .desc = &descriptors,
        .get_string_descriptor = get_string_descriptor,
    };

    return usbd_init_cls(&cls_config);
}

int pb_dev_cls_write(const void *buf, size_t length)
{
    return usbd_xfer_start(USB_EP1_IN, (void *)buf, length);
}

int pb_dev_cls_read(void *buf, size_t length)
{
    return usbd_xfer_start(USB_EP2_OUT, buf, length);
}

int pb_dev_cls_xfer_complete(void)
{
    return usbd_xfer_complete();
}

/*
 * Command mode's transport on USB (usb.md 2, pb/cm.h): the class on the usbd
 * stack, over the controller that plat_cm_init() registered.
 */

/* The class first: usbd_init() enumerates with its descriptors */
int cm_transport_init(void)
{
    int rc = pb_dev_cls_init();

    if (rc != PB_OK)
        return rc;

    return usbd_init();
}

int cm_transport_connect(void)
{
    return usbd_connect();
}

int cm_transport_disconnect(void)
{
    return usbd_disconnect();
}

int cm_transport_read(void *buf, size_t length)
{
    return pb_dev_cls_read(buf, length);
}

int cm_transport_write(const void *buf, size_t length)
{
    return pb_dev_cls_write(buf, length);
}

int cm_transport_complete(void)
{
    return pb_dev_cls_xfer_complete();
}
