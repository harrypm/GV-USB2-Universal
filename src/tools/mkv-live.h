/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * mkv-live.h — a live Matroska stream of the stick's picture and sound,
 * for gvusb2-capture --mkv. Header-only, all static.
 *
 * One stream carries both, so a reader needs one pipe (no two-FIFO open
 * order to deadlock on) and gets timestamps it can trust:
 *
 *   track 1  V_UNCOMPRESSED, ColourSpace 'UYVY' (ffmpeg: rawvideo
 *            uyvy422), 720x576 / 720x480, interlaced top field first,
 *            display aspect 4:3, BT.601 colour (625 / 525), limited range
 *   track 2  A_PCM/INT/LIT, 48 kHz, 2 channels, 16 bit (the line input)
 *
 * Timestamps (µs: TimestampScale 1000) as the Windows DirectShow filter
 * stamps its samples: the first frame and the first audio chunks are
 * anchored to the host's monotonic clock, after that each counts in its
 * own units - a frame is seq x frame period (a dropped frame leaves a
 * gap of whole frame periods, never a shifted picture), audio is pos /
 * 48000 (lost packets were filled with silence by the library). Time 0 is
 * the start of the first frame; audio from before it is dropped, to the
 * sample, so both tracks start together (the audio interface starts
 * about a second before the video one).
 *
 * Layout: EBML header, a Segment of unknown size (it is live), Info,
 * Tracks, then one Cluster per frame / audio chunk, each with its own
 * Timestamp and one SimpleBlock at relative time 0, flushed at once.
 * ffmpeg reads it from a pipe or FIFO: -f matroska -i pipe:0.
 *
 * Fed from two threads (video: the library's frame worker; audio: its
 * delivery thread) under one lock, and written by a third: the callbacks
 * only copy into a queue (up to MKV_QUEUE_BYTES, ~3 s of PAL) and return.
 * The library keeps three frame buffers, so a callback that blocked for
 * more than a frame period would cost frames; a reader or disk that
 * stalls now costs nothing until the queue is full (then frames are
 * dropped and counted, leaving gaps in the timestamps).
 */
#ifndef MKV_LIVE_H
#define MKV_LIVE_H

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../libgvusb2/gvusb2.h"

/* ---------------------------------------------------------------- EBML */

struct mkv_buf {
    uint8_t *p;
    size_t   len, cap;
    int      oom;
};

static void mkv_put(struct mkv_buf *b, const void *data, size_t n)
{
    if (b->oom)
        return;
    if (b->len + n > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        uint8_t *np;

        while (cap < b->len + n)
            cap *= 2;
        np = realloc(b->p, cap);
        if (!np) {
            b->oom = 1;
            return;
        }
        b->p = np;
        b->cap = cap;
    }
    memcpy(b->p + b->len, data, n);
    b->len += n;
}

static void mkv_id(struct mkv_buf *b, uint32_t id)
{
    uint8_t v[4];
    int n = id > 0xffffff ? 4 : id > 0xffff ? 3 : id > 0xff ? 2 : 1;
    int i;

    for (i = 0; i < n; i++)
        v[i] = (uint8_t)(id >> (8 * (n - 1 - i)));
    mkv_put(b, v, (size_t)n);
}

/* an element size as an 8-byte vint (any size, fixed width) */
static void mkv_size8(struct mkv_buf *b, uint64_t size)
{
    uint8_t v[8];
    int i;

    v[0] = 0x01;
    for (i = 1; i < 8; i++)
        v[i] = (uint8_t)(size >> (8 * (7 - i)));
    mkv_put(b, v, 8);
}

static void mkv_uint(struct mkv_buf *b, uint32_t id, uint64_t val)
{
    uint8_t v[9];
    int n = 1, i;

    while (n < 8 && (val >> (8 * n)))
        n++;
    mkv_id(b, id);
    v[0] = (uint8_t)(0x80 | n);
    for (i = 0; i < n; i++)
        v[1 + i] = (uint8_t)(val >> (8 * (n - 1 - i)));
    mkv_put(b, v, (size_t)n + 1);
}

static void mkv_str(struct mkv_buf *b, uint32_t id, const char *s)
{
    size_t n = strlen(s);
    uint8_t size = (uint8_t)(0x80 | n);   /* short strings only (< 127) */

    mkv_id(b, id);
    mkv_put(b, &size, 1);
    mkv_put(b, s, n);
}

static void mkv_double(struct mkv_buf *b, uint32_t id, double d)
{
    uint64_t bits;
    uint8_t v[9];
    int i;

    memcpy(&bits, &d, 8);
    mkv_id(b, id);
    v[0] = 0x88;
    for (i = 0; i < 8; i++)
        v[1 + i] = (uint8_t)(bits >> (8 * (7 - i)));
    mkv_put(b, v, 9);
}

