/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * Frame assembly from the video endpoint's isochronous payload.
 *
 * A faithful userspace port of the kernel driver's
 * gvusb2_vid_process_data()/process_status_packet()/copy_video() logic
 * (Isaac-Lozano/GV-USB2-Driver), including its interlacing mechanism:
 * on line completion the write position skips one extra scanline, so
 * each field's lines land on alternating scanlines and the next field
 * fills the gaps.
 *
 * Packet format (first byte):
 *   bit7 set   status packet; bit6 = odd field (frame complete)
 *   bit7 clear data packet; 4-byte header, mod-64 counter in byte 1
 *
 * Runs on the libusb event thread only; no USB calls here, so it can be
 * driven directly by tests/test-assembler.c.
 */
#include <string.h>

#include "internal.h"

/* UYVY broadcast black (U=0x80 Y=0x10 V=0x80 Y=0x10). memset(0) would
 * be U=V=0, which renders as saturated green. */
void gvusb2_fill_black(uint8_t *p, size_t len)
{
    size_t i;

    for (i = 0; i + 3 < len; i += 4) {
        p[i]     = 0x80;
        p[i + 1] = 0x10;
        p[i + 2] = 0x80;
        p[i + 3] = 0x10;
    }
}

/* fold the event thread's pending counters into the shared stats */
void gvusb2_stats_flush(gvusb2_ctx *c)
{
    pthread_mutex_lock(&c->lock);
    c->stats.frames      += c->pend.frames;
    c->stats.desyncs     += c->pend.desyncs;
    c->stats.overflows   += c->pend.overflows;
    c->stats.iso_errors  += c->pend.iso_errors;
    c->stats.urb_errors  += c->pend.urb_errors;
    c->stats.data_bytes  += c->pend.data_bytes;
    c->stats.status_pkts += c->pend.status_pkts;
    pthread_mutex_unlock(&c->lock);
    memset(&c->pend, 0, sizeof(c->pend));
}

/* idle until the first status packet marks a field boundary */
void gvusb2_asm_reset(gvusb2_ctx *c)
{
    c->f_pos = 0;
    c->f_line = 0;
    c->f_field = 0;
    c->f_active = 0;
    c->counter = 0;
}

static void start_frame(gvusb2_ctx *c)
{
    c->f_pos = 0;
    c->f_line = 0;
    c->f_field = 0;
    c->f_active = 1;
}

static void emit_frame(gvusb2_ctx *c)
{
    c->pend.frames++;
    gvusb2_stats_flush(c);       /* pollers see the count promptly */
    gvusb2_frame_ready(c);       /* swaps c->frame to a fresh buffer */
}

static void copy_video(gvusb2_ctx *c, const uint8_t *src, int len)
{
    const size_t bpl = (size_t)c->fmt.width * 2;

    while (len > 0) {
        size_t left = bpl - c->f_line;
        size_t n = ((size_t)len < left) ? (size_t)len : left;

        if (c->f_pos + n > c->frame_len) {
            c->pend.overflows++;
            return;   /* kernel behaviour: drop the rest of the packet */
        }

        memcpy(c->frame + c->f_pos, src, n);
        c->f_pos += n;
        c->f_line += n;
        len -= (int)n;
        src += n;

        if (c->f_line == bpl) {
            /* interlace: this field's next line is two scanlines on */
            c->f_pos += bpl;
            c->f_line = 0;
        }
    }
}

static void status_packet(gvusb2_ctx *c, uint8_t status)
{
    if (!c->f_active) {
        start_frame(c);
        return;
    }

    if (status & 0x40) {
        /* odd field -> frame complete */
        emit_frame(c);
        start_frame(c);
    } else {
        /* even field -> second field starts at line 1 */
        c->f_pos = (size_t)c->fmt.width * 2;
        c->f_line = 0;
        if (c->f_field == 1) {
            emit_frame(c);
            start_frame(c);
        } else {
            c->f_field = 1;
        }
    }
}

void gvusb2_asm_packet(gvusb2_ctx *c, const uint8_t *buf, int len)
{
    if (len < 4)
        return;   /* kernel: "video packet too small" */

    if (buf[0] & 0x80) {
        c->counter = (c->counter + 1) % 64;
        c->pend.status_pkts++;
        status_packet(c, buf[0]);
    } else {
        if (c->counter != buf[1])
            c->pend.desyncs++;
        c->counter = (buf[1] + 1) % 64;
        c->pend.data_bytes += (uint64_t)(len - 4);

        if (c->f_active)
            copy_video(c, buf + 4, len - 4);
    }
}
