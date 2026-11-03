/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * STK1150 bridge initialisation.
 * Port of the init sequence in gvusb2-vid.c from
 * Isaac-Lozano/GV-USB2-Driver: GPIO setup, slave-IC hard reset of the
 * TW9910, then the exact "phase3" register table.
 */
#include <stddef.h>
#include <unistd.h>

#include "internal.h"

struct regval {
    uint16_t reg;
    uint8_t val;
};

/* exact phase3 table from the kernel driver (order preserved) */
static const struct regval stk1150_init_table[] = {
    { 0x000d, 0x00 }, { 0x000f, 0x00 }, { 0x0018, 0x10 },
    { 0x001b, 0x0e }, { 0x001c, 0x46 }, { 0x001a, 0x14 },
    { 0x0019, 0x00 }, { 0x0300, 0x12 }, { 0x0350, 0x41 },
    { 0x0351, 0x00 }, { 0x0352, 0x00 }, { 0x0353, 0x00 },
    { 0x0300, 0x80 }, { 0x0018, 0x10 }, { 0x0103, 0x00 },
    { 0x0100, 0x33 }, { 0x0202, 0x08 },
    { 0xffff, 0xff }   /* sentinel */
};

int gvusb2_stk1150_init(gvusb2_ctx *c)
{
    const struct regval *t;
    uint8_t reg0;
    int r;

    /* GPIO: video-decoder reset pin -> output, and high */
    r = gvusb2_reg_set_mask(c, 0x0002, 0x08, 0x08);
    if (r) return r;
    r = gvusb2_reg_set_mask(c, 0x0000, 0x08, 0x08);
    if (r) return r;

    /*
     * Hard-reset the TW9910 by toggling its reset GPIO pin
     * (active low, 10-20 ms either way in the kernel driver).
     */
    r = gvusb2_reg_read(c, 0x0000, &reg0);
    if (r) return r;
    r = gvusb2_reg_write(c, 0x0000, (uint8_t)(reg0 & ~0x08));
    if (r) return r;
    usleep(15000);
    r = gvusb2_reg_write(c, 0x0000, (uint8_t)((reg0 & 0xf7) | 0x08));
    if (r) return r;
    usleep(15000);

    /* main register table */
    for (t = stk1150_init_table; t->reg != 0xffff; t++) {
        r = gvusb2_reg_write(c, t->reg, t->val);
        if (r) return r;
    }

    /* I2C bus setup: 0x0202 clock divider is in the table above;
     * disable the alternate I2C controller. */
    return gvusb2_reg_write(c, 0x02ff, 0x00);
}

int gvusb2_stk1150_stream_start(gvusb2_ctx *c)
{
    int r = gvusb2_reg_write(c, 0x0100, 0xb3);   /* capture on */
    if (r) return r;
    return gvusb2_reg_write(c, 0x0103, 0x00);    /* no VBI */
}

int gvusb2_stk1150_stream_stop(gvusb2_ctx *c)
{
    int r = gvusb2_reg_write(c, 0x0100, 0x33);   /* capture off */
    if (r) return r;
    return gvusb2_reg_write(c, 0x0103, 0x00);
}