/* a master element: open writes the ID and an 8-byte size to patch */
static size_t mkv_open(struct mkv_buf *b, uint32_t id)
{
    mkv_id(b, id);
    mkv_size8(b, 0);
    return b->len;
}

static void mkv_close(struct mkv_buf *b, size_t start)
{
    uint64_t size = b->len - start;
    int i;

    if (b->oom)
        return;
    for (i = 1; i < 8; i++)
        b->p[start - 8 + i] = (uint8_t)(size >> (8 * (7 - i)));
}

/* -------------------------------------------------------------- stream */

#define MKV_TRACK_VIDEO 1
#define MKV_TRACK_AUDIO 2
#define MKV_AUDIO_ANCHOR_CHUNKS 50   /* ~0.5 s of chunks to anchor audio */
#define MKV_AUDIO_HELD 32             /* chunks kept until the anchor is set */
#define MKV_QUEUE_BYTES (64u << 20)   /* ~3 s of PAL frames + audio */

/* one cluster, ready to write */
struct mkv_item {
    struct mkv_item *next;
    size_t           len;
    uint8_t          data[];
};

struct mkv_held {
    uint64_t pos;
    size_t   len, cap;
    uint8_t *data;
};

struct mkv_live {
    FILE           *f;
    pthread_mutex_t lock;
    int             failed;          /* a write failed: the reader is gone */
    int             audio;           /* the stream has an audio track */
    /* video */
    int             fps_num, fps_den, width, height, vbi_rows;
    int64_t         period_ns;
    int             v_started;
    uint64_t        seq0, last_seq;
    int64_t         v0_ns;           /* host time of frame seq0's start */
    uint64_t        frames, dropped; /* written / missing (seq gaps) */
    /* audio */
    int             a_seen;          /* chunks seen for the anchor */
    int64_t         a0_ns;           /* host time of sample 0 */
    int             a_writing;
    uint64_t        a_first;         /* first sample written (time 0) */
    int64_t         a_offset_us;     /* A0 - V0 */
    uint64_t        samples;         /* written */
    /* the latest chunks from before the anchor was set: the ones that
       reach past the first frame's start are written when it is */
    struct mkv_held held[MKV_AUDIO_HELD];
    int             held_next, held_count;
    /* the writer thread and its queue */
    pthread_t       writer;
    int             writer_on, closing;
    pthread_cond_t  cond;
    struct mkv_item *head, *tail;
    size_t          queued, queued_max;
    uint64_t        overflow_frames, overflow_chunks;
};

static int64_t mkv_now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/*
 * One cluster holding one block, queued for the writer (lock held).
 * 0 = queued; -1 = not (the reader is gone, or the queue is full).
 */
static int mkv_block(struct mkv_live *m, int track, uint64_t ts_us,
                     const uint8_t *data, size_t len)
{
    uint8_t head[64];
    size_t n = 0, block = 4 + len, timestamp_len, cluster;
    int tsn = 1, i;
    struct mkv_item *item;

    if (m->failed)
        return -1;
    while (tsn < 8 && (ts_us >> (8 * tsn)))
        tsn++;
    timestamp_len = 1 + 1 + (size_t)tsn;            /* E7, size, value */
    cluster = timestamp_len + 1 + 8 + block;        /* + A3, size, block */

    /* Cluster */
    head[n++] = 0x1F; head[n++] = 0x43; head[n++] = 0xB6; head[n++] = 0x75;
    head[n++] = 0x01;
    for (i = 1; i < 8; i++)
        head[n++] = (uint8_t)((uint64_t)cluster >> (8 * (7 - i)));
    /* Timestamp */
    head[n++] = 0xE7;
    head[n++] = (uint8_t)(0x80 | tsn);
    for (i = 0; i < tsn; i++)
        head[n++] = (uint8_t)(ts_us >> (8 * (tsn - 1 - i)));
    /* SimpleBlock: track, relative time 0, keyframe */
    head[n++] = 0xA3;
    head[n++] = 0x01;
    for (i = 1; i < 8; i++)
        head[n++] = (uint8_t)((uint64_t)block >> (8 * (7 - i)));
    head[n++] = (uint8_t)(0x80 | track);
    head[n++] = 0;
    head[n++] = 0;
    head[n++] = 0x80;

    if (m->queued + n + len > MKV_QUEUE_BYTES ||
        !(item = malloc(sizeof(*item) + n + len))) {
        if (track == MKV_TRACK_VIDEO)
            m->overflow_frames++;
        else
            m->overflow_chunks++;
        return -1;
    }
    item->next = NULL;
    item->len = n + len;
    memcpy(item->data, head, n);
    memcpy(item->data + n, data, len);
    if (m->tail)
        m->tail->next = item;
    else
        m->head = item;
    m->tail = item;
    m->queued += item->len;
    if (m->queued > m->queued_max)
        m->queued_max = m->queued;
    pthread_cond_signal(&m->cond);
    return 0;
}

