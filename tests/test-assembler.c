/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * Offline tests for the frame assembler (assemble.c) and the delivery
 * worker (deliver.c), driven with synthetic isochronous packets — no
 * device or libusb I/O needed.
 *
 * Geometry is shrunk to 4x4 pixels (8 bytes/line, 32 bytes/frame) so
 * expected buffers can be written out by hand.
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

#define W   4
#define H   4
#define BPL (W * 2)
#define LEN (BPL * H)

static gvusb2_ctx *mk_ctx(void)
{
    gvusb2_ctx *c = calloc(1, sizeof(*c));

    pthread_mutex_init(&c->lock, NULL);
    pthread_mutex_init(&c->i2c_lock, NULL);
    pthread_cond_init(&c->cond, NULL);
    c->fmt.width = W;
    c->fmt.height = H;
    if (gvusb2_bufs_alloc(c, LEN)) {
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

/* data packet with the expected counter, 'n' payload bytes of 'v' */
static void data(gvusb2_ctx *c, uint8_t v, int n)
{
    uint8_t p[4 + 64];

    p[0] = 0x00;
    p[1] = (uint8_t)c->counter;
    p[2] = p[3] = 0;
    memset(p + 4, v, (size_t)n);
    gvusb2_asm_packet(c, p, 4 + n);
}

static void stats(gvusb2_ctx *c, gvusb2_stats *st)
{
    gvusb2_stats_flush(c);
    gvusb2_get_stats(c, st);
}

static const uint8_t *ready_buf(gvusb2_ctx *c)
{
    return c->ready_pending ? c->fbuf[c->ready_idx] : NULL;
}

static int row_is(const uint8_t *f, int row, uint8_t v)
{
    int i;

    for (i = 0; i < BPL; i++)
        if (f[row * BPL + i] != v)
            return 0;
    return 1;
}

/* the normal path: activate, field 0, field 1, odd status -> frame */
static void test_weave(void)
{
    gvusb2_ctx *c = mk_ctx();
    const uint8_t *f;
    gvusb2_stats st;

    fprintf(stderr, "test_weave\n");
    status(c, 0x40);                  /* a frame end: the next one starts */
    data(c, 'A', BPL);                /* field 0 -> row 0 */
    data(c, 'B', BPL);                /*         -> row 2 */
    status(c, 0x00);                  /* even: second field at row 1 */
    data(c, 'C', BPL);                /* field 1 -> row 1 */
    data(c, 'D', BPL);                /*         -> row 3 */
    status(c, 0x40);                  /* odd: frame complete */

    f = ready_buf(c);
    CHECK(f != NULL);
    if (f) {
        CHECK(row_is(f, 0, 'A'));
        CHECK(row_is(f, 1, 'C'));
        CHECK(row_is(f, 2, 'B'));
        CHECK(row_is(f, 3, 'D'));
    }
    CHECK(c->frame != f);             /* assembler moved to a new buffer */
    CHECK(c->fseq[c->ready_idx] == 0);   /* first frame period */
    stats(c, &st);
    CHECK(st.frames == 1);
    CHECK(st.partial == 0);
    CHECK(st.desyncs == 0);
    CHECK(st.overflows == 0);
    CHECK(st.status_pkts == 3);
    CHECK(st.data_bytes == 4 * BPL);
    rm_ctx(c);
}

/* data before a frame start is counted but not stored; only a frame-end
 * marker starts a frame (a second-field marker does not) */
static void test_idle_until_status(void)
{
    gvusb2_ctx *c = mk_ctx();
    gvusb2_stats st;

    fprintf(stderr, "test_idle_until_status\n");
    data(c, 'X', BPL);
    CHECK(c->f_active == 0);
    CHECK(c->f_pos == 0);
    status(c, 0x00);                  /* mid-frame: keep waiting */
    CHECK(c->f_active == 0);
    status(c, 0x40);                  /* frame end: start */
    CHECK(c->f_active == 1);
    stats(c, &st);
    CHECK(st.data_bytes == BPL);
    CHECK(st.frames == 0);
    rm_ctx(c);
}

/* a frame with only one field is dropped, counted, and its period still
 * advances the sequence; the next whole frame is delivered */
static void test_partial_dropped(void)
{
    gvusb2_ctx *c = mk_ctx();
    const uint8_t *f;
    gvusb2_stats st;

    fprintf(stderr, "test_partial_dropped\n");
    status(c, 0x40);                  /* start */
    data(c, 'P', BPL);                /* field 0 only ... */
    status(c, 0x40);                  /* ... then a frame end: drop */
    stats(c, &st);
    CHECK(st.frames == 0);
    CHECK(st.partial == 1);
    CHECK(c->ready_pending == 0);

    status(c, 0x00);                  /* second field only ... */
    data(c, 'Q', BPL);
    status(c, 0x40);                  /* ... drop as well */
    stats(c, &st);
    CHECK(st.partial == 2);

    data(c, 'A', BPL);                /* a whole frame */
    data(c, 'B', BPL);
    status(c, 0x00);
    data(c, 'C', BPL);
    data(c, 'D', BPL);
    status(c, 0x40);
    f = ready_buf(c);
    CHECK(f != NULL);
    if (f) {
        CHECK(row_is(f, 0, 'A'));
        CHECK(row_is(f, 1, 'C'));
        CHECK(row_is(f, 2, 'B'));
        CHECK(row_is(f, 3, 'D'));
    }
    CHECK(c->fseq[c->ready_idx] == 2);   /* two periods went before it */
    stats(c, &st);
    CHECK(st.frames == 1);
    rm_ctx(c);
}

/* safety net: a stream that never shows the expected markers still
 * starts after GVUSB2_RESYNC_MAX status packets, and still delivers
 * after GVUSB2_RESYNC_MAX frame ends without a whole frame */
static void test_resync_safety_net(void)
{
    gvusb2_ctx *c = mk_ctx();
    gvusb2_stats st;
    int i;

    fprintf(stderr, "test_resync_safety_net\n");
    for (i = 0; i < GVUSB2_RESYNC_MAX - 1; i++)
        status(c, 0x00);
    CHECK(c->f_active == 0);
    status(c, 0x00);                  /* the 8th: start anyway */
    CHECK(c->f_active == 1);

    for (i = 0; i < GVUSB2_RESYNC_MAX - 1; i++)
        status(c, 0x40);              /* empty frames: dropped */
    stats(c, &st);
    CHECK(st.partial == (uint64_t)(GVUSB2_RESYNC_MAX - 1));
    CHECK(st.frames == 0);
    status(c, 0x40);                  /* the 8th: deliver anyway */
    stats(c, &st);
    CHECK(st.frames == 1);
    rm_ctx(c);
}

/* a line split across packets is reassembled in place */
static void test_split_lines(void)
{
    gvusb2_ctx *c = mk_ctx();
    const uint8_t *f;

    fprintf(stderr, "test_split_lines\n");
    status(c, 0x40);
    data(c, 'A', 3);
    data(c, 'A', BPL - 3);            /* completes row 0 */
    data(c, 'B', BPL + 2);            /* row 2 + 2 bytes of row 4 (none) */
    status(c, 0x00);
    data(c, 'C', 2 * BPL);            /* rows 1 and 3 in one packet */
    status(c, 0x40);

    f = ready_buf(c);
    CHECK(f != NULL);
    if (f) {
        CHECK(row_is(f, 0, 'A'));
        CHECK(row_is(f, 1, 'C'));
        CHECK(row_is(f, 2, 'B'));
        CHECK(row_is(f, 3, 'C'));
    }
    rm_ctx(c);
}

/* two even statuses in a row also complete a frame (kernel logic) */
static void test_even_even_emits(void)
{
    gvusb2_ctx *c = mk_ctx();
    gvusb2_stats st;

    fprintf(stderr, "test_even_even_emits\n");
    status(c, 0x40);                  /* start */
    status(c, 0x00);                  /* -> field 1 */
    status(c, 0x00);                  /* field 1 already: emit */
    stats(c, &st);
    CHECK(st.frames == 1);
    CHECK(c->f_field == 0 && c->f_active == 1);
    rm_ctx(c);
}

/* too much data: overflow counted, no write past the buffer */
static void test_overflow(void)
{
    gvusb2_ctx *c = mk_ctx();
    gvusb2_stats st;
    int i;

    fprintf(stderr, "test_overflow\n");
    status(c, 0x40);
    for (i = 0; i < 8; i++)
        data(c, 'Z', BPL);            /* field 0 only has room for 2 */
    stats(c, &st);
    CHECK(st.overflows > 0);
    CHECK(c->f_pos <= (size_t)LEN);
    rm_ctx(c);
}

/* sequence counter: a gap is a desync; status packets advance it */
static void test_desync_and_short(void)
{
    gvusb2_ctx *c = mk_ctx();
    gvusb2_stats st;
    uint8_t p[8] = { 0x00, 0, 0, 0, 1, 2, 3, 4 };
    uint8_t tiny[3] = { 0x80, 0, 0 };

    fprintf(stderr, "test_desync_and_short\n");
    status(c, 0x00);                  /* counter 0 -> 1 */
    p[1] = 1;
    gvusb2_asm_packet(c, p, 8);       /* in sequence */
    p[1] = 5;
    gvusb2_asm_packet(c, p, 8);       /* expected 2: desync */
    gvusb2_asm_packet(c, tiny, 3);    /* < 4 bytes: ignored entirely */
    stats(c, &st);
    CHECK(st.desyncs == 1);
    CHECK(st.status_pkts == 1);
    CHECK(c->counter == 6);
    rm_ctx(c);
}

/* ---- delivery worker ---- */

struct slow_consumer {
    pthread_mutex_t m;
    pthread_cond_t  cv;
    int             entered;
    int             release;
    uint8_t         seen[8];
    int             nseen;
    const uint8_t  *asm_at_cb;   /* c->frame while in the callback */
    gvusb2_ctx     *c;
};

static void slow_cb(uint8_t *frame, size_t len, void *user)
{
    struct slow_consumer *s = user;

    (void)len;
    pthread_mutex_lock(&s->m);
    if (s->nseen < 8)
        s->seen[s->nseen++] = frame[0];
    s->entered++;
    s->asm_at_cb = s->c->frame;
    if (s->asm_at_cb == frame)
        s->seen[7] = 0xee;            /* aliasing marker: must not happen */
    pthread_cond_broadcast(&s->cv);
    while (!s->release)
        pthread_cond_wait(&s->cv, &s->m);
    pthread_mutex_unlock(&s->m);
}

static void wait_entered(struct slow_consumer *s, int n)
{
    pthread_mutex_lock(&s->m);
    while (s->entered < n)
        pthread_cond_wait(&s->cv, &s->m);
    pthread_mutex_unlock(&s->m);
}

static void emit_marked(gvusb2_ctx *c, uint8_t v)
{
    c->frame[0] = v;
    gvusb2_frame_ready(c);
}

/* a busy consumer costs frames (newest wins), never blocks the producer */
static void test_worker_drops_oldest(void)
{
    gvusb2_ctx *c = mk_ctx();
    struct slow_consumer s;
    gvusb2_stats st;

    fprintf(stderr, "test_worker_drops_oldest\n");
    memset(&s, 0, sizeof(s));
    pthread_mutex_init(&s.m, NULL);
    pthread_cond_init(&s.cv, NULL);
    s.c = c;
    c->cb = slow_cb;
    c->cb_user = &s;
    CHECK(gvusb2_worker_start(c) == GVUSB2_OK);

    emit_marked(c, 1);
    wait_entered(&s, 1);              /* consumer now stuck on frame 1 */
    emit_marked(c, 2);                /* parked in the ready slot */
    emit_marked(c, 3);                /* replaces 2 -> one drop */

    pthread_mutex_lock(&s.m);
    s.release = 1;
    pthread_cond_broadcast(&s.cv);
    pthread_mutex_unlock(&s.m);
    wait_entered(&s, 2);

    gvusb2_worker_stop(c);
    gvusb2_get_stats(c, &st);
    CHECK(s.nseen == 2);
    CHECK(s.seen[0] == 1);
    CHECK(s.seen[1] == 3);
    CHECK(s.seen[7] != 0xee);
    CHECK(st.cb_dropped == 1);

    pthread_cond_destroy(&s.cv);
    pthread_mutex_destroy(&s.m);
    rm_ctx(c);
}

/* stop with nothing pending returns promptly; restart works */
static void test_worker_stop_idle(void)
{
    gvusb2_ctx *c = mk_ctx();

    fprintf(stderr, "test_worker_stop_idle\n");
    CHECK(gvusb2_worker_start(c) == GVUSB2_OK);
    gvusb2_worker_stop(c);
    CHECK(c->worker_started == 0);
    CHECK(gvusb2_worker_start(c) == GVUSB2_OK);
    gvusb2_worker_stop(c);
    rm_ctx(c);
}

static void test_fill_black(void)
{
    uint8_t b[8];

    fprintf(stderr, "test_fill_black\n");
    gvusb2_fill_black(b, sizeof(b));
    CHECK(b[0] == 0x80 && b[1] == 0x10 && b[2] == 0x80 && b[3] == 0x10);
    CHECK(b[4] == 0x80 && b[7] == 0x10);
}

int main(void)
{
    test_weave();
    test_idle_until_status();
    test_partial_dropped();
    test_resync_safety_net();
    test_split_lines();
    test_even_even_emits();
    test_overflow();
    test_desync_and_short();
    test_worker_drops_oldest();
    test_worker_stop_idle();
    test_fill_black();

    if (failures) {
        fprintf(stderr, "test-assembler: %d FAILURE(S)\n", failures);
        return 1;
    }
    fprintf(stderr, "test-assembler: all passed\n");
    return 0;
}
