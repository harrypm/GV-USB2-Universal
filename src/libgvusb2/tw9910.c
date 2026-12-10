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
#include <stdio.h>

#include "internal.h"

/* TW9910 registers (names follow the mainline driver) */
enum {
    TW_ID         = 0x00,  /* Product ID Code */
    TW_STATUS1    = 0x01,  /* Chip Status I (TW_ST1_* in internal.h) */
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
 * v4l2_ctrl_handler_setup() at probe. gvusb2_setup() then writes the
 * standard's level calibration over brightness, contrast, saturation and
 * CNTRL1 (core.c apply_levels, measured 2026-12-09: 0x64 / 0x80 / 0x00
 * were 1-3% off on PAL and left NTSC's 7.5 IRE setup in the picture) */
static const struct tw_regval procamp_defaults[] = {
    /* brightness 0 (kernel state: tw[10]=0; the old 0x80 overshot
     * and produced the green cast — A/B diff 2026-11-03) */
    { TW_BRIGHT,    0x00 },
    /*
     * Contrast = luma gain x 100: 0x64 is unity. The 2019 driver's 0x80
     * (gain 1.28) measured 2026-12-08 on PAL 75% SMPTE bars from a
     * DeckLink analog out: grey 221.8 (ref 180), 100% white CLIPPED at
     * 254 (ref 235). With 0x64: grey 176.8, white 231.6, black 15.5,
     * every bar within 4 codes; chroma unchanged either way.
     */
    { TW_CONTRAST,  0x64 },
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
    gvusb2_sleep_us(2000);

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
    unsigned vact, vdelay, vend;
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

    /*
     * Bridge vertical harvest window (2026-12-02): V end 0x0116/0x0117
     * was fixed at 0xf2 (start 2 + 240 lines/field) for both standards —
     * the cause of PAL's 480-of-576 lines. mainline stk1160 uses 0x0121
     * for PAL, and 0x0121 is a hard ceiling here: any end past it (0x0122+,
     * including 2 + 288) stops the bridge sending video, so no frames
     * complete (measured: 0x0121 -> ~286 lines/field at 25 fps, 0x0122 -> 0).
     */
    vend = 2u + vact;
    if (vend > 0x0121u)
        vend = 0x0121u;
    r = gvusb2_reg_write(c, 0x0116, (uint8_t)(vend & 0xff));
    if (r) return r;
    r = gvusb2_reg_write(c, 0x0117, (uint8_t)(vend >> 8));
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
     * Power the analog side up BEFORE the lock wait (2026-12-08, Windows
     * port). Stream stop powers it down, which freezes STATUS1: a second
     * stream in the same session then waited out the full timeout on a
     * stale status (the Linux driver's "+3.3 s start", 2026-12-04). The
     * first stream after gvusb2_setup() is unchanged: phase6 has already
     * powered everything up. Outputs are enabled below, after the settle,
     * as before.
     */
    r = gvusb2_tw9910_power_up(c);
    if (r) return r;

    /*
     * Sync-lock wait, then settle (A/B diff insight, 2026-11-03): the
     * kernel driver streams seconds after probe, by which time the
     * decoder has locked and its auto standard detection has settled;
     * streaming earlier killed chroma / gave NTSC geometry.
     *
     * Fixed 2026-12-02: this loop used to test STATUS1 bit0, which is
     * DET50 (50 Hz detected), not HLOCK — on PAL it passed instantly,
     * so only the settle delay below did the work, and an NTSC source
     * always waited out the full timeout. It now waits for a real
     * HLOCK+VLOCK with video present (live register read: 0x01 -> 0x69
     * within ~300 ms of setup on a PAL source). Without a signal it
     * gives up after ~1 s and streams anyway (the device free-runs);
     * callers can report that via gvusb2_get_signal().
     */
    {
        const uint8_t want = TW_ST1_HLOCK | TW_ST1_VLOCK;
        const uint64_t t0 = gvusb2_now_ms();
        int locked = 0, reads = 0;
        uint8_t st = 0;
        unsigned settle_ms = 700;

        /* up to 1 s, by the clock: a sleep can last longer than asked
         * (Windows timer resolution) */
        while (gvusb2_now_ms() - t0 < 1000) {
            if (gvusb2_tw_read(c, TW_STATUS1, &st) != GVUSB2_OK)
                break;
            reads++;
            if (!(st & TW_ST1_VDLOSS) && (st & want) == want) {
                locked = 1;
                break;
            }
            gvusb2_sleep_us(5000);
        }
        /*
         * Standard-detect settle: 700 ms after the decoder's last
         * configuration change, not after every stream start (2026-12-09).
         * The settle covers a decoder that was just set up, switched or
         * powered up (streaming earlier killed chroma / gave NTSC geometry,
         * 2026-11-03). A decoder locked at the first read and configured
         * long enough ago has settled: a new capture process opens the
         * stick, detects the standard and starts ~1 s later, so the fixed
         * sleep only added 0.7 s to every preview start and every PAL/NTSC
         * follow. Lock found during the wait, or no lock: the full settle
         * after it, as before.
         */
        if (locked && reads == 1 && c->decoder_cfg_ms) {
            const uint64_t since = gvusb2_now_ms() - c->decoder_cfg_ms;
            settle_ms = since >= 700 ? 0 : (unsigned)(700 - since);
        }
        if (c->debug)
            fprintf(stderr, "gvusb2: decoder %s (STATUS1=0x%02x), settle %u ms\n",
                    locked ? "locked" : "NOT locked — no signal?", st, settle_ms);
        if (settle_ms)
            gvusb2_sleep_us(settle_ms * 1000u);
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
     * gvusb2_tw9910_set_std() already programs the right PAL window,
     * so for PAL stream start must NOT touch the crop regs.
     *
     * NTSC is the opposite (verified live 2026-12-02 on a real NTSC
     * source): with set_std's mainline window (VDELAY 18 / VACTIVE 240
     * / HDELAY 0x0f / HACTIVE 0xd0) the bridge emits one status packet
     * and then only empty iso packets — zero frames, ever. Writing the
     * kernel's stream-start constants brings NTSC up at once: 29.97
     * fps, 60 status pkts/s, 691200 B (full 720x480) per frame.
     */
    if (c->std == GVUSB2_NTSC) {
        static const struct tw_regval ntsc_crop[] = {
            { TW_VDELAY_LO,  0x13 },
            { TW_VACTIVE_LO, 0xf4 },
            { TW_HDELAY_LO,  0x12 },
            { TW_HACTIVE_LO, 0xd2 },
            { 0xff, 0xff }
        };
        const struct tw_regval *t;

        r = gvusb2_tw_set_mask(c, TW_CROP_HI, 0xf0, 0x00);  /* &= 0x0f */
        if (r) return r;
        for (t = ntsc_crop; t->reg != 0xff; t++) {
            r = gvusb2_tw_write(c, t->reg, t->val);
            if (r) return r;
        }
    }

    /* tw9910_s_stream(1): OEN_TRI_SEL = all on, then power up */
    r = gvusb2_tw_set_mask(c, TW_OPFORM, 0x07, 0x00);
    if (r) return r;
    r = gvusb2_tw_set_mask(c, TW_ACNTL1, 0x0e, 0x00);
    if (r) return r;
    return gvusb2_tw_set_mask(c, TW_ACNTL2, 0x40, 0x00);
}

/* the power half of tw9910_s_stream(1): ADC/PLL power-downs cleared */
int gvusb2_tw9910_power_up(gvusb2_ctx *c)
{
    int r = gvusb2_tw_set_mask(c, TW_ACNTL1, 0x0e, 0x00);
    if (r) return r;
    r = gvusb2_tw_set_mask(c, TW_ACNTL2, 0x40, 0x00);
    if (r) return r;
    if (c->tw_powered_down) {
        /* the ADCs / PLL restart: a configuration change for the settle */
        c->tw_powered_down = 0;
        c->decoder_cfg_ms = gvusb2_now_ms();
    }
    return GVUSB2_OK;
}

/* mainline tw9910_s_stream(0): tri-state outputs + power down */
int gvusb2_tw9910_stream_stop(gvusb2_ctx *c)
{
    uint8_t off = (c->tw9910_rev == 1) ? 0x07 : 0x06;
    int r;

    c->tw_powered_down = 1;   /* also when a write below fails: settle again */
    r = gvusb2_tw_set_mask(c, TW_OPFORM, 0x07, off);
    if (r) return r;
    r = gvusb2_tw_set_mask(c, TW_ACNTL1, 0x0e, 0x0e);
    if (r) return r;
    return gvusb2_tw_set_mask(c, TW_ACNTL2, 0x40, 0x40);
}
