/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * webcam-shared.h — mode set, frame transform, and sink code shared
 * between gvusb2-webcam (userspace capture) and gvusb2-webcam-kernel
 * (hybrid: kernel capture + userspace sink).
 *
 * Header-only on purpose: each tool is a single translation unit, and
 * everything here is static and operates on the shared globals below.
 *
 * Sinks:
 *   - v4l2loopback: one device per native mode (/dev/video4..9, see
 *     scripts/reload-loopback.sh), fed packed 4:2:2 via write().
 *   - akvcam: ONE device with the full native format menu; its output
 *     node (/dev/video10) takes RGB24 via frame-atomic mmap streaming
 *     (the rw write() path drifted frame boundaries — the "rolling"
 *     bug, 2026-11-03).
 */
#ifndef WEBCAM_SHARED_H
#define WEBCAM_SHARED_H

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/videodev2.h>

/* ---- mode set (user-specified 2026-11-03) ---- */
struct mode_def {
    const char *name;
    int w, h;
    int ntsc;      /* 1 = NTSC family, 0 = PAL family */
    int dev_nr;    /* matching v4l2loopback /dev/videoN */
    int vbi;       /* needs the VBI harvest window (pending) */
};
static const struct mode_def g_modes[] = {
    { "640x480", 640, 480, 1, 4, 0 },
    { "720x480", 720, 480, 1, 5, 0 },
    { "720x486", 720, 486, 1, 6, 1 },
    { "720x576", 720, 576, 0, 7, 0 },
    { "720x512", 720, 512, 1, 8, 1 },
    { "720x608", 720, 608, 0, 9, 1 },
};
#define N_MODES (sizeof(g_modes) / sizeof(g_modes[0]))
#define MODE_NAMES "640x480 720x480 720x486 720x576 720x512 720x608"

static const struct mode_def *g_mode = &g_modes[3];  /* default 720x576 */

#define AKVCAM_OUTPUT_NODE "/dev/video10"

static const struct mode_def *find_mode(const char *name)
{
    size_t i;

    for (i = 0; i < N_MODES; i++)
        if (!strcmp(name, g_modes[i].name))
            return &g_modes[i];
    return NULL;
}

static int native_height(const struct mode_def *m)
{
    return m->ntsc ? 480 : 576;
}

/* ---- sink state ---- */
enum sink_type { SINK_LOOPBACK, SINK_AKVCAM };
static int g_sink = SINK_LOOPBACK;
static int g_fd = -1;
static uint64_t g_written = 0, g_dropped = 0;

static uint8_t g_scratch[720 * 608 * 2];
static uint8_t g_rgb[720 * 608 * 3];

#define AKV_NBUFS 4
static void  *g_akv_map[AKV_NBUFS];
static size_t g_akv_len[AKV_NBUFS];
static int    g_akv_streaming = 0;

/* ---- transform: native 4:2:2 -> selected mode ----
 * - horizontal pair-nearest scale for 640-wide (720->640 on the 4:2:2
 *   chroma-pair grid, so no chroma corruption)
 * - black-filled tail lines for VBI-pending heights (486/512/608) */
