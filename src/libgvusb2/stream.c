/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Isochronous video streaming: libusb transfer plumbing, the shared
 * event thread, and stream start/stop. Payload parsing lives in
 * assemble.c, frame hand-off to the user callback in deliver.c, audio in
 * audio.c.
 *
 * USB geometry: by default 16 transfers x 64 iso packets of 3072 bytes
 * on endpoint 0x82 (192 KB per URB — SWIOTLB hosts cannot DMA-map
 * larger single chunks; see internal.h). Total in-flight buffering
 * matches the kernel driver (3 MB). 64 packets is also a multiple of 8
 * microframes, which WinUSB requires for a high-speed isochronous read.
 *
 * Threads: one libusb event thread per context, shared by video and
 * audio (gvusb2_events_get/put): the first user starts it, the last one
 * stops it. A stream stops by cancelling its own transfers and waiting
 * for them to retire (the 'drain' condition), so the other stream keeps
 * running undisturbed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "internal.h"

/* ------------------------------------------------------------------ */
/* shared event thread                                                */
/* ------------------------------------------------------------------ */

static void *event_thread_fn(void *arg)
{
    gvusb2_ctx *c = (gvusb2_ctx *)arg;

    while (!c->ev_quit) {
        struct timeval tv = { 0, 200000 };

        libusb_handle_events_timeout_completed(c->usb, &tv,
                                               (int *)&c->ev_quit);
    }
    return NULL;
}

int gvusb2_events_get(gvusb2_ctx *c)
{
    int r = GVUSB2_OK;

    pthread_mutex_lock(&c->ev_lock);
    if (c->ev_users == 0) {
        c->ev_quit = 0;
        if (pthread_create(&c->event_thread, NULL, event_thread_fn, c)) {
            gvusb2_set_err(c, "pthread_create (USB events) failed");
            r = GVUSB2_ERR;
        } else {
            c->thread_started = 1;
        }
    }
    if (r == GVUSB2_OK)
        c->ev_users++;
    pthread_mutex_unlock(&c->ev_lock);
    return r;
}

void gvusb2_events_put(gvusb2_ctx *c)
{
    pthread_mutex_lock(&c->ev_lock);
    if (c->ev_users > 0 && --c->ev_users == 0 && c->thread_started) {
        c->ev_quit = 1;
        libusb_interrupt_event_handler(c->usb);
        pthread_join(c->event_thread, NULL);
        c->thread_started = 0;
    }
    pthread_mutex_unlock(&c->ev_lock);
}

int gvusb2_wait_drained(gvusb2_ctx *c, const int *live, int timeout_ms)
{
    const uint64_t t0 = gvusb2_now_ms();
    int r = 0;

    pthread_mutex_lock(&c->lock);
    while (*live > 0) {
        struct timespec ts;

        if (gvusb2_now_ms() - t0 >= (uint64_t)timeout_ms) {
            r = -1;
            break;
        }
        /* pthread_cond_timedwait takes CLOCK_REALTIME absolute time */
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 100L * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000L;
        }
        pthread_cond_timedwait(&c->drain, &c->lock, &ts);
    }
    pthread_mutex_unlock(&c->lock);
    return r;
}

/* ------------------------------------------------------------------ */
/* libusb isochronous plumbing                                        */
/* ------------------------------------------------------------------ */

