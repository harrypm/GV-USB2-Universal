/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * Audio capture: the stick's stereo line input.
 *
 * Port of the native Linux driver's audio path (src/linux/gvusb2.c,
 * aud_open / aud_complete / adc_init, verified there 2026-12-03: 20 s
 * capture = 20.03 s wall clock, 0 errors, also with video running):
 *
 *   interface 2, the altsetting carrying isochronous IN 0x84 with
 *   wMaxPacketSize 256; bInterval 4 = one packet per 1 ms carrying
 *   192 bytes of raw S16LE, 48 kHz, 2 channels, no headers.
 *   ADC: GPIO 4/5 outputs (0x0002 |= 0x30, 0x0000 bits 0x30 = 0x10),
 *   AC97 off (0x0500 = 0), I2S on (0x050c = 1).
 *
 * Data path: the event thread copies each packet into a ~1 s ring
 * (a lost packet becomes 1 ms of silence, so the sample count stays a
 * clock); a delivery thread hands whole chunks to the consumer, so a
 * slow consumer never stalls USB event handling (video shares it).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

void gvusb2_audio_init_state(gvusb2_ctx *c)
{
    pthread_mutex_init(&c->alock, NULL);
    pthread_cond_init(&c->acond, NULL);
}

void gvusb2_audio_free_state(gvusb2_ctx *c)
{
    free(c->aring);
    c->aring = NULL;
    pthread_cond_destroy(&c->acond);
    pthread_mutex_destroy(&c->alock);
}

int gvusb2_has_audio(const gvusb2_ctx *c)
{
    return c && c->audio_if >= 0;
}

void gvusb2_get_audio_stats(const gvusb2_ctx *c, gvusb2_audio_stats *out)
{
    pthread_mutex_lock(&((gvusb2_ctx *)c)->alock);
    *out = c->astats;
    pthread_mutex_unlock(&((gvusb2_ctx *)c)->alock);
}

/* ------------------------------------------------------------------ */
/* ring (alock held)                                                  */
/* ------------------------------------------------------------------ */

static void ring_put(gvusb2_ctx *c, const uint8_t *src, size_t n)
{
    if (n > GVUSB2_AUD_RING - c->afill) {
        /* consumer more than ~1 s behind: drop this packet, keep time */
        c->adropped += n;
        return;
    }
    if (c->adropped) {
        /* the stream is bytes, not frames: drop up to 3 more so the loss
         * is whole frames and L/R stay aligned */
        size_t fix = (GVUSB2_AUDIO_FRAME - c->adropped % GVUSB2_AUDIO_FRAME) %
                     GVUSB2_AUDIO_FRAME;

        if (fix > n)
            fix = n;
        if (src)
            src += fix;
        n -= fix;
        c->adropped += fix;
        if (c->adropped % GVUSB2_AUDIO_FRAME == 0) {
            c->askip += c->adropped / GVUSB2_AUDIO_FRAME;
            c->astats.overruns += c->adropped / GVUSB2_AUDIO_FRAME;
            c->adropped = 0;
        }
    }
    while (n) {
        size_t run = GVUSB2_AUD_RING - c->ahead;

        if (run > n)
            run = n;
        if (src) {
            memcpy(c->aring + c->ahead, src, run);
            src += run;
        } else {
            memset(c->aring + c->ahead, 0, run);   /* silence */
        }
        c->ahead = (c->ahead + run) % GVUSB2_AUD_RING;
        c->afill += run;
        n -= run;
    }
}

/* ------------------------------------------------------------------ */
/* USB                                                                */
/* ------------------------------------------------------------------ */

