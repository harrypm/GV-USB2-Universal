/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * Isochronous video streaming: libusb transfer plumbing, the event
 * thread, and stream start/stop. Payload parsing lives in assemble.c,
 * frame hand-off to the user callback in deliver.c.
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
/* libusb isochronous plumbing                                        */
/* ------------------------------------------------------------------ */

static void LIBUSB_CALL iso_cb(struct libusb_transfer *t)
{
    gvusb2_ctx *c = (gvusb2_ctx *)t->user_data;
    int i;
    int resubmitted = 0;
    int retry;

    if (t->status == LIBUSB_TRANSFER_COMPLETED) {
        for (i = 0; i < t->num_iso_packets; i++) {
            const struct libusb_iso_packet_descriptor *d =
                &t->iso_packet_desc[i];

            if (d->status != LIBUSB_TRANSFER_COMPLETED) {
                c->pend.iso_errors++;
                continue;
            }
            /* packets sit at a fixed stride in the transfer buffer */
            gvusb2_asm_packet(c,
                              t->buffer + (size_t)i * GVUSB2_VIDEO_PKT_SIZE,
                              (int)d->actual_length);
        }
    } else if (t->status != LIBUSB_TRANSFER_CANCELLED) {
        c->pend.urb_errors++;
    }

    /*
     * Resubmit on success and on transient failures (like the kernel
     * driver's completion handler) so one bad URB does not permanently
     * shrink the in-flight pool. Cancellation (stop) and device removal
     * retire the transfer.
     */
    retry = t->status != LIBUSB_TRANSFER_CANCELLED &&
            t->status != LIBUSB_TRANSFER_NO_DEVICE;

    pthread_mutex_lock(&c->lock);
    if (t->status == LIBUSB_TRANSFER_NO_DEVICE)
        c->disconnected = 1;
    if (retry && c->streaming) {
        int r;

        /* libusb overwrites the lengths on completion */
        for (i = 0; i < t->num_iso_packets; i++)
            t->iso_packet_desc[i].length = GVUSB2_VIDEO_PKT_SIZE;
        r = libusb_submit_transfer(t);
        if (r == 0)
            resubmitted = 1;
        else {
            c->pend.urb_errors++;
            if (r == LIBUSB_ERROR_NO_DEVICE)
                c->disconnected = 1;
        }
    }
    if (!resubmitted)
        c->live_transfers--;
    pthread_mutex_unlock(&c->lock);

    gvusb2_stats_flush(c);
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
    int r, i;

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
    if (c->disconnected) {
        pthread_mutex_unlock(&c->lock);
        gvusb2_set_err(c, "device disconnected");
        return GVUSB2_ERR_DISCONNECTED;
    }
    c->streaming = 1;
    memset(&c->stats, 0, sizeof(c->stats));
    pthread_mutex_unlock(&c->lock);

    c->cb = cb;
    c->cb_user = user;

    /*
     * Fresh assembler + stats. Pre-fill every buffer with black: PAL
     * currently delivers 480 of 576 lines (see dev notes) and the
     * undelivered tail must render as clean black. NTSC is complete.
     */
    for (i = 0; i < GVUSB2_NBUF; i++)
        gvusb2_fill_black(c->fbuf[i], c->frame_len);
    c->ready_pending = 0;
    gvusb2_asm_reset(c);
    memset(&c->pend, 0, sizeof(c->pend));

    /* kernel start order: TW9910 + bridge capture on, then transfers */
    r = gvusb2_tw9910_stream_start(c);
    if (r) goto fail_hw;
    r = gvusb2_stk1150_stream_start(c);
    if (r) goto fail_hw;

    r = gvusb2_worker_start(c);
    if (r) goto fail_hw;

    r = pthread_create(&c->event_thread, NULL, event_thread_fn, c);
    if (r) {
        gvusb2_set_err(c, "pthread_create failed (%d)", r);
        r = GVUSB2_ERR;
        goto fail_worker;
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
        goto fail_worker;
    }

    gvusb2_tw_reg_dump(c, "after stream start");
    gvusb2_bridge_reg_dump(c, "after stream start");
    return GVUSB2_OK;

fail_worker:
    gvusb2_worker_stop(c);
fail_hw:
    pthread_mutex_lock(&c->lock);
    c->streaming = 0;
    pthread_mutex_unlock(&c->lock);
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
    gvusb2_worker_stop(c);
    gvusb2_stream_free_all(c);

    /* kernel stop order: bridge capture off, then tw9910 s_stream(0).
     * Both fail harmlessly if the device is gone. */
    gvusb2_stk1150_stream_stop(c);
    gvusb2_tw9910_stream_stop(c);
    return GVUSB2_OK;
}

int gvusb2_check_stream(gvusb2_ctx *c)
{
    int r = GVUSB2_OK;

    pthread_mutex_lock(&c->lock);
    if (c->disconnected)
        r = GVUSB2_ERR_DISCONNECTED;
    else if (c->streaming && c->live_transfers <= 0)
        r = GVUSB2_ERR_USB;
    pthread_mutex_unlock(&c->lock);

    if (r == GVUSB2_ERR_DISCONNECTED)
        gvusb2_set_err(c, "device disconnected while streaming");
    else if (r)
        gvusb2_set_err(c, "all isochronous transfers failed; stream dead");
    return r;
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

    if (c->debug)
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
