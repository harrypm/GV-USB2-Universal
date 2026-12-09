/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * libgvusb2 core: device discovery, open/claim, setup orchestration.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <errno.h>
#include <time.h>
#endif

#include "internal.h"

void gvusb2_sleep_us(unsigned us)
{
#ifdef _WIN32
    if (us >= 1000)
        Sleep(us / 1000);
#else
    struct timespec ts;

    ts.tv_sec = (time_t)(us / 1000000u);
    ts.tv_nsec = (long)(us % 1000000u) * 1000L;
    while (nanosleep(&ts, &ts) == -1 && errno == EINTR)
        ;
#endif
}

uint64_t gvusb2_now_ms(void)
{
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

void gvusb2_set_err(gvusb2_ctx *c, const char *fmt, ...)
{
    va_list ap;

    if (!c)
        return;
    va_start(ap, fmt);
    vsnprintf(c->err, sizeof(c->err), fmt, ap);
    va_end(ap);
}

int gvusb2_map_usb_err(int e)
{
    switch (e) {
    case LIBUSB_SUCCESS:          return GVUSB2_OK;
    case LIBUSB_ERROR_ACCESS:     return GVUSB2_ERR_NO_PERM;
    case LIBUSB_ERROR_BUSY:       return GVUSB2_ERR_BUSY;
    case LIBUSB_ERROR_NOT_FOUND:  return GVUSB2_ERR_NOT_FOUND;
    case LIBUSB_ERROR_NO_DEVICE:  return GVUSB2_ERR_DISCONNECTED;
    case LIBUSB_ERROR_INVALID_PARAM: return GVUSB2_ERR_INVALID;
    default:                      return GVUSB2_ERR_USB;
    }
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
#ifdef _WIN32
    case GVUSB2_ERR_BUSY:         return "device busy — another program is "
                                          "using the GV-USB2";
    case GVUSB2_ERR_NO_PERM:      return "access denied — another program "
                                          "may be using the GV-USB2";
    case GVUSB2_ERR_NO_DRIVER:    return "the GV-USB2 has no usable driver — "
                                          "install libusbK with Zadig on "
                                          "\"Interface 0\" (video; WinUSB "
                                          "cannot start there) and libusbK "
                                          "or WinUSB on \"Interface 2\" "
                                          "(audio); see "
                                          "docs/INSTALL-WINDOWS.md";
#else
    case GVUSB2_ERR_BUSY:         return "device busy";
    case GVUSB2_ERR_NO_PERM:      return "permission denied — install "
                                          "packaging/udev/99-gvusb2.rules "
                                          "(see scripts/linux-bringup.sh) "
                                          "or run as root";
    case GVUSB2_ERR_NO_DRIVER:    return "no usable USB driver for the "
                                          "GV-USB2 interface";
#endif
    case GVUSB2_ERR_I2C_TIMEOUT:  return "I2C timeout talking to the decoder";
    case GVUSB2_ERR_USB:          return "USB error";
    case GVUSB2_ERR_INVALID:      return "invalid argument or device response";
    case GVUSB2_ERR_DISCONNECTED: return "GV-USB2 disconnected";
    case GVUSB2_ERR_NO_SIGNAL:    return "no video signal on the input";
    default:                      return "unknown error";
    }
}

static const gvusb2_format formats[] = {
    [GVUSB2_NTSC] = { 720, 480, 30000, 1001, 1, "29.97", "59.94i" },
    [GVUSB2_PAL]  = { 720, 576,    25,    1, 1, "25",    "50i"    },
};

/* (re)size the assembly buffers for a standard */
static int apply_standard(gvusb2_ctx *c, gvusb2_standard std)
{
    const gvusb2_format *f = &formats[std == GVUSB2_NTSC ? GVUSB2_NTSC
                                                         : GVUSB2_PAL];
    int r = gvusb2_bufs_alloc(c, (size_t)f->width * (size_t)f->height * 2);

    if (r)
        return r;
    c->fmt = *f;
    c->std = std;
    return GVUSB2_OK;
}

static void ctx_free(gvusb2_ctx *c)
{
    gvusb2_bufs_free(c);
    gvusb2_audio_free_state(c);
    pthread_mutex_destroy(&c->ev_lock);
    pthread_cond_destroy(&c->drain);
    pthread_cond_destroy(&c->cond);
    pthread_mutex_destroy(&c->i2c_lock);
    pthread_mutex_destroy(&c->lock);
    free(c);
}

/*
 * Map a failed claim of one of our interfaces. On Windows a claim of an
 * interface without WinUSB fails NOT_FOUND / NOT_SUPPORTED (libusb's
 * WinUSB backend has no handle for it).
 */