static void LIBUSB_CALL aud_cb(struct libusb_transfer *t)
{
    gvusb2_ctx *c = (gvusb2_ctx *)t->user_data;
    int i, retry, resubmitted = 0;

    if (t->status == LIBUSB_TRANSFER_COMPLETED ||
        (t->status != LIBUSB_TRANSFER_CANCELLED &&
         t->status != LIBUSB_TRANSFER_NO_DEVICE)) {
        int whole_lost = t->status != LIBUSB_TRANSFER_COMPLETED;

        pthread_mutex_lock(&c->alock);
        for (i = 0; i < t->num_iso_packets; i++) {
            const struct libusb_iso_packet_descriptor *d =
                &t->iso_packet_desc[i];
            size_t len;

            if (whole_lost || d->status != LIBUSB_TRANSFER_COMPLETED) {
                c->astats.iso_errors++;
                ring_put(c, NULL, GVUSB2_AUD_PKT_BYTES);
                continue;
            }
            len = d->actual_length;
            if (!len)
                continue;
            c->astats.bytes += len;
            /*
             * A byte stream, not whole frames per packet: measured on
             * Windows 2026-12-08, 5032 packets of 192 bytes mostly, but
             * also 190 / 194 / 126 / 128 / 226; concatenated as they come
             * they give a clean 1 kHz tone. (The native driver feeds them
             * to ALSA the same way.) Never trim a packet.
             */
            if (len % GVUSB2_AUDIO_FRAME)
                c->astats.odd_packets++;
            ring_put(c, t->buffer + (size_t)i * GVUSB2_AUD_PKT_SIZE, len);
        }
        if (c->afill >= c->achunk)
            pthread_cond_signal(&c->acond);
        pthread_mutex_unlock(&c->alock);
    }

    retry = t->status != LIBUSB_TRANSFER_CANCELLED &&
            t->status != LIBUSB_TRANSFER_NO_DEVICE;

    pthread_mutex_lock(&c->lock);
    if (t->status == LIBUSB_TRANSFER_NO_DEVICE)
        c->disconnected = 1;
    if (retry && c->audio_on) {
        int r;

        for (i = 0; i < t->num_iso_packets; i++)
            t->iso_packet_desc[i].length = GVUSB2_AUD_PKT_SIZE;
        r = libusb_submit_transfer(t);
        if (r == 0)
            resubmitted = 1;
        else if (r == LIBUSB_ERROR_NO_DEVICE)
            c->disconnected = 1;
    }
    if (!resubmitted) {
        c->audio_live--;
        pthread_cond_broadcast(&c->drain);
    }
    pthread_mutex_unlock(&c->lock);
}

static void free_transfers(gvusb2_ctx *c)
{
    int i;

    for (i = 0; i < GVUSB2_AUD_TRANSFERS; i++) {
        if (c->axfers[i]) {
            libusb_free_transfer(c->axfers[i]);
            c->axfers[i] = NULL;
        }
        free(c->abufs[i]);
        c->abufs[i] = NULL;
    }
}

/* cancel, wait for retirement; 0 = all retired (safe to free) */
static int retire_transfers(gvusb2_ctx *c)
{
    int i;

    for (i = 0; i < GVUSB2_AUD_TRANSFERS; i++)
        if (c->axfers[i])
            libusb_cancel_transfer(c->axfers[i]);
    if (gvusb2_wait_drained(c, &c->audio_live, 3000)) {
        gvusb2_set_err(c, "audio transfers did not retire within 3 s");
        return -1;
    }
    return 0;
}

static int submit_transfers(gvusb2_ctx *c)
{
    int i, p, r;

    for (i = 0; i < GVUSB2_AUD_TRANSFERS; i++) {
        struct libusb_transfer *t = libusb_alloc_transfer(GVUSB2_AUD_PACKETS);

        c->abufs[i] = calloc(GVUSB2_AUD_PACKETS, GVUSB2_AUD_PKT_SIZE);
        if (!t || !c->abufs[i]) {
            if (t)
                libusb_free_transfer(t);
            gvusb2_set_err(c, "audio transfer OOM");
            return GVUSB2_ERR;
        }
        t->dev_handle      = c->dh;
        t->endpoint        = GVUSB2_EP_AUDIO;
        t->type            = LIBUSB_TRANSFER_TYPE_ISOCHRONOUS;
        t->timeout         = 0;
        t->flags           = 0;
        t->buffer          = c->abufs[i];
        t->length          = GVUSB2_AUD_PACKETS * GVUSB2_AUD_PKT_SIZE;
        t->num_iso_packets = GVUSB2_AUD_PACKETS;
        t->callback        = aud_cb;
        t->user_data       = c;
        for (p = 0; p < GVUSB2_AUD_PACKETS; p++)
            t->iso_packet_desc[p].length = GVUSB2_AUD_PKT_SIZE;
        c->axfers[i] = t;
    }
    for (i = 0; i < GVUSB2_AUD_TRANSFERS; i++) {
        pthread_mutex_lock(&c->lock);
        c->audio_live++;
        pthread_mutex_unlock(&c->lock);
        r = libusb_submit_transfer(c->axfers[i]);
        if (r) {
            pthread_mutex_lock(&c->lock);
            c->audio_live--;
            pthread_mutex_unlock(&c->lock);
            gvusb2_set_err(c, "audio iso submit %d failed: %s", i,
                           libusb_error_name(r));
            return gvusb2_map_usb_err(r);
        }
    }
    return GVUSB2_OK;
}

