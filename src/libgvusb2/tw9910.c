/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * TW9910 video decoder programming.
 *
 * The init table ("phase6") and procamp defaults come from
 * gvusb2-v4l2.c of Isaac-Lozano/GV-USB2-Driver; the standard-selection
 * and stream on/off register sequences are ports of tw9910_s_std() and
 * tw9910_s_stream() from the mainline Linux tw9910 driver
 * (drivers/media/i2c/tw9910.c).
 */
#include <stddef.h>
#include <unistd.h>

#include "internal.h"

/* TW9910 registers (names follow the mainline driver) */
enum {
    TW_ID         = 0x00,  /* Product ID Code */
    TW_STATUS1    = 0x01,  /* Chip Status I (bit0 = HLOCK) */
    TW_INFORM     = 0x02,  /* Input Format */
    TW_OPFORM     = 0x03,  /* Output Format Control */
    TW_OUTCTR1    = 0x05,  /* Output Control I */
    TW_ACNTL1     = 0x06,  /* Analog Control 1 (power-downs, SRESET) */
    TW_CROP_HI    = 0x07,  /* Cropping, High */
    TW_VDELAY_LO  = 0x08,  /* Vertical Delay, Low */
    TW_VACTIVE_LO = 0x09,  /* Vertical Active, Low */
    TW_HDELAY_LO  = 0x0a,  /* Horizontal Delay, Low */
    TW_HACTIVE_LO = 0x0b,  /* Horizontal Active, Low */
    TW_BRIGHT     = 0x10,
    TW_CONTRAST   = 0x11,
    TW_SHARPNESS  = 0x12,
    TW_SAT_U      = 0x13,
    TW_SAT_V      = 0x14,
    TW_HUE        = 0x15,
    TW_VBICNTL    = 0x19,
    TW_ACNTL2     = 0x1a,  /* Analog Control 2 (PLL power-down) */
    TW_OUTCTR2    = 0x1b,
    TW_VVBI       = 0x55,
    TW_OVSEND     = 0x6e,
};

struct tw_regval {
    uint8_t reg;
    uint8_t val;
};

/* kernel driver's phase6 init table (order preserved) */
static const struct tw_regval phase6[] = {
    { 0x06, 0x00 },   /* ACNTL1: power everything up */
    { 0x03, 0xa2 },   /* OPFORM */
    { 0x05, 0x01 },   /* OUTCTR1 */
    { 0x19, 0xde },   /* VBICNTL: MPOUT = FIELD */
    { 0x1a, 0x0f },   /* ACNTL2 */
    { 0x1b, 0x00 },   /* OUTCTR2 */
    { 0x6e, 0x28 },   /* OVSEND */
    { 0x06, 0x80 },   /* ACNTL1: SRESET (self-clearing) */
    { 0xff, 0xff }
};

/* procamp defaults written by the kernel driver's
 * v4l2_ctrl_handler_setup() at probe */
static const struct tw_regval procamp_defaults[] = {
    /* brightness 0 (kernel state: tw[10]=0; the old 0x80 overshot
     * and produced the green cast — A/B diff 2026-11-03) */
    { TW_BRIGHT,    0x00 },
    { TW_CONTRAST,  0x80 },
    { TW_SAT_U,     0x80 },
    { TW_SAT_V,     0x80 },
    { TW_HUE,       0x00 },
    { TW_SHARPNESS, 0x50 },  /* ctrl 0 -> (0&0x0f)|0x50 */
    { 0xff, 0xff }
};

int gvusb2_tw9910_init(gvusb2_ctx *c)
{
    const struct tw_regval *t;
    uint8_t id;
    int r;

    for (t = procamp_defaults; t->reg != 0xff; t++) {
        r = gvusb2_tw_write(c, t->reg, t->val);
        if (r) return r;
    }

    for (t = phase6; t->reg != 0xff; t++) {
        r = gvusb2_tw_write(c, t->reg, t->val);
        if (r) return r;
    }

    /* SRESET is self-clearing; give the decoder a moment */
    usleep(2000);

    /* read the ID to learn the silicon revision (used on stream stop) */
    r = gvusb2_tw_read(c, TW_ID, &id);
    if (r) return r;
    if (((id & 0xf8) >> 3) != 0x0b) {
        gvusb2_set_err(c, "TW9910 ID mismatch: got 0x%02x "
                         "(expected ID nibble 0x0b) — I2C path broken?",
                         id);
        return GVUSB2_ERR_INVALID;
    }
    c->tw9910_rev = id & 0x07;
    if (c->tw9910_rev > 1) {
        gvusb2_set_err(c, "TW9910 revision %d unsupported", c->tw9910_rev);
        return GVUSB2_ERR_INVALID;
    }
    return GVUSB2_OK;
}

