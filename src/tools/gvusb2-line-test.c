/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-line-test — PAL-only live register experiment runner.
 *
 * Streams PAL 720x576 (userspace lib), runs PHASES of live TW9910
 * writes, and per phase reports: fps, wire bytes/frame => lines/frame,
 * delivered rows, and STATUS/SDT readback. Writes a YUV+PNG snapshot
 * per phase for visual verification.
 *
 *   PHASE = SECONDS[:tw:RR=VV[,tw:RR=VV...]]
 *
 *   ./gvusb2-line-test -o /tmp/lt 5 5:tw:1c=97 5:tw:1c=17
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>

#include "../libgvusb2/gvusb2.h"

static volatile sig_atomic_t g_stop;
static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
static uint8_t *g_last;
static size_t g_len;
static int g_w, g_h;
static unsigned long g_rows_sum, g_rows_n, g_rows_min = ~0ul, g_rows_max;

static void on_sig(int s) { (void)s; g_stop = 1; }

static int row_is_fill(const uint8_t *row, size_t bpl)
{
    size_t i;
    for (i = 0; i + 3 < bpl; i += 4)
        if (row[i] != 0x80 || row[i + 1] != 0x10 ||
            row[i + 2] != 0x80 || row[i + 3] != 0x10)
            return 0;
    return 1;
}

static void frame_cb(uint8_t *frame, size_t len, void *user)
{
    size_t bpl = (size_t)g_w * 2;
    unsigned long rows = 0;
    int y;
    (void)user;

    for (y = 0; y < g_h; y++)
        if (!row_is_fill(frame + (size_t)y * bpl, bpl))
            rows++;

    pthread_mutex_lock(&g_m);
    if (g_last && len == g_len)
        memcpy(g_last, frame, len);
    g_rows_sum += rows; g_rows_n++;
    if (rows < g_rows_min) g_rows_min = rows;
    if (rows > g_rows_max) g_rows_max = rows;
    pthread_mutex_unlock(&g_m);

    for (size_t i = 0; i + 3 < len; i += 4) {
        frame[i] = 0x80; frame[i + 1] = 0x10;
        frame[i + 2] = 0x80; frame[i + 3] = 0x10;
    }
}

static void dump_state(gvusb2_ctx *c)
{
    uint8_t v;
    static const unsigned regs[] = { 0x01, 0x07, 0x08, 0x09, 0x0a, 0x0b,
                                     0x1c, 0x1d, 0x55 };
    fprintf(stderr, "    state:");
    for (size_t i = 0; i < sizeof regs / sizeof regs[0]; i++) {
        if (gvusb2_tw_reg_read(c, regs[i], &v) == 0)
            fprintf(stderr, " %02x=%02x", regs[i], v);
    }
    fprintf(stderr, "\n");
}

int main(int argc, char **argv)
{
    gvusb2_ctx *ctx = NULL;
    const char *prefix = "/tmp/line";
    gvusb2_format vf;
    int r, i, phase = 0, first = 1;
    gvusb2_stats s0, s1;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) prefix = argv[++i];
        else { first = i; break; }
    }
    if (first >= argc) {
        fprintf(stderr, "usage: %s [-o PREFIX] PHASE...  "
                "(PHASE=SEC[:tw:RR=VV,...])\n", argv[0]);
        return 2;
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    r = gvusb2_open(&ctx);
    if (r) { fprintf(stderr, "open: %s (%s)\n", gvusb2_strerror(r),
                     gvusb2_last_error(ctx)); return 1; }
    r = gvusb2_setup(ctx, GVUSB2_PAL, GVUSB2_COMPOSITE);
    if (r) { fprintf(stderr, "setup: %s (%s)\n", gvusb2_strerror(r),
                     gvusb2_last_error(ctx)); gvusb2_close(ctx); return 1; }
    gvusb2_get_format(ctx, &vf);
    g_w = vf.width;
    g_h = vf.height;
    g_len = (size_t)g_w * g_h * 2;
    g_last = calloc(1, g_len);
    r = gvusb2_start_streaming(ctx, frame_cb, NULL);
    if (r) { fprintf(stderr, "stream: %s (%s)\n", gvusb2_strerror(r),
                     gvusb2_last_error(ctx)); gvusb2_close(ctx); return 1; }
    fprintf(stderr, "PAL %dx%d @ %s fps (%s)\n", g_w, g_h, vf.rate_label,
            vf.scan_label);

    for (i = first; i < argc && !g_stop; i++, phase++) {
        char spec[512], *colon, *save = NULL, *tok;
        int secs;
        double bpf;
        char yuv[256], png[256], cmd[1024];

        snprintf(spec, sizeof spec, "%s", argv[i]);
        colon = strchr(spec, ':');
        if (colon) *colon++ = 0;
        secs = atoi(spec) < 1 ? 1 : atoi(spec);

        fprintf(stderr, "\n== phase %d (%ds): %s\n", phase, secs,
                colon ? colon : "baseline");
        if (colon) {
            for (tok = strtok_r(colon, ",", &save); tok;
                 tok = strtok_r(NULL, ",", &save)) {
                unsigned reg, val;
                if (sscanf(tok, "tw:%x=%x", &reg, &val) == 2) {
                    r = gvusb2_tw_reg_write_live(ctx, reg, val);
                    fprintf(stderr, "  tw[%02x]=%02x: %s\n", reg, val,
                            r ? gvusb2_last_error(ctx) : "ok");
                } else {
                    fprintf(stderr, "  bad spec '%s'\n", tok);
                }
            }
        }
        sleep(1);
        pthread_mutex_lock(&g_m);
        g_rows_sum = g_rows_n = g_rows_max = 0; g_rows_min = ~0ul;
        pthread_mutex_unlock(&g_m);
        gvusb2_get_stats(ctx, &s0);
        for (int t = 0; t < secs && !g_stop; t++)
            sleep(1);
        gvusb2_get_stats(ctx, &s1);
        dump_state(ctx);

        bpf = s1.frames > s0.frames
            ? (double)(s1.data_bytes - s0.data_bytes) /
              (double)(s1.frames - s0.frames) : 0.0;
        pthread_mutex_lock(&g_m);
        fprintf(stderr,
            "  fps=%.1f wire=%.0f B/frame => %.1f lines/frame "
            "| data rows min=%lu avg=%.1f max=%lu | desync=%llu ovf=%llu\n",
            (double)(s1.frames - s0.frames) / secs, bpf, bpf / (g_w * 2),
            g_rows_n ? g_rows_min : 0,
            g_rows_n ? (double)g_rows_sum / g_rows_n : 0.0, g_rows_max,
            (unsigned long long)(s1.desyncs - s0.desyncs),
            (unsigned long long)(s1.overflows - s0.overflows));

        snprintf(yuv, sizeof yuv, "%s-%d.yuv", prefix, phase);
        snprintf(png, sizeof png, "%s-%d.png", prefix, phase);
        FILE *f = fopen(yuv, "wb");
        if (f) { fwrite(g_last, 1, g_len, f); fclose(f); }
        pthread_mutex_unlock(&g_m);
        snprintf(cmd, sizeof cmd,
            "ffmpeg -nostdin -loglevel error -y -f rawvideo "
            "-pixel_format uyvy422 -video_size %dx%d -i '%s' "
            "-frames:v 1 '%s'", g_w, g_h, yuv, png);
        if (system(cmd) == 0)
            fprintf(stderr, "  snapshot: %s\n", png);
    }

    gvusb2_stop_streaming(ctx);
    gvusb2_close(ctx);
    return 0;
}