/* the 2019 driver's gvusb2_snd_reset_adc() */
static int adc_init(gvusb2_ctx *c)
{
    int r = gvusb2_reg_set_mask(c, 0x0002, 0x30, 0x30);
    if (r) return r;
    r = gvusb2_reg_set_mask(c, 0x0000, 0x30, 0x10);
    if (r) return r;
    r = gvusb2_reg_write(c, 0x0500, 0x00);   /* AC97 off */
    if (r) return r;
    return gvusb2_reg_write(c, 0x050c, 0x01);   /* I2S on */
}

/* ------------------------------------------------------------------ */
/* delivery thread                                                    */
/* ------------------------------------------------------------------ */

static void *aworker_fn(void *arg)
{
    gvusb2_ctx *c = (gvusb2_ctx *)arg;
    uint8_t *buf = malloc(c->achunk);

    if (!buf)
        return NULL;
    for (;;) {
        gvusb2_audio_chunk a;
        size_t tail, first;

        pthread_mutex_lock(&c->alock);
        while (c->afill < c->achunk && !c->aworker_quit)
            pthread_cond_wait(&c->acond, &c->alock);
        if (c->aworker_quit) {
            pthread_mutex_unlock(&c->alock);
            break;
        }
        tail = (c->ahead + GVUSB2_AUD_RING - c->afill) % GVUSB2_AUD_RING;
        first = GVUSB2_AUD_RING - tail;
        if (first > c->achunk)
            first = c->achunk;
        memcpy(buf, c->aring + tail, first);
        memcpy(buf + first, c->aring, c->achunk - first);
        c->afill -= c->achunk;
        /* data lost to an overrun sits before this chunk in time (to
         * within the ring's length; only a consumer stalled > 1 s
         * causes one) */
        c->apos += c->askip;
        c->askip = 0;
        a.pos = c->apos;
        c->apos += c->achunk / GVUSB2_AUDIO_FRAME;
        pthread_mutex_unlock(&c->alock);

        a.data = buf;
        a.len = c->achunk;
        if (c->acb)
            c->acb(&a, c->acb_user);
    }
    free(buf);
    return NULL;
}

static void worker_stop(gvusb2_ctx *c)
{
    if (!c->aworker_started)
        return;
    pthread_mutex_lock(&c->alock);
    c->aworker_quit = 1;
    pthread_cond_signal(&c->acond);
    pthread_mutex_unlock(&c->alock);
    pthread_join(c->aworker, NULL);
    c->aworker_started = 0;
}

/* ------------------------------------------------------------------ */
/* public                                                             */
/* ------------------------------------------------------------------ */

