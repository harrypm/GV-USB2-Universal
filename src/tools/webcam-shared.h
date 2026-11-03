/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * webcam-shared.h — mode set, frame transform, and sink code shared
 * between gvusb2-webcam (userspace capture) and gvusb2-webcam-kernel
 * (hybrid: kernel capture + userspace sink).
 *
 * This file is #included by both tools; it provides the mode table,
 * transform_frame(), uyvy_to_rgb24(), akvcam_output_init/fini(), and
 * frame_cb() as static functions that operate on the shared globals.
 */

#ifndef WEBCAM_SHARED_H
#define WEBCAM_SHARED_H

#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/videodev2.h>

/* ---- mode set ---- */
struct mode_def {
    const char *name;
    int w, h;
    int ntsc;      /* 1 = NTSC family, 0 = PAL family */
    int dev_nr;    /* matching /dev/videoN */
    int vbi;       /* needs the VBI harvest window */
};
static const struct mode_def g_modes[] = {
    { "640x480", 640, 480, 1, 4, 0 },
    { "720x480", 720, 480, 1, 5, 0 },
    { "720x486", 720, 486, 1, 6, 1 },
    { "720x576", 720, 576, 0, 7, 0 },
    { "720x512", 720, 512, 1, 8, 1 },
    { "720x608", 720, 608, 0, 9, 1 },
};
static const struct mode_def *g_mode = &g_modes[3];  /* default 720x576 */
static uint8_t g_scratch[720 * 608 * 2];
static uint8_t g_rgb[720 * 608 * 3];

/* ---- sink type ---- */
enum sink_type { SINK_LOOPBACK, SINK_AKVCAM };
static int g_sink = SINK_LOOPBACK;

/* ---- sink fd (output device) ---- */
static int g_fd = -1;
static uint64_t g_written = 0, g_dropped = 0;

/* ---- akvcam mmap output ---- */
#define AKV_NBUFS 4
static void *g_akv_map[AKV_NBUFS];
static int g_akv_streaming = 0;

/* ---- transform: native UYVY -> selected mode ---- */
static size_t transform_frame(const uint8_t *src, size_t src_len,
                              uint8_t *dst)
{
    const int src_h = g_mode->ntsc ? 480 : 576;
    const int out_w = g_mode->w;
    const int out_h = g_mode->h;
    const size_t src_line = 1440;
    const size_t out_line = (size_t)out_w * 2;
    int y;

    for (y = 0; y < out_h; y++) {
        uint8_t *d = dst + (size_t)y * out_line;

        if (y < src_h && (size_t)(y + 1) * src_line <= src_len) {
            const uint8_t *s = src + (size_t)y * src_line;
            if (out_w == 720) {
                memcpy(d, s, out_line);
            } else {
                int po, pi;
                for (po = 0; po < out_w / 2; po++) {
                    pi = po * 9 / 8;
                    d[po * 4 + 0] = s[pi * 4 + 0];
                    d[po * 4 + 1] = s[pi * 4 + 1];
                    d[po * 4 + 2] = s[pi * 4 + 2];
                    d[po * 4 + 3] = s[pi * 4 + 3];
                }
            }
        } else {
            size_t i;
            for (i = 0; i + 3 < out_line; i += 4) {
                d[i] = 0x80; d[i + 1] = 0x10;
                d[i + 2] = 0x80; d[i + 3] = 0x10;
            }
        }
    }
    return out_line * (size_t)out_h;
}

