/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-kernel-state — write the EXACT kernel-driver register state
 * at stream start (all differing TW9910 regs from the A/B diff), then
 * measure delivered lines. This tests whether the kernel's crop
 * override WRITES (not the chip-clamped readback) plus the unknown
 * regs it leaves at different values are what enable 576-line harvest.
 *
 * Registers to write (from the full A/B diff at stream start):
 *   tw[08]=0x13, tw[09]=0xf4, tw[0a]=0x12, tw[0b]=0xd2  (kernel crop)
 *   tw[1e]=0x08, tw[30]=0x0a, tw[31]=0x00, tw[55]=0x10  (unknown regs)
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

static int measure_rows(const char *label)
{
    int rows = 0, rr;
    time_t t0 = time(NULL);

    memset(&g_acc, 0, sizeof(g_acc));
    while (!g_stop && time(NULL) - t0 < 3)
        usleep(500000);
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
    r = gvusb2_setup(ctx, GVUSB2_PAL, GVUSB2_COMPOSITE);
    if (r) {
        fprintf(stderr, "setup failed: %s\n", gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }

    r = gvusb2_start_streaming(ctx, acc_cb, &g_acc);
    if (r) {
        fprintf(stderr, "streaming failed: %s\n", gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }

    measure_rows("baseline (no kernel-state writes)");

    /* Phase 1: kernel crop override writes */
    printf("writing kernel crop override: 08=13 09=f4 0a=12 0b=d2\n");
    gvusb2_tw_reg_write_live(ctx, 0x08, 0x13);
    gvusb2_tw_reg_write_live(ctx, 0x09, 0xf4);
    gvusb2_tw_reg_write_live(ctx, 0x0a, 0x12);
    gvusb2_tw_reg_write_live(ctx, 0x0b, 0xd2);
    {
        int rows = measure_rows("after crop override");
        if (rows > 500) {
            printf("  -> CROP OVERRIDE IS THE KEY! %d rows\n", rows);
            goto done;
        }
    }

    /* Phase 2: + unknown regs */
    printf("adding unknown regs: 1e=08 30=0a 31=00 55=10\n");
    gvusb2_tw_reg_write_live(ctx, 0x1e, 0x08);
    gvusb2_tw_reg_write_live(ctx, 0x30, 0x0a);
    gvusb2_tw_reg_write_live(ctx, 0x31, 0x00);
    gvusb2_tw_reg_write_live(ctx, 0x55, 0x10);
    {
        int rows = measure_rows("after crop + unknown regs");
        if (rows > 500) {
            printf("  -> UNKNOWN REGS + CROP = THE KEY! %d rows\n", rows);
            goto done;
        }
    }

    /* Phase 3: unknown regs alone (crop reverted to set_std values) */
    printf("reverting crop to set_std values, keeping unknown regs\n");
    gvusb2_tw_reg_write_live(ctx, 0x08, 0x18);   /* PAL vdelay 24 */
    gvusb2_tw_reg_write_live(ctx, 0x09, 0x20);   /* PAL vactive 288 low */
    {
        int rows = measure_rows("after unknown regs only (crop reverted)");
        if (rows > 500)
            printf("  -> UNKNOWN REGS ALONE = THE KEY! %d rows\n", rows);
        else
            printf("  -> no combination delivered 576; the difference "
                   "is deeper than register state\n");
    }

done:
    gvusb2_stop_streaming(ctx);
    gvusb2_close(ctx);
    return 0;
}
