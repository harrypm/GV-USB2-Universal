/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-sdt-watch — monitor SDT (0x1c) during streaming; if it
 * transitions from 0x97 to 0x17 (bit 7 clears — suspected PAL->NTSC
 * harvest-geometry switch), write it back LIVE and measure whether
 * the delivered line count changes.
 *
 * This tests the hypothesis that the device's auto-standard-detector
 * re-latches to NTSC during our (but not the kernel's) streaming
 * session, cutting the harvest from 288 to 240 lines/field.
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
static uint8_t g_sdt_writes = 0;

static void acc_cb(uint8_t *frame, size_t len, void *user)
{
    struct acc *a = (struct acc *)user;
    int r, c;

    (void)len;
    for (r = 0; r < 576; r++) {
        const uint8_t *line = frame + (size_t)r * W * 2;
        double rowsum = 0.0;
        for (c = 1; c < W * 2; c += 2)     /* UYVY Y at odd offsets */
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

int main(void)
{
    gvusb2_ctx *ctx = NULL;
    uint8_t sdt;
    int r;
    int i;
    time_t t0;
    int rows_before = 0, rows_after = 0;
    int rr;

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    r = gvusb2_open(&ctx);
    if (r) {
        fprintf(stderr, "open failed: %s\n", gvusb2_last_error(ctx));
        return 1;
    }
    r = gvusb2_setup(ctx, GVUSB2_PAL, GVUSB2_COMPOSITE);
    if (r) {
        fprintf(stderr, "setup failed: %s\n", gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }

    printf("SDT before streaming: ");
    if (gvusb2_tw_reg_read(ctx, 0x1c, &sdt) == 0)
        printf("0x%02x\n", sdt);
    else
        printf("read failed\n");

    memset(&g_acc, 0, sizeof(g_acc));
    r = gvusb2_start_streaming(ctx, acc_cb, &g_acc);
    if (r) {
        fprintf(stderr, "streaming failed: %s\n", gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }

    /* Phase 1: stream 3 s, watch SDT every 500 ms */
    printf("phase 1: streaming 3 s, watching SDT...\n");
    t0 = time(NULL);
    while (!g_stop && time(NULL) - t0 < 3)
        usleep(500000);
    for (rr = 0; rr < 576; rr++)
        if (g_acc.row_content[rr])
            rows_before++;

    if (gvusb2_tw_reg_read(ctx, 0x1c, &sdt) == 0)
        printf("SDT after 3 s of streaming: 0x%02x %s\n", sdt,
               (sdt & 0x80) ? "(bit 7 SET - PAL latch)" :
               "(bit 7 CLEAR - suspected NTSC switch!)");
    printf("rows delivered in phase 1: %d of 576\n", rows_before);
    printf("frames: %llu\n", (unsigned long long)g_acc.frames);

    /* Phase 2: if bit 7 cleared, write SDT back to 0x97 LIVE */
    if (!(sdt & 0x80)) {
        printf("phase 2: writing SDT = 0x97 live, streaming 3 s...\n");
        memset(&g_acc, 0, sizeof(g_acc));
        g_sdt_writes++;
        gvusb2_tw_reg_write_live(ctx, 0x1c, 0x97);

        t0 = time(NULL);
        while (!g_stop && time(NULL) - t0 < 3)
            usleep(500000);
        for (rr = 0; rr < 576; rr++)
            if (g_acc.row_content[rr])
                rows_after++;

        if (gvusb2_tw_reg_read(ctx, 0x1c, &sdt) == 0)
            printf("SDT after restore attempt: 0x%02x\n", sdt);
        printf("rows delivered in phase 2: %d of 576\n", rows_after);
        printf("frames: %llu\n", (unsigned long long)g_acc.frames);

        if (rows_after > rows_before + 20)
            printf("VERDICT: SDT bit 7 controls the harvest geometry! "
                   "Live restore WORKS -> bake into the driver\n");
        else if (rows_after == rows_before)
            printf("VERDICT: SDT restore had no effect on line count "
                   "(either it didn't stick or it's not the cause)\n");
        else
            printf("VERDICT: partial effect (%d -> %d rows)\n",
                   rows_before, rows_after);
    } else {
        printf("bit 7 still set — SDT transition didn't happen this "
               "run; the 480-line delivery has another cause\n");
    }

    /* Phase 3: try forcing PAL via SDT regardless */
    printf("phase 3: forcing SDT = 0x92 (PAL B/G/H/I forced?)...\n");
    memset(&g_acc, 0, sizeof(g_acc));
    gvusb2_tw_reg_write_live(ctx, 0x1c, 0x92);
    t0 = time(NULL);
    while (!g_stop && time(NULL) - t0 < 3)
        usleep(500000);
    {
        int rows3 = 0;
        for (rr = 0; rr < 576; rr++)
            if (g_acc.row_content[rr])
                rows3++;
        if (gvusb2_tw_reg_read(ctx, 0x1c, &sdt) == 0)
            printf("SDT reads back: 0x%02x, rows: %d of 576\n",
                   sdt, rows3);
        printf("frames: %llu\n", (unsigned long long)g_acc.frames);
    }

    gvusb2_stop_streaming(ctx);
    gvusb2_close(ctx);
    return 0;
}
