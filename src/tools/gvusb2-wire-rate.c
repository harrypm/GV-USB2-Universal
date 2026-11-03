/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-wire-rate — measure the actual DATA BYTES arriving per second
 * on the iso endpoint. This determines whether the DEVICE is sending
 * fewer bytes (480-line harvest = 17.3 MB/s) or the full 576-line
 * stream (20.7 MB/s) that our assembler is somehow dropping.
 *
 * Also counts status packets to determine field cadence.
 *
 * Expected for full PAL: ~20.7 MB/s, 50 status packets/s (2 per frame)
 * Expected for 480-line: ~17.3 MB/s, 50 status packets/s
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../libgvusb2/gvusb2.h"

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int s)
{
    (void)s;
    g_stop = 1;
}

int main(void)
{
    gvusb2_ctx *ctx = NULL;
    gvusb2_stats start, end;
    int r;
    double seconds = 10.0;
    double mbps, fps, status_ps, implied_lines;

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

    r = gvusb2_start_streaming(ctx, NULL, NULL);
    if (r) {
        fprintf(stderr, "streaming failed: %s\n", gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }

    printf("streaming 10 s, measuring wire data rate...\n");
    sleep(1);
    gvusb2_get_stats(ctx, &start);
    sleep(10);
    gvusb2_get_stats(ctx, &end);

    mbps = (double)(end.data_bytes - start.data_bytes)
           / (seconds * 1024.0 * 1024.0);
    fps = (double)(end.frames - start.frames) / seconds;
    status_ps = (double)(end.status_pkts - start.status_pkts) / seconds;
    implied_lines = mbps * 1024.0 * 1024.0 / (1440.0 * 25.0);

    printf("\n  WIRE RATE: %.1f MB/s\n", mbps);
    printf("  frames: %.1f fps\n", fps);
    printf("  status packets: %.1f/s (2/frame expected = 50)\n", status_ps);
    printf("  implied lines/frame: %.0f (from data rate)\n", implied_lines);
    printf("\n  EXPECTED for 480-line: 17.3 MB/s\n");
    printf("  EXPECTED for 576-line: 20.7 MB/s\n");
    printf("\n  VERDICT: device is sending ");
    if (mbps > 19.0)
        printf("the full 576-line stream — OUR ASSEMBLER is "
               "dropping lines\n");
    else if (mbps < 18.5)
        printf("only 480 lines — the DEVICE is the bottleneck\n");
    else
        printf("an intermediate rate — investigate\n");

    gvusb2_stop_streaming(ctx);
    gvusb2_close(ctx);
    return 0;
}
