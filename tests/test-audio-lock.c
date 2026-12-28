/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Offline tests for libgvusb2's audio path with its time stamps and the
 * lock to the video clock (audio.c): the ring, gvusb2_audio_take(),
 * gvusb2_audio_deliver() and the frame times from gvusb2_frame_ready(),
 * driven with simulated clocks - no device, no libusb I/O, one thread.
 *
 * tests/test-avlock.c tests the lock's arithmetic and what it achieves;
 * this one tests that the library feeds it and hands on its output
 * correctly.
 *
 * The audio is a byte stream cut into 1 ms packets of whatever the
 * stick's crystal produced (191 to 193 bytes here: not whole sample
 * frames, as the real stick), eight packets per transfer. Left is always
 * 1000 and right -2000, so a sample out of place shows.
 */
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        failures++; \
    } \
} while (0)

#define CHUNK_BYTES 1920
#define CHUNK       (CHUNK_BYTES / GVUSB2_AUDIO_FRAME)
#define BYTE_RATE   (GVUSB2_AUDIO_RATE * GVUSB2_AUDIO_FRAME)
#define T0_NS       5000000000000ll     /* an arbitrary epoch */

static void set_env(const char *value)
{
#ifdef _WIN32
    _putenv_s("GVUSB2_AUDIO_LOCK", value);
#else
    if (*value)
        setenv("GVUSB2_AUDIO_LOCK", value, 1);
    else
        unsetenv("GVUSB2_AUDIO_LOCK");
#endif
}

/* ------------------------------------------------------------ consumer */

struct sink {
    uint64_t chunks;
    uint64_t next_pos;          /* the pos the next chunk must have */
    uint64_t jumps;             /* chunks whose pos was not that */
    uint64_t jumped;            /* frames skipped by those */
    uint64_t bad_len;
    uint64_t bad_samples;       /* frames that are not (1000, -2000) or
                                   silence */
    uint64_t silent;            /* frames of silence */
    uint64_t skip_frames;       /* not checked: the converter's start */
    /* lock off: the chunk's time against the crystal's */
    double   byte_rate;         /* the crystal's real bytes per second */
    double   worst_t_err;       /* s */
};

static void on_chunk(const gvusb2_audio_chunk *a, void *user)
{
    struct sink *s = user;
    const int16_t *p = (const int16_t *)(const void *)a->data;
    size_t i, frames = a->len / GVUSB2_AUDIO_FRAME;

    if (a->len != CHUNK_BYTES)
        s->bad_len++;
    if (a->pos != s->next_pos) {
        s->jumps++;
        s->jumped += a->pos - s->next_pos;
    }
    for (i = 0; i < frames; i++) {
        if (a->pos + i < s->skip_frames)
            continue;
        if (p[i * 2] == 0 && p[i * 2 + 1] == 0)
            s->silent++;
        else if (p[i * 2] != 1000 || p[i * 2 + 1] != -2000)
            s->bad_samples++;
    }
    if (s->byte_rate > 0.0) {
        /* when had the crystal produced this chunk's last byte? */
        double want = (double)(a->pos + frames) * GVUSB2_AUDIO_FRAME /
                      s->byte_rate;
        double got = (double)(a->t_ns - T0_NS) * 1e-9;

        if (fabs(got - want) > s->worst_t_err)
            s->worst_t_err = fabs(got - want);
    }
    s->next_pos = a->pos + frames;
    s->chunks++;
}

/* ------------------------------------------------------------- fixture */

static gvusb2_ctx *mk_ctx(int fps_num, int fps_den, gvusb2_audio_lock mode,
                          struct sink *s)
{
    gvusb2_ctx *c = calloc(1, sizeof(*c));

    pthread_mutex_init(&c->lock, NULL);
    pthread_cond_init(&c->cond, NULL);
    gvusb2_audio_init_state(c);
    c->fmt.width = 4;
    c->fmt.height = 4;
    c->fmt.fps_num = fps_num;
    c->fmt.fps_den = fps_den;
    if (gvusb2_bufs_alloc(c, 32)) {
        fprintf(stderr, "alloc failed\n");
        exit(2);
    }
    gvusb2_asm_reset(c);
    c->aring = malloc(GVUSB2_AUD_RING);
    c->achunk = CHUNK_BYTES;
    memset(s, 0, sizeof(*s));
    c->acb = on_chunk;
    c->acb_user = s;
    c->alk_mode = mode;
    CHECK(gvusb2_audio_lock_open(c) == GVUSB2_OK);
    return c;
}

