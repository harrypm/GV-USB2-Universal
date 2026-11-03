/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-std-transition — test whether the kernel's NTSC-then-PAL
 * standard sequence (probe default NTSC + v4l2-ctl user override to
 * PAL) is what enables 576-line delivery. Our setup only ever sets
 * PAL; the kernel sees NTSC first then transitions.
 *
 * Also tests: the kernel driver's audio-side insmod writes (the
 * sound module claims interface 2 and sets altsetting before the
 * video module probes). Maybe the AUDIO interface claim matters.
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
    int row_content[576];
    unsigned long long frames;
};

static struct acc g_acc;

static void acc_cb(uint8_t *frame, size_t len, void *user)
{
    struct acc *a = (struct acc *)user;
    int r, c;

    (void)len;
    for (r = 0; r < 576; r++) {
        const uint8_t *line = frame + (size_t)r * W * 2;
        double rowsum = 0.0;
        for (c = 1; c < W * 2; c += 2)
            rowsum += line[c];
        if (rowsum > W * 24)
            a->row_content[r]++;
    }
    a->frames++;
}

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int s)
{
    (void)s;
    g_stop = 1;
}

static int measure_rows(gvusb2_ctx *ctx, const char *label)
{
    int rows = 0, rr;
    time_t t0 = time(NULL);

    memset(&g_acc, 0, sizeof(g_acc));
    gvusb2_start_streaming(ctx, acc_cb, &g_acc);
    while (!g_stop && time(NULL) - t0 < 3)
        usleep(500000);
    gvusb2_stop_streaming(ctx);
    for (rr = 0; rr < 576; rr++)
        if (g_acc.row_content[rr])
            rows++;
    printf("%s: %d of 576 rows, %llu frames\n", label, rows,
           (unsigned long long)g_acc.frames);
    return rows;
}

int main(void)
{
    gvusb2_ctx *ctx = NULL;
    int r;

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    r = gvusb2_open(&ctx);
    if (r) {
        fprintf(stderr, "open failed: %s\n", gvusb2_last_error(ctx));
        return 1;
    }

    /* Test 1: our normal PAL-only setup */
    r = gvusb2_setup(ctx, GVUSB2_PAL, GVUSB2_COMPOSITE);
    if (r) {
        fprintf(stderr, "setup(PAL) failed\n");
        gvusb2_close(ctx);
        return 1;
    }
    printf("test 1: PAL-only (our normal setup)\n");
    measure_rows(ctx, "  result");

    /* Test 2: NTSC first, then PAL (kernel's sequence) */
    printf("test 2: NTSC setup, then switch to PAL (kernel sequence)\n");
    r = gvusb2_set_standard(ctx, GVUSB2_NTSC);
    if (r) fprintf(stderr, "  set NTSC failed\n");
    sleep(1);  /* let the chip settle in NTSC */
    r = gvusb2_set_standard(ctx, GVUSB2_PAL);
    if (r) fprintf(stderr, "  set PAL failed\n");
    sleep(1);  /* transition time */
    measure_rows(ctx, "  result");

    /* Test 3: full teardown and re-setup as NTSC then PAL */
    printf("test 3: close + re-open + NTSC setup + PAL switch + stream\n");
    gvusb2_close(ctx);
    ctx = NULL;
    sleep(1);
    r = gvusb2_open(&ctx);
    if (r) {
        fprintf(stderr, "re-open failed\n");
        return 1;
    }
    r = gvusb2_setup(ctx, GVUSB2_NTSC, GVUSB2_COMPOSITE);
    if (r) {
        fprintf(stderr, "setup(NTSC) failed\n");
        gvusb2_close(ctx);
        return 1;
    }
    printf("  streaming NTSC briefly...\n");
    {
        time_t t0 = time(NULL);
        memset(&g_acc, 0, sizeof(g_acc));
        gvusb2_start_streaming(ctx, acc_cb, &g_acc);
        while (!g_stop && time(NULL) - t0 < 2)
            usleep(500000);
        gvusb2_stop_streaming(ctx);
        printf("  NTSC frames: %llu\n", (unsigned long long)g_acc.frames);
    }
    r = gvusb2_set_standard(ctx, GVUSB2_PAL);
    if (r) fprintf(stderr, "  switch to PAL failed\n");
    sleep(1);
    measure_rows(ctx, "  result after NTSC->PAL");

    gvusb2_close(ctx);
    return 0;
}