/* writes the queue out; flushes whenever it has caught up */
static void *mkv_writer(void *arg)
{
    struct mkv_live *m = arg;

    pthread_mutex_lock(&m->lock);
    for (;;) {
        struct mkv_item *item;
        int more, ok;

        while (!m->head && !m->closing)
            pthread_cond_wait(&m->cond, &m->lock);
        item = m->head;
        if (!item)
            break;                      /* closing, and all written */
        m->head = item->next;
        if (!m->head)
            m->tail = NULL;
        m->queued -= item->len;
        more = m->head != NULL;
        ok = !m->failed;
        pthread_mutex_unlock(&m->lock);
        if (ok)
            ok = fwrite(item->data, 1, item->len, m->f) == item->len &&
                 (more || fflush(m->f) == 0);
        free(item);
        pthread_mutex_lock(&m->lock);
        if (!ok)
            m->failed = 1;              /* the rest is dropped unwritten */
    }
    pthread_mutex_unlock(&m->lock);
    return NULL;
}

/*
 * Set up before either stream starts. m->audio = 1 before the audio
 * starts (its chunks are only held until the first frame), back to 0 if
 * it would not start: the header then has no audio track.
 */
static void mkv_live_init(struct mkv_live *m, FILE *f,
                          const gvusb2_format *vf)
{
    memset(m, 0, sizeof(*m));
    m->f = f;
    m->fps_num = vf->fps_num;
    m->fps_den = vf->fps_den;
    m->width = vf->width;
    m->height = vf->height;
    m->vbi_rows = vf->vbi_rows;
    m->period_ns = (int64_t)1000000000 * vf->fps_den / vf->fps_num;
    pthread_mutex_init(&m->lock, NULL);
    pthread_cond_init(&m->cond, NULL);
}

/*
 * The stream header, before the video starts. Aspect 4:3 on the full 720
 * (the PAR the camera extension and the DirectShow filter give: 16:15
 * PAL, 8:9 NTSC). A VBI frame keeps that pixel aspect, so the whole frame
 * is 768x608 = 24:19 (PAL) / 640x512 = 5:4 (NTSC) and its picture rows
 * still 4:3.
 */