static void LIBUSB_CALL iso_cb(struct libusb_transfer *t)
{
    gvusb2_ctx *c = (gvusb2_ctx *)t->user_data;
    /* the transfer completed with its last packet: the nearest thing to
     * a bus time libusb gives. Earlier packets are that much older. */
    const int64_t now = gvusb2_now_ns();
    int i;
    int resubmitted = 0;
    int retry;

    if (t->status == LIBUSB_TRANSFER_COMPLETED) {
        for (i = 0; i < t->num_iso_packets; i++) {
            const struct libusb_iso_packet_descriptor *d =
                &t->iso_packet_desc[i];

            c->pkt_t_ns = now - (int64_t)(t->num_iso_packets - 1 - i) *
                                    c->video_pkt_ns;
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
    if (!resubmitted) {
        c->live_transfers--;
        pthread_cond_broadcast(&c->drain);
    }
    pthread_mutex_unlock(&c->lock);

    gvusb2_stats_flush(c);
}

/* cancel every video transfer and wait for them to retire; returns 0, or
 * -1 if some never did (then they must stay allocated: freeing an
 * in-flight transfer is undefined) */
static int retire_video_transfers(gvusb2_ctx *c)
{
    int i;

    for (i = 0; i < GVUSB2_MAX_TRANSFERS; i++) {
        if (c->xfers[i])
            libusb_cancel_transfer(c->xfers[i]);
        /* NOT_FOUND (already completed) is fine to ignore */
    }
    if (gvusb2_wait_drained(c, &c->live_transfers, 3000)) {
        gvusb2_set_err(c, "video transfers did not retire within 3 s");
        return -1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* public start/stop                                                  */
/* ------------------------------------------------------------------ */

static int start_common(gvusb2_ctx *c, gvusb2_frame_cb cb,
                        gvusb2_frame_ex_cb cb_ex, void *user)
{
    int r, i, drained;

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
    c->cb_ex = cb_ex;
    c->cb_user = user;

    /*
     * Fresh assembler + stats. Pre-fill every buffer with black: lines
     * the device does not deliver (PAL rows 574-575, or a smaller source
     * in a bigger frame) must render as clean black.
     */
    for (i = 0; i < GVUSB2_NBUF; i++)
        gvusb2_fill_black(c->fbuf[i], c->frame_len);
    c->ready_pending = 0;
    gvusb2_asm_reset(c);
    memset(&c->pend, 0, sizeof(c->pend));
    /* seq starts from 0 again, perhaps at another frame rate */
    gvusb2_audio_lock_video_reset(c);

    /*
     * Kernel start order: video altsetting, TW9910 + bridge capture on,
     * then transfers. (Re)selecting the altsetting here, and dropping to
     * altsetting 0 at stop, mirrors the native driver: the endpoint
     * starts fresh for every stream and no bandwidth is held while idle.
     *
     * Measured on Windows/libusbK 2026-12-08: starting on an endpoint a
     * previous stream left at altsetting 5 gave 0.5-1.3 s of transfers
     * failing ERROR_INVALID_PARAMETER (141..18988 per start) and a packet
     * desync; after a stop at altsetting 0: 0 errors, 0 desyncs. Going
     * through altsetting 0 first also covers a previous process that was
     * killed before its stop.
     */
    libusb_set_interface_alt_setting(c->dh, c->video_if, 0);
    r = libusb_set_interface_alt_setting(c->dh, c->video_if, c->video_alt);
    if (r) {
        gvusb2_set_err(c, "alt setting %d on interface %d: %s", c->video_alt,
                       c->video_if, libusb_error_name(r));
        r = gvusb2_map_usb_err(r);
        goto fail_hw;
    }
    r = gvusb2_tw9910_stream_start(c);
    if (r) goto fail_hw;
    r = gvusb2_stk1150_stream_start(c);
    if (r) goto fail_hw;

    r = gvusb2_worker_start(c);
    if (r) goto fail_hw;

    r = gvusb2_events_get(c);
    if (r) goto fail_worker;

    r = gvusb2_stream_submit_all(c);
    if (r) {
        pthread_mutex_lock(&c->lock);
        c->streaming = 0;
        pthread_mutex_unlock(&c->lock);
        drained = retire_video_transfers(c) == 0;
        gvusb2_events_put(c);
        if (drained)
            gvusb2_stream_free_all(c);
        goto fail_worker;
    }

    pthread_mutex_lock(&c->lock);
    c->video_running = 1;
    pthread_mutex_unlock(&c->lock);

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

int gvusb2_start_streaming(gvusb2_ctx *c, gvusb2_frame_cb cb, void *user)
{
    return start_common(c, cb, NULL, user);
}

int gvusb2_start_streaming_ex(gvusb2_ctx *c, gvusb2_frame_ex_cb cb,
                              void *user)
{
    return start_common(c, NULL, cb, user);
}

int gvusb2_stop_streaming(gvusb2_ctx *c)
{
    int drained;

    pthread_mutex_lock(&c->lock);
    if (!c->streaming) {
        pthread_mutex_unlock(&c->lock);
        return GVUSB2_OK;
    }
    c->streaming = 0;
    c->video_running = 0;
    pthread_mutex_unlock(&c->lock);

    drained = retire_video_transfers(c) == 0;
    gvusb2_events_put(c);
    gvusb2_worker_stop(c);
    if (drained)
        gvusb2_stream_free_all(c);
    /* no video clock any more: the audio lock holds its ratio */
    gvusb2_audio_lock_video_reset(c);

    /* kernel stop order: bridge capture off, then tw9910 s_stream(0),
     * then altsetting 0 (frees the isochronous bandwidth). All fail
     * harmlessly if the device is gone. */
    gvusb2_stk1150_stream_stop(c);
    gvusb2_tw9910_stream_stop(c);
    if (drained)
        libusb_set_interface_alt_setting(c->dh, c->video_if, 0);
    return drained ? GVUSB2_OK : GVUSB2_ERR_USB;
}

int gvusb2_check_stream(gvusb2_ctx *c)
{
    int r = GVUSB2_OK;

    /* "every transfer died" only once a stream's transfers were submitted:
     * a stream that is still starting (lock wait) has none in flight yet.
     * Found 2026-12-08: a monitor polling from another thread ended a
     * capture during the video start. */
    pthread_mutex_lock(&c->lock);
    if (c->disconnected)
        r = GVUSB2_ERR_DISCONNECTED;
    else if ((c->video_running && c->live_transfers <= 0) ||
             (c->audio_running && c->audio_live <= 0))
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
#ifdef _WIN32
        /* WinUSB: a high-speed isochronous read spans whole 1 ms frames */
        n_pkts -= n_pkts % 8;
        if (n_pkts < 8) n_pkts = 8;
#endif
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
        /* count it live first: it can complete before submit returns */
        pthread_mutex_lock(&c->lock);
        c->live_transfers++;
        pthread_mutex_unlock(&c->lock);
        r = libusb_submit_transfer(c->xfers[i]);
        if (r) {
            pthread_mutex_lock(&c->lock);
            c->live_transfers--;
            pthread_mutex_unlock(&c->lock);
            gvusb2_set_err(c, "iso submit %d failed: %s", i,
                           libusb_error_name(r));
            r = gvusb2_map_usb_err(r);
            goto fail;
        }
    }
    return GVUSB2_OK;

fail:
    /*
     * Already-submitted transfers keep running; the caller clears
     * 'streaming', cancels them and waits for them to retire before
     * gvusb2_stream_free_all().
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