/* port of mainline tw9910_s_std(): hact = 720, hdelay = 15 */
int gvusb2_tw9910_set_std(gvusb2_ctx *c, gvusb2_standard std)
{
    const unsigned hact = 720, hdelay = 15;
    unsigned vact, vdelay;
    uint8_t crop_hi;
    int r;

    if (std == GVUSB2_NTSC) {
        vact = 240;
        vdelay = 18;
        r = gvusb2_tw_set_mask(c, TW_VVBI, 0x10, 0x10);
    } else {
        vact = 288;
        vdelay = 24;
        r = gvusb2_tw_set_mask(c, TW_VVBI, 0x10, 0x00);
    }
    if (r) return r;

    crop_hi = (uint8_t)(((vdelay >> 2) & 0xc0) |
                        ((vact >> 4) & 0x30) |
                        ((hdelay >> 6) & 0x0c) |
                        ((hact >> 8) & 0x03));
    r = gvusb2_tw_write(c, TW_CROP_HI, crop_hi);
    if (r) return r;
    r = gvusb2_tw_write(c, TW_VDELAY_LO, (uint8_t)vdelay);
    if (r) return r;
    return gvusb2_tw_write(c, TW_VACTIVE_LO, (uint8_t)vact);
}

/* port of the kernel driver's vidioc_s_input(): INFORM mux bits.
 * composite = composite decode + Mux0; S-Video = S decode + Mux1 */
int gvusb2_tw9910_set_input(gvusb2_ctx *c, gvusb2_input in)
{
    uint8_t inform;
    uint8_t val = (in == GVUSB2_SVIDEO) ? 0x14 : 0x00;
    int r = gvusb2_tw_read(c, TW_INFORM, &inform);
    if (r) return r;
    return gvusb2_tw_write(c, TW_INFORM, (uint8_t)((inform & 0xc3) | val));
}

/*
 * Stream start = the kernel driver's start_streaming() TW9910 part:
 * the crop-window override, then mainline tw9910_s_stream(1)
 * (outputs enabled + power up).
 */
int gvusb2_tw9910_stream_start(gvusb2_ctx *c)
{
    int r;

    /*
     * HLOCK wait (A/B diff insight, 2026-11-03): the kernel driver
     * streams seconds after probe, by which time the TW9910 has
     * HLOCK'd (STATUS1 bit0). In that locked state the chip CLAMPS
     * our crop constants to the geometry it supports (13->12,
     * f4->f0, 12->0a, d2->d0) — and produces live chroma. Writing
     * the clamped values directly in an UNLOCKED state produced
     * zero frames. So: wait for HLOCK, then send the ORIGINAL
     * kernel constants and let the chip clamp them itself.
     */
    {
        int i;
        uint8_t st;
        for (i = 0; i < 200; i++) {          /* up to ~1 s */
            if (gvusb2_tw_read(c, TW_STATUS1, &st) != GVUSB2_OK)
                break;
            if (st & 0x01)                   /* HLOCK */
                break;
            usleep(5000);
        }
        /*
         * Standard-recognition settle: HLOCK arrives quickly, but
         * the chip's auto standard detection (SDT=0x97) needs more
         * fields to settle on PAL. The kernel driver streams seconds
         * after probe and gets 576-line frames; writing crop regs
         * immediately after HLOCK got us 480 (NTSC geometry) and the
         * chip did not clamp our values (2026-11-03 A/B). Give the
         * recognizer the extra time the kernel implicitly provides.
         */
        usleep(700000);
    }

    /*
     * NO crop override here (2026-11-03 fix). The kernel driver's
     * start_streaming rewrites the crop window (0x13/f4/12/d2 +
     * CROP_HI &= 0x0f) — in ITS session the long-settled chip clamps
     * those to 12/f0/0a/d0 and still delivers full frames. In OUR
     * timing the same writes stick UNCLAMPED and destroy the correct
     * full-PAL window (VDELAY=24/VACTIVE=288/CROP_HI=0x12) that
     * gvusb2_tw9910_set_std() just programmed — clipping delivery to
     * 240 lines/field (480 of 576) and clearing the 288-line bit.
     * Verified by register dumps: v5 post-setup state was the correct
     * PAL window; post-stream-start was the broken override.
     * gvusb2_tw9910_set_std() already programs the right window per
     * standard, so stream start must NOT touch the crop regs.
     */

    /* tw9910_s_stream(1): OEN_TRI_SEL = all on, then power up */
    r = gvusb2_tw_set_mask(c, TW_OPFORM, 0x07, 0x00);
    if (r) return r;
    r = gvusb2_tw_set_mask(c, TW_ACNTL1, 0x0e, 0x00);
    if (r) return r;
    return gvusb2_tw_set_mask(c, TW_ACNTL2, 0x40, 0x00);
}

/* mainline tw9910_s_stream(0): tri-state outputs + power down */
int gvusb2_tw9910_stream_stop(gvusb2_ctx *c)
{
    uint8_t off = (c->tw9910_rev == 1) ? 0x07 : 0x06;
    int r;

    r = gvusb2_tw_set_mask(c, TW_OPFORM, 0x07, off);
    if (r) return r;
    r = gvusb2_tw_set_mask(c, TW_ACNTL1, 0x0e, 0x0e);
    if (r) return r;
    return gvusb2_tw_set_mask(c, TW_ACNTL2, 0x40, 0x40);
}
