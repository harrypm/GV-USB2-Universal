/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * test-audgap: the stop detector of the audio stream (src/libgvusb2/audgap.c)
 * against a model of an isochronous queue.
 *
 * The model is what was measured on Windows on 2026-12-27 (WinUSB through
 * libusb, dev-notes/av-lock): N transfers of 8 ms in flight; a transfer
 * queued while the stream runs follows the last one without a gap; one
 * queued after the stream has run out, or before it runs again, starts
 * 5.33 ms after the last one queued (or after now). The callbacks run on
 * one thread, a little after the transfer ends, and all at once after the
 * thread was held up.
 *
 * Checked: silence asked for = time the stream really stopped, to a quarter
 * of a millisecond per stop (a callback's own lateness is all the detector
 * has to go by); nothing asked for when nothing was lost (late callbacks,
 * clocks that differ); silence asked for by mistake is taken back.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audgap.h"

#define RATE   48000u
#define DUR_MS 8.0
#define RESTART_MS (16.0 / 3.0)   /* 13.33 ms from one to the next */
#define PER_STOP_MS 0.25

static int g_fail;

#define CHECK(cond, ...) \
    do { \
        if (!(cond)) { \
            printf("  FAIL: "); \
            printf(__VA_ARGS__); \
            printf("\n"); \
            g_fail++; \
        } \
    } while (0)

static uint32_t g_seed;

static double rnd(void)
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return (double)(g_seed >> 8) / 16777216.0;
}

typedef struct {
    double at_ms, len_ms;       /* the event thread does nothing from..for */
} pause_t;

typedef struct {
    int      transfers;         /* in flight */
    double   seconds;
    double   clock_ppm;         /* host clock against the bus clock */
    double   jitter_ms;         /* a callback is up to this late on its own */
    double   every_ms;          /* pauses of pause_min..max this often */
    double   pause_min_ms, pause_max_ms;
    const pause_t *pauses;      /* and these */
    int      n_pauses;
    double   slow_from_ms, slow_for_ms, slow_ms; /* every callback this late */
} scenario;

typedef struct {
    double stopped_ms;          /* the stream really stopped for (after the
                                   first round) */
    double silence_ms;          /* asked for, less taken back */
    double asked_ms, back_ms;
    int    asks, backs;
    double worst_ms;            /* largest |asked - stopped| once settled */
} result;

static result run(const scenario *s)
{
    enum { MAXQ = 64 };
    double end[MAXQ];           /* bus time each transfer in flight ends */
    int head = 0, k;
    const int n = s->transfers;
    double last_end, running_from, thread_free = 0.0;
    double next_pause = s->every_ms;
    int ip = 0;
    long cb = 0;
    gvusb2_audgap g;
    result r;
    const double host = 1.0 + s->clock_ppm * 1e-6;

    memset(&r, 0, sizeof(r));
    gvusb2_audgap_reset(&g, n + 8);
    /* the first round: each one queued on its own */
    last_end = 0.0;
    running_from = RESTART_MS;
    for (k = 0; k < n; k++) {
        last_end += RESTART_MS + DUR_MS;
        end[k] = last_end;
    }
    for (;;) {
        const double e = end[head];
        double c = e + 0.03 + rnd() * s->jitter_ms;  /* its callback */
        double start, hole;
        int64_t f;

        if (e > s->seconds * 1000.0)
            break;
        if (c < thread_free)
            c = thread_free;
        /* pauses of the thread: one that began by then holds the callback
         * until it is over */
        for (;;) {
            double at, len;

            if (ip < s->n_pauses && s->pauses[ip].at_ms <= c) {
                at = s->pauses[ip].at_ms;
                len = s->pauses[ip].len_ms;
                ip++;
            } else if (s->every_ms > 0.0 && next_pause <= c) {
                at = next_pause;
                len = s->pause_min_ms +
                      rnd() * (s->pause_max_ms - s->pause_min_ms);
                next_pause += s->every_ms * (0.7 + 0.6 * rnd());
            } else {
                break;
            }
            if (at + len > c)
                c = at + len;
        }
        if (s->slow_for_ms > 0.0 && c >= s->slow_from_ms &&
            c < s->slow_from_ms + s->slow_for_ms && c < e + s->slow_ms)
            c = e + s->slow_ms;
        thread_free = c + 0.02;

        /* the library's side: the first round is not used */
        if (cb >= n) {
            f = gvusb2_audgap_transfer(&g, (int64_t)(c * host * 1e6),
                                       (int64_t)(DUR_MS * 1e6), RATE);
            if (f > 0) {
                r.asks++;
                r.asked_ms += (double)f * 1000.0 / RATE;
            } else if (f < 0) {
                r.backs++;
                r.back_ms += (double)-f * 1000.0 / RATE;
            }
        }
        cb++;

        /* queue it again */
        if (c >= last_end) {
            start = c + RESTART_MS;         /* the stream had run out */
            running_from = start;
        } else if (c < running_from) {
            start = last_end + RESTART_MS;  /* queued before it runs again:
                                               on its own, like the first */
        } else {
            start = last_end;               /* the stream goes on */
        }
        hole = start - last_end;
        /* the detector starts with the first transfer of the second round:
         * what stopped before that one is not its business */
        if (cb > 1)
            r.stopped_ms += hole;
        last_end = start + DUR_MS;
        end[head] = last_end;
        head = (head + 1) % n;
        r.silence_ms = r.asked_ms - r.back_ms;
    }
    r.worst_ms = fabs(r.silence_ms - r.stopped_ms);
    return r;
}