int gvusb2_audio_start(gvusb2_ctx *c, size_t chunk_bytes,
                       gvusb2_audio_cb cb, void *user)
{
    int r, drained;

    if (c->audio_if < 0) {
        gvusb2_set_err(c, "no audio interface (endpoint 0x84) found");
        return GVUSB2_ERR_INVALID;
    }
    pthread_mutex_lock(&c->lock);
    if (c->audio_on) {
        pthread_mutex_unlock(&c->lock);
        gvusb2_set_err(c, "audio already running");
        return GVUSB2_ERR_BUSY;
    }
    if (c->disconnected) {
        pthread_mutex_unlock(&c->lock);
        gvusb2_set_err(c, "device disconnected");
        return GVUSB2_ERR_DISCONNECTED;
    }
    pthread_mutex_unlock(&c->lock);

    if (!c->aring) {
        c->aring = malloc(GVUSB2_AUD_RING);
        if (!c->aring) {
            gvusb2_set_err(c, "audio ring OOM");
            return GVUSB2_ERR;
        }
    }
    if (!chunk_bytes)
        chunk_bytes = GVUSB2_AUDIO_RATE / 100 * GVUSB2_AUDIO_FRAME; /* 10 ms */
    chunk_bytes -= chunk_bytes % GVUSB2_AUDIO_FRAME;
    if (chunk_bytes < GVUSB2_AUDIO_FRAME)
        chunk_bytes = GVUSB2_AUDIO_FRAME;
    if (chunk_bytes > GVUSB2_AUD_RING / 2)
        chunk_bytes = GVUSB2_AUD_RING / 2 - (GVUSB2_AUD_RING / 2) %
                                            GVUSB2_AUDIO_FRAME;

    if (!c->audio_claimed) {
        r = libusb_kernel_driver_active(c->dh, c->audio_if);
        if (r == 1) {
            r = libusb_detach_kernel_driver(c->dh, c->audio_if);
            if (r) {
                gvusb2_set_err(c, "a kernel driver holds the audio "
                                  "interface and detach failed: %s",
                               libusb_error_name(r));
                return gvusb2_map_usb_err(r);
            }
        }
        r = libusb_claim_interface(c->dh, c->audio_if);
        if (r) {
            gvusb2_set_err(c, "claim audio interface %d: %s", c->audio_if,
                           libusb_error_name(r));
#ifdef _WIN32
            if (r == LIBUSB_ERROR_NOT_FOUND ||
                r == LIBUSB_ERROR_NOT_SUPPORTED)
                return GVUSB2_ERR_NO_DRIVER;
#endif
            return r == LIBUSB_ERROR_ACCESS ? GVUSB2_ERR_NO_PERM
                                            : GVUSB2_ERR_BUSY;
        }
        c->audio_claimed = 1;
    }
    r = libusb_set_interface_alt_setting(c->dh, c->audio_if, c->audio_alt);
    if (r) {
        gvusb2_set_err(c, "audio alt setting %d on interface %d: %s",
                       c->audio_alt, c->audio_if, libusb_error_name(r));
        return gvusb2_map_usb_err(r);
    }
    r = adc_init(c);
    if (r)
        goto fail_alt;

    pthread_mutex_lock(&c->alock);
    c->ahead = c->afill = 0;
    c->askip = c->apos = 0;
    c->adropped = 0;
    memset(&c->astats, 0, sizeof(c->astats));
    c->achunk = chunk_bytes;
    c->acb = cb;
    c->acb_user = user;
    c->aworker_quit = 0;
    pthread_mutex_unlock(&c->alock);

    if (pthread_create(&c->aworker, NULL, aworker_fn, c)) {
        gvusb2_set_err(c, "pthread_create (audio delivery) failed");
        r = GVUSB2_ERR;
        goto fail_alt;
    }
    c->aworker_started = 1;

    r = gvusb2_events_get(c);
    if (r)
        goto fail_worker;

    pthread_mutex_lock(&c->lock);
    c->audio_on = 1;
    pthread_mutex_unlock(&c->lock);

    r = submit_transfers(c);
    if (r) {
        pthread_mutex_lock(&c->lock);
        c->audio_on = 0;
        pthread_mutex_unlock(&c->lock);
        drained = retire_transfers(c) == 0;
        gvusb2_events_put(c);
        if (drained)
            free_transfers(c);
        goto fail_worker;
    }
    pthread_mutex_lock(&c->lock);
    c->audio_running = 1;
    pthread_mutex_unlock(&c->lock);
    return GVUSB2_OK;

fail_worker:
    worker_stop(c);
fail_alt:
    libusb_set_interface_alt_setting(c->dh, c->audio_if, 0);
    return r;
}

int gvusb2_audio_stop(gvusb2_ctx *c)
{
    int drained;

    pthread_mutex_lock(&c->lock);
    if (!c->audio_on) {
        pthread_mutex_unlock(&c->lock);
        return GVUSB2_OK;
    }
    c->audio_on = 0;
    c->audio_running = 0;
    pthread_mutex_unlock(&c->lock);

    drained = retire_transfers(c) == 0;
    gvusb2_events_put(c);
    worker_stop(c);
    if (drained)
        free_transfers(c);

    /* release the isochronous bandwidth while idle (native driver) */
    libusb_set_interface_alt_setting(c->dh, c->audio_if, 0);
    return drained ? GVUSB2_OK : GVUSB2_ERR_USB;
}
