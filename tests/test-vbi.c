/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Offline tests for the VBI output frame mode: the decoder / bridge
 * windows (defaults, their invariants, the GVUSB2_VBI_* overrides) and the
 * assembly of full-size 720x608 / 720x512 frames from 304 / 256-line
 * fields. No device or libusb I/O.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

static int failures;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        failures++; \
    } \
} while (0)

#ifdef _WIN32
static void set_env(const char *k, const char *v) { _putenv_s(k, v ? v : ""); }
#else
static void set_env(const char *k, const char *v)
{
    if (v)
        setenv(k, v, 1);
    else
        unsetenv(k);
}
#endif

/* ---------------------------------------------------------------- windows */

static void check_invariants(gvusb2_standard std, const gvusb2_window *w)
{
    const unsigned lines = std == GVUSB2_NTSC ? 256 : 304;
    const unsigned field = std == GVUSB2_NTSC ? 262 : 312;

    CHECK(w->vend - w->vstart == lines);          /* the frame's lines */
    CHECK(w->vactive + 1 >= w->vend);             /* the bridge's ceiling */
    CHECK(w->vdelay + w->vactive <= field);       /* data sheet constraint */
    CHECK(w->vdelay < 1024 && w->vactive < 1024); /* 10-bit registers */
}

static void test_window_defaults(void)
{
    gvusb2_window w;

    printf("test_window_defaults\n");
    set_env("GVUSB2_VBI_PAL", NULL);
    set_env("GVUSB2_VBI_NTSC", NULL);

    CHECK(gvusb2_vbi_window(GVUSB2_PAL, &w) == 0);
    CHECK(w.vdelay == 7 && w.vactive == 305 && w.vstart == 2 && w.vend == 306);
    check_invariants(GVUSB2_PAL, &w);
    /* same bottom edge as the BT.656 window (VDELAY 24 + VACTIVE 288) */
    CHECK(w.vdelay + w.vactive == 24 + 288);
    /* first delivered line: active line L = vstart is line VDELAY - 2 + L */
    CHECK(w.vdelay - 2 + w.vstart == 7);
    CHECK(w.vdelay - 2 + (w.vend - 1) == 310);

    CHECK(gvusb2_vbi_window(GVUSB2_NTSC, &w) == 0);
    CHECK(w.vdelay == 4 && w.vactive == 258 && w.vstart == 2 && w.vend == 258);
    check_invariants(GVUSB2_NTSC, &w);
    CHECK(w.vdelay + w.vactive == 18 + 244);
    /* 525 lines: active line L is line VDELAY + 1 + L */
    CHECK(w.vdelay + 1 + w.vstart == 7);
    CHECK(w.vdelay + 1 + (w.vend - 1) == 262);
    /* NTSC656: field 2 has vactive - 1 lines, still holding the window */
    CHECK(w.vactive - 1 + 1 >= w.vend);
}

static void test_window_override(void)
{
    gvusb2_window w;

    printf("test_window_override\n");
    set_env("GVUSB2_VBI_PAL", "8,304,1,305");
    CHECK(gvusb2_vbi_window(GVUSB2_PAL, &w) == 1);
    CHECK(w.vdelay == 8 && w.vactive == 304 && w.vstart == 1 && w.vend == 305);

    set_env("GVUSB2_VBI_PAL", "0x7,0x131,0x2,0x132");      /* hex */
    CHECK(gvusb2_vbi_window(GVUSB2_PAL, &w) == 1);
    CHECK(w.vactive == 305 && w.vend == 306);

    /* refused: the default comes back */
    set_env("GVUSB2_VBI_PAL", "7,305,2");                  /* 3 numbers */
    CHECK(gvusb2_vbi_window(GVUSB2_PAL, &w) == 0 && w.vactive == 305);
    set_env("GVUSB2_VBI_PAL", "7,305,2,306,1");            /* 5 numbers */
    CHECK(gvusb2_vbi_window(GVUSB2_PAL, &w) == 0);
    set_env("GVUSB2_VBI_PAL", "7,288,2,306");              /* past VACTIVE */
    CHECK(gvusb2_vbi_window(GVUSB2_PAL, &w) == 0 && w.vactive == 305);
    set_env("GVUSB2_VBI_PAL", "7,305,2,320");              /* > 304 lines */
    CHECK(gvusb2_vbi_window(GVUSB2_PAL, &w) == 0);
    set_env("GVUSB2_VBI_PAL", "30,305,2,306");             /* past the field */
    CHECK(gvusb2_vbi_window(GVUSB2_PAL, &w) == 0);
    set_env("GVUSB2_VBI_PAL", "7,305,306,306");            /* empty */
    CHECK(gvusb2_vbi_window(GVUSB2_PAL, &w) == 0);
    set_env("GVUSB2_VBI_PAL", "7,1100,2,306");             /* past 10 bits */
    CHECK(gvusb2_vbi_window(GVUSB2_PAL, &w) == 0);
    /* a PAL override does not touch NTSC */
    set_env("GVUSB2_VBI_PAL", "8,304,1,305");
    CHECK(gvusb2_vbi_window(GVUSB2_NTSC, &w) == 0 && w.vactive == 258);
    set_env("GVUSB2_VBI_NTSC", "5,257,2,258");
    CHECK(gvusb2_vbi_window(GVUSB2_NTSC, &w) == 1 && w.vdelay == 5);
    set_env("GVUSB2_VBI_PAL", NULL);
    set_env("GVUSB2_VBI_NTSC", NULL);
}

