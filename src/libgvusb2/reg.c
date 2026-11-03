/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * STK1150 bridge register access.
 *
 * Port of gvusb2-core.c from Isaac-Lozano/GV-USB2-Driver:
 *   read : bmRequestType 0xC0 (IN|VENDOR|DEVICE), bRequest 0x00,
 *          wValue 0x0000, wIndex = register, wLength 1
 *   write: bmRequestType 0x40 (OUT|VENDOR|DEVICE), bRequest 0x01,
 *          wValue = data byte, wIndex = register, wLength 0
 * Note the write quirk: the data byte travels in wValue with an
 * empty body.
 */
#include "internal.h"

#define GVUSB2_CTRL_TIMEOUT_MS 1000

int gvusb2_reg_read(gvusb2_ctx *c, uint16_t reg, uint8_t *val)
{
    int r = libusb_control_transfer(
        c->dh,
        LIBUSB_ENDPOINT_IN | LIBUSB_REQUEST_TYPE_VENDOR |
            LIBUSB_RECIPIENT_DEVICE,
        0x00, 0x0000, reg, val, 1, GVUSB2_CTRL_TIMEOUT_MS);

    if (r < 0) {
        gvusb2_set_err(c, "reg read 0x%04x failed: %s", reg,
                       libusb_error_name(r));
        return GVUSB2_ERR_USB;
    }
    if (r != 1) {
        gvusb2_set_err(c, "reg read 0x%04x: short transfer (%d bytes)", reg, r);
        return GVUSB2_ERR_USB;
    }
    return GVUSB2_OK;
}

int gvusb2_reg_write(gvusb2_ctx *c, uint16_t reg, uint8_t val)
{
    int r = libusb_control_transfer(
        c->dh,
        LIBUSB_ENDPOINT_OUT | LIBUSB_REQUEST_TYPE_VENDOR |
            LIBUSB_RECIPIENT_DEVICE,
        0x01, val, reg, NULL, 0, GVUSB2_CTRL_TIMEOUT_MS);

    if (r < 0) {
        gvusb2_set_err(c, "reg write 0x%04x = 0x%02x failed: %s", reg, val,
                       libusb_error_name(r));
        return GVUSB2_ERR_USB;
    }
    return GVUSB2_OK;
}

int gvusb2_reg_set_mask(gvusb2_ctx *c, uint16_t reg, uint8_t mask, uint8_t val)
{
    uint8_t old;
    int r = gvusb2_reg_read(c, reg, &old);
    if (r != GVUSB2_OK)
        return r;
    return gvusb2_reg_write(c, reg, (uint8_t)((old & ~mask) | (val & mask)));
}