static int claim_err(int r)
{
#ifdef _WIN32
    if (r == LIBUSB_ERROR_NOT_FOUND || r == LIBUSB_ERROR_NOT_SUPPORTED)
        return GVUSB2_ERR_NO_DRIVER;
#endif
    if (r == LIBUSB_ERROR_ACCESS)
        return GVUSB2_ERR_NO_PERM;
    if (r == LIBUSB_ERROR_NO_DEVICE)
        return GVUSB2_ERR_DISCONNECTED;
    return GVUSB2_ERR_BUSY;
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
    pthread_mutex_init(&c->i2c_lock, NULL);
    pthread_cond_init(&c->cond, NULL);
    pthread_cond_init(&c->drain, NULL);
    pthread_mutex_init(&c->ev_lock, NULL);
    gvusb2_audio_init_state(c);

    c->debug = getenv("GVUSB2_DEBUG") != NULL;

    r = libusb_init(&c->usb);
    if (r) {
        ctx_free(c);
        return gvusb2_map_usb_err(r);
    }

    /*
     * Open explicitly (not libusb_open_device_with_vid_pid) to keep the
     * reason a plugged-in stick cannot be opened: Linux EACCES = usbfs
     * permissions; Windows NOT_FOUND = no WinUSB driver on any of its
     * interfaces (measured 2026-12-08 with the interfaces driverless).
     */
    {
        libusb_device **list;
        ssize_t n = libusb_get_device_list(c->usb, &list);
        ssize_t i;
        int found = 0;

        r = LIBUSB_ERROR_NOT_FOUND;
        for (i = 0; i < n; i++) {
            struct libusb_device_descriptor d;
            if (libusb_get_device_descriptor(list[i], &d) ==
                LIBUSB_SUCCESS &&
                d.idVendor == GVUSB2_VID && d.idProduct == GVUSB2_PID) {
                found = 1;
                r = libusb_open(list[i], &c->dh);
                if (r == LIBUSB_SUCCESS)
                    break;
            }
        }
        if (n >= 0)
            libusb_free_device_list(list, 1);
        if (!found || r != LIBUSB_SUCCESS) {
            int code;

            if (!found)
                code = GVUSB2_ERR_NOT_FOUND;
#ifdef _WIN32
            else if (r == LIBUSB_ERROR_NOT_FOUND ||
                     r == LIBUSB_ERROR_NOT_SUPPORTED)
                code = GVUSB2_ERR_NO_DRIVER;
#endif
            else if (r == LIBUSB_ERROR_ACCESS)
                code = GVUSB2_ERR_NO_PERM;
            else
                code = gvusb2_map_usb_err(r);
            libusb_exit(c->usb);
            ctx_free(c);
            return code;
        }
    }

    r = discover_interfaces(c);
    if (r)
        goto fail;

    if (c->debug)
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
            r = gvusb2_map_usb_err(r);
            goto fail;
        }
    }
    /* r < 0 (e.g. NOT_SUPPORTED on some platforms) is informational */

    r = libusb_claim_interface(c->dh, c->video_if);
    if (r) {
        gvusb2_set_err(c, "claim video interface %d: %s", c->video_if,
                       libusb_error_name(r));
        r = claim_err(r);
        goto fail;
    }

    r = libusb_set_interface_alt_setting(c->dh, c->video_if,
                                         (int)c->video_alt);
    if (r) {
        gvusb2_set_err(c, "alt setting %d on interface %d failed: %s",
                       c->video_alt, c->video_if, libusb_error_name(r));
        r = gvusb2_map_usb_err(r);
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
        if (c->debug || ar)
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
    ctx_free(c);
    return r;
}

