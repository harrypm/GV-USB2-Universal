/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * libgvusb2 core: device discovery, open/claim, setup orchestration.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

void gvusb2_set_err(gvusb2_ctx *c, const char *fmt, ...)
{
    va_list ap;

    if (!c)
        return;
    va_start(ap, fmt);
    vsnprintf(c->err, sizeof(c->err), fmt, ap);
    va_end(ap);
}

const char *gvusb2_last_error(const gvusb2_ctx *c)
{
    return c ? c->err : "null context";
}

const char *gvusb2_strerror(int code)
{
    switch (code) {
    case GVUSB2_OK:               return "ok";
    case GVUSB2_ERR:              return "error";
    case GVUSB2_ERR_NOT_FOUND:    return "GV-USB2 not found (is it plugged in?)";
    case GVUSB2_ERR_BUSY:         return "device busy";
    case GVUSB2_ERR_NO_PERM:      return "permission denied — install "
                                          "packaging/udev/99-gvusb2.rules "
                                          "(see scripts/linux-bringup.sh) "
                                          "or run as root";
    case GVUSB2_ERR_I2C_TIMEOUT:  return "I2C timeout talking to the decoder";
    case GVUSB2_ERR_USB:          return "USB error";
    case GVUSB2_ERR_INVALID:      return "invalid argument or device response";
    default:                      return "unknown error";
    }
}

static void set_dims(gvusb2_standard std, int *w, int *h, int *fps)
{
    if (std == GVUSB2_NTSC) {
        *w = 720; *h = 480; *fps = 30;   /* really 30000/1001 */
    } else {
        *w = 720; *h = 576; *fps = 25;
    }
}

static int discover_interfaces(gvusb2_ctx *c)
{
    libusb_device *dev = libusb_get_device(c->dh);
    struct libusb_config_descriptor *cfg = NULL;
    int r, i, a, e;

    r = libusb_get_active_config_descriptor(dev, &cfg);
    if (r != LIBUSB_SUCCESS)
        r = libusb_get_config_descriptor(dev, 0, &cfg);
    if (r != LIBUSB_SUCCESS) {
        gvusb2_set_err(c, "config descriptor: %s", libusb_error_name(r));
        return GVUSB2_ERR_USB;
    }

    for (i = 0; i < cfg->bNumInterfaces; i++) {
        const struct libusb_interface *iface = &cfg->interface[i];

        for (a = 0; a < iface->num_altsetting; a++) {
            const struct libusb_interface_descriptor *alt =
                &iface->altsetting[a];

            for (e = 0; e < alt->bNumEndpoints; e++) {
                const struct libusb_endpoint_descriptor *ep =
                    &alt->endpoint[e];
                uint8_t addr = ep->bEndpointAddress;
                uint8_t type = (uint8_t)(ep->bmAttributes & 0x03);

                if (type != LIBUSB_TRANSFER_TYPE_ISOCHRONOUS)
                    continue;
                if (!(addr & 0x80))
                    continue;   /* IN only */

                /* the kernel driver matches ep 0x82 with wMaxPacketSize
                 * 0x1400 (1024 x 3 transactions = 3072 bytes) */
                if (addr == GVUSB2_EP_VIDEO &&
                    ep->wMaxPacketSize == GVUSB2_VIDEO_WMAXPKT) {
                    c->video_if = i;
                    c->video_alt = a;
                } else if (addr == GVUSB2_EP_AUDIO &&
                           ep->wMaxPacketSize == GVUSB2_AUDIO_WMAXPKT) {
                    c->audio_if = i;
                    c->audio_alt = a;
                }
            }
        }
    }
    libusb_free_config_descriptor(cfg);

    if (c->video_if < 0) {
        gvusb2_set_err(c, "no isochronous IN endpoint 0x82 with "
                          "wMaxPacketSize 0x1400 found — unexpected "
                          "device descriptor layout");
        return GVUSB2_ERR_INVALID;
    }
    return GVUSB2_OK;
}

