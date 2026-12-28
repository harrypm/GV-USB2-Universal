/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * avlock - audio locked to the video clock. See avlock.h.
 *
 * Coordinates: input frames are numbered from 0 as they are appended
 * (silence filled in for gaps counts). The converter's place is an input
 * position x = xi + xf / 2^32; each output frame advances it by 'step'
 * (Q32, input frames per output frame = 1 / ratio).
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "avlock.h"

#define CH          2
#define FS          48000.0
#define PI_         3.14159265358979323846
#define Q32         4294967296.0

/* interpolation filter: Kaiser-windowed sinc, cut-off at Nyquist.
 * 48 taps, beta 10.06: flat to about 20.8 kHz, images from 27.2 kHz up
 * (what folds back below 20.8 kHz at a ratio near 1) about 100 dB down. */
#define TAPS        48
#define HALF        (TAPS / 2)
#define PH_BITS     10
#define PHASES      (1 << PH_BITS)
#define KAISER_BETA 10.06

/* clock recovery */
#define G_MAX       0.006     /* ratio stays within 1 +- 0.6 % */
#define DLL_HZ      0.5       /* time filters' bandwidth */
#define DLL_OUT     0.010     /* s: an arrival further than this from where
                                 the filter expects it is a held-up delivery,
                                 not the stream's clock, and is left out */
#define DLL_REANCHOR 1.0      /* s of host time with nothing but such
                                 arrivals: the filter's line is wrong, it
                                 starts again from the arrival */
#define T_WARM      3.0       /* s at ratio 1; the offset is the mean of the
                                 second half */
#define W_FAST      0.5       /* rad/s, loop while acquiring */
#define W_SLOW      0.1       /* rad/s, loop when locked */
#define T_ACQ_MIN   20.0      /* s in the fast loop at least */
#define LOCK_IN     0.0005    /* s: locked when the error stays below this */
#define LOCK_HOLD   5.0       /* ... for this long */
#define LOCK_OUT    0.020     /* s: back to the fast loop above this */
#define RESYNC      0.5       /* s: take the offset anew above this */
#define GAP_MAX     (10 * 48000)  /* frames of silence filled in at most */
#define LOST_RUN    3         /* video: arrivals in a row the same whole number
                                 of frame periods late = frames lost */
#define LOST_MIN_IN 50        /* ... once the line has taken this many in */

struct tfilt {
    int      init;
    uint64_t c;      /* count at the last update */
    double   t;      /* filtered host time of count c, s */
    double   p;      /* seconds per count */
    double   pnom;
    double   t_out;  /* host time of the first arrival left out in the
                        present run of them; < 0: none */
    /* video only (whole = 1): frames lost while the host held the stream up
     * leave the count behind the clock. tf_update() moves it on by them. */
    int      whole;
    uint64_t lost;   /* frame periods added to the counts given */
    uint64_t k_run;  /* periods late in the present run of arrivals */
    unsigned n_run;  /* arrivals in it */
    unsigned n_in;   /* arrivals taken in since the line began */
};

struct gvusb2_avlock {
    gvusb2_avlock_mode mode;
    double    pnom;            /* nominal frame period, s */

    /* converter */
    double   *coef;            /* (PHASES + 1) x TAPS */
    int16_t  *buf;             /* input frames base .. base + fill - 1 */
    size_t    cap, fill;
    int64_t   base;
    int64_t   xi;
    uint32_t  xf;
    uint64_t  step;
    double    g;               /* ratio: output frames per input frame */
    int       started, dry;
    uint64_t  next_pos;
    int       have_last;
    int64_t   last_idx;
    uint64_t  in_total, out_total, slips, resyncs;

    /* clocks */
    int       have_t0;
    int64_t   t0;
    struct tfilt tv, ta;
    int       state;
    double    t_state;         /* when the state began */
    double    t_prev;
    double    t_in;            /* since when the error is below LOCK_IN */
    double    warm_sum;
    unsigned  warm_n;
    double    e0;              /* the offset the streams started with */
    double    integ;
    double    elp;             /* the error the loop works on (low-passed) */
    double    ef;              /* smoothed error for the state and the stats */
};

/* ------------------------------------------------------------ time filter */

