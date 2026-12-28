/* SPDX-License-Identifier: GPL-3.0-or-later */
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
 *
 * Time: every transfer's completion time is kept with the ring, so each
 * chunk carries the time its last sample was on the bus (t_ns), whenever
 * the consumer gets to it.
 *
 * Stops (Windows, measured 2026-12-27 through WinUSB): when the host has no
 * transfer queued the stream stops on the bus and the audio of that time is
 * gone, with no packet flagged (audgap.h). The first round of transfers is
 * like that, so its data is not used: the audio starts with the second
 * round. After that a stop is found from the callback times and put back as
 * silence (stats: holes, hole_frames), a fraction of a second after the
 * place it belongs; a transfer that comes back short is made up at once.
 * Elsewhere this has not been measured: the data are used as they come.
 *
 * Lock (gvusb2_audio_set_lock): the delivery thread passes the chunks
 * through avlock.c, which converts the audio to the video clock, and
 * cuts the result into chunks of the same size.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "avlock.h"
#include "internal.h"

#ifdef _WIN32
#define AUD_GAPFILL 1           /* see the top */
/* the lock's default: on where it has been measured on a stick (an hour
 * each in PAL and NTSC, pauses put in; docs/AV-LOCK.md) and the stops are
 * filled in; off elsewhere until measured there */
#define AUD_LOCK_DEFAULT GVUSB2_AUDIO_LOCK_RESAMPLE
#else
#define AUD_GAPFILL 0
#define AUD_LOCK_DEFAULT GVUSB2_AUDIO_LOCK_OFF
#endif

void gvusb2_audio_init_state(gvusb2_ctx *c)
{
    c->alk_mode = AUD_LOCK_DEFAULT;
    pthread_mutex_init(&c->alock, NULL);
    pthread_cond_init(&c->acond, NULL);
    pthread_mutex_init(&c->lk_lock, NULL);
}

