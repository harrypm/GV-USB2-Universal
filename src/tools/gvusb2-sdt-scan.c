/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-sdt-scan — diagnostic: scan TW9910 SDT (Standard Selection,
 * reg 0x1c) values against the live signal. The upstream drivers
 * never write SDT (Isaac-Lozano's phase6 has {0x1c,0x0f} commented
 * out), leaving the chip at its power-on default — observed behaviour:
 * NTSC geometry (480 delivered lines) and dead chroma with a PAL
 * input, i.e. the decoder runs in NTSC mode and the 4.43 MHz burst
 * can never demodulate.
 *
 * With EBU bars connected, the correct PAL value shows live chroma
 * (high chroma std) and (possibly) more delivered lines. ~40 s.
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
    double colsum[8];
    double csum, csq;
    unsigned long long samples, frames;
    int row_content[576];   /* per-scanline content hit count */
};

static struct acc g_acc;

static void acc_cb(uint8_t *frame, size_t len, void *user)
{
    struct acc *a = (struct acc *)user;
    int r, c;

    (void)len;
    /* real-content test: Y at odd offsets (UYVY); count a row as
     * content if its Y mean exceeds the broadcast-black fill (16) */
    for (r = 0; r < 576; r++) {
        const uint8_t *line = frame + (size_t)r * W * 2;
        double rowsum = 0.0;

        for (c = 0; c < W; c += 2) {
            double ch;

            a->colsum[c / 90] += line[c * 2];
            ch = line[c * 2 + 1];
            a->csum += ch;
            a->csq += ch * ch;
            a->samples++;
            rowsum += line[c * 2 + 1];   /* UYVY luma */
        }
        if (rowsum > W * 24)      /* Y mean > 24 = real video */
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
    uint8_t v;
    int r;
    int sdt;
    int best = -1;
    int best_rows = 0;
    double best_cstd = 0.0;

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    r = gvusb2_open(&ctx);
    if (r) {
        fprintf(stderr, "gvusb2-sdt-scan: open failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        return 1;
    }
    r = gvusb2_setup(ctx, GVUSB2_PAL, GVUSB2_COMPOSITE);
    if (r) {
        fprintf(stderr, "gvusb2-sdt-scan: setup failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }

    /* current decoder state before touching anything */
    printf("TW9910 state before scan (live signal connected):\n");
    if (gvusb2_tw_reg_read(ctx, 0x01, &v) == 0)
        printf("  STATUS1 (0x01) = 0x%02x\n", v);
    if (gvusb2_tw_reg_read(ctx, 0x02, &v) == 0)
        printf("  INFORM  (0x02) = 0x%02x\n", v);
    if (gvusb2_tw_reg_read(ctx, 0x1c, &v) == 0)
        printf("  SDT     (0x1c) = 0x%02x   <-- current standard select\n", v);
    if (gvusb2_tw_reg_read(ctx, 0x1d, &v) == 0)
        printf("  SDTR    (0x1d) = 0x%02x   <-- standard recognition\n", v);
    if (gvusb2_tw_reg_read(ctx, 0x31, &v) == 0)
        printf("  STATUS2 (0x31) = 0x%02x\n", v);
    printf("\n");

    printf("scanning SDT values 0x00-0x0f (PAL bars live, ~2 s each)...\n");
    printf("%-10s %8s %8s %8s %8s %8s\n",
           "SDT", "Cmean", "Cstd", "spread", "rows", "frames");
    printf("------------------------------------------------------------"
           "------\n");

    for (sdt = 0x00; sdt <= 0x0f && !g_stop; sdt++) {
        double seg[8], mn = 1e9, mx = -1e9, cmean, cvar, cstd;
        unsigned long long per_seg;
        int rows = 0;
        time_t t0;
        int s, rr;

        memset(&g_acc, 0, sizeof(g_acc));

        r = gvusb2_tw_reg_write(ctx, 0x1c, (unsigned)sdt);
        if (r) {
            fprintf(stderr, "SDT 0x%02x write failed\n", sdt);
            continue;
        }

        r = gvusb2_start_streaming(ctx, acc_cb, &g_acc);
        if (r) {
            fprintf(stderr, "streaming failed for SDT 0x%02x: %s\n",
                    sdt, gvusb2_last_error(ctx));
            continue;
        }
        t0 = time(NULL);
        while (!g_stop && time(NULL) - t0 < 2)
            usleep(100000);
        gvusb2_stop_streaming(ctx);

        if (g_acc.frames == 0 || g_acc.samples == 0) {
            printf("0x%02x       (no frames)\n", sdt);
            continue;
        }
        per_seg = g_acc.samples / 8;
        for (s = 0; s < 8; s++) {
            seg[s] = g_acc.colsum[s] / (double)per_seg;
            if (seg[s] < mn) mn = seg[s];
            if (seg[s] > mx) mx = seg[s];
        }
        cmean = g_acc.csum / (double)g_acc.samples;
        cvar = g_acc.csq / (double)g_acc.samples - cmean * cmean;
        cstd = (cvar > 0) ? sqrt(cvar) : 0;
        for (rr = 0; rr < 576; rr++)
            if (g_acc.row_content[rr])
                rows++;

        printf("0x%02x      %8.1f %8.1f %8.1f %8d %8llu\n",
               sdt, cmean, cstd, mx - mn, rows,
               (unsigned long long)g_acc.frames);

        if (g_acc.frames > 10 && rows > best_rows) {
            best_rows = rows;
            best = sdt;
        }
        if (g_acc.frames > 10 && cstd > best_cstd)
            best_cstd = cstd;
    }

    printf("------------------------------------------------------------\n");
    if (best < 0) {
        printf("VERDICT: no frames.\n");
    } else {
        printf("VERDICT: best SDT = 0x%02x -> %d of 576 rows "
               "(chroma std %.1f)\n", best, best_rows, best_cstd);
        if (best_rows >= 570)
            printf("  -> FULL PAL frame: adopt this SDT for PAL\n");
        else
            printf("  -> partial frame; compare rows per value above\n");
    }

    gvusb2_close(ctx);
    return 0;
}