static void rm_ctx(gvusb2_ctx *c)
{
    gvusb2_audio_free_state(c);     /* closes the lock, frees the ring */
    gvusb2_bufs_free(c);
    pthread_cond_destroy(&c->cond);
    pthread_mutex_destroy(&c->lock);
    free(c);
}

/* ------------------------------------------------------------- driver */

struct sim {
    gvusb2_ctx *c;
    double fps;
    double adc_ppm, src_ppm;    /* against the host clock */
    double jitter_us;           /* +- on every completion time */
    int    video;               /* frames arrive */
    int    take_every_ms;       /* the consumer's pace; 0 = at once */
    /* a stop of the audio stream on the bus (audgap.h): the audio of
     * [hole_from, hole_to) ms is lost; at fill_at that much silence goes
     * into the ring, as audio.c does when it finds the stop. The event
     * thread was held up for the same time: video_hold 1 = the frames that
     * ended in it are handed over late, all at hole_to; 2 = they are lost
     * and the frame count does not move for them */
    uint64_t hole_from, hole_to, fill_at;
    int      video_hold;
    uint64_t hole_bytes;
    /* state */
    uint64_t ms;                /* host time since the start */
    double   pb;                /* bytes the crystal has produced */
    uint64_t sent;              /* bytes put in packets */
    double   pv;                /* frame periods the source has completed */
    uint64_t frames;            /* frames handed to the library */
    uint32_t rng;
    uint8_t  pkt[8][200];
    size_t   pkt_len[8];
};

static double jitter(struct sim *m)
{
    m->rng = m->rng * 1664525u + 1013904223u;
    return ((double)(m->rng >> 8) / 16777216.0 * 2.0 - 1.0) *
           m->jitter_us * 1e-6;
}

static void take_all(gvusb2_ctx *c)
{
    static int16_t buf[CHUNK_BYTES / 2];    /* aligned for the samples */

    for (;;) {
        gvusb2_audio_chunk a;
        int got;

        pthread_mutex_lock(&c->alock);
        got = gvusb2_audio_take(c, (uint8_t *)buf, &a);
        pthread_mutex_unlock(&c->alock);
        if (!got)
            break;
        gvusb2_audio_deliver(c, &a);
    }
}

static void run_ms(struct sim *m, uint64_t ms)
{
    static const uint8_t pattern[4] = { 0xE8, 0x03, 0x30, 0xF8 };
    gvusb2_ctx *c = m->c;
    uint64_t end = m->ms + ms;

    while (m->ms < end) {
        double t0 = (double)m->ms * 1e-3, pv0 = m->pv;
        size_t slot = (size_t)(m->ms % 8), n, i;

        m->ms++;
        /* this millisecond's audio packet */
        m->pb += BYTE_RATE * 1e-3 * (1.0 + m->adc_ppm * 1e-6);
        n = (size_t)((uint64_t)floor(m->pb) - m->sent);
        for (i = 0; i < n; i++)
            m->pkt[slot][i] = pattern[(m->sent + i) % 4];
        m->pkt_len[slot] = n;
        m->sent += n;

        /* frames that ended in it, at their real time */
        if (m->video) {
            const int held = m->video_hold && m->ms > m->hole_from &&
                             m->ms <= m->hole_to;

            m->pv += 1e-3 * m->fps * (1.0 + m->src_ppm * 1e-6);
            while ((uint64_t)floor(m->pv) > m->frames) {
                double f = ((double)(m->frames + 1) - pv0) / (m->pv - pv0);
                double t = t0 + f * 1e-3 + jitter(m);

                if (held && m->video_hold == 1)
                    t = (double)m->hole_to * 1e-3;   /* the late callback */
                c->pkt_t_ns = T0_NS + (int64_t)llround(t * 1e9);
                if (!(held && m->video_hold == 2))
                    gvusb2_frame_ready(c);
                m->frames++;
            }
        }

        /* the audio stream stopped on the bus: this packet is lost */
        if (m->ms > m->hole_from && m->ms <= m->hole_to) {
            m->hole_bytes += m->pkt_len[slot];
            m->pkt_len[slot] = 0;
        }
        if (m->fill_at && m->ms == m->fill_at) {
            /* audio.c: the stop found, filled with silence, whole frames */
            pthread_mutex_lock(&c->alock);
            gvusb2_audio_ring_put(c, NULL, (size_t)(m->hole_bytes -
                                  m->hole_bytes % GVUSB2_AUDIO_FRAME));
            pthread_mutex_unlock(&c->alock);
        }

        /* the audio transfer: eight packets (none while the thread is held
         * up: the next callback comes after it, with the time of then) */
        if (slot == 7 && !(m->ms > m->hole_from && m->ms < m->hole_to)) {
            double t = (double)m->ms * 1e-3 + jitter(m);

            pthread_mutex_lock(&c->alock);
            for (i = 0; i < 8; i++)
                gvusb2_audio_ring_put(c, m->pkt[i], m->pkt_len[i]);
            c->a_t_ns = T0_NS + (int64_t)llround(t * 1e9);
            pthread_mutex_unlock(&c->alock);
        }
        if (!m->take_every_ms || m->ms % (uint64_t)m->take_every_ms == 0)
            take_all(c);
    }
}

