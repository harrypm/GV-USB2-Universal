/* SPDX-License-Identifier: GPL-3.0-or-later */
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

int64_t gvusb2_now_ns(void)
{
#ifdef _WIN32
    static LARGE_INTEGER freq;   /* constant once read */
    LARGE_INTEGER n;

    if (!freq.QuadPart)
        QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&n);
    return (int64_t)(n.QuadPart / freq.QuadPart) * 1000000000LL +
           (int64_t)(n.QuadPart % freq.QuadPart) * 1000000000LL /
               freq.QuadPart;
#else
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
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
#elif defined(__APPLE__)
    /* macOS: no driver and no permissions to set up; an open that is
       refused means another process has the stick (measured 2026-12-10:
       a second gvusb2-capture gets LIBUSB_ERROR_ACCESS) */
    case GVUSB2_ERR_BUSY:
    case GVUSB2_ERR_NO_PERM:      return "the GV-USB2 is in use by another "
                                          "program (it serves one at a "
                                          "time) — stop the capture or "
                                          "preview there";
    case GVUSB2_ERR_NO_DRIVER:    return "no usable USB driver for the "
                                          "GV-USB2 interface";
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
    [GVUSB2_NTSC] = { 720, 480, 30000, 1001, 1, "29.97", "59.94i", 0 },
    [GVUSB2_PAL]  = { 720, 576,    25,    1, 1, "25",    "50i",    0 },
};