static size_t transform_frame(const uint8_t *src, size_t src_len,
                              uint8_t *dst)
{
    const int src_h = native_height(g_mode);
    const int out_w = g_mode->w;
    const int out_h = g_mode->h;
    const size_t src_line = 720 * 2;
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
                    pi = po * 360 / (out_w / 2);
                    memcpy(d + po * 4, s + pi * 4, 4);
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

/* ---- UYVY -> RGB24, BT.601 limited range (Y 16..235, C 16..240),
 * 8.8 fixed point ---- */
static uint8_t clamp8(int x)
{
    return (uint8_t)(x < 0 ? 0 : (x > 255 ? 255 : x));
}

static size_t uyvy_to_rgb24(const uint8_t *src, size_t src_len,
                            uint8_t *dst)
{
    const size_t npairs = ((size_t)g_mode->w * (size_t)g_mode->h) / 2;
    size_t p;

    if (npairs * 4 > src_len)
        return 0;
    for (p = 0; p < npairs; p++, src += 4, dst += 6) {
        const int d = src[0] - 128, e = src[2] - 128;
        const int rc = 409 * e + 128;
        const int gc = -100 * d - 208 * e + 128;
        const int bc = 516 * d + 128;
        const int y0 = 298 * (src[1] - 16);
        const int y1 = 298 * (src[3] - 16);

        dst[0] = clamp8((y0 + rc) >> 8);
        dst[1] = clamp8((y0 + gc) >> 8);
        dst[2] = clamp8((y0 + bc) >> 8);
        dst[3] = clamp8((y1 + rc) >> 8);
        dst[4] = clamp8((y1 + gc) >> 8);
        dst[5] = clamp8((y1 + bc) >> 8);
    }
    return npairs * 6;
}

/* ---- akvcam mmap output streaming ----
 * REQBUFS + QBUF + STREAMON, then per frame DQBUF (free buffer) ->
 * fill -> QBUF. Whole frames by construction. */
static void akvcam_output_fini(int fd)
{
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    struct v4l2_requestbuffers req;
    int i;

    if (g_akv_streaming)
        ioctl(fd, VIDIOC_STREAMOFF, &type);
    for (i = 0; i < AKV_NBUFS; i++) {
        if (g_akv_map[i] && g_akv_map[i] != MAP_FAILED)
            munmap(g_akv_map[i], g_akv_len[i]);
        g_akv_map[i] = NULL;
        g_akv_len[i] = 0;
    }
    memset(&req, 0, sizeof(req));
    req.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    req.memory = V4L2_MEMORY_MMAP;
    ioctl(fd, VIDIOC_REQBUFS, &req);   /* count 0: free the buffers */
    g_akv_streaming = 0;
}

static int akvcam_output_init(int fd)
{
    struct v4l2_requestbuffers req;
    struct v4l2_buffer buf;
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    unsigned i;

    memset(&req, 0, sizeof(req));
    req.count = AKV_NBUFS;
    req.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(fd, VIDIOC_REQBUFS, &req) < 0)
        return -1;

    for (i = 0; i < req.count && i < AKV_NBUFS; i++) {
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (ioctl(fd, VIDIOC_QUERYBUF, &buf) < 0)
            goto fail;
        g_akv_map[i] = mmap(NULL, buf.length, PROT_READ | PROT_WRITE,
                            MAP_SHARED, fd, buf.m.offset);
        if (g_akv_map[i] == MAP_FAILED) {
            g_akv_map[i] = NULL;
            goto fail;
        }
        g_akv_len[i] = buf.length;

        /* prime the output cycle with the (empty) buffer */
        buf.bytesused = 0;
        if (ioctl(fd, VIDIOC_QBUF, &buf) < 0)
            goto fail;
    }

    if (ioctl(fd, VIDIOC_STREAMON, &type) < 0)
        goto fail;
    g_akv_streaming = 1;
    return 0;

fail:
    {
        int saved = errno;
        akvcam_output_fini(fd);
        errno = saved;
    }
    return -1;
}

/*
 * Pick the sink and its device node. An explicit --sink wins; otherwise
 * akvcam is used when its output node is writable, else the per-mode
 * v4l2loopback device. 'dev' may be pre-set by the caller (override).
 */
static const char *sink_route(int sink_forced, const char *dev)
{
    static char devbuf[32];

    if (!sink_forced)
        g_sink = access(AKVCAM_OUTPUT_NODE, W_OK) == 0 ? SINK_AKVCAM
                                                       : SINK_LOOPBACK;
    if (dev)
        return dev;
    if (g_sink == SINK_AKVCAM)
        return AKVCAM_OUTPUT_NODE;
    snprintf(devbuf, sizeof(devbuf), "/dev/video%d", g_mode->dev_nr);
    return devbuf;
}

/*
 * Open the sink device, announce the output format and frame rate,
 * and start mmap streaming for akvcam. 'fourcc' applies to the
 * loopback sink only (akvcam always takes RGB24). Prints its own
 * diagnostics; returns 0 or -1.
 */