static void sim_init(struct sim *m, gvusb2_ctx *c, double fps)
{
    memset(m, 0, sizeof(*m));
    m->c = c;
    m->fps = fps;
    m->rng = 12345;
    m->video = 1;
}

/* --------------------------------------------------------------- tests */

/* lock off: every chunk says when its last sample was on the bus, also
 * when the consumer takes the chunks late and in bursts */
static void test_stamps(int take_every_ms)
{
    struct sink s;
    gvusb2_ctx *c = mk_ctx(25, 1, GVUSB2_AUDIO_LOCK_OFF, &s);
    struct sim m;
    gvusb2_audio_lock_stats ls;

    sim_init(&m, c, 25.0);
    m.adc_ppm = -22.0;
    m.take_every_ms = take_every_ms;
    s.byte_rate = BYTE_RATE * (1.0 + m.adc_ppm * 1e-6);
    run_ms(&m, 20000);

    CHECK(s.chunks >= 1990 && s.chunks <= 2000);
    CHECK(s.jumps == 0 && s.bad_len == 0);
    CHECK(s.bad_samples == 0 && s.silent == 0);
    /* a packet is whole bytes: 5 us; the times are nanoseconds */
    CHECK(s.worst_t_err < 12e-6);
    gvusb2_get_audio_lock_stats(c, &ls);
    CHECK(ls.mode == GVUSB2_AUDIO_LOCK_OFF && ls.in_frames == 0);
    rm_ctx(c);
}

/* lock off, the consumer away for 1.5 s: the ring overruns, pos jumps by
 * what was lost, and the times stay on the crystal's clock */
static void test_overrun(void)
{
    struct sink s;
    gvusb2_ctx *c = mk_ctx(25, 1, GVUSB2_AUDIO_LOCK_OFF, &s);
    gvusb2_audio_stats as;
    struct sim m;

    sim_init(&m, c, 25.0);
    m.adc_ppm = 30.0;
    s.byte_rate = BYTE_RATE * (1.0 + m.adc_ppm * 1e-6);
    run_ms(&m, 2000);
    m.take_every_ms = 1000000;      /* nobody takes */
    run_ms(&m, 1500);
    m.take_every_ms = 0;
    run_ms(&m, 2000);

    gvusb2_get_audio_stats(c, &as);
    CHECK(as.overruns > 20000 && as.overruns < 28000);   /* about 0.5 s */
    CHECK(s.jumps == 1 && s.jumped == as.overruns);
    CHECK(s.bad_len == 0 && s.bad_samples == 0 && s.silent == 0);
    /* the queue is taken back at the nominal rate: 1 s of it at 30 ppm is
     * 30 us; the loss is made whole sample frames: up to 3 bytes, 16 us */
    CHECK(s.worst_t_err < 60e-6);
    rm_ctx(c);
}

/* lock on: the library feeds avlock from both sides, the output comes in
 * the consumer's chunk size with a gap-free pos, and its count follows
 * the frames */
