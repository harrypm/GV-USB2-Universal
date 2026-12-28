/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Offline tests and a clock simulation for avlock (avlock.c: the stick's
 * audio locked to its video clock). No device, no libusb.
 *
 * Part 1 tests the converter on its own (fixed ratio).
 *
 * Part 2 simulates a capture and measures what the lock does. The model:
 *   - the host clock is the reference; everything else is off by some ppm
 *   - the source's frame rate (a deck on a reference, or a VCR: offset,
 *     wander, a step at a tape change)
 *   - the stick's audio crystal (offset, plus a shift as it warms up)
 *   - USB as libgvusb2 uses it: one audio packet per 1 ms frame with the
 *     samples the crystal produced (47, 48 or 49 frames), 8 packets per
 *     transfer; video transfers of 64 microframes (8 ms); completions a
 *     little late, and much later during a host hiccup
 *   - the audio ring (1 s) and the 10 ms chunks cut from it
 *   - frames lost, audio packets lost, a stalled consumer, a signal break,
 *     the host held up for longer than the video transfers in flight
 * Two ways of time-stamping are run:
 *   wire      the transfer's completion time, taken back by the packets
 *             (video) or samples (audio) that came after in the transfer
 *   callback  the time the frame or chunk reaches the consumer
 *
 * The result that counts is not avlock's own error figure but the true
 * one, from the model: output sample m plays at m / 48000; it was taken at
 * a known instant; the video clock (frames completed x frame period) at
 * that instant is known. Their difference, against its value at the
 * start, is the A/V error in the file.
 *
 *   test-avlock                run everything, print the table
 *   test-avlock --seed N       the same with other random numbers
 *   test-avlock --trace NAME   one scenario, one line per second
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "avlock.h"

static int failures;
static uint64_t seed_base;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        failures++; \
    } \
} while (0)

#define FS      48000.0
#define PI_     3.14159265358979323846
#define CHUNK   480             /* frames: libgvusb2's default, 10 ms */
#define RING    48000           /* frames: libgvusb2's audio ring, 1 s */
#define HALF    24              /* the converter's look-ahead, frames */

/* ------------------------------------------------------------------ rng */

static uint64_t rng_state;

static void rng_seed(uint64_t s)
{
    rng_state = s * 0x9E3779B97F4A7C15ull + 0x1234567ull;
    if (!rng_state)
        rng_state = 1;
}

static uint64_t rng_u64(void)
{
    rng_state ^= rng_state >> 12;
    rng_state ^= rng_state << 25;
    rng_state ^= rng_state >> 27;
    return rng_state * 0x2545F4914F6CDD1Dull;
}

static double rnd(void)         /* [0, 1) */
{
    return (double)(rng_u64() >> 11) * (1.0 / 9007199254740992.0);
}

static int64_t ns(double t)
{
    /* an arbitrary epoch: avlock must not care where time starts */
    return 1000000000000ll + (int64_t)llround(t * 1e9);
}

/* ------------------------------------------------- part 1: the converter */

static void fill_noise(int16_t *b, size_t frames)
{
    size_t i;

    for (i = 0; i < frames * 2; i++)
        b[i] = (int16_t)(rng_u64() >> 48);
}

/* feeds 'in' in chunks (fixed size, or random sizes when chunk == 0);
 * returns the frames written to 'out' */
static size_t run_fixed(gvusb2_avlock *a, const int16_t *in, size_t frames,
                        size_t chunk, int16_t *out, size_t out_cap)
{
    size_t done = 0, nout = 0;

    while (done < frames) {
        size_t n = chunk ? chunk : 1 + (size_t)(rnd() * 997.0);
        size_t got;

        if (n > frames - done)
            n = frames - done;
        got = gvusb2_avlock_audio(a, in + done * 2, n, done,
                                  ns((double)(done + n) / FS),
                                  out + nout * 2, out_cap - nout);
        CHECK(got <= gvusb2_avlock_max_out(n));
        nout += got;
        done += n;
    }
    return nout;
}

static void test_identity(gvusb2_avlock_mode mode)
{
    enum { N = 20000 };
    int16_t *in = malloc(N * 4), *out = malloc((N + 64) * 4);
    gvusb2_avlock *a = gvusb2_avlock_new(25, 1, mode);
    gvusb2_avlock_stats s;
    size_t nout;

    rng_seed(11);
    fill_noise(in, N);
    gvusb2_avlock_set_manual(a, 1.0);
    nout = run_fixed(a, in, N, CHUNK, out, N + 64);
    /* everything but the look-ahead is out, and it is the input */
    CHECK(nout == N - HALF);
    CHECK(memcmp(in, out, nout * 4) == 0);
    gvusb2_avlock_get_stats(a, &s);
    CHECK(s.state == GVUSB2_AVLOCK_MANUAL);
    CHECK(s.in_frames == N && s.out_frames == nout && s.slips == 0);
    gvusb2_avlock_free(a);
    free(in);
    free(out);
}