static void tf_update(struct tfilt *f, uint64_t count, double t)
{
    double dn, pred, e, w;

    if (!f->init) {
        f->init = 1;
        f->c = count;
        f->t = t;
        f->p = f->pnom;
        f->t_out = -1.0;
        f->lost = 0;
        f->n_run = f->n_in = 0;
        return;
    }
    count += f->lost;
    if (count <= f->c)
        return;
    dn = (double)(count - f->c);
    pred = f->t + dn * f->p;
    e = t - pred;
    if (f->whole && e > DLL_OUT && f->n_in >= LOST_MIN_IN) {
        /*
         * Frames lost: the event thread was held up for longer than the
         * video transfers in flight cover, the stream stopped on the bus,
         * and the frames that ended meanwhile never came (no frame end, so
         * no count). The source kept its timing: the frames after it come
         * on the line, a whole number of periods late for their count. A
         * held-up delivery does not look like that for long: those
         * arrivals bunch up and their lateness falls by a period from one
         * to the next. Up to RESYNC; past that the offset is taken anew.
         */
        const double k = floor(e / f->p + 0.5);

        if (k >= 1.0 && k * f->p <= RESYNC &&
            fabs(e - k * f->p) <= DLL_OUT) {
            if (f->n_run && (uint64_t)k == f->k_run) {
                f->n_run++;
            } else {
                f->k_run = (uint64_t)k;
                f->n_run = 1;
            }
            if (f->n_run >= LOST_RUN) {
                f->lost += f->k_run;
                count += f->k_run;
                f->n_run = 0;
                dn = (double)(count - f->c);
                pred = f->t + dn * f->p;
                e = t - pred;
            }
        } else {
            f->n_run = 0;
        }
    }
    if (fabs(e) > DLL_OUT) {
        /* the counts are still the stream's clock: carry the line on */
        if (f->t_out < 0.0)
            f->t_out = t;
        if (t - f->t_out >= DLL_REANCHOR) {
            f->t = t;
            f->t_out = -1.0;
        } else {
            f->t = pred;
        }
        f->c = count;
        return;
    }
    f->t_out = -1.0;
    f->n_run = 0;
    f->n_in++;
    /* second-order loop, critically damped, gains for the nominal time
     * this update spans (updates are not evenly spaced: lost frames,
     * chunks delivered in bursts) */
    w = 2.0 * PI_ * DLL_HZ * dn * f->pnom;
    if (w > 0.5)
        w = 0.5;
    f->t = pred + 1.4142135623730951 * w * e;
    f->p += w * w * e / dn;
    f->c = count;
}

/* the count the filter puts at host time t */
static double tf_eval(const struct tfilt *f, double t)
{
    return (double)f->c + (t - f->t) / f->p;
}

/* ----------------------------------------------------------------- filter */

static double bessel_i0(double x)
{
    double sum = 1.0, term = 1.0, q = x * x / 4.0;
    int k;

    for (k = 1; k < 64; k++) {
        term *= q / ((double)k * k);
        sum += term;
        if (term < sum * 1e-17)
            break;
    }
    return sum;
}

static double *build_coef(void)
{
    double *c = malloc(sizeof(*c) * (PHASES + 1) * TAPS);
    double i0b = bessel_i0(KAISER_BETA);
    int p, j;

    if (!c)
        return NULL;
    for (p = 0; p <= PHASES; p++) {
        double *row = c + (size_t)p * TAPS, sum = 0.0;
        double d = (double)p / PHASES;

        for (j = 0; j < TAPS; j++) {
            double u = (double)(j - HALF + 1) - d;   /* tap offset */
            double r = u / HALF, s, w;

            if (p == 0 || p == PHASES) {
                /* whole positions: the input sample itself, exactly */
                row[j] = (j - HALF + 1 == (p ? 1 : 0)) ? 1.0 : 0.0;
                continue;
            }
            s = sin(PI_ * u) / (PI_ * u);
            w = r * r < 1.0 ? bessel_i0(KAISER_BETA * sqrt(1.0 - r * r)) / i0b
                            : 0.0;
            row[j] = s * w;
            sum += row[j];
        }
        if (p != 0 && p != PHASES)
            for (j = 0; j < TAPS; j++)
                row[j] /= sum;               /* unity gain at every phase */
    }
    return c;
}

/* -------------------------------------------------------------- converter */