/* (re)size the assembly buffers for a standard (and the VBI mode) */
static int apply_standard(gvusb2_ctx *c, gvusb2_standard std)
{
    gvusb2_format f = formats[std == GVUSB2_NTSC ? GVUSB2_NTSC : GVUSB2_PAL];
    int r;

    if (c->vbi) {
        f.vbi_rows = GVUSB2_VBI_ROWS;
        f.height += GVUSB2_VBI_ROWS;
    }
    r = gvusb2_bufs_alloc(c, (size_t)f.width * (size_t)f.height * 2);
    if (r)
        return r;
    c->fmt = f;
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
                    /* high speed: a packet every 2^(bInterval - 1)
                     * microframes of 125 us */
                    c->video_pkt_ns = 125000LL <<
                        (ep->bInterval >= 1 && ep->bInterval <= 4
                             ? ep->bInterval - 1 : 0);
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

/*
 * Sticks plugged in, counted from the bus without opening or claiming
 * anything: safe while another process captures from one.
 */
int gvusb2_count_devices(void)
{
    libusb_context *usb = NULL;
    libusb_device **list;
    ssize_t n, i;
    int count = 0;
    int r = libusb_init(&usb);

    if (r)
        return gvusb2_map_usb_err(r);
    n = libusb_get_device_list(usb, &list);
    if (n < 0) {
        libusb_exit(usb);
        return gvusb2_map_usb_err((int)n);
    }
    for (i = 0; i < n; i++) {
        struct libusb_device_descriptor d;

        if (libusb_get_device_descriptor(list[i], &d) == LIBUSB_SUCCESS &&
            d.idVendor == GVUSB2_VID && d.idProduct == GVUSB2_PID)
            count++;
    }
    libusb_free_device_list(list, 1);
    libusb_exit(usb);
    return count;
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
    c->pa_bright = 128;
    c->pa_contrast = 100;
    c->pa_sat = 128;
    c->pa_hue = 128;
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

static int apply_levels(gvusb2_ctx *ctx);   /* the level calibration, below */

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
    /* the standard's level calibration with the application's trims */
    r = apply_levels(ctx);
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
    r = apply_levels(ctx);   /* PAL and NTSC calibrate differently */
    if (r) return r;
    ctx->decoder_cfg_ms = gvusb2_now_ms();
    return GVUSB2_OK;
}

int gvusb2_set_vbi(gvusb2_ctx *ctx, int on)
{
    int r = check_not_streaming(ctx);

    if (r) return r;
    on = !!on;
    if (ctx->vbi == on)
        return GVUSB2_OK;
    ctx->vbi = on;
    if (!ctx->fmt.width)
        return GVUSB2_OK;            /* before setup: gvusb2_setup applies it */

    /* set up already: the windows and the frame size now */
    r = gvusb2_tw9910_set_std(ctx, ctx->std);
    if (!r)
        r = apply_standard(ctx, ctx->std);
    if (r) {
        /* back to the old mode, best effort: the flag, the windows and the
         * frame size stay in step (a later set_standard rewrites them) */
        ctx->vbi = !on;
        (void)gvusb2_tw9910_set_std(ctx, ctx->std);
        gvusb2_set_err(ctx, "VBI frame mode %s failed: %s", on ? "on" : "off",
                       gvusb2_strerror(r));
        return r;
    }
    ctx->decoder_cfg_ms = gvusb2_now_ms();   /* the next start settles */
    return GVUSB2_OK;
}

int gvusb2_get_vbi(const gvusb2_ctx *ctx)
{
    return ctx->vbi;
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

/*
 * Level calibration (2026-12-09, dev-notes/levels): the TW9910 register
 * values that give Rec. 601 levels - black 16, white 235, EBU 75% / 100%
 * bars within 1 code of luma and 1-2 codes of chroma - from a reference
 * analog source (Blackmagic Intensity Pro 4K analog out, composite).
 * Measured on this design's decoder at the old defaults (brightness 0,
 * contrast 0x64, saturation 0x80, CNTRL1 0xcc as the chip resets):
 *   PAL   black 15.4, white 231.5 (gain 0.987), chroma +1.9% U / +3.5% V
 *   NTSC  black 33.9, white 236.5: the 7.5 IRE setup came through as
 *         picture, gain 0.925; chroma -6.3% U / -4.4% V (the encoder's
 *         0.925 setup scale)
 * NTSC sets CNTRL1 SET7 (0x10: "black is 7.5 IRE above blanking"), which
 * removes the setup as an offset; the contrast restores the gain. An NTSC
 * source without setup (NTSC-J) would read 7.5 IRE dark with it.
 * The application's procamp values are trims around this: brightness 128,
 * contrast 100, saturation 128 and hue 128 give these registers.
 */
struct level_cal {
    int bright;          /* added to the brightness register (signed) */
    int contrast;        /* the contrast register at contrast 100 */
    int sat_u, sat_v;    /* SAT_U / SAT_V at saturation 128 */
    uint8_t cntrl1;      /* CNTRL1 (0x0c) */
};
static const struct level_cal cal_pal  = { 1, 101, 126, 124, 0xcc };
static const struct level_cal cal_ntsc = { 1, 108, 137, 134, 0xdc };

static const struct level_cal *level_cal_for(gvusb2_standard std)
{
    return std == GVUSB2_NTSC ? &cal_ntsc : &cal_pal;
}

static int write_brightness(gvusb2_ctx *ctx)
{
    const int s = clampi(ctx->pa_bright - 128 + level_cal_for(ctx->std)->bright, -128, 127);
    return gvusb2_tw_write(ctx, 0x10, (uint8_t)(s & 0xff));
}

static int write_contrast(gvusb2_ctx *ctx)
{
    const int v = (ctx->pa_contrast * level_cal_for(ctx->std)->contrast + 50) / 100;
    return gvusb2_tw_write(ctx, 0x11, (uint8_t)clampi(v, 0, 255));
}

static int write_saturation(gvusb2_ctx *ctx)
{
    const struct level_cal *k = level_cal_for(ctx->std);
    int r = gvusb2_tw_write(ctx, 0x13, (uint8_t)clampi((ctx->pa_sat * k->sat_u + 64) / 128, 0, 255));
    if (r) return r;
    return gvusb2_tw_write(ctx, 0x14, (uint8_t)clampi((ctx->pa_sat * k->sat_v + 64) / 128, 0, 255));
}

/* the standard's calibration with the application's trims (setup and
 * every standard change, also a running capture switching PAL / NTSC) */
static int apply_levels(gvusb2_ctx *ctx)
{
    int r = gvusb2_tw_write(ctx, 0x0c, level_cal_for(ctx->std)->cntrl1);
    if (r) return r;
    r = write_brightness(ctx);
    if (r) return r;
    r = write_contrast(ctx);
    if (r) return r;
    return write_saturation(ctx);
}

int gvusb2_set_brightness(gvusb2_ctx *ctx, int v)
{
    ctx->pa_bright = clampi(v, 0, 255);
    return write_brightness(ctx);
}

int gvusb2_set_contrast(gvusb2_ctx *ctx, int v)
{
    ctx->pa_contrast = clampi(v, 0, 255);
    return write_contrast(ctx);
}

int gvusb2_set_saturation(gvusb2_ctx *ctx, int v)
{
    ctx->pa_sat = clampi(v, 0, 255);
    return write_saturation(ctx);
}

int gvusb2_set_hue(gvusb2_ctx *ctx, int v)
{
    ctx->pa_hue = clampi(v, 0, 255);
    return gvusb2_tw_write(ctx, 0x15, (uint8_t)((ctx->pa_hue + 0x80) & 0xff));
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