static void test_lock(int fps_num, int fps_den, gvusb2_audio_lock mode,
                      double adc_ppm, double src_ppm)
{
    struct sink s;
    gvusb2_ctx *c = mk_ctx(fps_num, fps_den, mode, &s);
    const double fps = (double)fps_num / fps_den;
    const double per_frame = GVUSB2_AUDIO_RATE / fps;
    const double want_ppm = ((1.0 + src_ppm * 1e-6) /
                             (1.0 + adc_ppm * 1e-6) - 1.0) * 1e6;
    gvusb2_audio_lock_stats ls;
    struct sim m;
    double d40, d150;

    sim_init(&m, c, fps);
    m.adc_ppm = adc_ppm;
    m.src_ppm = src_ppm;
    m.jitter_us = 100.0;
    s.skip_frames = 64;         /* the interpolator starting from nothing */

    run_ms(&m, 2000);
    gvusb2_get_audio_lock_stats(c, &ls);
    CHECK(ls.mode == mode);
    CHECK(ls.state == 0 && ls.ratio_ppm == 0.0);    /* measuring */
    CHECK(ls.in_frames > 90000);

    /* the audio's place on the output side (what is converted, plus what
     * the crystal has produced and the converter has not had yet) against
     * the video clock, in samples */
    run_ms(&m, 38000);
    gvusb2_get_audio_lock_stats(c, &ls);
    CHECK(ls.state == 2);
    d40 = (double)ls.out_frames + (m.pb / GVUSB2_AUDIO_FRAME -
                                   (double)ls.in_frames) - m.pv * per_frame;

    run_ms(&m, 110000);
    gvusb2_get_audio_lock_stats(c, &ls);
    d150 = (double)ls.out_frames + (m.pb / GVUSB2_AUDIO_FRAME -
                                    (double)ls.in_frames) - m.pv * per_frame;
    CHECK(ls.state == 2 && ls.resyncs == 0);
    CHECK(fabs(ls.ratio_ppm - want_ppm) < 8.0);
    CHECK(fabs(ls.error_ms) < 0.2);
    /* 110 s on: without the lock the counts part by |want_ppm| x 5.3
     * frames; with it they stay within a few samples */
    CHECK(fabs(d150 - d40) < 6.0);
    fprintf(stderr, "  %s %s: ratio %+.1f ppm (clocks: %+.1f), audio against "
                    "frames over 110 s: %+.2f samples (unlocked: %+.0f)\n",
            fps_den == 1 ? "PAL " : "NTSC",
            mode == GVUSB2_AUDIO_LOCK_SLIP ? "slip    " : "resample",
            ls.ratio_ppm, want_ppm, d150 - d40,
            -want_ppm * 1e-6 * 110.0 * GVUSB2_AUDIO_RATE);

    CHECK(s.jumps == 0 && s.bad_len == 0);
    CHECK(s.bad_samples == 0 && s.silent == 0);
    CHECK(s.chunks == s.next_pos / CHUNK);
    /* everything converted is delivered, but for less than one chunk */
    CHECK(ls.out_frames >= s.next_pos && ls.out_frames - s.next_pos < CHUNK);
    if (mode == GVUSB2_AUDIO_LOCK_SLIP) {
        uint64_t d = ls.in_frames > ls.out_frames
                         ? ls.in_frames - ls.out_frames
                         : ls.out_frames - ls.in_frames;

        /* in and out differ by the slips and the 24-frame look-ahead */
        CHECK(ls.slips > 0 && ls.slips + 40 >= d && ls.slips <= d + 40);
    } else {
        CHECK(ls.slips == 0);
    }
    rm_ctx(c);
}

/* video stops and starts again (seq from 0): the audio goes on without a
 * break at the ratio it had, then locks again */
static void test_video_restart(void)
{
    struct sink s;
    gvusb2_ctx *c = mk_ctx(25, 1, GVUSB2_AUDIO_LOCK_RESAMPLE, &s);
    gvusb2_audio_lock_stats ls;
    struct sim m;
    double held;

    sim_init(&m, c, 25.0);
    m.adc_ppm = -22.0;
    m.src_ppm = 40.0;
    m.jitter_us = 100.0;
    s.skip_frames = 64;
    run_ms(&m, 60000);
    gvusb2_get_audio_lock_stats(c, &ls);
    CHECK(ls.state == 2);
    held = ls.ratio_ppm;

    /* gvusb2_stop_streaming() */
    m.video = 0;
    gvusb2_audio_lock_video_reset(c);
    run_ms(&m, 10000);
    gvusb2_get_audio_lock_stats(c, &ls);
    CHECK(ls.state == 0);
    CHECK(ls.ratio_ppm == held);

    /* gvusb2_start_streaming(): NTSC this time */
    c->fmt.fps_num = 30000;
    c->fmt.fps_den = 1001;
    gvusb2_asm_reset(c);
    gvusb2_audio_lock_video_reset(c);
    m.video = 1;
    m.fps = 30000.0 / 1001.0;
    m.pv = 0.0;
    m.frames = 0;
    run_ms(&m, 60000);
    gvusb2_get_audio_lock_stats(c, &ls);
    CHECK(ls.state == 2 && ls.resyncs == 0);
    CHECK(fabs(ls.ratio_ppm - 62.0) < 8.0);

    CHECK(s.jumps == 0 && s.bad_len == 0);
    CHECK(s.bad_samples == 0 && s.silent == 0);
    rm_ctx(c);
}