static void test_chunking(void)
{
    enum { N = 30000 };
    int16_t *in = malloc(N * 4);
    int16_t *o1 = malloc((N + 64) * 4), *o2 = malloc((N + 64) * 4);
    gvusb2_avlock *a;
    size_t n1, n2;

    rng_seed(12);
    fill_noise(in, N);
    a = gvusb2_avlock_new(25, 1, GVUSB2_AVLOCK_RESAMPLE);
    gvusb2_avlock_set_manual(a, 1.000137);
    n1 = run_fixed(a, in, N, CHUNK, o1, N + 64);
    gvusb2_avlock_free(a);
    a = gvusb2_avlock_new(25, 1, GVUSB2_AVLOCK_RESAMPLE);
    gvusb2_avlock_set_manual(a, 1.000137);
    n2 = run_fixed(a, in, N, 0, o2, N + 64);
    gvusb2_avlock_free(a);
    /* how the input is cut up changes nothing */
    CHECK(n1 == n2);
    CHECK(memcmp(o1, o2, n1 * 4) == 0);
    /* 137 ppm more out than in: 4 frames on 30000 */
    CHECK(n1 >= N - HALF + 3 && n1 <= N - HALF + 5);
    free(in);
    free(o1);
    free(o2);
}

/* a jump in pos becomes silence of that length, and what does not fit the
 * call's buffer comes from gvusb2_avlock_read() */
static void test_gap(void)
{
    enum { GAP = 4800, N = 2 * CHUNK + GAP };
    int16_t in[CHUNK * 2], *out = calloc(N, 4);
    gvusb2_avlock *a = gvusb2_avlock_new(30000, 1001, GVUSB2_AVLOCK_RESAMPLE);
    size_t cap = gvusb2_avlock_max_out(CHUNK), nout = 0, got, i;
    gvusb2_avlock_stats s;
    int quiet = 1;

    for (i = 0; i < CHUNK * 2; i++)
        in[i] = 1000;
    gvusb2_avlock_set_manual(a, 1.0);
    nout += gvusb2_avlock_audio(a, in, CHUNK, 0, ns(0.010), out, cap);
    got = gvusb2_avlock_audio(a, in, CHUNK, CHUNK + GAP, ns(0.120),
                              out + nout * 2, cap);
    CHECK(got == cap);
    nout += got;
    while ((got = gvusb2_avlock_read(a, out + nout * 2, cap)) > 0)
        nout += got;
    CHECK(nout == N - HALF);
    for (i = CHUNK; i < CHUNK + GAP; i++)
        if (out[i * 2] || out[i * 2 + 1])
            quiet = 0;
    CHECK(quiet);
    CHECK(out[(CHUNK - 1) * 2] == 1000 && out[(CHUNK + GAP) * 2] == 1000);
    gvusb2_avlock_get_stats(a, &s);
    CHECK(s.in_frames == N);
    gvusb2_avlock_free(a);
    free(out);
}

/* two tones through the converter at a fixed ratio, against the same tones
 * computed at the converter's own positions; returns the worse S/N, dB */
static double tone_snr(double ratio, double f_l, double f_r)
{
    enum { N = 48000 };
    const double amp = 0.8 * 32767.0;
    int16_t in[CHUNK * 2], out[(CHUNK + 16) * 2];
    gvusb2_avlock *a = gvusb2_avlock_new(25, 1, GVUSB2_AVLOCK_RESAMPLE);
    double sig[2] = { 0, 0 }, err[2] = { 0, 0 }, snr[2];
    size_t done, i;

    gvusb2_avlock_set_manual(a, ratio);
    for (done = 0; done < N; done += CHUNK) {
        uint64_t m;
        double x, step;
        size_t got;

        for (i = 0; i < CHUNK; i++) {
            double n = (double)(done + i);

            in[i * 2] = (int16_t)lrint(amp * sin(2 * PI_ * f_l * n / FS));
            in[i * 2 + 1] = (int16_t)lrint(amp * sin(2 * PI_ * f_r * n / FS));
        }
        got = gvusb2_avlock_audio(a, in, CHUNK, done,
                                  ns((double)(done + CHUNK) / FS),
                                  out, CHUNK + 16);
        gvusb2_avlock_position(a, &m, &x, &step);
        for (i = 0; i < got; i++) {
            double xi = x - (double)(got - i) * step;
            double il = amp * sin(2 * PI_ * f_l * xi / FS);
            double ir = amp * sin(2 * PI_ * f_r * xi / FS);

            if (m - got + i < 64)       /* the start from nothing */
                continue;
            sig[0] += il * il;
            sig[1] += ir * ir;
            err[0] += (out[i * 2] - il) * (out[i * 2] - il);
            err[1] += (out[i * 2 + 1] - ir) * (out[i * 2 + 1] - ir);
        }
    }
    gvusb2_avlock_free(a);
    snr[0] = 10.0 * log10(sig[0] / err[0]);
    snr[1] = 10.0 * log10(sig[1] / err[1]);
    return snr[0] < snr[1] ? snr[0] : snr[1];
}

