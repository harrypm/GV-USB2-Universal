/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * gvusb2-vbi-probe - checks the VBI output frame mode on a stick, in one
 * run, with a source connected (anything with sync; best one that carries
 * VBI content: VITC, closed captions, teletext, WSS, VPS):
 *
 *  1. plain mode: frames/s and lines per field (PAL 287, NTSC 240)
 *  2. VBI mode, default window: frames/s and lines per field (PAL 304,
 *     NTSC 256), the luma of the 32 VBI rows line by line, and where the
 *     plain picture sits in the VBI frame
 *  3. when 2 delivers no frames: two variants (bridge window from line 1;
 *     SDT ATREG set, so the decoder has one VACTIVE) and a sweep of the
 *     bridge window's end under the VBI decoder window, which shows where
 *     delivery stops - at the decoder's VACTIVE + 1 if the theory in
 *     libgvusb2/tw9910.c holds, at 0x0121 if the bridge has a limit of
 *     its own
 *
 * One frame of each mode goes to -o DIR as raw UYVY and a luma PGM.
 * Exit status 0 when the VBI frame mode delivers whole frames at the
 * full rate, 1 when not, 2 when the stick cannot be used.
 */
#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "../libgvusb2/gvusb2.h"
#include "tool-common.h"

#define PROG "gvusb2-vbi-probe"

static void sleep_ms(unsigned ms)
{
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) == -1)
        ;
#endif
}

static double now_s(void)
{
#ifdef _WIN32
    return (double)GetTickCount64() / 1000.0;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
#endif
}

static void set_env(const char *k, const char *v)
{
#ifdef _WIN32
    _putenv_s(k, v ? v : "");
#else
    if (v)
        setenv(k, v, 1);
    else
        unsetenv(k);
#endif
}

static int make_dir(const char *d)
{
#ifdef _WIN32
    return _mkdir(d) == 0 || errno == EEXIST ? 0 : -1;
#else
    return mkdir(d, 0755) == 0 || errno == EEXIST ? 0 : -1;
#endif
}

/* ------------------------------------------------------------- capture */

struct grab {
    pthread_mutex_t lock;
    uint8_t *buf;
    size_t len;
    uint64_t n;
};

static void grab_cb(const gvusb2_frame *f, void *user)
{
    struct grab *g = (struct grab *)user;

    pthread_mutex_lock(&g->lock);
    if (g->len != f->len) {
        free(g->buf);
        g->buf = malloc(f->len);
        g->len = g->buf ? f->len : 0;
    }
    if (g->buf)
        memcpy(g->buf, f->data, f->len);
    g->n++;
    pthread_mutex_unlock(&g->lock);
}

struct result {
    int started;            /* streaming started */
    double fps;             /* frames per second after the warm-up */
    double lines;           /* average lines per field on the wire */
    double nominal;         /* the standard's frame rate */
    uint64_t frames, partial, overflows;
    gvusb2_format fmt;
    uint8_t *frame;         /* the last frame (malloc), or NULL */
    size_t len;
};

static void result_free(struct result *r)
{
    free(r->frame);
    memset(r, 0, sizeof(*r));
}

/* stream 'seconds' after a 0.5 s warm-up; measure the rate and the lines
 * per field from the device's own counters */