/* ---- UYVY -> RGB24 ---- */
#define CLAMP8(x) ((x) < 0 ? 0 : ((x) > 255 ? 255 : (x)))
static size_t uyvy_to_rgb24(const uint8_t *src, size_t src_len,
                            uint8_t *dst)
{
    const size_t npairs = ((size_t)g_mode->w * g_mode->h) / 2;
    size_t di = 0, si = 0, p;

    if (npairs * 4 > src_len)
        return 0;
    for (p = 0; p < npairs; p++) {
        int u = src[si] - 128, v = src[si + 2] - 128;
        int y0 = src[si + 1], y1 = src[si + 3];

        dst[di++] = CLAMP8(y0 + (int)(1.402 * v));
        dst[di++] = CLAMP8(y0 - (int)(0.344 * u) - (int)(0.714 * v));
        dst[di++] = CLAMP8(y0 + (int)(1.772 * u));
        dst[di++] = CLAMP8(y1 + (int)(1.402 * v));
        dst[di++] = CLAMP8(y1 - (int)(0.344 * u) - (int)(0.714 * v));
        dst[di++] = CLAMP8(y1 + (int)(1.772 * u));
        si += 4;
    }
    return di;
}

/* ---- akvcam mmap output streaming ---- */
static int akvcam_output_init(int fd)
{
    struct v4l2_requestbuffers req;
    struct v4l2_buffer buf;
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    int i;

    memset(&req, 0, sizeof(req));
    req.count = AKV_NBUFS;
    req.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(fd, VIDIOC_REQBUFS, &req) < 0)
        return -1;

    for (i = 0; i < (int)req.count && i < AKV_NBUFS; i++) {
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (ioctl(fd, VIDIOC_QUERYBUF, &buf) < 0)
            return -1;
        g_akv_map[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE,
                             MAP_SHARED, fd, buf.m.offset);
        if (g_akv_map[i] == MAP_FAILED)
            return -1;

        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        buf.bytesused = 0;
        if (ioctl(fd, VIDIOC_QBUF, &buf) < 0)
            return -1;
    }

    if (ioctl(fd, VIDIOC_STREAMON, &type) < 0)
        return -1;
    g_akv_streaming = 1;
    return 0;
}

static void akvcam_output_fini(int fd)
{
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    struct v4l2_requestbuffers req;
    int i;

    if (!g_akv_streaming)
        return;
    ioctl(fd, VIDIOC_STREAMOFF, &type);
    for (i = 0; i < AKV_NBUFS; i++) {
        if (g_akv_map[i] && g_akv_map[i] != MAP_FAILED)
            munmap(g_akv_map[i], 0);
        g_akv_map[i] = NULL;
    }
    memset(&req, 0, sizeof(req));
    req.count = 0;
    req.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    req.memory = V4L2_MEMORY_MMAP;
    ioctl(fd, VIDIOC_REQBUFS, &req);
    g_akv_streaming = 0;
}

/* ---- frame callback: transform + write to sink ---- */
static void frame_cb(uint8_t *frame, size_t len, void *user)
{
    size_t out_len, off = 0;
    uint8_t *out;

    (void)user;
    if (g_fd < 0)
        return;

    out = (g_mode->w == 720 && g_mode->h == (g_mode->ntsc ? 480 : 576))
              ? frame
              : g_scratch;
    out_len = (out == frame) ? len : transform_frame(frame, len, g_scratch);

    if (g_sink == SINK_AKVCAM) {
        struct v4l2_buffer vb;

        out_len = uyvy_to_rgb24(out, out_len, g_rgb);
        out = g_rgb;

        memset(&vb, 0, sizeof(vb));
        vb.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        vb.memory = V4L2_MEMORY_MMAP;
        if (ioctl(g_fd, VIDIOC_DQBUF, &vb) < 0) {
            g_dropped++;
            return;
        }
        if ((size_t)vb.index >= AKV_NBUFS)
            return;
        memcpy(g_akv_map[vb.index], out, out_len);
        vb.bytesused = out_len;
        vb.field = V4L2_FIELD_NONE;
        if (ioctl(g_fd, VIDIOC_QBUF, &vb) < 0) {
            g_dropped++;
            return;
        }
        g_written++;
        return;
    }

    /* loopback sink: plain write() */
    while (off < out_len) {
        ssize_t n = write(g_fd, out + off, out_len - off);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        g_dropped++;
        return;
    }
    g_written++;
}

#endif /* WEBCAM_SHARED_H */