/* the mode switch before setup only records the choice */
static void test_set_vbi_before_setup(void)
{
    gvusb2_ctx *c = calloc(1, sizeof(*c));

    printf("test_set_vbi_before_setup\n");
    pthread_mutex_init(&c->lock, NULL);
    CHECK(gvusb2_get_vbi(c) == 0);
    CHECK(gvusb2_set_vbi(c, 5) == GVUSB2_OK);     /* any true value */
    CHECK(gvusb2_get_vbi(c) == 1);
    CHECK(c->fmt.width == 0);                     /* nothing programmed */
    c->streaming = 1;
    CHECK(gvusb2_set_vbi(c, 0) == GVUSB2_ERR_BUSY);
    CHECK(gvusb2_get_vbi(c) == 1);
    c->streaming = 0;
    CHECK(gvusb2_set_vbi(c, 0) == GVUSB2_OK && gvusb2_get_vbi(c) == 0);
    pthread_mutex_destroy(&c->lock);
    free(c);
}

/* ---------------------------------------------------------------- frames */

#define W   720
#define BPL (W * 2)

static gvusb2_ctx *mk_ctx(int height)
{
    gvusb2_ctx *c = calloc(1, sizeof(*c));

    pthread_mutex_init(&c->lock, NULL);
    pthread_mutex_init(&c->i2c_lock, NULL);
    pthread_cond_init(&c->cond, NULL);
    c->fmt.width = W;
    c->fmt.height = height;
    if (gvusb2_bufs_alloc(c, (size_t)BPL * (size_t)height)) {
        fprintf(stderr, "alloc failed\n");
        exit(2);
    }
    gvusb2_asm_reset(c);
    return c;
}

static void rm_ctx(gvusb2_ctx *c)
{
    gvusb2_worker_stop(c);
    gvusb2_bufs_free(c);
    pthread_cond_destroy(&c->cond);
    pthread_mutex_destroy(&c->i2c_lock);
    pthread_mutex_destroy(&c->lock);
    free(c);
}

static void status(gvusb2_ctx *c, uint8_t flags)
{
    uint8_t p[4] = { (uint8_t)(0x80 | flags), 0, 0, 0 };
    gvusb2_asm_packet(c, p, 4);
}

/* one field of 'lines' lines in device-sized packets (3068 payload bytes,
 * so lines split across packets as on the wire); line n of field f is
 * filled with (f << 7 | n & 0x7f) and its first two bytes carry n */
static void field(gvusb2_ctx *c, int f, int lines)
{
    static uint8_t wire[4 + 3068];
    size_t total = (size_t)lines * BPL, sent = 0;

    while (sent < total) {
        size_t n = total - sent < 3068 ? total - sent : 3068;
        size_t i;

        wire[0] = 0x00;
        wire[1] = (uint8_t)c->counter;
        wire[2] = wire[3] = 0;
        for (i = 0; i < n; i++) {
            size_t at = sent + i;
            int line = (int)(at / BPL), col = (int)(at % BPL);
            uint8_t v = (uint8_t)((f << 7) | (line & 0x7f));

            if (col == 0) v = (uint8_t)(line >> 8);
            if (col == 1) v = (uint8_t)(line & 0xff);
            wire[4 + i] = v;
        }
        gvusb2_asm_packet(c, wire, (int)(4 + n));
        sent += n;
    }
}

struct grab {
    uint8_t *frame;
    size_t len;
    int n;
};

static void grab_cb(uint8_t *frame, size_t len, void *user)
{
    struct grab *g = (struct grab *)user;

    if (!g->frame)
        g->frame = malloc(len);
    memcpy(g->frame, frame, len);
    g->len = len;
    g->n++;
}

static void wait_frames(struct grab *g, int n)
{
    int i;

    for (i = 0; i < 2000 && g->n < n; i++)
        gvusb2_sleep_us(1000);
}

