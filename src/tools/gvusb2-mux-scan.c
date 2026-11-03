/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-mux-scan — diagnostic: try every TW9910 INFORM input-mux
 * combination against the live signal and report which one carries
 * actual video. With a test pattern connected (e.g. EBU 75% bars) a
 * working mux shows a large column-mean spread (the bar staircase);
 * a dead/free-running input is flat (~128 everywhere).
 *
 * Run this INSTEAD of gvusb2-webcam / gvusb2-capture (one claim per
 * device). Takes about 20 seconds.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../libgvusb2/gvusb2.h"

#define W 720
#define H 480 /* delivered rows only — the crop tail is always zero */

struct acc {
    double colsum[8];
    double chroma_sum;
    unsigned long long samples;
    unsigned long long frames;
};

static void acc_cb(uint8_t *frame, size_t len, void *user)
{
    struct acc *a = (struct acc *)user;
    int r, c;

    (void)len;
    for (r = 0; r < H; r++) {
        const uint8_t *line = frame + (size_t)r * W * 2;
        for (c = 0; c < W; c += 2) {
            a->colsum[c / 90] += line[c * 2];      /* luma */
            a->chroma_sum += line[c * 2 + 1];      /* chroma */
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

int main(void)
{
    static const struct {
        unsigned val;
        const char *name;
    } cands[] = {
        { 0x00, "composite Mux0 (kernel default)" },
        { 0x04, "composite Mux1" },
        { 0x08, "composite Mux2" },
        { 0x0c, "composite Mux3" },
        { 0x10, "S-Video   Mux0" },
        { 0x14, "S-Video   Mux1 (kernel default)" },
        { 0x18, "S-Video   Mux2" },
        { 0x1c, "S-Video   Mux3" },
    };
    gvusb2_ctx *ctx = NULL;
    int r;
    unsigned i;
    int best = -1;
    double best_spread = 0.0;

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    r = gvusb2_open(&ctx);
    if (r) {
        fprintf(stderr, "gvusb2-mux-scan: open failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        return 1;
    }
    r = gvusb2_setup(ctx, GVUSB2_PAL, GVUSB2_COMPOSITE);
    if (r) {
        fprintf(stderr, "gvusb2-mux-scan: setup failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }

    printf("scanning TW9910 input muxes (PAL, ~2 s each)...\n");
    printf("%-36s %8s %8s %8s %8s\n",
           "INFORM setting", "Ymean", "spread", "Cmean", "frames");
    printf("-------------------------------------------------------"
           "-------------------\n");

    for (i = 0; i < sizeof(cands) / sizeof(cands[0]) && !g_stop; i++) {
        struct acc a;
        double seg[8], mn = 1e9, mx = -1e9, ymean = 0, cmean;
        unsigned long long per_seg;
        time_t t0;
        int s;

        memset(&a, 0, sizeof(a));

        r = gvusb2_set_inform_raw(ctx, cands[i].val);
        if (r) {
            fprintf(stderr, "INFORM 0x%02x write failed\n", cands[i].val);
            continue;
        }

        r = gvusb2_start_streaming(ctx, acc_cb, &a);
        if (r) {
            fprintf(stderr, "streaming failed for 0x%02x: %s\n",
                    cands[i].val, gvusb2_last_error(ctx));
            continue;
        }

        t0 = time(NULL);
        while (!g_stop && time(NULL) - t0 < 2)
            usleep(100000);
        gvusb2_stop_streaming(ctx);

        if (a.frames == 0) {
            printf("0x%02x %-33s %8s (no frames)\n",
                   cands[i].val, cands[i].name, "-");
            continue;
        }
        per_seg = a.samples / 8;
        for (s = 0; s < 8; s++) {
            seg[s] = a.colsum[s] / (double)per_seg;
            if (seg[s] < mn) mn = seg[s];
            if (seg[s] > mx) mx = seg[s];
            ymean += seg[s];
        }
        ymean /= 8;
        cmean = a.chroma_sum / (double)a.samples;

        printf("0x%02x %-33s %8.1f %8.1f %8.1f %8llu\n",
               cands[i].val, cands[i].name, ymean, mx - mn, cmean,
               (unsigned long long)a.frames);

        if (a.frames > 10 && (mx - mn) > best_spread) {
            best_spread = mx - mn;
            best = (int)i;
        }
    }

    printf("-------------------------------------------------------"
           "-------------------\n");
    if (best < 0) {
        printf("VERDICT: no mux showed content spread — signal not\n"
               "reaching the decoder via any mux. Next suspects:\n"
               "  - AGC / analog gain regs, sync timing, or the\n"
               "    kernel-oracle A/B (scripts/linux-bringup.sh --oracle)\n");
    } else {
        printf("VERDICT: best mux = 0x%02x (%s), column spread %.1f\n",
               cands[best].val, cands[best].name, best_spread);
        if (best_spread < 40)
            printf("  (spread still small — likely NOT real content;\n"
                   "  with EBU bars connected expect > 100)\n");
        else
            printf("  -> carries real content; update the composite/\n"
                   "     S-Video mappings in libgvusb2 to use this mux\n");
    }

    gvusb2_close(ctx);
    return 0;
}