static void test_tones(void)
{
    static const struct { double ratio, fl, fr; } t[] = {
        { 1.000022, 997.0, 10007.0 },     /* the measured 22 ppm */
        { 0.999650, 997.0, 10007.0 },     /* a VCR running fast */
        { 1.000022, 15013.0, 19997.0 },
        { 1.006, 997.0, 19997.0 },        /* the limit of the range */
        { 0.994, 5003.0, 19997.0 },
    };
    size_t i;

    fprintf(stderr, "converter, fixed ratio, two tones at -1.9 dBFS "
                    "(16-bit in, 16-bit out):\n");
    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
        double snr = tone_snr(t[i].ratio, t[i].fl, t[i].fr);

        fprintf(stderr, "  ratio %+7.0f ppm  %5.0f Hz + %5.0f Hz   "
                        "S/N %.1f dB\n",
                (t[i].ratio - 1.0) * 1e6, t[i].fl, t[i].fr, snr);
        /* two 16-bit roundings alone give about 93 dB at this level */
        CHECK(snr > 88.0);
    }
}

/* ------------------------------------------------ part 2: the simulation */

enum { ST_WIRE, ST_CALLBACK };

struct scen {
    const char *name;
    unsigned fn, fd;            /* nominal frame rate */
    double secs;
    int stamp;
    gvusb2_avlock_mode mode;
    int tone;                   /* run with samples and measure the S/N */

    /* clocks, ppm against the host clock */
    double adc_ppm;             /* the stick's audio crystal */
    double adc_warm_ppm;        /* more as it warms up (tau 10 min) */
    double src_ppm;             /* the source's frame rate */
    double wander_ppm, wander_s;   /* sine on the source's rate */
    double step_at, step_ppm;   /* the source's rate jumps (tape change) */

    /* trouble */
    double hic_per_s, hic_ms;   /* host hiccups: completions held up to
                                   this long */
    double vdrop_p;             /* frames the consumer never gets */
    double aloss_p;             /* audio packets lost on the bus */
    double aodd_p;              /* audio packets that come 16 frames short,
                                   the next one carrying them (the stick
                                   sends 126 / 226-byte packets among its
                                   192-byte ones, docs/WINDOWS-DRIVER.md) */
    double stall_at, stall_s;   /* the consumer stalls: frames dropped,
                                   audio ring overruns */
    double break_at, break_s;   /* no signal: no frames complete */
    double hold_at, hold_s;     /* the host held up once: completions wait;
                                   the frames that end after the 128 ms of
                                   video transfers in flight are lost, and
                                   seq does not move for them (no frame end
                                   came); the audio's stop is filled */

    /* what is asked of the result */
    double settle_s;            /* counted from here */
    double excl_s;              /* after a break: not counted this long,
                                   then the offset is taken as the new one */
    double lim_ms;              /* worst true A/V error */
    double lim_step_ppm;        /* fastest ratio change over one second */
    unsigned want_resyncs;
};

struct res {
    double unlocked_ms;         /* drift at the end without the lock */
    double lock_s;              /* first time LOCKED, -1: never */
    double err_max_ms, err_rms_ms, err_end_ms;
    double ratio_ppm;           /* mean after settling */
    double step_ppm;            /* largest ratio change over 1 s */
    double snr_db;
    uint64_t slips, resyncs, in_frames, out_frames;
    uint64_t vlost, vlost_true; /* frames avlock counted in / really lost */
    unsigned unlocks;           /* times it fell out of LOCKED */
};

#define HN 4096                 /* ms of clock history */
#define VQUEUE 0.128            /* s of video transfers in flight */

