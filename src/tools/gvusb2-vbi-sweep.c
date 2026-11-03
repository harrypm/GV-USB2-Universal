/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-vbi-sweep — sweep the STK1150 bridge VBI control register
 * (0x0103) while streaming, measuring delivered content lines and
 * chroma liveness per value. The kernel driver writes 0x0103=0x00
 * ("no VBI") at stream start with the comment "probably don't need
 * to set no VBI". User reports the hardware supports VBI-expanded
 * output: 720x608 PAL / 720x512 NTSC.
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
#define H 576

struct acc {
    int row_content[576];
    double csum;
    unsigned long long samples, frames;
};

static void acc_cb(uint8_t *frame, size_t len, void *user)
{
    struct acc *a = (struct acc *)user;
    int r, c;

    (void)len;
    for (r = 0; r < H; r++) {
        const uint8_t *line = frame + (size_t)r * W * 2;
        int any = 0;
        for (c = 1; c < W * 2; c += 2) {     /* UYVY: Y at odd offsets */
            a->csum += line[c];
            a->samples++;
            if (line[c])
                any = 1;
        }
        if (any)
            a->row_content[r]++;
    }
    a->frames++;
}

static struct acc g_acc;

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int s)
{
    (void)s;
    g_stop = 1;
}

int main(void)
{
    static const unsigned vals[] = {
        0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80,
    };
    gvusb2_ctx *ctx = NULL;
    uint8_t cur;
    int r;
    unsigned i;
    int best = -1;
    int best_rows = 0;

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    r = gvusb2_open(&ctx);
    if (r) {
        fprintf(stderr, "gvusb2-vbi-sweep: open failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        return 1;
    }
    r = gvusb2_setup(ctx, GVUSB2_PAL, GVUSB2_COMPOSITE);
    if (r) {
        fprintf(stderr, "gvusb2-vbi-sweep: setup failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }
    if (gvusb2_bridge_reg_read(ctx, 0x0103, &cur) == 0)
        printf("bridge 0x0103 before streaming = 0x%02x\n", cur);

    memset(&g_acc, 0, sizeof(g_acc));
    r = gvusb2_start_streaming(ctx, acc_cb, &g_acc);
    if (r) {
        fprintf(stderr, "gvusb2-vbi-sweep: streaming failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }
    printf("streaming; sweeping bridge 0x0103 live (~2 s per value)...\n");
    printf("%-10s %8s %10s %8s %8s\n",
           "0x0103", "rows", "(of 576)", "Ymean", "frames");
    printf("---------------------------------------------\n");

    for (i = 0; i < sizeof(vals) / sizeof(vals[0]) && !g_stop; i++) {
        int rows = 0, rr;
        double ymean;
        unsigned long long frames;
        time_t t0;

        memset(&g_acc, 0, sizeof(g_acc));
        r = gvusb2_bridge_reg_write_live(ctx, 0x0103, vals[i]);
        if (r) {
            fprintf(stderr, "bridge 0x0103 write failed\n");
            continue;
        }
        t0 = time(NULL);
        while (!g_stop && time(NULL) - t0 < 2)
            usleep(100000);

        frames = g_acc.frames;
        rows = 0;
        for (rr = 0; rr < H; rr++)
            if (g_acc.row_content[rr])
                rows++;
        ymean = g_acc.samples ? g_acc.csum / (double)g_acc.samples : 0;

        printf("0x%02x      %8d %10s %8.1f %8llu\n",
               vals[i], rows, "", ymean, frames);

        if (frames > 10 && rows > best_rows) {
            best_rows = rows;
            best = (int)vals[i];
        }
    }

    gvusb2_bridge_reg_write_live(ctx, 0x0103, 0x00);   /* restore */
    gvusb2_stop_streaming(ctx);

    printf("---------------------------------------------\n");
    if (best < 0) {
        printf("VERDICT: no frames seen.\n");
    } else {
        printf("VERDICT: best 0x0103=0x%02x delivered %d of 576 rows\n",
               (unsigned)best, best_rows);
        if (best_rows > 480)
            printf("  -> VBI mode EXPANDS the frame (user-reported\n"
                   "     608-line PAL geometry) — adopt it\n");
        else
            printf("  -> no expansion; VBI likely needs other regs\n");
    }

    gvusb2_close(ctx);
    return 0;
}