/* audio alone: ratio 1, and with RESAMPLE that is the input bit for bit */
static void test_audio_only(void)
{
    struct sink s;
    gvusb2_ctx *c = mk_ctx(25, 1, GVUSB2_AUDIO_LOCK_RESAMPLE, &s);
    gvusb2_audio_lock_stats ls;
    struct sim m;

    sim_init(&m, c, 25.0);
    m.video = 0;
    m.adc_ppm = -22.0;
    s.byte_rate = BYTE_RATE * (1.0 + m.adc_ppm * 1e-6);
    run_ms(&m, 30000);
    gvusb2_get_audio_lock_stats(c, &ls);
    CHECK(ls.state == 0 && ls.ratio_ppm == 0.0);
    CHECK(ls.in_frames - ls.out_frames == 24);      /* the look-ahead */
    CHECK(s.jumps == 0 && s.bad_samples == 0 && s.silent == 0);
    /* a converted chunk says when its own last sample was on the bus: not
     * the input chunk's time, which is later by what the converter and the
     * re-chunking still hold (up to a chunk, 10 ms here) */
    CHECK(s.worst_t_err < 12e-6);
    rm_ctx(c);
}

/* lock on, then a stop of the audio stream on the bus, filled in later
 * with silence (what audio.c does on Windows). The lock must not chase it:
 * afterwards the audio stands against the video clock where it stood.
 * Its time filter leaves the arrivals before the fill out (more than 10 ms
 * off its line, for less than 1 s), so it does not. Returns the worst
 * offset afterwards, ms. */
static double test_hole(int hole_ms, int fill_delay_ms, int video_hold,
                        int expect_ok)
{
    struct sink s;
    gvusb2_ctx *c = mk_ctx(25, 1, GVUSB2_AUDIO_LOCK_RESAMPLE, &s);
    const double per_frame = GVUSB2_AUDIO_RATE / 25.0;
    gvusb2_audio_lock_stats ls, l0;
    struct sim m;
    double d0, d, worst = 0.0, ratio_dev = 0.0;
    uint64_t k;

    sim_init(&m, c, 25.0);
    m.adc_ppm = -22.0;
    m.src_ppm = 4.0;
    m.jitter_us = 100.0;
    s.skip_frames = 64;
    run_ms(&m, 60000);
    gvusb2_get_audio_lock_stats(c, &l0);
    CHECK(l0.state == 2);
    d0 = (double)l0.out_frames + (m.pb / GVUSB2_AUDIO_FRAME -
                                  (double)l0.in_frames) - m.pv * per_frame;

    m.hole_from = m.ms;
    m.hole_to = m.ms + (uint64_t)hole_ms;
    m.fill_at = m.hole_to + (uint64_t)fill_delay_ms;
    m.video_hold = video_hold;
    /* 30 s after it, watching the audio's place against the video clock
     * (the silence counted in, the audio not yet filled in counted as
     * missing) and the ratio */
    for (k = 0; k < 300; k++) {
        run_ms(&m, 100);
        gvusb2_get_audio_lock_stats(c, &ls);
        if (m.ms >= m.fill_at) {
            d = (double)ls.out_frames + (m.pb / GVUSB2_AUDIO_FRAME -
                                         (double)ls.in_frames) - m.pv * per_frame;
            if (fabs(d - d0) > worst)
                worst = fabs(d - d0);
        }
        if (fabs(ls.ratio_ppm - l0.ratio_ppm) > ratio_dev)
            ratio_dev = fabs(ls.ratio_ppm - l0.ratio_ppm);
    }
    gvusb2_get_audio_lock_stats(c, &ls);
    fprintf(stderr, "  hole %4d ms, filled %3d ms later, video %s: worst %.2f ms "
                    "off afterwards, ratio moved by up to %.0f ppm, state %d, "
                    "resyncs %llu\n",
            hole_ms, fill_delay_ms,
            video_hold == 0 ? "on time   " : video_hold == 1 ? "late      " : "lost (seq)",
            worst / 48.0, ratio_dev, ls.state, (unsigned long long)ls.resyncs);
    if (expect_ok) {
        CHECK(ls.state == 2 && ls.resyncs == 0);
        CHECK(worst / 48.0 < 1.0);
        CHECK(ratio_dev < 200.0);
    }
    rm_ctx(c);
    return worst / 48.0;
}