int gvusb2_open(gvusb2_ctx **out)
{
    gvusb2_ctx *c;
    int r;

    *out = NULL;
    c = calloc(1, sizeof(*c));
    if (!c)
        return GVUSB2_ERR;
    c->video_if = c->video_alt = c->audio_if = c->audio_alt = -1;
    pthread_mutex_init(&c->lock, NULL);

    r = libusb_init(&c->usb);
    if (r) {
        gvusb2_set_err(c, "libusb_init: %s", libusb_error_name(r));
        free(c);
        return GVUSB2_ERR_USB;
    }

    c->dh = libusb_open_device_with_vid_pid(c->usb, GVUSB2_VID, GVUSB2_PID);
    if (!c->dh) {
        /* distinguish "not plugged in" from "plugged in but no
         * permission on the usbfs node" */
        libusb_device **list;
        ssize_t n = libusb_get_device_list(c->usb, &list);
        ssize_t i;
        int found = 0;

        for (i = 0; i < n; i++) {
            struct libusb_device_descriptor d;
            if (libusb_get_device_descriptor(list[i], &d) ==
                LIBUSB_SUCCESS &&
                d.idVendor == GVUSB2_VID && d.idProduct == GVUSB2_PID) {
                found = 1;
                break;
            }
        }
        libusb_free_device_list(list, 1);
        libusb_exit(c->usb);
        pthread_mutex_destroy(&c->lock);
        free(c);
        return found ? GVUSB2_ERR_NO_PERM : GVUSB2_ERR_NOT_FOUND;
    }

    r = discover_interfaces(c);
    if (r)
        goto fail;

    if (getenv("GVUSB2_DEBUG"))
        fprintf(stderr, "gvusb2: video interface %d altsetting %d; "
                "audio interface %d altsetting %d\n",
                c->video_if, c->video_alt, c->audio_if, c->audio_alt);

    /* if a kernel driver claimed the video interface, detach it */
    r = libusb_kernel_driver_active(c->dh, c->video_if);
    if (r == 1) {
        r = libusb_detach_kernel_driver(c->dh, c->video_if);
        if (r) {
            gvusb2_set_err(c, "a kernel driver holds the interface and "
                              "detach failed (needs root): %s",
                              libusb_error_name(r));
            goto fail;
        }
    } else if (r < 0) {
        /* informational only on some platforms */
        r = 0;
    }

    r = libusb_claim_interface(c->dh, c->video_if);
    if (r == LIBUSB_ERROR_ACCESS) {
        gvusb2_set_err(c, "claim_interface: access denied");
        r = GVUSB2_ERR_NO_PERM;
        goto fail;
    }
    if (r) {
        gvusb2_set_err(c, "claim_interface: %s", libusb_error_name(r));
        r = GVUSB2_ERR_BUSY;
        goto fail;
    }

    r = libusb_set_interface_alt_setting(c->dh, c->video_if,
                                         (int)c->video_alt);
    if (r) {
        gvusb2_set_err(c, "alt setting %d on interface %d failed: %s",
                       c->video_alt, c->video_if, libusb_error_name(r));
        goto fail_release;
    }

    /*
     * A/B 2026-11-03: the kernel sound driver (gvusb2-snd) runs
     * usb_set_interface(2, 1) at probe — the audio isochronous
     * altsetting — and leaves it selected even when its ALSA bind
     * fails. Our userspace session never touched interface 2.
     * GVUSB2_AUDIO_ALT=1 replicates that.
     */
    if (getenv("GVUSB2_AUDIO_ALT") && c->audio_if >= 0) {
        int ar = libusb_kernel_driver_active(c->dh, c->audio_if);
        if (ar == 1)
            libusb_detach_kernel_driver(c->dh, c->audio_if);
        ar = libusb_claim_interface(c->dh, c->audio_if);
        if (ar == 0) {
            ar = libusb_set_interface_alt_setting(c->dh, c->audio_if,
                                                  (int)c->audio_alt);
            c->audio_claimed = 1;
        }
        if (getenv("GVUSB2_DEBUG") || ar)
            fprintf(stderr, "gvusb2: audio interface %d alt %d: %s\n",
                    c->audio_if, c->audio_alt, libusb_error_name(ar));
    }

    *out = c;
    return GVUSB2_OK;

fail_release:
    libusb_release_interface(c->dh, c->video_if);
fail:
    libusb_close(c->dh);
    libusb_exit(c->usb);
    pthread_mutex_destroy(&c->lock);
    free(c);
    return r;
}