/* a whole frame of 'lines'-line fields into a buffer of 'height' rows */
static void assemble(int height, int lines, int *overflows, struct grab *g)
{
    gvusb2_ctx *c = mk_ctx(height);
    gvusb2_stats st;

    c->cb = grab_cb;
    c->cb_user = g;
    CHECK(gvusb2_worker_start(c) == GVUSB2_OK);
    status(c, 0x40);              /* frame end: a frame begins */
    field(c, 0, lines);
    status(c, 0x00);              /* second field */
    field(c, 1, lines);
    status(c, 0x40);              /* frame end: deliver */
    wait_frames(g, 1);
    gvusb2_stats_flush(c);
    gvusb2_get_stats(c, &st);
    *overflows = (int)st.overflows;
    rm_ctx(c);
}

static void check_rows(const struct grab *g, int rows)
{
    int r, bad = 0;

    for (r = 0; r < rows && g->frame; r++) {
        const uint8_t *row = g->frame + (size_t)r * BPL;
        const int f = r & 1, line = r >> 1;
        const uint8_t v = (uint8_t)((f << 7) | (line & 0x7f));

        /* rows weave: even rows field 1, odd rows field 2, in line order */
        if (row[0] != (uint8_t)(line >> 8) || row[1] != (uint8_t)(line & 0xff) ||
            row[2] != v || row[BPL - 1] != v)
            bad++;
    }
    CHECK(bad == 0);
}

static void test_frame_pal_608(void)
{
    struct grab g = { 0 };
    int ovf = -1;

    printf("test_frame_pal_608\n");
    assemble(608, 304, &ovf, &g);
    CHECK(g.n == 1);
    CHECK(g.len == (size_t)BPL * 608);
    CHECK(ovf == 0);
    check_rows(&g, 608);
    free(g.frame);
}

static void test_frame_ntsc_512(void)
{
    struct grab g = { 0 };
    int ovf = -1;

    printf("test_frame_ntsc_512\n");
    assemble(512, 256, &ovf, &g);
    CHECK(g.n == 1);
    CHECK(g.len == (size_t)BPL * 512);
    CHECK(ovf == 0);
    check_rows(&g, 512);
    free(g.frame);
}

/* VBI-length fields into a plain-size buffer: the rows that do not fit
 * are dropped (overflow), the frame is still delivered whole */
static void test_frame_vbi_fields_plain_buffer(void)
{
    struct grab g = { 0 };
    int ovf = -1;

    printf("test_frame_vbi_fields_plain_buffer\n");
    assemble(576, 304, &ovf, &g);
    CHECK(g.n == 1);
    CHECK(ovf > 0);
    check_rows(&g, 574);          /* rows before the last line pair */
    free(g.frame);
}

/* the plain PAL window (287 lines) into a VBI-size buffer: the rows the
 * device did not send stay black */
static void test_frame_short_fields_black_tail(void)
{
    struct grab g = { 0 };
    int ovf = -1;
    size_t i, nonblack = 0;

    printf("test_frame_short_fields_black_tail\n");
    {
        gvusb2_ctx *c = mk_ctx(608);
        int b;

        for (b = 0; b < GVUSB2_NBUF; b++)
            gvusb2_fill_black(c->fbuf[b], c->frame_len);
        c->cb = grab_cb;
        c->cb_user = &g;
        CHECK(gvusb2_worker_start(c) == GVUSB2_OK);
        status(c, 0x40);
        field(c, 0, 302);
        status(c, 0x00);
        field(c, 1, 302);
        status(c, 0x40);
        wait_frames(&g, 1);
        gvusb2_stats_flush(c);
        {
            gvusb2_stats st;
            gvusb2_get_stats(c, &st);
            ovf = (int)st.overflows;
        }
        rm_ctx(c);
    }
    CHECK(g.n == 1 && ovf == 0);
    check_rows(&g, 604);
    for (i = (size_t)BPL * 604; g.frame && i < g.len; i += 2)
        if (g.frame[i] != 0x80 || g.frame[i + 1] != 0x10)
            nonblack++;
    CHECK(nonblack == 0);
    free(g.frame);
}

int main(void)
{
    test_window_defaults();
    test_window_override();
    test_set_vbi_before_setup();
    test_frame_pal_608();
    test_frame_ntsc_512();
    test_frame_vbi_fields_plain_buffer();
    test_frame_short_fields_black_tail();
    if (failures) {
        fprintf(stderr, "test-vbi: %d failure(s)\n", failures);
        return 1;
    }
    printf("test-vbi: all passed\n");
    return 0;
}