void gvusb2_audio_free_state(gvusb2_ctx *c)
{
    gvusb2_audio_lock_close(c);
    free(c->aring);
    c->aring = NULL;
    pthread_mutex_destroy(&c->lk_lock);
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

void gvusb2_audio_ring_put(gvusb2_ctx *c, const uint8_t *src, size_t n)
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
    /* the transfer completed with its last packet (see stream.c) */
    const int64_t now = gvusb2_now_ns();
    int i, retry, resubmitted = 0;

    if (t->status == LIBUSB_TRANSFER_COMPLETED ||
        (t->status != LIBUSB_TRANSFER_CANCELLED &&
         t->status != LIBUSB_TRANSFER_NO_DEVICE)) {
        int whole_lost = t->status != LIBUSB_TRANSFER_COMPLETED;
        int first_round = 0;

        pthread_mutex_lock(&c->alock);
        if (AUD_GAPFILL && c->a_round < GVUSB2_AUD_TRANSFERS) {
            /* not one after the other on the bus yet (see the top) */
            c->a_round++;
            first_round = 1;
        } else if (AUD_GAPFILL) {
            const int64_t f = gvusb2_audgap_transfer(
                &c->agap, now, GVUSB2_AUD_PACKETS * 1000000LL,
                GVUSB2_AUDIO_RATE);

            if (f > 0) {
                c->astats.holes++;
                c->astats.hole_frames += (uint64_t)f;
                gvusb2_audio_ring_put(c, NULL,
                                      (size_t)f * GVUSB2_AUDIO_FRAME);
            } else if (f < 0) {
                const uint64_t back = (uint64_t)-f < c->astats.hole_frames
                    ? (uint64_t)-f : c->astats.hole_frames;

                c->astats.hole_frames -= back;
                c->a_cut += (size_t)back * GVUSB2_AUDIO_FRAME;
            }
            /*
             * A transfer that starts the stream again brings less than its
             * 8 ms: 1472 bytes for 1536, the first packet is short
             * (measured 2026-12-27; a third of a millisecond each, 5 ms
             * after a long stop). In 580 000 transfers of a running stream
             * none had under 1524. Make it up in front of the data.
             */
            if (!whole_lost) {
                size_t got = 0;

                for (i = 0; i < t->num_iso_packets; i++)
                    got += t->iso_packet_desc[i].status ==
                           LIBUSB_TRANSFER_COMPLETED
                        ? t->iso_packet_desc[i].actual_length
                        : GVUSB2_AUD_PKT_BYTES;
                if (got + GVUSB2_AUD_SHORT <
                    GVUSB2_AUD_PACKETS * GVUSB2_AUD_PKT_BYTES) {
                    size_t pad = GVUSB2_AUD_PACKETS * GVUSB2_AUD_PKT_BYTES -
                                 got;

                    pad -= pad % GVUSB2_AUDIO_FRAME;
                    c->astats.hole_frames += pad / GVUSB2_AUDIO_FRAME;
                    gvusb2_audio_ring_put(c, NULL, pad);
                }
            }
        }
        for (i = 0; i < t->num_iso_packets && !first_round; i++) {
            const struct libusb_iso_packet_descriptor *d =
                &t->iso_packet_desc[i];
            const uint8_t *src = t->buffer + (size_t)i * GVUSB2_AUD_PKT_SIZE;
            size_t len;

            if (whole_lost || d->status != LIBUSB_TRANSFER_COMPLETED) {
                c->astats.iso_errors++;
                gvusb2_audio_ring_put(c, NULL, GVUSB2_AUD_PKT_BYTES);
                continue;
            }
            len = d->actual_length;
            if (!len)
                continue;
            c->astats.bytes += len;
            if (c->a_cut) {
                /* whole frames, so the byte stream keeps its alignment */
                size_t cut = len - len % GVUSB2_AUDIO_FRAME;

                if (cut > c->a_cut)
                    cut = c->a_cut;
                c->a_cut -= cut;
                src += cut;
                len -= cut;
                if (!len)
                    continue;
            }
            /*
             * A byte stream, not whole frames per packet: measured on
             * Windows 2026-12-08, 5032 packets of 192 bytes mostly, but
             * also 190 / 194 / 126 / 128 / 226; concatenated as they come
             * they give a clean 1 kHz tone. (The native driver feeds them
             * to ALSA the same way.) Never trim a packet.
             */
            if (len % GVUSB2_AUDIO_FRAME)
                c->astats.odd_packets++;
            gvusb2_audio_ring_put(c, src, len);
        }
        if (!first_round)
            c->a_t_ns = now;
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

int gvusb2_audio_take(gvusb2_ctx *c, uint8_t *buf, gvusb2_audio_chunk *a)
{
    size_t tail, first;

    if (c->afill < c->achunk)
        return 0;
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
    a->pos = c->apos;
    c->apos += c->achunk / GVUSB2_AUDIO_FRAME;
    a->data = buf;
    a->len = c->achunk;
    /*
     * The newest data was on the bus at a_t_ns; this chunk's last sample
     * came before everything still queued (and before what an overrun in
     * progress has dropped). That keeps (pos + frames, t_ns) on the
     * stick's sample clock however late the chunk is taken.
     */
    a->t_ns = c->a_t_ns
        ? c->a_t_ns - (int64_t)((uint64_t)(c->afill + c->adropped) *
                                1000000000ull /
                                (GVUSB2_AUDIO_RATE * GVUSB2_AUDIO_FRAME))
        : 0;
    return 1;
}

void gvusb2_audio_deliver(gvusb2_ctx *c, const gvusb2_audio_chunk *a)
{
    const size_t frames = a->len / GVUSB2_AUDIO_FRAME;
    int first = 1;

    if (!c->alk_out) {          /* lock off */
        if (c->acb)
            c->acb(a, c->acb_user);
        return;
    }
    for (;;) {
        const size_t room = c->alk_cap - c->alk_fill;
        int16_t *dst = c->alk_out + c->alk_fill * GVUSB2_AUDIO_CHANNELS;
        gvusb2_avlock_stats ls;
        double x = 0.0, step = 1.0;
        size_t got;

        pthread_mutex_lock(&c->lk_lock);
        got = first
            ? gvusb2_avlock_audio(c->alk, (const int16_t *)(const void *)a->data,
                                  frames, a->pos, a->t_ns, dst, room)
            : gvusb2_avlock_read(c->alk, dst, room);
        /* where the next output sample sits in the input, and how much
         * input there is: for the chunks' time stamps below */
        gvusb2_avlock_position(c->alk, NULL, &x, &step);
        gvusb2_avlock_get_stats(c->alk, &ls);
        pthread_mutex_unlock(&c->lk_lock);
        first = 0;
        c->alk_fill += got;
        /* the consumer asked for chunks of this size */
        while (c->alk_fill >= frames) {
            gvusb2_audio_chunk o;
            /*
             * The newest input frame was on the bus at a->t_ns. This chunk's
             * last sample lies before the converted audio still held here
             * and before the input the converter has not used yet: that
             * many input frames earlier.
             */
            const double behind = (double)ls.in_frames - 1.0 -
                (x - (double)(c->alk_fill - frames + 1) * step);

            o.data = (const uint8_t *)c->alk_out;
            o.len = a->len;
            o.pos = c->alk_opos;
            o.t_ns = a->t_ns
                ? a->t_ns - (int64_t)(behind * (1e9 / GVUSB2_AUDIO_RATE))
                : 0;
            if (c->acb)
                c->acb(&o, c->acb_user);
            c->alk_opos += frames;
            c->alk_fill -= frames;
            memmove(c->alk_out, c->alk_out + frames * GVUSB2_AUDIO_CHANNELS,
                    c->alk_fill * GVUSB2_AUDIO_FRAME);
        }
        if (got < room)
            break;              /* nothing held back (after a gap) */
    }
}

static void *aworker_fn(void *arg)
{
    gvusb2_ctx *c = (gvusb2_ctx *)arg;
    uint8_t *buf = malloc(c->achunk);

    if (!buf)
        return NULL;
    for (;;) {
        gvusb2_audio_chunk a;

        pthread_mutex_lock(&c->alock);
        while (c->afill < c->achunk && !c->aworker_quit)
            pthread_cond_wait(&c->acond, &c->alock);
        if (c->aworker_quit) {
            pthread_mutex_unlock(&c->alock);
            break;
        }
        gvusb2_audio_take(c, buf, &a);
        pthread_mutex_unlock(&c->alock);

        gvusb2_audio_deliver(c, &a);
    }
    free(buf);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* lock to the video clock                                            */
/* ------------------------------------------------------------------ */

int gvusb2_audio_lock_open(gvusb2_ctx *c)
{
    const size_t frames = c->achunk / GVUSB2_AUDIO_FRAME;
    const char *e = getenv("GVUSB2_AUDIO_LOCK");
    int mode = c->alk_mode;
    gvusb2_avlock *a;

    if (e && *e) {
        if (!strcmp(e, "resample") || !strcmp(e, "on") || !strcmp(e, "1")) {
            mode = GVUSB2_AUDIO_LOCK_RESAMPLE;
        } else if (!strcmp(e, "slip") || !strcmp(e, "2")) {
            mode = GVUSB2_AUDIO_LOCK_SLIP;
        } else if (!strcmp(e, "off") || !strcmp(e, "0")) {
            mode = GVUSB2_AUDIO_LOCK_OFF;
        } else {
            gvusb2_set_err(c, "GVUSB2_AUDIO_LOCK=%s: off, resample or slip", e);
            return GVUSB2_ERR_INVALID;
        }
    }
    gvusb2_audio_lock_close(c);
    pthread_mutex_lock(&c->lk_lock);
    memset(&c->alk_last, 0, sizeof(c->alk_last));
    pthread_mutex_unlock(&c->lk_lock);
    if (mode == GVUSB2_AUDIO_LOCK_OFF)
        return GVUSB2_OK;

    a = gvusb2_avlock_new(c->fmt.fps_num > 0 ? (unsigned)c->fmt.fps_num : 25,
                          c->fmt.fps_den > 0 ? (unsigned)c->fmt.fps_den : 1,
                          mode == GVUSB2_AUDIO_LOCK_SLIP
                              ? GVUSB2_AVLOCK_SLIP : GVUSB2_AVLOCK_RESAMPLE);
    c->alk_cap = frames + gvusb2_avlock_max_out(frames);
    c->alk_out = malloc(c->alk_cap * GVUSB2_AUDIO_FRAME);
    if (!a || !c->alk_out) {
        gvusb2_avlock_free(a);
        free(c->alk_out);
        c->alk_out = NULL;
        gvusb2_set_err(c, "audio lock OOM");
        return GVUSB2_ERR;
    }
    c->alk_fill = 0;
    c->alk_opos = 0;
    pthread_mutex_lock(&c->lk_lock);
    c->alk = a;
    c->alk_last.mode = (gvusb2_audio_lock)mode;
    pthread_mutex_unlock(&c->lk_lock);
    return GVUSB2_OK;
}

static void lock_stats(const gvusb2_ctx *c, gvusb2_audio_lock_stats *out)
{
    gvusb2_avlock_stats s;

    gvusb2_avlock_get_stats(c->alk, &s);
    out->mode = c->alk_last.mode;
    out->state = s.state;
    out->error_ms = s.error_ms;
    out->ratio_ppm = s.ratio_ppm;
    out->in_frames = s.in_frames;
    out->out_frames = s.out_frames;
    out->slips = s.slips;
    out->resyncs = s.resyncs;
}

/* the delivery thread must have stopped */
void gvusb2_audio_lock_close(gvusb2_ctx *c)
{
    gvusb2_avlock *a;

    pthread_mutex_lock(&c->lk_lock);
    a = c->alk;
    if (a)
        lock_stats(c, &c->alk_last);
    c->alk = NULL;
    pthread_mutex_unlock(&c->lk_lock);
    gvusb2_avlock_free(a);
    free(c->alk_out);
    c->alk_out = NULL;
    c->alk_fill = c->alk_cap = 0;
}

void gvusb2_audio_lock_frame(gvusb2_ctx *c, uint64_t seq, int64_t t_ns)
{
    if (!t_ns)
        return;
    pthread_mutex_lock(&c->lk_lock);
    if (c->alk)
        gvusb2_avlock_video(c->alk, seq, t_ns);
    pthread_mutex_unlock(&c->lk_lock);
}

void gvusb2_audio_lock_video_reset(gvusb2_ctx *c)
{
    pthread_mutex_lock(&c->lk_lock);
    if (c->alk)
        gvusb2_avlock_video_reset(c->alk,
                                  c->fmt.fps_num > 0 ? (unsigned)c->fmt.fps_num : 25,
                                  c->fmt.fps_den > 0 ? (unsigned)c->fmt.fps_den : 1);
    pthread_mutex_unlock(&c->lk_lock);
}

int gvusb2_audio_set_lock(gvusb2_ctx *c, gvusb2_audio_lock mode)
{
    if (mode != GVUSB2_AUDIO_LOCK_OFF && mode != GVUSB2_AUDIO_LOCK_RESAMPLE &&
        mode != GVUSB2_AUDIO_LOCK_SLIP) {
        gvusb2_set_err(c, "audio lock mode %d", (int)mode);
        return GVUSB2_ERR_INVALID;
    }
    pthread_mutex_lock(&c->lock);
    if (c->audio_on) {
        pthread_mutex_unlock(&c->lock);
        gvusb2_set_err(c, "audio lock: set it before the audio starts");
        return GVUSB2_ERR_BUSY;
    }
    c->alk_mode = mode;
    pthread_mutex_unlock(&c->lock);
    return GVUSB2_OK;
}

void gvusb2_get_audio_lock_stats(const gvusb2_ctx *c,
                                 gvusb2_audio_lock_stats *out)
{
    pthread_mutex_lock(&((gvusb2_ctx *)c)->lk_lock);
    if (c->alk)
        lock_stats(c, out);
    else
        *out = c->alk_last;
    pthread_mutex_unlock(&((gvusb2_ctx *)c)->lk_lock);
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
    c->a_t_ns = 0;
    c->a_round = 0;
    c->a_cut = 0;
    /* more callbacks than transfers in flight: when the event thread was
     * held up and nothing was lost, that many run late in a row */
    gvusb2_audgap_reset(&c->agap, GVUSB2_AUD_TRANSFERS + 8);
    memset(&c->astats, 0, sizeof(c->astats));
    c->achunk = chunk_bytes;
    c->acb = cb;
    c->acb_user = user;
    c->aworker_quit = 0;
    pthread_mutex_unlock(&c->alock);

    r = gvusb2_audio_lock_open(c);
    if (r)
        goto fail_alt;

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
    gvusb2_audio_lock_close(c);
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
    gvusb2_audio_lock_close(c);
    if (drained)
        free_transfers(c);

    /* release the isochronous bandwidth while idle (native driver) */
    libusb_set_interface_alt_setting(c->dh, c->audio_if, 0);
    return drained ? GVUSB2_OK : GVUSB2_ERR_USB;
}