static void simulate(const struct scen *sc, struct res *r, int trace)
{
    static struct { double th, pv, pa; } hist[HN];
    static double ratios[128];
    struct { uint64_t seq; double wire; } vq[8];
    gvusb2_avlock *a = gvusb2_avlock_new(sc->fn, sc->fd, sc->mode);
    const double fps = (double)sc->fn / sc->fd, pnom = 1.0 / fps;
    const double usb = 1e-3 * (1.0 + 13e-6);   /* the host controller's
                                                  frame clock, +13 ppm */
    const double amp = 0.8 * 32767.0, f_l = 997.0, f_r = 15013.0;
    int16_t in[CHUNK * 2], out[(CHUNK + 16) * 2];
    double th = 0.0, pv = 0.0, pa = 0.0, hic_until = -1.0;
    double vtc = 0.0, atc = 0.0;
    uint64_t vdone = 0, a_true = 0, apos = 0, askip = 0, held = 0, vlag = 0, j;
    int64_t lib_off = 0;        /* library's count - true count */
    size_t ring = 0, xfer = 0;
    int nvq = 0, prev_state = GVUSB2_AVLOCK_WARMUP, rebased = 0;
    double e0 = 0.0, eu0 = 0.0, e_last = 0.0, eu_last = 0.0;
    unsigned n0 = 0, nrat = 0;
    double sum2 = 0.0, sumr = 0.0, sig = 0.0, nse = 0.0, next_trace = 0.0;
    uint64_t nstat = 0;
    double excl_from = sc->break_s > 0.0 ? sc->break_at : 1e30;
    double excl_to = sc->break_at + sc->break_s + sc->excl_s;

    memset(r, 0, sizeof(*r));
    r->lock_s = -1.0;
    memset(hist, 0, sizeof(hist));
    CHECK(a != NULL);
    if (!a)
        return;

    for (j = 1;; j++) {
        double thp = th, pvp = pv, dt, dv, da;
        int stalled, in_break;
        uint64_t n;

        th = (double)j * usb;
        if (th > sc->secs)
            break;
        dt = th - thp;

        /* the clocks */
        dv = sc->src_ppm;
        if (sc->wander_s > 0.0)
            dv += sc->wander_ppm * sin(2 * PI_ * th / sc->wander_s);
        if (sc->step_at > 0.0 && th >= sc->step_at)
            dv += sc->step_ppm;
        da = sc->adc_ppm + sc->adc_warm_ppm * (1.0 - exp(-th / 600.0));
        in_break = sc->break_s > 0.0 && th >= sc->break_at &&
                   th < sc->break_at + sc->break_s;
        stalled = sc->stall_s > 0.0 && th >= sc->stall_at &&
                  th < sc->stall_at + sc->stall_s;
        if (!in_break)
            pv += dt * fps * (1.0 + dv * 1e-6);
        pa += dt * FS * (1.0 + da * 1e-6);
        hist[j % HN].th = th;
        hist[j % HN].pv = pv;
        hist[j % HN].pa = pa;
        if (sc->hic_per_s > 0.0 && rnd() < sc->hic_per_s * 1e-3) {
            double u = th + sc->hic_ms * 1e-3 * (0.2 + 0.8 * rnd());

            if (u > hic_until)
                hic_until = u;
        }
        if (sc->hold_s > 0.0 && th >= sc->hold_at &&
            th < sc->hold_at + sc->hold_s &&
            hic_until < sc->hold_at + sc->hold_s)
            hic_until = sc->hold_at + sc->hold_s;

        /* this frame's audio packet: what the crystal produced */
        n = (uint64_t)floor(pa) - a_true;
        a_true += n;
        n += held;
        held = 0;
        if (sc->aodd_p > 0.0 && n > 16 && rnd() < sc->aodd_p) {
            held = 16;
            n -= 16;
        }
        if (sc->aloss_p > 0.0 && rnd() < sc->aloss_p) {
            lib_off += 48 - (int64_t)n;     /* audio.c: 1 ms of silence */
            n = 48;
        }
        xfer += (size_t)n;

        /* frames whose last packet is in this frame */
        while ((uint64_t)floor(pv) > vdone && nvq < 8) {
            double frac = ((double)(vdone + 1) - pvp) / (pv - pvp);
            int micro = (int)ceil(frac * 8.0);

            micro = micro < 1 ? 1 : micro > 8 ? 8 : micro;
            vq[nvq].seq = vdone++;
            vq[nvq].wire = thp + micro * dt / 8.0;
            nvq++;
        }

        /* video transfer complete: 64 microframes */
        if (j % 8 == 0) {
            double tc = th + 100e-6 + 150e-6 * rnd();
            int q;

            if (th < hic_until)
                tc = hic_until + 50e-6 * rnd();
            if (tc < vtc)
                tc = vtc;
            vtc = tc;
            for (q = 0; q < nvq; q++) {
                double t;

                if (sc->hold_s > 0.0 && vq[q].wire >= sc->hold_at + VQUEUE &&
                    vq[q].wire < sc->hold_at + sc->hold_s) {
                    vlag++;             /* lost, and seq does not move */
                    continue;
                }
                if (stalled || (sc->vdrop_p > 0.0 && rnd() < sc->vdrop_p))
                    continue;           /* seq moves on, nothing delivered */
                t = sc->stamp == ST_WIRE ? tc - (th - vq[q].wire)
                                         : tc + 50e-6 + 300e-6 * rnd();
                gvusb2_avlock_video(a, vq[q].seq - vlag, ns(t));
            }
            nvq = 0;
        }

        /* audio transfer complete: 8 packets, 3 ms off the video ones */
        if (j % 8 != 3)
            continue;
        {
            double tc = th + 100e-6 + 150e-6 * rnd(), t_cb;

            if (th < hic_until)
                tc = hic_until + 50e-6 * rnd();
            if (tc < atc)
                tc = atc;
            atc = tc;
            t_cb = tc + 30e-6 + 200e-6 * rnd();
            ring += xfer;
            xfer = 0;
            if (ring > RING) {          /* overrun: the oldest goes */
                askip += ring - RING;
                ring = RING;
            }
            while (!stalled && ring >= CHUNK) {
                gvusb2_avlock_stats s;
                uint64_t pos, m;
                double t, x, step, pax, tau = 0.0, pvx = 0.0, e, eu;
                size_t got, i;
                uint64_t k;
                int found = 0;

                apos += askip;
                askip = 0;
                pos = apos;
                apos += CHUNK;
                ring -= CHUNK;
                /* wire: the chunk's last sample is 'ring' frames before
                 * the transfer's last one */
                t = sc->stamp == ST_WIRE ? tc - (double)ring / FS : t_cb;
                t_cb += 20e-6;
                if (sc->tone) {
                    for (i = 0; i < CHUNK; i++) {
                        double p = (double)(pos + i);

                        in[i * 2] = (int16_t)lrint(
                            amp * sin(2 * PI_ * f_l * p / FS));
                        in[i * 2 + 1] = (int16_t)lrint(
                            amp * sin(2 * PI_ * f_r * p / FS));
                    }
                    got = gvusb2_avlock_audio(a, in, CHUNK, pos, ns(t),
                                              out, CHUNK + 16);
                } else {
                    got = gvusb2_avlock_audio(a, NULL, CHUNK, pos, ns(t),
                                              NULL, 0);
                }
                gvusb2_avlock_position(a, &m, &x, &step);
                gvusb2_avlock_get_stats(a, &s);
                if (sc->tone) {
                    for (i = 0; i < got; i++) {
                        double xi = x - (double)(got - i) * step;
                        double il = amp * sin(2 * PI_ * f_l * xi / FS);
                        double ir = amp * sin(2 * PI_ * f_r * xi / FS);

                        if (m - got + i < 64)
                            continue;
                        sig += il * il + ir * ir;
                        nse += (out[i * 2] - il) * (out[i * 2] - il) +
                               (out[i * 2 + 1] - ir) * (out[i * 2 + 1] - ir);
                    }
                }

                /* the truth: when was input position x taken, and where
                 * was the video clock then */
                pax = x - (double)lib_off;
                for (k = j; k > 0 && j - k < HN - 2; k--) {
                    if (hist[k % HN].pa <= pax) {
                        if (k < j) {
                            double p0 = hist[k % HN].pa;
                            double p1 = hist[(k + 1) % HN].pa;
                            double f = (pax - p0) / (p1 - p0);

                            tau = hist[k % HN].th + f * (hist[(k + 1) % HN].th -
                                                         hist[k % HN].th);
                            pvx = hist[k % HN].pv + f * (hist[(k + 1) % HN].pv -
                                                         hist[k % HN].pv);
                            found = 1;
                        }
                        break;
                    }
                }
                if (!found)
                    continue;
                e = (double)m / FS - pvx * pnom;    /* with the lock */
                eu = x / FS - pvx * pnom;           /* samples as counted */
                if (n0 < 10) {          /* the offset the capture starts with */
                    e0 += (e - e0) / (n0 + 1);
                    eu0 += (eu - eu0) / (n0 + 1);
                    n0++;
                }
                if (tau >= excl_to && !rebased) {
                    e0 = e;             /* the offset after the break */
                    rebased = 1;
                }
                e_last = e - e0;
                eu_last = eu - eu0;

                if (s.state == GVUSB2_AVLOCK_LOCKED && r->lock_s < 0.0)
                    r->lock_s = th;
                if (prev_state == GVUSB2_AVLOCK_LOCKED &&
                    s.state != GVUSB2_AVLOCK_LOCKED)
                    r->unlocks++;
                prev_state = s.state;

                if (th >= sc->settle_s && !(th >= excl_from && th < excl_to)) {
                    double old = ratios[nrat % 100];

                    if (fabs(e_last) > r->err_max_ms)
                        r->err_max_ms = fabs(e_last);
                    sum2 += e_last * e_last;
                    sumr += s.ratio_ppm;
                    nstat++;
                    if (nrat >= 100 && fabs(s.ratio_ppm - old) > r->step_ppm)
                        r->step_ppm = fabs(s.ratio_ppm - old);
                    ratios[nrat++ % 100] = s.ratio_ppm;
                } else {
                    nrat = 0;
                }
                if (trace && th >= next_trace) {
                    printf("%8.1f s  state %d  true %+9.4f ms  own %+9.4f ms"
                           "  ratio %+9.2f ppm  unlocked %+9.3f ms\n",
                           th, s.state, e_last * 1e3, s.error_ms,
                           s.ratio_ppm, eu_last * 1e3);
                    next_trace += trace;
                }
            }
        }
    }

    {
        gvusb2_avlock_stats s;

        gvusb2_avlock_get_stats(a, &s);
        r->slips = s.slips;
        r->resyncs = s.resyncs;
        r->vlost = s.vlost;
        r->vlost_true = vlag;
        r->in_frames = s.in_frames;
        r->out_frames = s.out_frames;
    }
    r->unlocked_ms = eu_last * 1e3;
    r->err_end_ms = e_last * 1e3;
    r->err_max_ms *= 1e3;
    r->err_rms_ms = nstat ? sqrt(sum2 / (double)nstat) * 1e3 : 0.0;
    r->ratio_ppm = nstat ? sumr / (double)nstat : 0.0;
    r->snr_db = nse > 0.0 ? 10.0 * log10(sig / nse) : 0.0;
    gvusb2_avlock_free(a);
}

