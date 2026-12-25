/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Frame delivery: triple buffering between the libusb event thread
 * (assembler) and a worker thread that runs the user callback.
 *
 *   fbuf[asm_idx]   being assembled (event thread)
 *   fbuf[ready_idx] newest complete frame, if ready_pending
 *   fbuf[work_idx]  being consumed by the callback (worker thread)
 *
 * Completing a frame swaps asm <-> ready; the worker swaps ready <->
 * work. Nobody waits on anybody: a slow callback costs frames (newest
 * wins, counted in stats.cb_dropped), never USB packets.
 *
 * Buffers are swapped, not copied, so a recycled buffer still holds an
 * older frame. That is harmless: the assembler overwrites every line
 * the device delivers, and lines it never delivers (the PAL tail, see
 * dev notes) stay at the black fill from stream start in all buffers.
 */
#include <stdlib.h>

#include "internal.h"

int gvusb2_bufs_alloc(gvusb2_ctx *c, size_t len)
{
    int i;

    for (i = 0; i < GVUSB2_NBUF; i++) {
        uint8_t *p = realloc(c->fbuf[i], len);
        if (!p) {
            gvusb2_bufs_free(c);
            gvusb2_set_err(c, "frame buffer alloc failed");
            return GVUSB2_ERR;
        }
        c->fbuf[i] = p;
    }
    c->asm_idx = 0;
    c->ready_idx = 1;
    c->work_idx = 2;
    c->ready_pending = 0;
    c->frame = c->fbuf[c->asm_idx];
    c->frame_len = len;
    return GVUSB2_OK;
}

void gvusb2_bufs_free(gvusb2_ctx *c)
{
    int i;

    for (i = 0; i < GVUSB2_NBUF; i++) {
        free(c->fbuf[i]);
        c->fbuf[i] = NULL;
    }
    c->frame = NULL;
    c->frame_len = 0;
}

void gvusb2_frame_ready(gvusb2_ctx *c)
{
    /* the frame-end packet's bus time (stream.c) */
    const int64_t t_ns = c->pkt_t_ns;
    uint64_t seq;
    int t;

    pthread_mutex_lock(&c->lock);
    if (c->ready_pending)
        c->stats.cb_dropped++;   /* consumer never took the last one */
    seq = c->asm_seq++;
    c->fseq[c->asm_idx] = seq;
    c->ft[c->asm_idx] = t_ns;
    t = c->asm_idx;
    c->asm_idx = c->ready_idx;
    c->ready_idx = t;
    c->ready_pending = 1;
    c->frame = c->fbuf[c->asm_idx];
    pthread_cond_signal(&c->cond);
    pthread_mutex_unlock(&c->lock);

    /* every frame the device completed, taken by the consumer or not */
    gvusb2_audio_lock_frame(c, seq, t_ns);
}

static void *worker_fn(void *arg)
{
    gvusb2_ctx *c = (gvusb2_ctx *)arg;

    for (;;) {
        int t;

        pthread_mutex_lock(&c->lock);
        while (!c->ready_pending && !c->worker_quit)
            pthread_cond_wait(&c->cond, &c->lock);
        if (c->worker_quit) {
            pthread_mutex_unlock(&c->lock);
            break;
        }
        t = c->work_idx;
        c->work_idx = c->ready_idx;
        c->ready_idx = t;
        c->ready_pending = 0;
        pthread_mutex_unlock(&c->lock);

        if (c->cb_ex) {
            gvusb2_frame f;

            f.data = c->fbuf[c->work_idx];
            f.len = c->frame_len;
            f.seq = c->fseq[c->work_idx];
            f.t_ns = c->ft[c->work_idx];
            c->cb_ex(&f, c->cb_user);
        } else if (c->cb) {
            c->cb(c->fbuf[c->work_idx], c->frame_len, c->cb_user);
        }
    }
    return NULL;
}

int gvusb2_worker_start(gvusb2_ctx *c)
{
    int r;

    c->worker_quit = 0;
    r = pthread_create(&c->worker, NULL, worker_fn, c);
    if (r) {
        gvusb2_set_err(c, "pthread_create (delivery) failed (%d)", r);
        return GVUSB2_ERR;
    }
    c->worker_started = 1;
    return GVUSB2_OK;
}

void gvusb2_worker_stop(gvusb2_ctx *c)
{
    if (!c->worker_started)
        return;
    pthread_mutex_lock(&c->lock);
    c->worker_quit = 1;
    pthread_cond_signal(&c->cond);
    pthread_mutex_unlock(&c->lock);
    pthread_join(c->worker, NULL);
    c->worker_started = 0;
    c->ready_pending = 0;
}