static int run(gvusb2_ctx *ctx, double seconds, struct result *res)
{
    struct grab g;
    gvusb2_stats a, b;
    double t0, t1;
    int r;

    memset(res, 0, sizeof(*res));
    memset(&g, 0, sizeof(g));
    pthread_mutex_init(&g.lock, NULL);
    gvusb2_get_format(ctx, &res->fmt);
    res->nominal = (double)res->fmt.fps_num / (double)res->fmt.fps_den;

    r = gvusb2_start_streaming_ex(ctx, grab_cb, &g);
    if (r) {
        fprintf(stderr, PROG ": stream start failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        pthread_mutex_destroy(&g.lock);
        return r;
    }
    res->started = 1;
    sleep_ms(500);
    gvusb2_get_stats(ctx, &a);
    t0 = now_s();
    sleep_ms((unsigned)(seconds * 1000.0));
    gvusb2_get_stats(ctx, &b);
    t1 = now_s();
    gvusb2_stop_streaming(ctx);

    res->frames = b.frames;
    res->partial = b.partial;
    res->overflows = b.overflows;
    res->fps = (double)(b.frames - a.frames) / (t1 - t0);
    if (b.status_pkts > a.status_pkts)
        res->lines = (double)(b.data_bytes - a.data_bytes) /
                     (double)(b.status_pkts - a.status_pkts) /
                     (double)(res->fmt.width * 2);
    pthread_mutex_lock(&g.lock);
    if (g.n && g.buf) {
        res->frame = g.buf;
        res->len = g.len;
        g.buf = NULL;
    }
    pthread_mutex_unlock(&g.lock);
    free(g.buf);
    pthread_mutex_destroy(&g.lock);
    return 0;
}

static int rate_ok(const struct result *r)
{
    return r->frames > 0 && fabs(r->fps - r->nominal) <= r->nominal * 0.05;
}

static void print_result(const char *what, const struct result *r)
{
    printf("  %-34s %dx%d  %6.2f fps (of %.2f)  %6.1f lines/field  "
           "frames %llu  partial %llu  overflows %llu\n",
           what, r->fmt.width, r->fmt.height, r->fps, r->nominal, r->lines,
           (unsigned long long)r->frames, (unsigned long long)r->partial,
           (unsigned long long)r->overflows);
}

/* ------------------------------------------------------------- files */

static void save(const char *dir, const char *name, const struct result *r)
{
    char path[1024];
    FILE *f;
    int x, y;

    if (!r->frame)
        return;
    snprintf(path, sizeof(path), "%s/%s.uyvy", dir, name);
    f = fopen(path, "wb");
    if (f) {
        fwrite(r->frame, 1, r->len, f);
        fclose(f);
    }
    snprintf(path, sizeof(path), "%s/%s-luma.pgm", dir, name);
    f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P5\n%d %d\n255\n", r->fmt.width, r->fmt.height);
    for (y = 0; y < r->fmt.height; y++)
        for (x = 0; x < r->fmt.width; x++)
            fputc(r->frame[((size_t)y * r->fmt.width + x) * 2 + 1], f);
    fclose(f);
    printf("  wrote %s/%s.uyvy and %s-luma.pgm\n", dir, name, name);
}

/* ------------------------------------------------------------- analysis */

/* the luma of one row: mean, spread, min/max (16 px margins left out) */
static void row_luma(const uint8_t *frame, int width, int row,
                     double *mean, double *sd, int *lo, int *hi)
{
    const uint8_t *p = frame + (size_t)row * width * 2;
    double s = 0, s2 = 0;
    int x, n = 0;

    *lo = 255;
    *hi = 0;
    for (x = 16; x < width - 16; x++) {
        int y = p[x * 2 + 1];
        s += y;
        s2 += (double)y * y;
        if (y < *lo) *lo = y;
        if (y > *hi) *hi = y;
        n++;
    }
    *mean = s / n;
    *sd = sqrt(s2 / n - *mean * *mean > 0 ? s2 / n - *mean * *mean : 0);
}

static void vbi_rows_report(const struct result *r, gvusb2_standard std)
{
    int row, data = 0;

    if (!r->frame || !r->fmt.vbi_rows)
        return;
    printf("\n  The %d VBI rows (line numbers from the data sheet; a source "
           "with known\n  VBI content tells whether they hold: e.g. closed "
           "captions on line 21,\n  VITC on 19/21 (PAL) or 14/16 (NTSC), "
           "WSS on 23 = row 32):\n\n", r->fmt.vbi_rows);
    printf("    row  line   mean   min  max  spread  looks like\n");
    for (row = 0; row < r->fmt.vbi_rows; row++) {
        const int f2 = row & 1;
        const int line = (f2 ? (std == GVUSB2_PAL ? 320 : 270) : 7) + row / 2;
        double mean, sd;
        int lo, hi;
        const char *kind;

        row_luma(r->frame, r->fmt.width, row, &mean, &sd, &lo, &hi);
        if (hi - lo >= 64 && sd >= 12) {
            kind = "data (pulses)";
            data++;
        } else if (hi - lo >= 24) {
            kind = "some structure";
        } else {
            kind = "flat";
        }
        printf("    %3d  %4d  %5.1f  %4d %4d  %6.1f  %s\n", row, line, mean,
               lo, hi, sd, kind);
    }
    printf("\n  %d of %d VBI rows look like data.\n", data, r->fmt.vbi_rows);
}

/*
 * Where the plain picture sits in the VBI frame: the row offset k (even:
 * the same field) for which plain row y matches VBI row y + k best. The
 * data sheet's line numbers give PAL 34 (plain row 0 = line 24) and NTSC
 * 30 (plain row 0 = line 22). Needs a still source with vertical detail;
 * colour bars alone cannot tell.
 */
static void alignment_report(const struct result *plain,
                             const struct result *vbi, gvusb2_standard std)
{
    const int expect = std == GVUSB2_PAL ? 34 : 30;
    const int w = plain->fmt.width;
    double best = 1e9, second = 1e9;
    int k, bestk = -1;

    if (!plain->frame || !vbi->frame)
        return;
    for (k = 20; k <= 44; k += 2) {
        double sum = 0;
        long n = 0;
        int y, x;

        for (y = 0; y + 2 < plain->fmt.height && y + k < vbi->fmt.height; y++) {
            const uint8_t *a = plain->frame + (size_t)y * w * 2;
            const uint8_t *b = vbi->frame + (size_t)(y + k) * w * 2;
            for (x = 16; x < w - 16; x += 4) {
                sum += abs((int)a[x * 2 + 1] - (int)b[x * 2 + 1]);
                n++;
            }
        }
        sum /= n ? n : 1;
        if (sum < best) {
            second = best;
            best = sum;
            bestk = k;
        } else if (sum < second) {
            second = sum;
        }
    }
    printf("\n  Picture position: plain row 0 = VBI row %d (mean luma "
           "difference %.1f, next best %.1f;\n  the data sheet's line "
           "numbers give %d)", bestk, best, second, expect);
    if (second - best < 1.0)
        printf(" - not conclusive: the source has too little vertical detail "
               "or moved between the two captures\n");
    else if (bestk == expect)
        printf(" - matches\n");
    else
        printf(" - DIFFERS by %d line(s): adjust vdelay by %d "
               "(GVUSB2_VBI_%s)\n", (bestk - expect) / 2,
               (bestk - expect) / 2, std == GVUSB2_PAL ? "PAL" : "NTSC");
}

static void reg_report(gvusb2_ctx *ctx)
{
    uint8_t crop = 0, vd = 0, va = 0, sdt = 0, b12 = 0, b16 = 0, b17 = 0;

    gvusb2_tw_reg_read(ctx, 0x07, &crop);
    gvusb2_tw_reg_read(ctx, 0x08, &vd);
    gvusb2_tw_reg_read(ctx, 0x09, &va);
    gvusb2_tw_reg_read(ctx, 0x1c, &sdt);
    gvusb2_bridge_reg_read(ctx, 0x0112, &b12);
    gvusb2_bridge_reg_read(ctx, 0x0116, &b16);
    gvusb2_bridge_reg_read(ctx, 0x0117, &b17);
    printf("  registers: TW9910 CROP_HI 0x%02x VDELAY %u VACTIVE %u SDT 0x%02x "
           "(read through the auto-selected copy); bridge V %u..%u\n",
           crop, ((crop & 0xc0u) << 2) | vd, ((crop & 0x30u) << 4) | va, sdt,
           b12, ((unsigned)b17 << 8) | b16);
}

/* ------------------------------------------------------------- main */

static void usage(FILE *f)
{
    fprintf(f,
"Usage: " PROG " [options]\n"
"\n"
"Check the VBI output frame mode (720x608 PAL / 720x512 NTSC) on the\n"
"GV-USB2, with a source connected. Takes the stick for about 10-40 s.\n"
"\n"
"  -s, --standard auto|pal|ntsc   (default auto: detect the source)\n"
"  -i, --input composite|svideo   (default composite)\n"
"  -t, --seconds S                measuring time per run (default 2)\n"
"  -o, --output DIR               frames are written here (default vbi-probe)\n"
"  --no-sweep                     no variants / sweep when VBI fails\n"
"  -h, --help\n"
"\n"
"Linux: unload the kernel driver first (sudo modprobe -r gvusb2).\n");
}

int main(int argc, char **argv)
{
    static const struct option opts[] = {
        { "standard", required_argument, NULL, 's' },
        { "input",    required_argument, NULL, 'i' },
        { "seconds",  required_argument, NULL, 't' },
        { "output",   required_argument, NULL, 'o' },
        { "no-sweep", no_argument,       NULL,  1  },
        { "help",     no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };
    gvusb2_standard std = GVUSB2_PAL;
    gvusb2_input input = GVUSB2_COMPOSITE;
    int auto_std = 1, sweep = 1, opt, r, ok;
    double seconds = 2.0;
    const char *dir = "vbi-probe";
    gvusb2_ctx *ctx = NULL;
    struct result plain, vbi;
    gvusb2_window w;
    const char *envname;

    while ((opt = getopt_long(argc, argv, "s:i:t:o:h", opts, NULL)) != -1) {
        switch (opt) {
        case 's':
            auto_std = !strcmp(optarg, "auto");
            if (!strcmp(optarg, "pal")) std = GVUSB2_PAL;
            else if (!strcmp(optarg, "ntsc")) std = GVUSB2_NTSC;
            else if (!auto_std) { usage(stderr); return 2; }
            break;
        case 'i':
            if (!strcmp(optarg, "svideo")) input = GVUSB2_SVIDEO;
            else if (strcmp(optarg, "composite")) { usage(stderr); return 2; }
            break;
        case 't': seconds = atof(optarg); if (seconds < 0.5) seconds = 0.5; break;
        case 'o': dir = optarg; break;
        case 1: sweep = 0; break;
        case 'h': usage(stdout); return 0;
        default: usage(stderr); return 2;
        }
    }
    if (make_dir(dir)) {
        perror(dir);
        return 2;
    }

    r = gvusb2_open(&ctx);
    if (r) {
        fprintf(stderr, PROG ": open failed: %s\n", gvusb2_strerror(r));
        return 2;
    }
    r = gvusb2_setup(ctx, std, input);
    if (r || (auto_std && auto_standard(PROG, ctx, &std) < 0)) {
        fprintf(stderr, PROG ": setup failed: %s (%s)\n", gvusb2_strerror(r),
                gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 2;
    }
    warn_signal(PROG, ctx, std);
    envname = std == GVUSB2_PAL ? "GVUSB2_VBI_PAL" : "GVUSB2_VBI_NTSC";

    printf("\n%s, %s input\n\n", std_name(std),
           input == GVUSB2_SVIDEO ? "S-Video" : "composite");

    /* 1. plain */
    run(ctx, seconds, &plain);
    print_result("plain mode", &plain);
    save(dir, "plain", &plain);

    /* 2. VBI, default window */
    set_env(envname, NULL);
    gvusb2_vbi_window(std, &w);
    r = gvusb2_set_vbi(ctx, 1);
    if (r) {
        fprintf(stderr, PROG ": VBI mode failed: %s (%s)\n", gvusb2_strerror(r),
                gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 2;
    }
    printf("\n  VBI window: vdelay %u vactive %u, bridge %u..%u\n", w.vdelay,
           w.vactive, w.vstart, w.vend);
    reg_report(ctx);
    run(ctx, seconds, &vbi);
    print_result("VBI mode (default window)", &vbi);
    save(dir, "vbi", &vbi);
    /* lines per field is an estimate (data bytes / status packets), not a
     * count: on a stick (2026-12-29) PAL gave 302.8 against 304 with every
     * frame whole (the bottom rows match the plain frame's, VITC on every
     * frame) and NTSC 256.4 against 256. Two lines of slack. */
    ok = rate_ok(&vbi) &&
         fabs(vbi.lines - (double)(w.vend - w.vstart)) <= 2.0;

    if (vbi.frames) {
        vbi_rows_report(&vbi, std);
        alignment_report(&plain, &vbi, std);
    }

    /* 3. variants and sweep */
    if (!vbi.frames && sweep) {
        char val[64];
        struct result v;
        uint8_t sdt = 0;
        unsigned vend, last_ok = 0, plain_end = std == GVUSB2_PAL ? 0x121 : 0xf2;

        printf("\n  No VBI frames: variants\n");
        snprintf(val, sizeof(val), "%u,%u,1,%u", w.vdelay + 1, w.vactive - 1,
                 w.vend - 1);
        set_env(envname, val);
        gvusb2_set_standard(ctx, std);
        run(ctx, seconds, &v);
        printf("  (%s=%s)\n", envname, val);
        print_result("bridge from line 1", &v);
        result_free(&v);

        set_env(envname, NULL);
        if (!gvusb2_tw_reg_read(ctx, 0x1c, &sdt)) {
            gvusb2_tw_reg_write(ctx, 0x1c, (unsigned)(sdt | 0x08));
            gvusb2_set_standard(ctx, std);
            run(ctx, seconds, &v);
            print_result("SDT ATREG set (one VACTIVE)", &v);
            result_free(&v);
            gvusb2_tw_reg_write(ctx, 0x1c, (unsigned)(sdt & 0x0f));
        }

        printf("\n  Sweep of the bridge window end under the VBI decoder window "
               "(vdelay %u, vactive %u):\n", w.vdelay, w.vactive);
        for (vend = plain_end; vend <= w.vend; vend += 4) {
            snprintf(val, sizeof(val), "%u,%u,%u,%u", w.vdelay, w.vactive,
                     w.vstart, vend);
            set_env(envname, val);
            gvusb2_set_standard(ctx, std);
            run(ctx, 1.0, &v);
            printf("    end 0x%04x: %6.2f fps %6.1f lines/field\n", vend, v.fps,
                   v.lines);
            if (v.frames)
                last_ok = vend;
            result_free(&v);
            if (vend < w.vend && vend + 4 > w.vend)
                vend = w.vend - 4;
        }
        set_env(envname, NULL);
        printf("\n  Delivery up to bridge end 0x%04x. ", last_ok);
        if (last_ok <= 0x121 && std == GVUSB2_PAL)
            printf("The ceiling did NOT move with VACTIVE: the bridge has a "
                   "limit of its own\n  (or the VACTIVE write missed the copy "
                   "in use - compare the ATREG run above).\n");
        else
            printf("\n");
    }

    printf("\n%s: VBI output frame mode %s\n", PROG,
           ok ? "WORKS (whole frames at the full rate, the window's lines)"
              : "does NOT work as set - see above");
    result_free(&plain);
    result_free(&vbi);
    gvusb2_close(ctx);
    (void)std_changed;            /* tool-common.h helpers this tool */
    (void)stream_dead;            /* does not need */
    return ok ? 0 : 1;
}