#define PAL   25, 1
#define NTSC  30000, 1001
#define RS    GVUSB2_AVLOCK_RESAMPLE

/*
 * The deck rows carry the two measured figures as the difference between
 * the stick's crystal and the source: 22 ppm slow (docs/WINDOWS-DRIVER.md
 * 7: -80 ms per hour) for PAL, 32.5 ppm slow (docs/MACOS-DRIVER.md: 117 ms
 * per hour) for NTSC. How that splits between the two against the host
 * clock is not known and is assumed. The VCR figures are assumptions, on
 * the wide side: a deck without a time-base corrector follows its tape;
 * ntsc-vcr has a crystal running fast, for the other sign.
 *
 * The limits are what the runs gave (seeds 0 to 9) with about as much
 * again: they keep the behaviour from getting worse, they are not a
 * specification. The callback rows are there to show what those stamps
 * cost: 8 ms transfers against 40 ms PAL frames leave a slow 8 ms
 * sawtooth in the arrival times that no filter can tell from the clock.
 */
static const struct scen scens[] = {
    { .name = "pal-deck", PAL, 3600, ST_WIRE, RS,
      .adc_ppm = -18, .src_ppm = 4,
      .settle_s = 60, .lim_ms = 0.3, .lim_step_ppm = 40 },
    { .name = "pal-deck", PAL, 3600, ST_CALLBACK, RS,
      .adc_ppm = -18, .src_ppm = 4,
      .settle_s = 60, .lim_ms = 12, .lim_step_ppm = 1500 },
    { .name = "pal-deck-4h", PAL, 4 * 3600, ST_WIRE, RS,
      .adc_ppm = -18, .adc_warm_ppm = 3, .src_ppm = 4,
      .settle_s = 60, .lim_ms = 0.3, .lim_step_ppm = 40 },
    { .name = "ntsc-deck", NTSC, 3600, ST_WIRE, RS,
      .adc_ppm = -27.5, .src_ppm = 5,
      .settle_s = 60, .lim_ms = 0.3, .lim_step_ppm = 20 },
    { .name = "ntsc-deck", NTSC, 3600, ST_CALLBACK, RS,
      .adc_ppm = -27.5, .src_ppm = 5,
      .settle_s = 60, .lim_ms = 2.5, .lim_step_ppm = 600 },
    { .name = "pal-vcr", PAL, 3600, ST_WIRE, RS,
      .adc_ppm = -22, .adc_warm_ppm = 6, .src_ppm = 350,
      .wander_ppm = 150, .wander_s = 23,
      .settle_s = 60, .lim_ms = 3, .lim_step_ppm = 80 },
    { .name = "pal-vcr", PAL, 3600, ST_CALLBACK, RS,
      .adc_ppm = -22, .adc_warm_ppm = 6, .src_ppm = 350,
      .wander_ppm = 150, .wander_s = 23,
      .settle_s = 60, .lim_ms = 12, .lim_step_ppm = 1500 },
    { .name = "ntsc-vcr", NTSC, 3600, ST_WIRE, RS,
      .adc_ppm = 32.5, .src_ppm = -280, .wander_ppm = 100, .wander_s = 41,
      .settle_s = 60, .lim_ms = 3, .lim_step_ppm = 80 },
    { .name = "tape-change", PAL, 3600, ST_WIRE, RS,
      .adc_ppm = -22, .src_ppm = 300, .step_at = 1200, .step_ppm = -550,
      .settle_s = 60, .lim_ms = 3, .lim_step_ppm = 200 },
    { .name = "rough-host", PAL, 3600, ST_WIRE, RS,
      .adc_ppm = -22, .src_ppm = 120, .wander_ppm = 60, .wander_s = 31,
      .hic_per_s = 0.2, .hic_ms = 60, .vdrop_p = 0.01, .aloss_p = 1e-4,
      .settle_s = 60, .lim_ms = 2, .lim_step_ppm = 200 },
    { .name = "rough-host", PAL, 3600, ST_CALLBACK, RS,
      .adc_ppm = -22, .src_ppm = 120, .wander_ppm = 60, .wander_s = 31,
      .hic_per_s = 0.2, .hic_ms = 60, .vdrop_p = 0.01, .aloss_p = 1e-4,
      .settle_s = 60, .lim_ms = 12, .lim_step_ppm = 1500 },
    { .name = "stall-3s", PAL, 3600, ST_WIRE, RS,
      .adc_ppm = -18, .src_ppm = 4, .stall_at = 900, .stall_s = 3,
      .settle_s = 60, .lim_ms = 0.3, .lim_step_ppm = 40 },
    { .name = "stall-3s", PAL, 3600, ST_CALLBACK, RS,
      .adc_ppm = -18, .src_ppm = 4, .stall_at = 900, .stall_s = 3,
      .settle_s = 60, .lim_ms = 12, .lim_step_ppm = 1500 },
    { .name = "break-2s", PAL, 3600, ST_WIRE, RS,
      .adc_ppm = -18, .src_ppm = 4, .break_at = 900, .break_s = 2,
      .excl_s = 60, .want_resyncs = 1,
      .settle_s = 60, .lim_ms = 0.3, .lim_step_ppm = 40 },
    /* the host held up for 300 ms: 4 frames lost without seq moving
     * (measured on a stick 2026-12-27: the lock followed them before
     * avlock counted them in) */
    { .name = "hold-300ms", PAL, 3600, ST_WIRE, RS,
      .adc_ppm = -22, .src_ppm = 4, .hold_at = 900, .hold_s = 0.3,
      .settle_s = 60, .lim_ms = 0.3, .lim_step_ppm = 40 },
    { .name = "hold-300ms", PAL, 3600, ST_CALLBACK, RS,
      .adc_ppm = -22, .src_ppm = 4, .hold_at = 900, .hold_s = 0.3,
      .settle_s = 60, .lim_ms = 12, .lim_step_ppm = 1500 },
    { .name = "hold-450ms", NTSC, 3600, ST_WIRE, RS,
      .adc_ppm = -27.5, .src_ppm = 5, .hold_at = 900, .hold_s = 0.45,
      .settle_s = 60, .lim_ms = 0.3, .lim_step_ppm = 40 },
    /* more than 0.5 s of frames lost: not counted in, the offset is taken
     * anew (the same audio comes out) */
    { .name = "hold-1s", PAL, 3600, ST_WIRE, RS,
      .adc_ppm = -22, .src_ppm = 4, .hold_at = 900, .hold_s = 1.0,
      .excl_s = 60, .want_resyncs = 1,
      .settle_s = 60, .lim_ms = 0.3, .lim_step_ppm = 40 },
    { .name = "pal-deck-slip", PAL, 3600, ST_WIRE, GVUSB2_AVLOCK_SLIP,
      .adc_ppm = -18, .src_ppm = 4,
      .settle_s = 60, .lim_ms = 0.3, .lim_step_ppm = 40 },
    { .name = "tone-5min", PAL, 300, ST_WIRE, RS, .tone = 1,
      .adc_ppm = -22, .src_ppm = 200, .wander_ppm = 100, .wander_s = 23,
      .settle_s = 60, .lim_ms = 3, .lim_step_ppm = 80 },
    { .name = "odd-packets", PAL, 3600, ST_WIRE, RS,
      .adc_ppm = -18, .src_ppm = 4, .aodd_p = 0.05,
      .settle_s = 60, .lim_ms = 0.3, .lim_step_ppm = 40 },
};