static void show(const char *name, const result *r)
{
    printf("  %-44s stopped %8.2f ms, silence %8.2f ms (%d times, "
           "%.2f ms taken back in %d)\n",
           name, r->stopped_ms, r->silence_ms, r->asks, r->back_ms, r->backs);
}

int main(void)
{
    scenario s;
    result r;
    int seed;

    printf("test-audgap\n");

    /* nothing lost: clean, clocks 100 ppm apart either way */
    for (seed = 0; seed < 3; seed++) {
        static const double ppm[3] = { 0.0, 100.0, -100.0 };
        char name[64];

        memset(&s, 0, sizeof(s));
        g_seed = 1u + (uint32_t)seed;
        s.transfers = 16;
        s.seconds = 600.0;
        s.clock_ppm = ppm[seed];
        s.jitter_ms = 0.25;
        r = run(&s);
        snprintf(name, sizeof(name), "clean, clocks %+.0f ppm, 10 min",
                 ppm[seed]);
        show(name, &r);
        CHECK(r.asks == 0 && r.backs == 0, "silence where nothing stopped");
        CHECK(r.stopped_ms == 0.0, "the model lost audio");
    }

    /* nothing lost: the thread held up for 20 to 110 ms about once a second
     * (128 ms in flight) */
    memset(&s, 0, sizeof(s));
    g_seed = 7;
    s.transfers = 16;
    s.seconds = 600.0;
    s.clock_ppm = 40.0;
    s.jitter_ms = 0.25;
    s.every_ms = 1000.0;
    s.pause_min_ms = 20.0;
    s.pause_max_ms = 110.0;
    r = run(&s);
    show("pauses of 20 to 110 ms, 16 in flight", &r);
    CHECK(r.stopped_ms == 0.0, "the model lost audio");
    CHECK(r.asks == 0 && r.backs == 0, "silence where nothing stopped");

    /* stops: pauses longer than the transfers in flight */
    {
        static const pause_t p[] = {
            { 5000.0, 150.0 }, { 11000.0, 131.0 }, { 17000.0, 200.0 },
            { 23000.0, 400.0 }, { 29000.0, 1500.0 }, { 36000.0, 129.0 },
        };

        memset(&s, 0, sizeof(s));
        g_seed = 11;
        s.transfers = 16;
        s.seconds = 60.0;
        s.clock_ppm = -60.0;
        s.jitter_ms = 0.25;
        s.every_ms = 1000.0;
        s.pause_min_ms = 20.0;
        s.pause_max_ms = 40.0;
        s.pauses = p;
        s.n_pauses = (int)(sizeof(p) / sizeof(p[0]));
        r = run(&s);
        show("6 pauses of 129 to 1500 ms, 16 in flight", &r);
        CHECK(r.stopped_ms > 1000.0, "the model lost too little: %.1f ms",
              r.stopped_ms);
        CHECK(r.worst_ms < PER_STOP_MS * 6, "silence off by %.3f ms", r.worst_ms);
    }

    /* the same with 8 and with 3 in flight, as on the stick */
    {
        static const pause_t p8[] = {
            { 10000.0, 30.0 }, { 16000.0, 50.0 }, { 22000.0, 60.0 },
            { 28000.0, 70.0 }, { 34000.0, 80.0 }, { 40000.0, 100.0 },
            { 46000.0, 150.0 },
        };
        static const pause_t p3[] = {
            { 10000.0, 10.0 }, { 16000.0, 20.0 }, { 22000.0, 30.0 },
            { 28000.0, 40.0 }, { 34000.0, 60.0 }, { 40000.0, 100.0 },
        };

        memset(&s, 0, sizeof(s));
        g_seed = 13;
        s.transfers = 8;
        s.seconds = 56.0;
        s.jitter_ms = 0.25;
        s.pauses = p8;
        s.n_pauses = (int)(sizeof(p8) / sizeof(p8[0]));
        r = run(&s);
        show("7 pauses of 30 to 150 ms, 8 in flight", &r);
        CHECK(r.stopped_ms > 100.0, "the model lost too little");
        CHECK(r.worst_ms < PER_STOP_MS * 5, "silence off by %.3f ms", r.worst_ms);

        s.transfers = 3;
        s.seconds = 50.0;
        s.pauses = p3;
        s.n_pauses = (int)(sizeof(p3) / sizeof(p3[0]));
        r = run(&s);
        show("6 pauses of 10 to 100 ms, 3 in flight", &r);
        CHECK(r.stopped_ms > 100.0, "the model lost too little");
        CHECK(r.worst_ms < PER_STOP_MS * 5, "silence off by %.3f ms", r.worst_ms);
    }

    /* a mistake and its repair: every callback 6 ms late for 400 ms with
     * nothing lost (a starved thread), then on time again */
    memset(&s, 0, sizeof(s));
    g_seed = 17;
    s.transfers = 16;
    s.seconds = 30.0;
    s.jitter_ms = 0.25;
    s.slow_from_ms = 10000.0;
    s.slow_for_ms = 400.0;
    s.slow_ms = 6.0;
    r = run(&s);
    show("every callback 6 ms late for 400 ms", &r);
    CHECK(r.stopped_ms == 0.0, "the model lost audio");
    CHECK(fabs(r.silence_ms) < 0.6, "%.3f ms of silence left in",
          r.silence_ms);

    if (g_fail) {
        printf("test-audgap: %d FAILED\n", g_fail);
        return 1;
    }
    printf("test-audgap: all passed\n");
    return 0;
}