static int mkv_live_header(struct mkv_live *m)
{
    struct mkv_buf b = { 0 };
    size_t ebml, info, tracks, entry, video, colour, aud;
    int pal = m->fps_num == 25;      /* 625 lines (576 or 608 rows) */
    /* display aspect of the whole frame, as a ratio */
    unsigned dw = 4, dh = 3;
    int ok;

    ebml = mkv_open(&b, 0x1A45DFA3);
    mkv_uint(&b, 0x4286, 1);                 /* EBMLVersion */
    mkv_uint(&b, 0x42F7, 1);                 /* EBMLReadVersion */
    mkv_uint(&b, 0x42F2, 4);                 /* EBMLMaxIDLength */
    mkv_uint(&b, 0x42F3, 8);                 /* EBMLMaxSizeLength */
    mkv_str(&b, 0x4282, "matroska");         /* DocType */
    mkv_uint(&b, 0x4287, 4);                 /* DocTypeVersion */
    mkv_uint(&b, 0x4285, 2);                 /* DocTypeReadVersion */
    mkv_close(&b, ebml);

    /* Segment, unknown size: live */
    mkv_id(&b, 0x18538067);
    {
        static const uint8_t unknown[8] = {
            0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff
        };
        mkv_put(&b, unknown, 8);
    }

    info = mkv_open(&b, 0x1549A966);
    mkv_uint(&b, 0x2AD7B1, 1000);            /* TimestampScale: µs */
    mkv_str(&b, 0x4D80, "gvusb2-capture");   /* MuxingApp */
    mkv_str(&b, 0x5741, "gvusb2-capture");   /* WritingApp */
    mkv_close(&b, info);

    tracks = mkv_open(&b, 0x1654AE6B);

    entry = mkv_open(&b, 0xAE);
    mkv_uint(&b, 0xD7, MKV_TRACK_VIDEO);     /* TrackNumber */
    mkv_uint(&b, 0x73C5, MKV_TRACK_VIDEO);   /* TrackUID */
    mkv_uint(&b, 0x83, 1);                   /* TrackType: video */
    mkv_uint(&b, 0x9C, 0);                   /* FlagLacing */
    mkv_str(&b, 0x86, "V_UNCOMPRESSED");     /* CodecID */
    mkv_uint(&b, 0x23E383, (uint64_t)m->period_ns);  /* DefaultDuration */
    if (m->vbi_rows) {
        dw = pal ? 24 : 5;
        dh = pal ? 19 : 4;
    }
    mkv_str(&b, 0x536E, m->vbi_rows ? (pal ? "GV-USB2 PAL VBI" : "GV-USB2 NTSC VBI")
                                    : (pal ? "GV-USB2 PAL" : "GV-USB2 NTSC"));  /* Name */
    video = mkv_open(&b, 0xE0);
    mkv_uint(&b, 0x9A, 1);                   /* FlagInterlaced */
    mkv_uint(&b, 0x9D, 1);                   /* FieldOrder: top first */
    mkv_uint(&b, 0xB0, (uint64_t)m->width);  /* PixelWidth */
    mkv_uint(&b, 0xBA, (uint64_t)m->height); /* PixelHeight */
    mkv_uint(&b, 0x54B0, dw);                /* DisplayWidth */
    mkv_uint(&b, 0x54BA, dh);                /* DisplayHeight */
    mkv_uint(&b, 0x54B2, 3);                 /* DisplayUnit: aspect */
    mkv_id(&b, 0x2EB524);                    /* ColourSpace (FourCC) */
    {
        static const uint8_t uyvy[5] = { 0x84, 'U', 'Y', 'V', 'Y' };
        mkv_put(&b, uyvy, 5);
    }
    colour = mkv_open(&b, 0x55B0);
    /* ISO/IEC 23001-8: 5 = BT.470BG (625), 6 = SMPTE 170M (525) */
    mkv_uint(&b, 0x55B1, pal ? 5 : 6);       /* MatrixCoefficients */
    mkv_uint(&b, 0x55B9, 1);                 /* Range: broadcast */
    mkv_uint(&b, 0x55BA, 1);                 /* TransferCharacteristics */
    mkv_uint(&b, 0x55BB, pal ? 5 : 6);       /* Primaries */
    mkv_close(&b, colour);
    mkv_close(&b, video);
    mkv_close(&b, entry);

    if (m->audio) {
        entry = mkv_open(&b, 0xAE);
        mkv_uint(&b, 0xD7, MKV_TRACK_AUDIO);
        mkv_uint(&b, 0x73C5, MKV_TRACK_AUDIO);
        mkv_uint(&b, 0x83, 2);               /* TrackType: audio */
        mkv_uint(&b, 0x9C, 0);
        mkv_str(&b, 0x86, "A_PCM/INT/LIT");
        mkv_str(&b, 0x536E, "GV-USB2 line in");
        aud = mkv_open(&b, 0xE1);
        mkv_double(&b, 0xB5, (double)GVUSB2_AUDIO_RATE); /* SamplingFrequency */
        mkv_uint(&b, 0x9F, GVUSB2_AUDIO_CHANNELS);        /* Channels */
        mkv_uint(&b, 0x6264, 16);                         /* BitDepth */
        mkv_close(&b, aud);
        mkv_close(&b, entry);
    }
    mkv_close(&b, tracks);

    pthread_mutex_lock(&m->lock);
    ok = !b.oom && fwrite(b.p, 1, b.len, m->f) == b.len && fflush(m->f) == 0;
    if (!ok)
        m->failed = 1;
    pthread_mutex_unlock(&m->lock);
    free(b.p);
    if (ok && pthread_create(&m->writer, NULL, mkv_writer, m) == 0)
        m->writer_on = 1;
    else
        ok = 0;
    return ok ? 0 : -1;
}

static void mkv_live_video(struct mkv_live *m, const gvusb2_frame *fr)
{
    int64_t now = mkv_now_ns();
    uint64_t k;

    pthread_mutex_lock(&m->lock);
    if (!m->v_started) {
        m->v_started = 1;
        m->seq0 = fr->seq;
        /* the frame arrives as its second field ends: it began a period
           earlier */
        m->v0_ns = now - m->period_ns;
    } else if (fr->seq > m->last_seq + 1) {
        m->dropped += fr->seq - m->last_seq - 1;
    }
    m->last_seq = fr->seq;
    k = fr->seq - m->seq0;
    if (mkv_block(m, MKV_TRACK_VIDEO,
                  k * (uint64_t)m->fps_den * 1000000u / (uint64_t)m->fps_num,
                  fr->data, fr->len) == 0)
        m->frames++;
    pthread_mutex_unlock(&m->lock);
}