static void test_api(void)
{
    struct sink s;
    gvusb2_ctx *c = mk_ctx(25, 1, GVUSB2_AUDIO_LOCK_OFF, &s);
    gvusb2_audio_lock_stats ls;

    {   /* the default a new context gets */
        gvusb2_ctx *d = calloc(1, sizeof(*d));

        gvusb2_audio_init_state(d);
#ifdef _WIN32
        CHECK(d->alk_mode == GVUSB2_AUDIO_LOCK_RESAMPLE);
#else
        CHECK(d->alk_mode == GVUSB2_AUDIO_LOCK_OFF);
#endif
        gvusb2_audio_free_state(d);
        free(d);
    }
    CHECK(gvusb2_audio_set_lock(c, (gvusb2_audio_lock)7) == GVUSB2_ERR_INVALID);
    CHECK(gvusb2_audio_set_lock(c, GVUSB2_AUDIO_LOCK_SLIP) == GVUSB2_OK);
    CHECK(c->alk_mode == GVUSB2_AUDIO_LOCK_SLIP);
    c->audio_on = 1;
    CHECK(gvusb2_audio_set_lock(c, GVUSB2_AUDIO_LOCK_OFF) == GVUSB2_ERR_BUSY);
    c->audio_on = 0;

    /* the environment decides at audio start */
    CHECK(gvusb2_audio_set_lock(c, GVUSB2_AUDIO_LOCK_OFF) == GVUSB2_OK);
    set_env("resample");
    CHECK(gvusb2_audio_lock_open(c) == GVUSB2_OK);
    gvusb2_get_audio_lock_stats(c, &ls);
    CHECK(ls.mode == GVUSB2_AUDIO_LOCK_RESAMPLE);
    CHECK(gvusb2_audio_set_lock(c, GVUSB2_AUDIO_LOCK_SLIP) == GVUSB2_OK);
    set_env("off");
    CHECK(gvusb2_audio_lock_open(c) == GVUSB2_OK);
    gvusb2_get_audio_lock_stats(c, &ls);
    CHECK(ls.mode == GVUSB2_AUDIO_LOCK_OFF);
    set_env("sometimes");
    CHECK(gvusb2_audio_lock_open(c) == GVUSB2_ERR_INVALID);
    set_env("");
    CHECK(gvusb2_audio_lock_open(c) == GVUSB2_OK);
    gvusb2_get_audio_lock_stats(c, &ls);
    CHECK(ls.mode == GVUSB2_AUDIO_LOCK_SLIP);

    /* closed: the last state stays readable */
    gvusb2_audio_lock_close(c);
    gvusb2_get_audio_lock_stats(c, &ls);
    CHECK(ls.mode == GVUSB2_AUDIO_LOCK_SLIP && ls.state == 0);
    rm_ctx(c);
}

int main(void)
{
    set_env("");    /* whatever the caller's environment says */

    test_stamps(0);
    test_stamps(200);
    test_overrun();
    test_audio_only();
    test_lock(25, 1, GVUSB2_AUDIO_LOCK_RESAMPLE, -22.0, 4.0);
    test_lock(30000, 1001, GVUSB2_AUDIO_LOCK_RESAMPLE, -27.5, 5.0);
    test_lock(25, 1, GVUSB2_AUDIO_LOCK_RESAMPLE, 25.0, -300.0);
    test_lock(30000, 1001, GVUSB2_AUDIO_LOCK_SLIP, -22.0, 150.0);
    test_video_restart();
    test_hole(100, 200, 0, 1);
    test_hole(300, 200, 0, 1);
    test_hole(600, 200, 0, 1);
    test_hole(300, 200, 1, 1);
    /* the video's own queue ran dry too: frames lost without the frame
     * count moving. avlock counts them in from the times of the frames
     * after them; before it did, the lock followed them (measured on a
     * stick 2026-12-27 with pauses of 200 ms and more put in,
     * dev-notes/av-lock) */
    test_hole(300, 200, 2, 1);
    test_hole(450, 200, 2, 1);
    test_api();

    if (failures) {
        fprintf(stderr, "test-audio-lock: %d FAILURE(S)\n", failures);
        return 1;
    }
    fprintf(stderr, "test-audio-lock: all passed\n");
    return 0;
}