void gvusb2_close(gvusb2_ctx *ctx)
{
    if (!ctx)
        return;
    gvusb2_stop_streaming(ctx);
    if (ctx->audio_claimed) {
        libusb_set_interface_alt_setting(ctx->dh, ctx->audio_if, 0);
        libusb_release_interface(ctx->dh, ctx->audio_if);
    }
    libusb_release_interface(ctx->dh, ctx->video_if);
    libusb_close(ctx->dh);
    libusb_exit(ctx->usb);
    free(ctx->frame);
    ctx->frame = NULL;
    ctx->frame_len = 0;
    pthread_mutex_destroy(&ctx->lock);
    free(ctx);
}

int gvusb2_setup(gvusb2_ctx *ctx, gvusb2_standard std, gvusb2_input input)
{
    int r;

    pthread_mutex_lock(&ctx->lock);
    if (ctx->streaming) {
        pthread_mutex_unlock(&ctx->lock);
        gvusb2_set_err(ctx, "cannot setup while streaming");
        return GVUSB2_ERR_BUSY;
    }
    pthread_mutex_unlock(&ctx->lock);

    /*
     * 0. audio-ADC bridge init — DISABLED for testing 2026-11-03:
     *    in the kernel oracle session the sound driver's ALSA bind
     *    fails (-16) BEFORE its ADC init runs, so the kernel's
     *    working 576-line captures happen WITHOUT these writes.
     *    Our port ran them unconditionally; they set GPIO 0x30 bits
     *    (SOUND_ENABLE / SDA_RESET) + I2S enable, which may gate the
     *    decoder's line delivery. Test: without them, do we get 576?
     *    (Earlier chroma death was fixed by the register-timing work,
     *    not by these writes — chroma stayed alive in v2/v3 which
     *    still had them; removing them isolates the line count.)
     */
#if 0
    r = gvusb2_reg_set_mask(ctx, 0x0002, 0x30, 0x30);
    if (r) return r;
    r = gvusb2_reg_set_mask(ctx, 0x0000, 0x30, 0x10);
    if (r) return r;
    r = gvusb2_reg_write(ctx, 0x0500, 0x00);
    if (r) return r;
    r = gvusb2_reg_write(ctx, 0x050c, 0x01);
    if (r) return r;
#endif

    /* 1. bridge: GPIO reset of the decoder + phase3 table + I2C bus */
    r = gvusb2_stk1150_init(ctx);
    if (r) return r;

    /*
     * 2. bridge H/V-start crop regs — REORDERED 2026-11-03 to match
     *    the kernel probe exactly: the kernel's ctrl_handler_setup
     *    writes these BEFORE phase6 (which ends in the TW9910 SRESET
     *    and reconfigures bridge regs 0x0018/0x0300). We previously
     *    wrote them after phase6/0x05f0; the bridge harvest window
     *    may latch differently across the reset boundary.
     */
    r = gvusb2_reg_write(ctx, 0x0112, 0x02);
    if (r) return r;
    r = gvusb2_reg_write(ctx, 0x0113, 0x00);
    if (r) return r;
    r = gvusb2_reg_write(ctx, 0x0116, 0xf2);
    if (r) return r;
    r = gvusb2_reg_write(ctx, 0x0117, 0x00);
    if (r) return r;
    r = gvusb2_reg_write(ctx, 0x0110, 0x04);
    if (r) return r;
    r = gvusb2_reg_write(ctx, 0x0111, 0x00);
    if (r) return r;
    r = gvusb2_reg_write(ctx, 0x0114, 0xa4);
    if (r) return r;
    r = gvusb2_reg_write(ctx, 0x0115, 0x05);
    if (r) return r;

    /* 3. decoder: procamp defaults, phase6 (SRESET), ID/revision */
    r = gvusb2_tw9910_init(ctx);
    if (r) return r;

    /* 4. bridge: "always double word" (kernel does this right after
     *    the tw9910 subdev + phase6, still inside v4l2_register) */
    r = gvusb2_reg_set_mask(ctx, 0x05f0, 0x08, 0x08);
    if (r) return r;

    /* 5. standard + input */
    r = gvusb2_tw9910_set_std(ctx, std);
    if (r) return r;
    r = gvusb2_tw9910_set_input(ctx, input);
    if (r) return r;

    ctx->std = std;
    ctx->input = input;
    set_dims(std, &ctx->width, &ctx->height, &ctx->fps);

    free(ctx->frame);
    ctx->frame_len = (size_t)ctx->width * (size_t)ctx->height * 2;
    ctx->frame = malloc(ctx->frame_len);
    if (!ctx->frame) {
        ctx->frame_len = 0;
        gvusb2_set_err(ctx, "frame buffer alloc failed");
        return GVUSB2_ERR;
    }

    gvusb2_tw_reg_dump(ctx, "after setup");
    gvusb2_bridge_reg_dump(ctx, "after setup");
    return GVUSB2_OK;
}