void gvusb2_close(gvusb2_ctx *ctx)
{
    if (!ctx)
        return;
    gvusb2_stop_streaming(ctx);
    gvusb2_audio_stop(ctx);
    if (ctx->audio_claimed) {
        libusb_set_interface_alt_setting(ctx->dh, ctx->audio_if, 0);
        libusb_release_interface(ctx->dh, ctx->audio_if);
    }
    libusb_release_interface(ctx->dh, ctx->video_if);
    libusb_close(ctx->dh);
    libusb_exit(ctx->usb);
    ctx_free(ctx);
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

/* bridge H/V-start crop defaults, in the kernel probe's write order */
static const struct {
    uint16_t reg;
    uint8_t  val;
} bridge_crop[] = {
    { 0x0112, 0x02 }, { 0x0113, 0x00 },   /* V start */
    { 0x0116, 0xf2 }, { 0x0117, 0x00 },   /* V end   */
    { 0x0110, 0x04 }, { 0x0111, 0x00 },   /* H start */
    { 0x0114, 0xa4 }, { 0x0115, 0x05 },   /* H end   */
};

int gvusb2_setup(gvusb2_ctx *ctx, gvusb2_standard std, gvusb2_input input)
{
    size_t i;
    int r;

    r = check_not_streaming(ctx);
    if (r) return r;

    /*
     * The audio-ADC bridge init (GPIO 0x30 + I2S enable: 0x0002/0x0000
     * masks 0x30, 0x0500=0x00, 0x050c=0x01) is deliberately NOT run
     * here: the kernel oracle's working captures happen without it
     * (its ALSA bind fails before ADC init). It belongs with the audio
     * capture work — see dev-notes/DEV-NOTES.md.
     */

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
    for (i = 0; i < sizeof(bridge_crop) / sizeof(bridge_crop[0]); i++) {
        r = gvusb2_reg_write(ctx, bridge_crop[i].reg, bridge_crop[i].val);
        if (r) return r;
    }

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

    ctx->input = input;
    r = apply_standard(ctx, std);
    if (r) return r;
    ctx->decoder_cfg_ms = gvusb2_now_ms();
    ctx->tw_powered_down = 0;   /* phase6 powered everything up */

    gvusb2_tw_reg_dump(ctx, "after setup");
    gvusb2_bridge_reg_dump(ctx, "after setup");
    return GVUSB2_OK;
}

int gvusb2_set_standard(gvusb2_ctx *ctx, gvusb2_standard std)
{
    int r = check_not_streaming(ctx);
    if (r) return r;

    r = gvusb2_tw9910_set_std(ctx, std);
    if (r) return r;

    r = apply_standard(ctx, std);
    if (r) return r;
    ctx->decoder_cfg_ms = gvusb2_now_ms();
    return GVUSB2_OK;
}

/*
 * Allowed while streaming, as the kernel driver's vidioc_s_input(): only
 * the TW9910 INFORM mux bits change (an I2C write like the procamp
 * setters); the raster and the bridge stay as they are, so the stream
 * goes on and the decoder relocks to the other input.
 */
int gvusb2_set_input(gvusb2_ctx *ctx, gvusb2_input input)
{
    int r = gvusb2_tw9910_set_input(ctx, input);
    if (r) return r;

    ctx->input = input;
    ctx->decoder_cfg_ms = gvusb2_now_ms();   /* the next stream start settles */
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

    if (!ctx->debug)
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

    if (!ctx->debug)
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

void gvusb2_get_format(const gvusb2_ctx *ctx, gvusb2_format *out)
{
    *out = ctx->fmt;
}

int gvusb2_get_signal(gvusb2_ctx *ctx, gvusb2_signal *out)
{
    uint8_t st;
    int r = gvusb2_tw_read(ctx, 0x01, &st);   /* STATUS1 */

    if (r)
        return r;
    out->raw = st;
    out->present = !(st & TW_ST1_VDLOSS);
    out->locked = out->present && (st & TW_ST1_HLOCK) &&
                  (st & TW_ST1_VLOCK);
    out->is_50hz = !!(st & TW_ST1_DET50);
    return GVUSB2_OK;
}

int gvusb2_detect_standard(gvusb2_ctx *ctx, int timeout_ms,
                           gvusb2_standard *out)
{
    gvusb2_signal sig;
    uint64_t t0;
    int r, streaming;

    /*
     * STATUS1 is frozen while the decoder is powered down, which stream
     * stop does (Linux finding 2026-12-04: a stale "locked" or "no
     * signal" after the previous stream). Power the analog side up
     * first; outputs stay as they are.
     */
    pthread_mutex_lock(&ctx->lock);
    streaming = ctx->streaming;
    pthread_mutex_unlock(&ctx->lock);
    if (!streaming) {
        r = gvusb2_tw9910_power_up(ctx);
        if (r)
            return r;
    }

    for (t0 = gvusb2_now_ms();;) {
        r = gvusb2_get_signal(ctx, &sig);
        if (r)
            return r;
        if (sig.locked) {
            *out = sig.is_50hz ? GVUSB2_PAL : GVUSB2_NTSC;
            return GVUSB2_OK;
        }
        if (gvusb2_now_ms() - t0 >= (uint64_t)(timeout_ms > 0 ? timeout_ms : 0))
            break;
        gvusb2_sleep_us(10000);
    }
    gvusb2_set_err(ctx, "no locked signal within %d ms (STATUS1=0x%02x)",
                   timeout_ms, sig.raw);
    return GVUSB2_ERR_NO_SIGNAL;
}
