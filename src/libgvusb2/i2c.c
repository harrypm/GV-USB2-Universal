/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * The STK1150 exposes an I2C master block at bridge regs 0x0200-0x0209.
 * Port of gvusb2-i2c.c from Isaac-Lozano/GV-USB2-Driver, with one fix:
 * the kernel driver's busy-wait never increments its attempt counter
 * (infinite-loop bug); this version is bounded.
 */
#include <unistd.h>

#include "internal.h"

/* I2C block registers */
#define I2C_CTRL      0x0200
#define I2C_STATUS    0x0201
#define I2C_CLKDIV    0x0202
#define I2C_ADDR_W    0x0203
#define I2C_SUBADDR_W 0x0204
#define I2C_DATA_W    0x0205
#define I2C_SUBADDR_R 0x0208
#define I2C_DATA_R    0x0209

#define I2C_WRITE_GO  0x05
#define I2C_READ_GO   0x60
#define I2C_FLAG_W    0x04
#define I2C_FLAG_R    0x01

static int i2c_busy_wait(gvusb2_ctx *c, uint8_t wait_mask)
{
    int i;

    for (i = 0; i < 100; i++) {
        uint8_t flag;
        int r = gvusb2_reg_read(c, I2C_STATUS, &flag);
        if (r != GVUSB2_OK)
            return r;
        if (flag & wait_mask)
            return GVUSB2_OK;
        usleep(200);
    }
    gvusb2_set_err(c, "i2c busy-wait timed out (mask 0x%02x)", wait_mask);
    return GVUSB2_ERR_I2C_TIMEOUT;
}

static int i2c_write_locked(gvusb2_ctx *c, uint8_t addr, uint8_t reg,
                            uint8_t val)
{
    int r;

    r = gvusb2_reg_write(c, I2C_ADDR_W, (uint8_t)(addr << 1));
    if (r) return r;
    r = gvusb2_reg_write(c, I2C_SUBADDR_W, reg);
    if (r) return r;
    r = gvusb2_reg_write(c, I2C_DATA_W, val);
    if (r) return r;
    r = gvusb2_reg_write(c, I2C_CTRL, I2C_WRITE_GO);
    if (r) return r;
    return i2c_busy_wait(c, I2C_FLAG_W);
}

static int i2c_read_locked(gvusb2_ctx *c, uint8_t addr, uint8_t reg,
                           uint8_t *val)
{
    int r;

    r = gvusb2_reg_write(c, I2C_ADDR_W, (uint8_t)((addr << 1) | 1));
    if (r) return r;
    r = gvusb2_reg_write(c, I2C_SUBADDR_R, reg);
    if (r) return r;
    r = gvusb2_reg_write(c, I2C_CTRL, I2C_READ_GO);
    if (r) return r;
    r = i2c_busy_wait(c, I2C_FLAG_R);
    if (r) return r;
    return gvusb2_reg_read(c, I2C_DATA_R, val);
}

/*
 * Each transaction is several bridge register accesses; serialise them
 * so concurrent callers (e.g. a signal poll while a procamp control is
 * being set) cannot interleave.
 */
int gvusb2_i2c_write(gvusb2_ctx *c, uint8_t addr, uint8_t reg, uint8_t val)
{
    int r;

    pthread_mutex_lock(&c->i2c_lock);
    r = i2c_write_locked(c, addr, reg, val);
    pthread_mutex_unlock(&c->i2c_lock);
    return r;
}

int gvusb2_i2c_read(gvusb2_ctx *c, uint8_t addr, uint8_t reg, uint8_t *val)
{
    int r;

    pthread_mutex_lock(&c->i2c_lock);
    r = i2c_read_locked(c, addr, reg, val);
    pthread_mutex_unlock(&c->i2c_lock);
    return r;
}

/* convenience wrappers for the TW9910 at its fixed address */
int gvusb2_tw_write(gvusb2_ctx *c, uint8_t reg, uint8_t val)
{
    return gvusb2_i2c_write(c, GVUSB2_TW9910_ADDR, reg, val);
}

int gvusb2_tw_read(gvusb2_ctx *c, uint8_t reg, uint8_t *val)
{
    return gvusb2_i2c_read(c, GVUSB2_TW9910_ADDR, reg, val);
}

int gvusb2_tw_set_mask(gvusb2_ctx *c, uint8_t reg, uint8_t mask, uint8_t val)
{
    uint8_t old;
    int r = gvusb2_tw_read(c, reg, &old);
    if (r != GVUSB2_OK)
        return r;
    return gvusb2_tw_write(c, reg, (uint8_t)((old & ~mask) | (val & mask)));
}