static int check_not_streaming(gvusb2_ctx *ctx)
{
    pthread_mutex_lock(&ctx->lock);
    if (ctx->streaming) {
        pthread_mutex_unlock(&ctx->lock);
        gvusb2_set_err(ctx, "cannot change settings while streaming");
        return GVUSB2_ERR_BUSY;
    }
    pthread_mutex_unlock(&ctx->lock);
    return GVUSB2_OK;
}

int gvusb2_set_standard(gvusb2_ctx *ctx, gvusb2_standard std)
{
    int r = check_not_streaming(ctx);
    if (r) return r;

    r = gvusb2_tw9910_set_std(ctx, std);
    if (r) return r;

    ctx->std = std;
    set_dims(std, &ctx->width, &ctx->height, &ctx->fps);

    free(ctx->frame);
    ctx->frame_len = (size_t)ctx->width * (size_t)ctx->height * 2;
    ctx->frame = malloc(ctx->frame_len);
    if (!ctx->frame) {
        ctx->frame_len = 0;
        gvusb2_set_err(ctx, "frame buffer alloc failed");
        return GVUSB2_ERR;
    }
    return GVUSB2_OK;
}

int gvusb2_set_input(gvusb2_ctx *ctx, gvusb2_input input)
{
    int r = check_not_streaming(ctx);
    if (r) return r;

    r = gvusb2_tw9910_set_input(ctx, input);
    if (r) return r;

    ctx->input = input;
    return GVUSB2_OK;
}

int gvusb2_set_inform_raw(gvusb2_ctx *ctx, unsigned inform_val)
{
    int r = check_not_streaming(ctx);
    if (r) return r;

    /* INFORM input-select field (IFSEL_S | YSEL_M1..M3), same layout
     * the kernel driver's s_input uses */
    return gvusb2_tw_set_mask(ctx, 0x02, 0x3c,
                              (uint8_t)(inform_val & 0x3c));
}

int gvusb2_tw_reg_write(gvusb2_ctx *ctx, unsigned reg, unsigned val)
{
    int r = check_not_streaming(ctx);
    if (r) return r;

    return gvusb2_tw_write(ctx, (uint8_t)reg, (uint8_t)val);
}

