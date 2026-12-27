/* SPDX-License-Identifier: GPL-3.0-or-later */
/* audgap: see audgap.h */
#include <string.h>

#include "audgap.h"

/*
 * Every callback of a window at least this late: the stream stopped. The
 * shortest stop seen on Windows is 5 frames (5 ms); a callback that is
 * merely late is followed by ones that are on time.
 */
#define HOLE_NS      4000000LL
/*
 * Up to this in a window is the host's clock against the bus's (100 ppm is
 * 20 us in a window of 24 transfers): followed, nothing put in.
 */
#define SLEW_NS      500000LL
/* A callback this much before its time, soon after silence was put in,
 * shows that the silence was not a stop. */
#define EARLY_NS     1000000LL
#define TAKE_BACK_NS 2000000000LL

void gvusb2_audgap_reset(gvusb2_audgap *g, int win)
{
    memset(g, 0, sizeof(*g));
    if (win < 4)
        win = 4;
    if (win > GVUSB2_AUDGAP_WIN_MAX)
        win = GVUSB2_AUDGAP_WIN_MAX;
    g->win = win;
}

/* whole frames now, the rest with the next call (rounds toward zero) */
static int64_t to_frames(gvusb2_audgap *g, int64_t ns, unsigned rate)
{
    int64_t f;

    g->carry_ns += ns;
    f = g->carry_ns * (int64_t)rate / 1000000000LL;
    g->carry_ns -= f * 1000000000LL / (int64_t)rate;
    return f;
}

int64_t gvusb2_audgap_transfer(gvusb2_audgap *g, int64_t now_ns,
                               int64_t dur_ns, unsigned rate)
{
    int64_t late, m, out = 0;
    int k;

    if (!g->started) {
        g->started = 1;
        g->bus_ns = now_ns;
        g->n = g->i = 0;
        return 0;
    }

    late = now_ns - (g->bus_ns + dur_ns);
    if (late < 0) {
        /*
         * A transfer has ended by the time its callback runs, so the
         * estimate was late: either it started from a late callback, or
         * silence was put in for callbacks that were only late.
         */
        if (-late > EARLY_NS && g->filled_ns > 0 &&
            now_ns - g->filled_at_ns < TAKE_BACK_NS) {
            const int64_t back = -late < g->filled_ns ? -late : g->filled_ns;

            g->filled_ns -= back;
            out = to_frames(g, -back, rate);
        }
        g->bus_ns = now_ns;
        late = 0;
    } else {
        /* one after the other until a whole window says otherwise */
        g->bus_ns += dur_ns;
    }

    g->late[g->i] = late;
    g->i = (g->i + 1) % g->win;
    if (g->n < g->win)
        g->n++;
    if (g->n < g->win)
        return out;

    m = g->late[0];
    for (k = 1; k < g->win; k++)
        if (g->late[k] < m)
            m = g->late[k];
    if (m >= HOLE_NS || (m > 0 && m <= SLEW_NS)) {
        for (k = 0; k < g->win; k++)
            g->late[k] -= m;
        g->bus_ns += m;
        if (m >= HOLE_NS) {
            if (now_ns - g->filled_at_ns >= TAKE_BACK_NS)
                g->filled_ns = 0;
            g->filled_ns += m;
            g->filled_at_ns = now_ns;
            out += to_frames(g, m, rate);
        }
    }
    return out;
}
