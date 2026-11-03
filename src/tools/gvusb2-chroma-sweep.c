/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-chroma-sweep — practical test: sweep the chroma gain/killer
 * registers against the live EBU bars and measure per-bar chroma.
 * With real colour, the 8 bars have very different chroma -> large
 * chroma segment spread. Dead chroma -> ~0.
 *
 * Phase A: saturation U/V (0x13/0x14) 0x20..0xff
 * Phase B: colour killer (0x2a) at SAT 0xc0
 * Phase C: ACNTL2 (0x1a) at SAT 0xc0
 */
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../libgvusb2/gvusb2.h"

#define W 720

struct acc {
    double colsum[8], csegsum[8], csum, csq;
    unsigned long long samples, frames;
};

static void acc_cb(uint8_t *frame, size_t len, void *user)
{
    struct acc *a = (struct acc *)user;
    int r, c;

    (void)len;
    for (r = 0; r < 480; r++) {
        const uint8_t *line = frame + (size_t)r * W * 2;
        for (c = 0; c < W; c += 2) {
            double ch;

            a->colsum[c / 90] += line[c * 2];
            ch = line[c * 2 + 1];
            a->csegsum[c / 90] += ch;
            a->csum += ch;
            a->csq += ch * ch;
            a->samples++;
        }
    }
    a->frames++;
}

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int s)
{
    (void)s;
    g_stop = 1;
}

struct step {
    const char *label;
    int n;
    uint8_t reg[3];
    uint8_t val[3];
};

int main(void)
{
    static const struct step steps[] = {
        { "A: SAT 0x20",          2, { 0x13, 0x14, 0 }, { 0x20, 0x20, 0 } },
        { "A: SAT 0x40",          2, { 0x13, 0x14, 0 }, { 0x40, 0x40, 0 } },
        { "A: SAT 0x60",          2, { 0x13, 0x14, 0 }, { 0x60, 0x60, 0 } },
        { "A: SAT 0x80 (default)",2, { 0x13, 0x14, 0 }, { 0x80, 0x80, 0 } },
        { "A: SAT 0xa0",          2, { 0x13, 0x14, 0 }, { 0xa0, 0xa0, 0 } },
        { "A: SAT 0xc0",          2, { 0x13, 0x14, 0 }, { 0xc0, 0xc0, 0 } },
        { "A: SAT 0xe0",          2, { 0x13, 0x14, 0 }, { 0xe0, 0xe0, 0 } },
        { "A: SAT 0xff",          2, { 0x13, 0x14, 0 }, { 0xff, 0xff, 0 } },
        { "B: CKILL 0x00 SATc0",  3, { 0x2a, 0x13, 0x14 }, { 0x00, 0xc0, 0xc0 } },
        { "B: CKILL 0x40 SATc0",  3, { 0x2a, 0x13, 0x14 }, { 0x40, 0xc0, 0xc0 } },
        { "B: CKILL 0x80 SATc0",  3, { 0x2a, 0x13, 0x14 }, { 0x80, 0xc0, 0xc0 } },
        { "B: CKILL 0xff SATc0",  3, { 0x2a, 0x13, 0x14 }, { 0xff, 0xc0, 0xc0 } },
        { "C: ACNTL2 0x00 SATc0", 3, { 0x1a, 0x13, 0x14 }, { 0x00, 0xc0, 0xc0 } },
        { "C: ACNTL2 0x0f SATc0", 3, { 0x1a, 0x13, 0x14 }, { 0x0f, 0xc0, 0xc0 } },
        { "C: ACNTL2 0x1f SATc0", 3, { 0x1a, 0x13, 0x14 }, { 0x1f, 0xc0, 0xc0 } },
        { "C: ACNTL2 0x2f SATc0", 3, { 0x1a, 0x13, 0x14 }, { 0x2f, 0xc0, 0xc0 } },
    };
    gvusb2_ctx *ctx = NULL;
    int r;
    unsigned i;
    int best = -1;
    double best_cseg = 0.0;

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    r = gvusb2_open(&ctx);
    if (r) {
        fprintf(stderr, "gvusb2-chroma-sweep: open failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        return 1;
    }
    r = gvusb2_setup(ctx, GVUSB2_PAL, GVUSB2_COMPOSITE);
    if (r) {
        fprintf(stderr, "gvusb2-chroma-sweep: setup failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }

    printf("sweeping chroma regs against live bars (~2 s per step)...\n");
    printf("%-22s %8s %8s %10s %8s %8s\n",
           "step", "Cmean", "Cstd", "Csegspread", "Yspread", "frames");
    printf("-------------------------------------------------------"
           "-------------------\n");

    for (i = 0; i < sizeof(steps) / sizeof(steps[0]) && !g_stop; i++) {
        struct acc a;
        double yseg[8], cseg[8];
        double ymn = 1e9, ymx = -1e9, cmn = 1e9, cmx = -1e9;
        double cmean, cvar, cstd;
        unsigned long long per_seg;
        time_t t0;
        int s, k;

        memset(&a, 0, sizeof(a));

        for (k = 0; k < steps[i].n; k++) {
            r = gvusb2_tw_reg_write(ctx, steps[i].reg[k], steps[i].val[k]);
            if (r) {
                fprintf(stderr, "reg 0x%02x write failed\n",
                        steps[i].reg[k]);
                break;
            }
        }
        if (r)
            continue;

        r = gvusb2_start_streaming(ctx, acc_cb, &a);
        if (r) {
            fprintf(stderr, "streaming failed: %s\n",
                    gvusb2_last_error(ctx));
            continue;
        }
        t0 = time(NULL);
        while (!g_stop && time(NULL) - t0 < 2)
            usleep(100000);
        gvusb2_stop_streaming(ctx);

        if (a.frames == 0 || a.samples == 0) {
            printf("%-22s (no frames)\n", steps[i].label);
            continue;
        }
        per_seg = a.samples / 8;
        for (s = 0; s < 8; s++) {
            yseg[s] = a.colsum[s] / (double)per_seg;
            cseg[s] = a.csegsum[s] / (double)per_seg;
            if (yseg[s] < ymn) ymn = yseg[s];
            if (yseg[s] > ymx) ymx = yseg[s];
            if (cseg[s] < cmn) cmn = cseg[s];
            if (cseg[s] > cmx) cmx = cseg[s];
        }
        cmean = a.csum / (double)a.samples;
        cvar = a.csq / (double)a.samples - cmean * cmean;
        cstd = (cvar > 0) ? sqrt(cvar) : 0;

        printf("%-22s %8.1f %8.1f %10.1f %8.1f %8llu\n",
               steps[i].label, cmean, cstd, cmx - cmn, ymx - ymn,
               (unsigned long long)a.frames);

        if (a.frames > 10 && (cmx - cmn) > best_cseg) {
            best_cseg = cmx - cmn;
            best = (int)i;
        }
    }

    printf("-------------------------------------------------------"
           "-------------------\n");
    if (best < 0) {
        printf("VERDICT: nothing moved the chroma.\n");
    } else {
        printf("VERDICT: best = '%s' (chroma bar spread %.1f)\n",
               steps[best].label, best_cseg);
        if (best_cseg > 60)
            printf("  -> COLOUR PRESENT: adopt these register values\n");
        else
            printf("  -> still no per-bar colour (need > 60 for bars)\n");
    }

    gvusb2_close(ctx);
    return 0;
}