static int sink_open(const char *prog, const char *dev, uint32_t fourcc)
{
    struct v4l2_format fmt;
    struct v4l2_streamparm parm;
    const uint32_t w = (uint32_t)g_mode->w, h = (uint32_t)g_mode->h;
    const uint32_t want = g_sink == SINK_AKVCAM ? V4L2_PIX_FMT_RGB24
                                                : fourcc;
    const uint32_t bpp = g_sink == SINK_AKVCAM ? 3 : 2;

    g_fd = open(dev, O_RDWR | O_NONBLOCK);
    if (g_fd < 0) {
        fprintf(stderr, "%s: cannot open %s: %s\n"
                        "(create the sink first: scripts/reload-loopback.sh "
                        "or scripts/load-akvcam.sh)\n",
                prog, dev, strerror(errno));
        return -1;
    }

    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    fmt.fmt.pix.width = w;
    fmt.fmt.pix.height = h;
    fmt.fmt.pix.pixelformat = want;
    fmt.fmt.pix.bytesperline = w * bpp;
    fmt.fmt.pix.sizeimage = w * h * bpp;
    /* akvcam takes progressive frames; loopback passes the weave through */
    fmt.fmt.pix.field = g_sink == SINK_AKVCAM ? V4L2_FIELD_NONE
                                              : V4L2_FIELD_INTERLACED;
    fmt.fmt.pix.colorspace = V4L2_COLORSPACE_SMPTE170M;
    if (ioctl(g_fd, VIDIOC_S_FMT, &fmt) < 0) {
        fprintf(stderr, "%s: VIDIOC_S_FMT(%s): %s\n", prog, dev,
                strerror(errno));
        goto fail;
    }
    if (fmt.fmt.pix.pixelformat != want || fmt.fmt.pix.width != w ||
        fmt.fmt.pix.height != h)
        fprintf(stderr, "%s: WARNING sink adjusted format to %ux%u "
                        "fourcc %08x\n", prog, fmt.fmt.pix.width,
                fmt.fmt.pix.height, fmt.fmt.pix.pixelformat);

    /* best-effort frame-rate hint; older v4l2loopback lacks S_PARM */
    memset(&parm, 0, sizeof(parm));
    parm.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    parm.parm.output.timeperframe.numerator = g_mode->ntsc ? 1001 : 1;
    parm.parm.output.timeperframe.denominator = g_mode->ntsc ? 30000 : 25;
    if (ioctl(g_fd, VIDIOC_S_PARM, &parm) < 0)
        fprintf(stderr, "%s: note: S_PARM not supported (fps hint not "
                        "announced)\n", prog);

    if (g_sink == SINK_AKVCAM && akvcam_output_init(g_fd) < 0) {
        fprintf(stderr, "%s: akvcam mmap output setup failed: %s\n", prog,
                strerror(errno));
        goto fail;
    }
    return 0;

fail:
    close(g_fd);
    g_fd = -1;
    return -1;
}

static void sink_close(void)
{
    if (g_fd < 0)
        return;
    if (g_sink == SINK_AKVCAM)
        akvcam_output_fini(g_fd);
    close(g_fd);
    g_fd = -1;
}

/* ---- frame callback: transform + write to sink ---- */
static void frame_cb(uint8_t *frame, size_t len, void *user)
{
    size_t out_len, off = 0;
    const uint8_t *out = frame;

    (void)user;
    if (g_fd < 0)
        return;

    out_len = len;
    if (g_mode->w != 720 || g_mode->h != native_height(g_mode)) {
        out_len = transform_frame(frame, len, g_scratch);
        out = g_scratch;
    }

    if (g_sink == SINK_AKVCAM) {
        struct v4l2_buffer vb;

        out_len = uyvy_to_rgb24(out, out_len, g_rgb);

        memset(&vb, 0, sizeof(vb));
        vb.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        vb.memory = V4L2_MEMORY_MMAP;
        if (ioctl(g_fd, VIDIOC_DQBUF, &vb) < 0) {
            /* EAGAIN: no free buffer (consumer slow/absent) — drop the
             * whole frame; frame-atomic, no drift */
            g_dropped++;
            return;
        }
        if (vb.index < AKV_NBUFS && g_akv_map[vb.index] &&
            out_len <= g_akv_len[vb.index]) {
            memcpy(g_akv_map[vb.index], g_rgb, out_len);
            vb.bytesused = (uint32_t)out_len;
        } else {
            vb.bytesused = 0;   /* hand the buffer back unfilled */
            g_dropped++;
        }
        vb.field = V4L2_FIELD_NONE;
        if (ioctl(g_fd, VIDIOC_QBUF, &vb) < 0) {
            g_dropped++;
            return;
        }
        if (vb.bytesused)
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
        /* EAGAIN: loopback buffers full (nobody consuming) — drop the
         * frame and keep the capture side healthy */
        g_dropped++;
        return;
    }
    g_written++;
}

#endif /* WEBCAM_SHARED_H */