int gvusb2_tw_reg_read(gvusb2_ctx *ctx, unsigned reg, uint8_t *val)
{
    return gvusb2_tw_read(ctx, (uint8_t)reg, val);
}

int gvusb2_tw_reg_write_live(gvusb2_ctx *ctx, unsigned reg, unsigned val)
{
    return gvusb2_tw_write(ctx, (uint8_t)reg, (uint8_t)val);
}

int gvusb2_bridge_reg_write_live(gvusb2_ctx *ctx, unsigned reg, unsigned val)
{
    return gvusb2_reg_write(ctx, (uint16_t)reg, (uint8_t)val);
}

int gvusb2_bridge_reg_read(gvusb2_ctx *ctx, unsigned reg, uint8_t *val)
{
    return gvusb2_reg_read(ctx, (uint16_t)reg, val);
}

void gvusb2_tw_reg_dump(gvusb2_ctx *ctx, const char *when)
{
    uint8_t v;
    int reg;

    if (!getenv("GVUSB2_DEBUG"))
        return;
    fprintf(stderr, "gvusb2: TW9910 regs %s:\n", when);
    for (reg = 0x00; reg <= 0x6f; reg++) {
        if (gvusb2_tw_reg_read(ctx, (unsigned)reg, &v) == 0)
            fprintf(stderr, "gvusb2 tw[%02x]=%02x\n", reg, v);
    }
}

void gvusb2_bridge_reg_dump(gvusb2_ctx *ctx, const char *when)
{
    uint8_t v;
    int reg;

    if (!getenv("GVUSB2_DEBUG"))
        return;
    fprintf(stderr, "gvusb2: STK1150 bridge regs %s:\n", when);
    for (reg = 0x0000; reg <= 0x05ff; reg++) {
        if (gvusb2_bridge_reg_read(ctx, (unsigned)reg, &v) == 0)
            fprintf(stderr, "gvusb2 br[%04x]=%02x\n", reg, v);
    }
}

static int clampi(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

int gvusb2_set_brightness(gvusb2_ctx *ctx, int v)
{
    v = clampi(v, 0, 255);
    return gvusb2_tw_write(ctx, 0x10, (uint8_t)((v + 0x80) & 0xff));
}

int gvusb2_set_contrast(gvusb2_ctx *ctx, int v)
{
    return gvusb2_tw_write(ctx, 0x11, (uint8_t)clampi(v, 0, 255));
}

int gvusb2_set_saturation(gvusb2_ctx *ctx, int v)
{
    int r;
    v = clampi(v, 0, 255);
    r = gvusb2_tw_write(ctx, 0x13, (uint8_t)v);
    if (r) return r;
    return gvusb2_tw_write(ctx, 0x14, (uint8_t)v);
}

int gvusb2_set_hue(gvusb2_ctx *ctx, int v)
{
    v = clampi(v, 0, 255);
    return gvusb2_tw_write(ctx, 0x15, (uint8_t)((v + 0x80) & 0xff));
}

int gvusb2_set_sharpness(gvusb2_ctx *ctx, int v)
{
    v = clampi(v, 0, 15);
    return gvusb2_tw_write(ctx, 0x12, (uint8_t)((v & 0x0f) | 0x50));
}

void gvusb2_get_stats(const gvusb2_ctx *ctx, gvusb2_stats *out)
{
    pthread_mutex_lock(&((gvusb2_ctx *)ctx)->lock);
    *out = ctx->stats;
    pthread_mutex_unlock(&((gvusb2_ctx *)ctx)->lock);
}

void gvusb2_get_format(const gvusb2_ctx *ctx, int *width, int *height,
                       int *fps)
{
    if (width)  *width = ctx->width;
    if (height) *height = ctx->height;
    if (fps)    *fps = ctx->fps;
}
