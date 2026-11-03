/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * Isochronous video streaming and frame assembly.
 *
 * The frame assembler is a faithful userspace port of the kernel
 * driver's gvusb2_vid_process_data()/process_status_packet()/
 * copy_video() logic (Isaac-Lozano/GV-USB2-Driver), including the
 * interlacing mechanism: on line completion the write position skips
 * one extra scanline, so each field's lines land on alternating
 * scanlines and the next field fills the gaps.
 *
 * USB geometry: by default 16 transfers x 64 iso packets of 3072 bytes
 * on endpoint 0x82 (192 KB per URB — SWIOTLB hosts cannot DMA-map
 * larger single chunks; see internal.h). Total in-flight buffering
 * matches the kernel driver (3 MB).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

/* ------------------------------------------------------------------ */
/* frame assembler (event thread only)                                */
/* ------------------------------------------------------------------ */

static void reset_frame(gvusb2_ctx *c)
{
    c->f_pos = 0;
    c->f_line = 0;
    c->f_field = 0;
    c->f_active = 1;
}

static void emit_frame(gvusb2_ctx *c)
{
    pthread_mutex_lock(&c->lock);
    c->stats.frames++;
    pthread_mutex_unlock(&c->lock);

    if (c->cb)
        c->cb(c->frame, c->frame_len, c->cb_user);
}

static void copy_video(gvusb2_ctx *c, const uint8_t *src, int len)
{
    const size_t bpl = (size_t)c->width * 2;

    while (len > 0) {
        size_t left = bpl - c->f_line;
        size_t n = ((size_t)len < left) ? (size_t)len : left;

        if (c->f_pos + n > c->frame_len) {
            pthread_mutex_lock(&c->lock);
            c->stats.overflows++;
            pthread_mutex_unlock(&c->lock);
            return;   /* kernel behaviour: drop the rest of the packet */
        }

        memcpy(c->frame + c->f_pos, src, n);
        c->f_pos += n;
        c->f_line += n;
        len -= (int)n;
        src += n;

        if (c->f_line == bpl) {
            /*
             * Interlace: consecutive lines of this field are two
             * scanlines apart; the other field fills the gaps.
             */
            c->f_pos += bpl;
            c->f_line = 0;
        }
    }
}

static void status_packet(gvusb2_ctx *c, uint8_t status)
{
    if (!c->f_active) {
        reset_frame(c);
        return;
    }

    if (status & 0x40) {
        /* odd field -> frame complete */
        emit_frame(c);
        reset_frame(c);
    } else {
        /* even field -> second field starts at line 1 */
        c->f_pos = (size_t)c->width * 2;
        c->f_line = 0;
        if (c->f_field == 1) {
            emit_frame(c);
            reset_frame(c);
        } else {
            c->f_field = 1;
        }
    }
}

static void process_packet(gvusb2_ctx *c, const uint8_t *buf, int len)
{
    if (len < 4)
        return;   /* kernel: "video packet too small" */

    if (buf[0] & 0x80) {
        /* status packet */
        c->counter = (c->counter + 1) % 64;
        pthread_mutex_lock(&c->lock);
        c->stats.status_pkts++;
        pthread_mutex_unlock(&c->lock);
        status_packet(c, buf[0]);
    } else {
        /* data packet: 4-byte header, mod-64 rolling counter in [1] */
        if (c->counter != buf[1]) {
            pthread_mutex_lock(&c->lock);
            c->stats.desyncs++;
            pthread_mutex_unlock(&c->lock);
        }
        c->counter = (buf[1] + 1) % 64;

        pthread_mutex_lock(&c->lock);
        c->stats.data_bytes += (uint64_t)(len - 4);
        pthread_mutex_unlock(&c->lock);

        if (c->f_active)
            copy_video(c, buf + 4, len - 4);
    }
}

/* ------------------------------------------------------------------ */
/* libusb isochronous plumbing                                        */
/* ------------------------------------------------------------------ */