#define NSCEN (sizeof(scens) / sizeof(scens[0]))

static void run_scens(void)
{
    size_t i;

    fprintf(stderr,
        "\nsimulated captures (true A/V error against the offset at the "
        "start; counted after 60 s):\n"
        "  scenario       stamps    length  no lock |  locked: worst      rms"
        "      end | lock in   ratio  ratio/1s | notes\n"
        "                                 s       ms |             ms       ms"
        "       ms |       s     ppm       ppm |\n");
    for (i = 0; i < NSCEN; i++) {
        const struct scen *sc = &scens[i];
        struct res r;
        char note[96] = "";

        rng_seed(1000 + i + 7919 * seed_base);
        simulate(sc, &r, 0);
        if (sc->mode == GVUSB2_AVLOCK_SLIP)
            snprintf(note, sizeof(note), "%llu samples slipped",
                     (unsigned long long)r.slips);
        else if (sc->tone)
            snprintf(note, sizeof(note), "S/N %.1f dB", r.snr_db);
        if (r.vlost_true || r.vlost)
            snprintf(note + strlen(note), sizeof(note) - strlen(note),
                     "%s%llu of %llu lost frames counted in",
                     note[0] ? ", " : "", (unsigned long long)r.vlost,
                     (unsigned long long)r.vlost_true);
        if (r.resyncs || r.unlocks)
            snprintf(note + strlen(note), sizeof(note) - strlen(note),
                     "%s%llu resync, %u unlock", note[0] ? ", " : "",
                     (unsigned long long)r.resyncs, r.unlocks);
        fprintf(stderr,
            "  %-14s %-8s %7.0f %+8.1f | %17.3f %8.3f %+8.3f | %7.0f %+7.1f "
            "%9.2f | %s\n",
            sc->name, sc->stamp == ST_WIRE ? "wire" : "callback", sc->secs,
            r.unlocked_ms, r.err_max_ms, r.err_rms_ms, r.err_end_ms,
            r.lock_s, r.ratio_ppm, r.step_ppm, note);

        CHECK(r.lock_s > 0.0);
        CHECK(r.err_max_ms < sc->lim_ms);
        CHECK(r.step_ppm < sc->lim_step_ppm);
        CHECK(r.resyncs == sc->want_resyncs);
        CHECK(r.vlost == (sc->want_resyncs ? 0 : r.vlost_true));
        if (sc->mode == GVUSB2_AVLOCK_SLIP) {
            /* no more slips than the clocks' difference asks for */
            uint64_t d = r.in_frames > r.out_frames
                             ? r.in_frames - r.out_frames
                             : r.out_frames - r.in_frames;

            CHECK(r.slips + HALF + 2 >= d);
            CHECK(r.slips <= d + d / 10 + 30);
        }
        if (sc->tone)
            CHECK(r.snr_db > 88.0);
    }
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--trace")) {
        size_t i;
        int n = 0;

        for (i = 0; i < NSCEN; i++) {
            struct res r;

            if (strcmp(scens[i].name, argv[2]))
                continue;
            printf("# %s, %s stamps\n", scens[i].name,
                   scens[i].stamp == ST_WIRE ? "wire" : "callback");
            rng_seed(1000 + i + 7919 * seed_base);
            simulate(&scens[i], &r, 1);
            n++;
        }
        if (!n)
            fprintf(stderr, "no scenario '%s'\n", argv[2]);
        return !n;
    }

    if (argc == 3 && !strcmp(argv[1], "--seed")) {
        seed_base = strtoull(argv[2], NULL, 10);
    } else if (argc != 1) {
        fprintf(stderr, "usage: test-avlock [--seed N | --trace NAME]\n");
        return 2;
    }

    test_identity(GVUSB2_AVLOCK_RESAMPLE);
    test_identity(GVUSB2_AVLOCK_SLIP);
    test_chunking();
    test_gap();
    test_tones();
    run_scens();

    if (failures) {
        fprintf(stderr, "test-avlock: %d FAILURE(S)\n", failures);
        return 1;
    }
    fprintf(stderr, "test-avlock: all passed\n");
    return 0;
}