static int16_t clip16(double v)
{
    long r = lrint(v);

    return (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
}

/* in == NULL: silence */
static int append(gvusb2_avlock *a, const int16_t *in, size_t frames)
{
    if (!a->dry) {
        if (a->fill + frames > a->cap || !a->buf) {
            size_t cap = a->cap ? a->cap : 4096;
            int16_t *nb;

            while (cap < a->fill + frames)
                cap *= 2;
            nb = realloc(a->buf, cap * CH * sizeof(int16_t));
            if (!nb)
                return -1;
            if (!a->buf)        /* the zeros that stand before frame 0 */
                memset(nb, 0, a->fill * CH * sizeof(int16_t));
            a->buf = nb;
            a->cap = cap;
        }
        if (in)
            memcpy(a->buf + a->fill * CH, in, frames * CH * sizeof(int16_t));
        else
            memset(a->buf + a->fill * CH, 0, frames * CH * sizeof(int16_t));
    }
    a->fill += frames;
    a->in_total += frames;
    return 0;
}

static size_t produce(gvusb2_avlock *a, int16_t *out, size_t out_cap)
{
    uint64_t p0, lim, n, m;
    int64_t keep;

    if (a->fill < (size_t)HALF + 1)
        return 0;
    /* output m sits at p0 + m x step (Q32, from buf[0]) and needs the input
     * up to HALF frames past its whole part */
    p0 = ((uint64_t)(a->xi - a->base) << 32) | a->xf;
    lim = (uint64_t)(a->fill - HALF) << 32;
    if (p0 >= lim)
        return 0;
    n = (lim - 1 - p0) / a->step + 1;
    if (!a->dry && n > out_cap)
        n = out_cap;

    if (!a->dry) {
        for (m = 0; m < n; m++) {
            uint64_t p = p0 + m * a->step;
            size_t ri = (size_t)(p >> 32);
            uint32_t fr = (uint32_t)p;

            if (a->mode == GVUSB2_AVLOCK_SLIP) {
                size_t idx = ri + (fr >= 0x80000000u);
                int64_t abs_idx = a->base + (int64_t)idx;

                if (a->have_last && abs_idx != a->last_idx + 1)
                    a->slips += (uint64_t)llabs(abs_idx - a->last_idx - 1);
                a->last_idx = abs_idx;
                a->have_last = 1;
                out[m * CH] = a->buf[idx * CH];
                out[m * CH + 1] = a->buf[idx * CH + 1];
            } else {
                unsigned ph = fr >> (32 - PH_BITS);
                double w = (double)(fr & ((1u << (32 - PH_BITS)) - 1)) /
                           (double)(1u << (32 - PH_BITS));
                const double *c0 = a->coef + (size_t)ph * TAPS;
                const double *c1 = c0 + TAPS;
                const int16_t *s = a->buf + (ri - HALF + 1) * CH;
                double l = 0.0, r = 0.0;
                int j;

                for (j = 0; j < TAPS; j++) {
                    double c = c0[j] + w * (c1[j] - c0[j]);

                    l += c * s[j * CH];
                    r += c * s[j * CH + 1];
                }
                out[m * CH] = clip16(l);
                out[m * CH + 1] = clip16(r);
            }
        }
    } else if (a->mode == GVUSB2_AVLOCK_SLIP) {
        /* the same count without the samples: how far the nearest input
         * index runs against the output index */
        uint64_t pe = p0 + (n - 1) * a->step;
        int64_t first = a->base + (int64_t)(p0 >> 32) +
                        ((uint32_t)p0 >= 0x80000000u);
        int64_t last = a->base + (int64_t)(pe >> 32) +
                       ((uint32_t)pe >= 0x80000000u);

        if (a->have_last)
            a->slips += (uint64_t)llabs(first - a->last_idx - 1);
        a->slips += (uint64_t)llabs((last - first) - (int64_t)(n - 1));
        a->last_idx = last;
        a->have_last = 1;
    }

    p0 += n * a->step;
    a->xi = a->base + (int64_t)(p0 >> 32);
    a->xf = (uint32_t)p0;
    a->out_total += n;

    /* drop the input no output needs any more */
    keep = a->xi - HALF + 1 - a->base;
    if (keep > 0) {
        if ((size_t)keep > a->fill)
            keep = (int64_t)a->fill;
        if (!a->dry)
            memmove(a->buf, a->buf + (size_t)keep * CH,
                    (a->fill - (size_t)keep) * CH * sizeof(int16_t));
        a->fill -= (size_t)keep;
        a->base += keep;
    }
    return (size_t)n;
}

/* ------------------------------------------------------------------- loop */

static void set_ratio(gvusb2_avlock *a, double g)
{
    if (g > 1.0 + G_MAX)
        g = 1.0 + G_MAX;
    else if (g < 1.0 - G_MAX)
        g = 1.0 - G_MAX;
    a->g = g;
    a->step = (uint64_t)llround(Q32 / g);
}

static void control(gvusb2_avlock *a, double t)
{
    double x, video, audio, e, dt, w;

    if (a->state == GVUSB2_AVLOCK_MANUAL || !a->tv.init || !a->ta.init)
        return;

    /* at host time t: the video clock, and the audio's place on the output
     * side (what is out, plus what the input still to convert will give) */
    x = (double)a->xi + (double)a->xf / Q32;
    video = tf_eval(&a->tv, t) * a->pnom;
    audio = ((double)a->out_total + (tf_eval(&a->ta, t) - x) * a->g) / FS;
    e = video - audio;          /* > 0: the audio is behind */

    if (a->state == GVUSB2_AVLOCK_WARMUP) {
        if (a->t_state < 0.0)
            a->t_state = t;
        if (t - a->t_state >= T_WARM / 2.0) {
            a->warm_sum += e;
            a->warm_n++;
        }
        if (t - a->t_state >= T_WARM && a->warm_n >= 8) {
            a->e0 = a->warm_sum / a->warm_n;
            a->state = GVUSB2_AVLOCK_ACQUIRING;
            a->t_state = a->t_prev = t;
            a->t_in = -1.0;
            a->elp = a->ef = 0.0;
        }
        return;
    }

    e -= a->e0;
    if (fabs(e) > RESYNC) {     /* a break, not a drift: start from here */
        a->e0 += e;
        e = 0.0;
        a->elp = 0.0;
        a->resyncs++;
    }
    dt = t - a->t_prev;
    a->t_prev = t;
    if (dt < 0.0)
        dt = 0.0;
    else if (dt > 0.1)
        dt = 0.1;

    /* PI loop, critically damped: error' = -2w error - integral. It works
     * on the error low-passed at 8w, far enough above the loop to leave it
     * alone and low enough to keep what is left of the delivery jitter out
     * of the ratio (it would be heard as flutter). */
    w = a->state == GVUSB2_AVLOCK_LOCKED ? W_SLOW : W_FAST;
    a->elp += (e - a->elp) * (dt / (1.0 / (8.0 * w) + dt));
    a->integ += w * w * a->elp * dt;
    if (a->integ > G_MAX)
        a->integ = G_MAX;
    else if (a->integ < -G_MAX)
        a->integ = -G_MAX;
    set_ratio(a, 1.0 + a->integ + 2.0 * w * a->elp);

    a->ef += (e - a->ef) * (dt / (1.0 + dt));
    if (a->state == GVUSB2_AVLOCK_ACQUIRING) {
        if (fabs(a->ef) < LOCK_IN) {
            if (a->t_in < 0.0)
                a->t_in = t;
            if (t - a->t_in >= LOCK_HOLD && t - a->t_state >= T_ACQ_MIN)
                a->state = GVUSB2_AVLOCK_LOCKED;
        } else {
            a->t_in = -1.0;
        }
    } else if (fabs(a->ef) > LOCK_OUT) {
        a->state = GVUSB2_AVLOCK_ACQUIRING;
        a->t_state = t;
        a->t_in = -1.0;
    }
}

/* -------------------------------------------------------------------- API */

gvusb2_avlock *gvusb2_avlock_new(unsigned fps_num, unsigned fps_den,
                                 gvusb2_avlock_mode mode)
{
    gvusb2_avlock *a;

    if (!fps_num || !fps_den)
        return NULL;
    a = calloc(1, sizeof(*a));
    if (!a)
        return NULL;
    a->mode = mode;
    a->pnom = (double)fps_den / (double)fps_num;
    a->tv.pnom = a->pnom;
    a->tv.whole = 1;
    a->ta.pnom = 1.0 / FS;
    a->g = 1.0;
    a->step = (uint64_t)1 << 32;
    /* output 0 sits on input 0 and reaches HALF - 1 frames before it */
    a->base = -(HALF - 1);
    a->fill = HALF - 1;
    a->state = GVUSB2_AVLOCK_WARMUP;
    a->t_state = -1.0;
    if (mode == GVUSB2_AVLOCK_RESAMPLE) {
        a->coef = build_coef();
        if (!a->coef) {
            free(a);
            return NULL;
        }
    }
    return a;
}

void gvusb2_avlock_free(gvusb2_avlock *a)
{
    if (!a)
        return;
    free(a->coef);
    free(a->buf);
    free(a);
}

static double rel_time(gvusb2_avlock *a, int64_t t_ns)
{
    if (!a->have_t0) {
        a->have_t0 = 1;
        a->t0 = t_ns;
    }
    return (double)(t_ns - a->t0) * 1e-9;
}

void gvusb2_avlock_video(gvusb2_avlock *a, uint64_t seq, int64_t t_ns)
{
    if (!a)
        return;
    /* frame seq ended: seq + 1 frame periods are complete */
    tf_update(&a->tv, seq + 1, rel_time(a, t_ns));
}

void gvusb2_avlock_video_reset(gvusb2_avlock *a, unsigned fps_num,
                               unsigned fps_den)
{
    if (!a)
        return;
    if (fps_num && fps_den)
        a->pnom = (double)fps_den / (double)fps_num;
    a->tv.init = 0;
    a->tv.pnom = a->pnom;
    if (a->state != GVUSB2_AVLOCK_MANUAL) {
        /* control() does nothing until frames arrive again, so the ratio
         * stays; then the warm-up measures the new offset */
        a->state = GVUSB2_AVLOCK_WARMUP;
        a->t_state = -1.0;
        a->warm_sum = 0.0;
        a->warm_n = 0;
    }
}

size_t gvusb2_avlock_audio(gvusb2_avlock *a, const int16_t *in, size_t frames,
                           uint64_t pos, int64_t t_ns,
                           int16_t *out, size_t out_cap)
{
    double t;

    if (!a)
        return 0;
    t = rel_time(a, t_ns);
    if (!a->started) {
        a->started = 1;
        a->dry = in == NULL;
        a->next_pos = pos;
    }
    if (pos > a->next_pos) {    /* data the consumer never got: silence */
        uint64_t gap = pos - a->next_pos;

        if (gap > GAP_MAX) {
            /* the input count stops being the audio's clock here: its time
             * filter starts again, the loop pulls in or takes the offset
             * anew */
            gap = GAP_MAX;
            a->ta.init = 0;
        }
        if (append(a, NULL, (size_t)gap))
            return 0;
    }
    if (frames && append(a, a->dry ? NULL : in, frames))
        return 0;
    a->next_pos = pos + frames;

    tf_update(&a->ta, a->in_total, t);
    control(a, t);
    return produce(a, out, out_cap);
}

size_t gvusb2_avlock_read(gvusb2_avlock *a, int16_t *out, size_t out_cap)
{
    if (!a || !a->started)
        return 0;
    return produce(a, out, out_cap);
}

size_t gvusb2_avlock_max_out(size_t frames)
{
    return frames + frames / 128 + 4;
}

void gvusb2_avlock_set_manual(gvusb2_avlock *a, double ratio)
{
    if (!a)
        return;
    a->state = GVUSB2_AVLOCK_MANUAL;
    set_ratio(a, ratio);
}

void gvusb2_avlock_get_stats(const gvusb2_avlock *a, gvusb2_avlock_stats *s)
{
    memset(s, 0, sizeof(*s));
    if (!a)
        return;
    s->state = a->state;
    s->error_ms = a->ef * 1e3;
    s->ratio_ppm = (a->g - 1.0) * 1e6;
    s->in_frames = a->in_total;
    s->out_frames = a->out_total;
    s->slips = a->slips;
    s->resyncs = a->resyncs;
    s->vlost = a->tv.lost;
}

void gvusb2_avlock_position(const gvusb2_avlock *a, uint64_t *out_frames,
                            double *in_pos, double *step)
{
    if (out_frames)
        *out_frames = a->out_total;
    if (in_pos)
        *in_pos = (double)a->xi + (double)a->xf / Q32;
    if (step)
        *step = (double)a->step / Q32;
}