static void LIBUSB_CALL iso_cb(struct libusb_transfer *t)
{
    gvusb2_ctx *c = (gvusb2_ctx *)t->user_data;
    int i;
    int resubmitted = 0;

    if (t->status == LIBUSB_TRANSFER_COMPLETED) {
        for (i = 0; i < t->num_iso_packets; i++) {
            const struct libusb_iso_packet_descriptor *d =
                &t->iso_packet_desc[i];

            if (d->status == LIBUSB_TRANSFER_COMPLETED)
                /* libusb's iso descriptor has no 'offset' field; our
                 * packets are a fixed stride, so compute the position */
                process_packet(
                    c,
                    (const uint8_t *)t->buffer +
                        (size_t)i * GVUSB2_VIDEO_PKT_SIZE,
                    (int)d->actual_length);
            else {
                pthread_mutex_lock(&c->lock);
                c->stats.iso_errors++;
                pthread_mutex_unlock(&c->lock);
            }
        }

        pthread_mutex_lock(&c->lock);
        if (c->streaming) {
            /* libusb overwrites the lengths on completion;
             * reset them before resubmitting */
            for (i = 0; i < t->num_iso_packets; i++)
                t->iso_packet_desc[i].length = GVUSB2_VIDEO_PKT_SIZE;

            if (libusb_submit_transfer(t) == 0) {
                resubmitted = 1;
            } else {
                c->stats.urb_errors++;
            }
        }
        if (!resubmitted)
            c->live_transfers--;
        pthread_mutex_unlock(&c->lock);
    } else {
        /* cancelled (stop) or failed */
        pthread_mutex_lock(&c->lock);
        if (t->status != LIBUSB_TRANSFER_CANCELLED)
            c->stats.urb_errors++;
        c->live_transfers--;
        pthread_mutex_unlock(&c->lock);
    }
}