/* audio from sample pos on, trimmed to time 0 (lock held, anchor set) */
static void mkv_audio_write(struct mkv_live *m, uint64_t pos,
                            const uint8_t *data, uint64_t n)
{
    uint64_t skip;
    int64_t ts;

    if (pos + n <= m->a_first)
        return;   /* all before the first frame */
    skip = pos < m->a_first ? m->a_first - pos : 0;
    ts = m->a_offset_us +
         (int64_t)((pos + skip) * 1000000ull / GVUSB2_AUDIO_RATE);
    if (ts < 0)
        ts = 0;
    if (mkv_block(m, MKV_TRACK_AUDIO, (uint64_t)ts,
                  data + skip * GVUSB2_AUDIO_FRAME,
                  (size_t)(n - skip) * GVUSB2_AUDIO_FRAME) == 0)
        m->samples += n - skip;
}

static void mkv_live_audio(struct mkv_live *m, const gvusb2_audio_chunk *a)
{
    int64_t now = mkv_now_ns();
    uint64_t n = a->len / GVUSB2_AUDIO_FRAME;
    int64_t a0;
    int i;

    if (!m->audio || !n)
        return;
    pthread_mutex_lock(&m->lock);
    if (m->a_writing) {
        mkv_audio_write(m, a->pos, a->data, n);
        pthread_mutex_unlock(&m->lock);
        return;
    }
    /*
     * Sample 0's host time: the chunk's last sample was taken just before
     * it arrived. Delivery only ever adds delay, so the smallest estimate
     * over the first chunks is the best one.
     */
    a0 = now - (int64_t)((a->pos + n) * 1000000000ull / GVUSB2_AUDIO_RATE);
    if (!m->a_seen || a0 < m->a0_ns)
        m->a0_ns = a0;
    m->a_seen++;
    if (!m->v_started ||
        (m->a_seen < MKV_AUDIO_ANCHOR_CHUNKS && m->frames < 25)) {
        struct mkv_held *h = &m->held[m->held_next];

        if (h->cap < a->len) {
            uint8_t *np = realloc(h->data, a->len);
            if (!np) {
                pthread_mutex_unlock(&m->lock);
                return;
            }
            h->data = np;
            h->cap = a->len;
        }
        memcpy(h->data, a->data, a->len);
        h->pos = a->pos;
        h->len = a->len;
        m->held_next = (m->held_next + 1) % MKV_AUDIO_HELD;
        if (m->held_count < MKV_AUDIO_HELD)
            m->held_count++;
        pthread_mutex_unlock(&m->lock);
        return;
    }
    /* the anchor, fixed from here on: time 0 is the first frame's start */
    m->a_writing = 1;
    if (m->v0_ns > m->a0_ns)
        m->a_first = (uint64_t)(((m->v0_ns - m->a0_ns) *
                                 (int64_t)GVUSB2_AUDIO_RATE +
                                 999999999) / 1000000000);
    m->a_offset_us = (m->a0_ns - m->v0_ns) / 1000;
    for (i = 0; i < m->held_count; i++) {
        struct mkv_held *h = &m->held[(m->held_next - m->held_count + i +
                                       MKV_AUDIO_HELD) % MKV_AUDIO_HELD];
        mkv_audio_write(m, h->pos, h->data, h->len / GVUSB2_AUDIO_FRAME);
    }
    for (i = 0; i < MKV_AUDIO_HELD; i++) {
        free(m->held[i].data);
        m->held[i].data = NULL;
    }
    m->held_count = 0;
    mkv_audio_write(m, a->pos, a->data, n);
    pthread_mutex_unlock(&m->lock);
}

/*
 * After both streams have stopped: write out what is queued, end the
 * writer. Returns once the stream is complete (or the reader is gone).
 */
static void mkv_live_finish(struct mkv_live *m)
{
    int i;

    pthread_mutex_lock(&m->lock);
    m->closing = 1;
    pthread_cond_signal(&m->cond);
    pthread_mutex_unlock(&m->lock);
    if (m->writer_on) {
        pthread_join(m->writer, NULL);
        m->writer_on = 0;
    }
    for (i = 0; i < MKV_AUDIO_HELD; i++) {
        free(m->held[i].data);
        m->held[i].data = NULL;
    }
}

static int mkv_live_failed(struct mkv_live *m)
{
    int failed;

    pthread_mutex_lock(&m->lock);
    failed = m->failed;
    pthread_mutex_unlock(&m->lock);
    return failed;
}

#endif /* MKV_LIVE_H */