static void *event_thread_fn(void *arg)
{
    gvusb2_ctx *c = (gvusb2_ctx *)arg;
    struct timeval tv = { 1, 0 };

    for (;;) {
        int more;

        pthread_mutex_lock(&c->lock);
        more = (c->streaming || c->live_transfers > 0);
        pthread_mutex_unlock(&c->lock);

        if (!more)
            break;

        libusb_handle_events_timeout(c->usb, &tv);
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* public start/stop                                                  */
/* ------------------------------------------------------------------ */

int gvusb2_start_streaming(gvusb2_ctx *c, gvusb2_frame_cb cb, void *user)
{
    int r;

    pthread_mutex_lock(&c->lock);
    if (c->streaming) {
        pthread_mutex_unlock(&c->lock);
        gvusb2_set_err(c, "already streaming");
        return GVUSB2_ERR_BUSY;
    }
    if (!c->frame) {
        pthread_mutex_unlock(&c->lock);
        gvusb2_set_err(c, "no frame buffer; call gvusb2_setup() first");
        return GVUSB2_ERR_INVALID;
    }
    c->streaming = 1;
    pthread_mutex_unlock(&c->lock);

    c->cb = cb;
    c->cb_user = user;

    /*
     * Fresh assembler + stats. Fill the frame with UYVY broadcast
     * black (U=0x80, Y=0x10, V=0x80, Y=0x10) instead of memset(0):
     * PAL currently delivers 480 of 576 lines (see dev notes) and the
     * undelivered tail must render as clean black — memset-zero is
     * U=V=0 which renders as saturated GREEN. NTSC (480) is fully
     * delivered so the fill never shows.
     */
    {
        size_t i;
        for (i = 0; i + 3 < c->frame_len; i += 4) {
            c->frame[i]     = 0x80;   /* U */
            c->frame[i + 1] = 0x10;   /* Y */
            c->frame[i + 2] = 0x80;   /* V */
            c->frame[i + 3] = 0x10;   /* Y */
        }
    }
    c->f_pos = 0;
    c->f_line = 0;
    c->f_field = 0;
    c->f_active = 0;
    c->counter = 0;
    pthread_mutex_lock(&c->lock);
    memset(&c->stats, 0, sizeof(c->stats));
    pthread_mutex_unlock(&c->lock);

    /* kernel start order: TW9910 crop + s_stream(1), bridge capture on,
     * then submit the transfers */
    r = gvusb2_tw9910_stream_start(c);
    if (r) goto fail_hw;
    r = gvusb2_stk1150_stream_start(c);
    if (r) goto fail_hw;

    r = pthread_create(&c->event_thread, NULL, event_thread_fn, c);
    if (r) {
        gvusb2_set_err(c, "pthread_create failed (%d)", r);
        goto fail_hw;
    }
    c->thread_started = 1;

    r = gvusb2_stream_submit_all(c);
    if (r) {
        pthread_mutex_lock(&c->lock);
        c->streaming = 0;
        pthread_mutex_unlock(&c->lock);
        pthread_join(c->event_thread, NULL);
        c->thread_started = 0;
        gvusb2_stream_free_all(c);
        goto fail_hw_stop;
    }

    gvusb2_tw_reg_dump(c, "after stream start");
    gvusb2_bridge_reg_dump(c, "after stream start");
    return GVUSB2_OK;

fail_hw:
    pthread_mutex_lock(&c->lock);
    c->streaming = 0;
    pthread_mutex_unlock(&c->lock);
fail_hw_stop:
    gvusb2_stk1150_stream_stop(c);
    gvusb2_tw9910_stream_stop(c);
    return r;
}

int gvusb2_stop_streaming(gvusb2_ctx *c)
{
    int i;

    pthread_mutex_lock(&c->lock);
    if (!c->streaming) {
        pthread_mutex_unlock(&c->lock);
        return GVUSB2_OK;
    }
    c->streaming = 0;
    pthread_mutex_unlock(&c->lock);

    for (i = 0; i < GVUSB2_MAX_TRANSFERS; i++) {
        if (c->xfers[i])
            libusb_cancel_transfer(c->xfers[i]);
        /* NOT_FOUND (already completed) is fine to ignore */
    }

    if (c->thread_started) {
        pthread_join(c->event_thread, NULL);
        c->thread_started = 0;
    }

    gvusb2_stream_free_all(c);

    /* kernel stop order: bridge capture off, then tw9910 s_stream(0) */
    gvusb2_stk1150_stream_stop(c);
    gvusb2_tw9910_stream_stop(c);
    return GVUSB2_OK;
}

/* ------------------------------------------------------------------ */
/* transfer allocation (called from start, before any events flow)    */
/* ------------------------------------------------------------------ */

int gvusb2_stream_submit_all(gvusb2_ctx *c)
{
    int i, p, r;
    int n_xfers = GVUSB2_DEF_TRANSFERS;
    int n_pkts = GVUSB2_DEF_ISO_PACKETS;
    const char *e;

    /* experiment knobs */
    if ((e = getenv("GVUSB2_TRANSFERS")) != NULL) {
        n_xfers = atoi(e);
        if (n_xfers < 1) n_xfers = 1;
        if (n_xfers > GVUSB2_MAX_TRANSFERS) n_xfers = GVUSB2_MAX_TRANSFERS;
    }
    if ((e = getenv("GVUSB2_ISO_PACKETS")) != NULL) {
        n_pkts = atoi(e);
        if (n_pkts < 1) n_pkts = 1;
        /* SWIOTLB hosts cannot DMA-map more than 256 KB contiguously */
        if (n_pkts * GVUSB2_VIDEO_PKT_SIZE > 256 * 1024)
            n_pkts = (256 * 1024) / GVUSB2_VIDEO_PKT_SIZE;   /* 85 */
    }
    c->n_xfers = n_xfers;
    c->n_pkts = n_pkts;

    if (getenv("GVUSB2_DEBUG"))
        fprintf(stderr, "gvusb2: %d transfers x %d iso packets "
                "(%d KB per URB)\n",
                n_xfers, n_pkts,
                n_pkts * GVUSB2_VIDEO_PKT_SIZE / 1024);

    for (i = 0; i < n_xfers; i++) {
        struct libusb_transfer *t = libusb_alloc_transfer(n_pkts);

        if (!t) {
            gvusb2_set_err(c, "libusb_alloc_transfer OOM");
            r = GVUSB2_ERR;
            goto fail;
        }

        c->bufs[i] = calloc((size_t)n_pkts, GVUSB2_VIDEO_PKT_SIZE);
        if (!c->bufs[i]) {
            libusb_free_transfer(t);
            gvusb2_set_err(c, "transfer buffer OOM");
            r = GVUSB2_ERR;
            goto fail;
        }

        t->dev_handle       = c->dh;
        t->endpoint         = GVUSB2_EP_VIDEO;
        t->type             = LIBUSB_TRANSFER_TYPE_ISOCHRONOUS;
        t->timeout          = 0;
        t->flags            = 0;
        t->buffer           = c->bufs[i];
        t->length           = n_pkts * GVUSB2_VIDEO_PKT_SIZE;
        t->num_iso_packets  = n_pkts;
        t->callback         = iso_cb;
        t->user_data        = c;

        for (p = 0; p < n_pkts; p++)
            t->iso_packet_desc[p].length = GVUSB2_VIDEO_PKT_SIZE;

        c->xfers[i] = t;
    }

    for (i = 0; i < n_xfers; i++) {
        r = libusb_submit_transfer(c->xfers[i]);
        if (r) {
            gvusb2_set_err(c, "iso submit %d failed: %s", i,
                           libusb_error_name(r));
            goto fail;
        }
        pthread_mutex_lock(&c->lock);
        c->live_transfers++;
        pthread_mutex_unlock(&c->lock);
    }
    return GVUSB2_OK;

fail:
    /*
     * Already-submitted transfers keep running; the caller clears
     * 'streaming' so the event thread drains them, after which
     * gvusb2_stream_free_all() (called by the caller) is safe.
     */
    return r;
}

void gvusb2_stream_free_all(gvusb2_ctx *c)
{
    int i;

    for (i = 0; i < GVUSB2_MAX_TRANSFERS; i++) {
        if (c->xfers[i]) {
            libusb_free_transfer(c->xfers[i]);
            c->xfers[i] = NULL;
        }
        free(c->bufs[i]);
        c->bufs[i] = NULL;
    }
    pthread_mutex_lock(&c->lock);
    c->live_transfers = 0;
    pthread_mutex_unlock(&c->lock);
}
