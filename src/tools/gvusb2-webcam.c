/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-webcam — feed GV-USB2 frames into a v4l2loopback device so
 * the capture stick appears as a normal webcam to every V4L2
 * application (OBS, Zoom, browsers, ffplay, ...).
 *
 * Setup once (root):
 *   sudo modprobe v4l2loopback video_nr=9 card_label="GV-USB2" \
 *        exclusive_caps=1
 * (scripts/setup-loopback.sh does this for you).
 *
 * Then run this tool as your user and pick "GV-USB2" as camera in any
 * application.
 *
 * Frame writes are non-blocking: if no application is consuming (or the
 * loopback buffers fill), frames are counted as dropped so USB
 * streaming never stalls.
 */
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <sys/ioctl.h>
#include <linux/videodev2.h>

#include <getopt.h>

#include "../libgvusb2/gvusb2.h"

static volatile sig_atomic_t g_stop = 0;
static int g_fd = -1;
static uint64_t g_written = 0, g_dropped = 0;

/* native SD mode set (user-specified 2026-11-03) */
struct mode_def {
    const char *name;
    int w, h;
    int ntsc;      /* 1 = NTSC family, 0 = PAL family */
    int dev_nr;    /* matching /dev/videoN */
    int vbi;       /* needs the VBI harvest window (post-audio) */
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
static uint8_t g_rgb[720 * 608 * 3];   /* akvcam sink: RGB24 frames */

enum sink_type { SINK_LOOPBACK, SINK_AKVCAM };
static int g_sink = SINK_LOOPBACK;

/* akvcam mmap output streaming state (frame-atomic; the rw write()
 * path drifted frame boundaries — the rolling bug, 2026-11-03) */
#define AKV_NBUFS 4
static void *g_akv_map[AKV_NBUFS];
static int g_akv_streaming = 0;

static void on_sig(int s)
{
    (void)s;
    g_stop = 1;
}

/*
 * Transform one native capture frame into the selected mode's frame:
 * - horizontal pair-nearest scale for 640-wide (720->640 on the UYVY
 *   chroma-pair grid, no chroma corruption)
 * - black-filled tail lines for VBI-pending heights (486/512/608)
 */
static size_t transform_frame(const uint8_t *src, size_t src_len,
                              uint8_t *dst)
{
    const int src_h = g_mode->ntsc ? 480 : 576;
    const int out_w = g_mode->w;
    const int out_h = g_mode->h;
    const size_t src_line = 1440;            /* 720 px UYVY */
    const size_t out_line = (size_t)out_w * 2;
    int y;

    for (y = 0; y < out_h; y++) {
        uint8_t *d = dst + (size_t)y * out_line;

        if (y < src_h && (size_t)(y + 1) * src_line <= src_len) {
            const uint8_t *s = src + (size_t)y * src_line;
            if (out_w == 720) {
                memcpy(d, s, out_line);
            } else {                          /* 640: pair-nearest */
                int po, pi;
                for (po = 0; po < out_w / 2; po++) {
                    pi = po * 9 / 8;          /* 320 out <- 360 in */
                    d[po * 4 + 0] = s[pi * 4 + 0];
                    d[po * 4 + 1] = s[pi * 4 + 1];
                    d[po * 4 + 2] = s[pi * 4 + 2];
                    d[po * 4 + 3] = s[pi * 4 + 3];
                }
            }
        } else {
            /* undelivered tail: UYVY broadcast black */
            size_t i;
            for (i = 0; i + 3 < out_line; i += 4) {
                d[i] = 0x80; d[i + 1] = 0x10;
                d[i + 2] = 0x80; d[i + 3] = 0x10;
            }
        }
    }
    return out_line * (size_t)out_h;
}

/* UYVY -> RGB24 (BT.601 limited range), pair-based, no chroma issues */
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

/* mmap output streaming for the akvcam sink: REQBUFS + QBUF + STREAMON,
 * then per frame DQBUF (get free buffer) -> fill -> QBUF (submit).
 * Whole frames by construction — no byte-stream drift. */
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

        /* prime the output cycle: submit the (empty) buffer */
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
            munmap(g_akv_map[i], 0);   /* length from QUERYBUF; kernel
                                          cleans up on STREAMOFF/REQBUFS */
        g_akv_map[i] = NULL;
    }
    memset(&req, 0, sizeof(req));
    req.count = 0;
    req.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    req.memory = V4L2_MEMORY_MMAP;
    ioctl(fd, VIDIOC_REQBUFS, &req);
    g_akv_streaming = 0;
}

static void frame_cb(uint8_t *frame, size_t len, void *user)
{
    size_t out_len, off = 0;
    uint8_t *out;

    (void)user;
    if (g_fd < 0)
        return;

    out = (g_mode->w == 720 && g_mode->h == (g_mode->ntsc ? 480 : 576))
              ? frame                            /* native passthrough */
              : g_scratch;
    out_len = (out == frame) ? len : transform_frame(frame, len, g_scratch);

    if (g_sink == SINK_AKVCAM) {
        struct v4l2_buffer vb;

        /* akvcam output side takes RGB24; it converts for whatever
         * format/resolution the consumer picked from the menu */
        out_len = uyvy_to_rgb24(out, out_len, g_rgb);
        out = g_rgb;

        memset(&vb, 0, sizeof(vb));
        vb.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        vb.memory = V4L2_MEMORY_MMAP;
        if (ioctl(g_fd, VIDIOC_DQBUF, &vb) < 0) {
            /* EAGAIN: no free output buffer (consumer slow/absent) —
             * drop the WHOLE frame; frame-atomic, no drift */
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

static void usage(FILE *f)
{
    fprintf(f,
"Usage: gvusb2-webcam [options]\n"
"\n"
"Expose the GV-USB2 as a normal webcam via labeled v4l2loopback\n"
"devices — one per native SD mode (OBS lists them by name).\n"
"\n"
"Options:\n"
"  -m, --mode RES            640x480 | 720x480 | 720x486 | 720x576 |\n"
"                             720x512 | 720x608  (default 720x576).\n"
"                             Routes to the matching device and sets\n"
"                             the capture standard automatically.\n"
"  -s, --standard pal|ntsc   shorthand for 720x576 / 720x480\n"
"  -i, --input composite|svideo\n"
"                             input select (default: composite)\n"
"  -d, --loopback DEV        override the auto-routed device\n"
"  -f, --fourcc uyvy|yuyv    pixel format (default uyvy, verified)\n"
"  -t, --seconds S           stop after S seconds (default: Ctrl-C)\n"
"  --brightness N            0..255   --contrast N   0..255\n"
"  --saturation N            0..255   --hue N        0..255\n"
"  --sharpness N             0..15\n"
"  -h, --help                this help\n"
"\n"
"Devices (scripts/reload-loopback.sh creates them):\n"
"  /dev/video4  GV-USB2 640x480   (NTSC square-pixel, scaled)\n"
"  /dev/video5  GV-USB2 720x480   (NTSC Rec.601)\n"
"  /dev/video6  GV-USB2 720x486   (NTSC +VBI — VBI lines pending)\n"
"  /dev/video7  GV-USB2 720x576   (PAL Rec.601)\n"
"  /dev/video8  GV-USB2 720x512   (NTSC +VBI full — pending)\n"
"  /dev/video9  GV-USB2 720x608   (PAL +VBI full — pending)\n");
}

int main(int argc, char **argv)
{
    static const struct option opts[] = {
        { "mode",        required_argument, NULL, 'm' },
        { "standard",   required_argument, NULL, 's' },
        { "pal",        no_argument,       NULL,  7  },
        { "ntsc",       no_argument,       NULL,  8  },
        { "input",      required_argument, NULL, 'i' },
        { "loopback",   required_argument, NULL, 'd' },
        { "sink",       required_argument, NULL,  10 },
        { "output-node", required_argument, NULL, 11 },
        { "fourcc",     required_argument, NULL, 'f' },
        { "seconds",    required_argument, NULL, 't' },
        { "brightness", required_argument, NULL,  1  },
        { "contrast",   required_argument, NULL,  2  },
        { "saturation", required_argument, NULL,  3  },
        { "hue",        required_argument, NULL,  4  },
        { "sharpness",  required_argument, NULL,  5  },
        { "help",       no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };

    gvusb2_ctx *ctx = NULL;
    gvusb2_standard std = GVUSB2_PAL;
    gvusb2_input input = GVUSB2_COMPOSITE;
    const char *loopdev = NULL;   /* default: auto-route by standard */
    uint32_t fourcc = V4L2_PIX_FMT_UYVY;   /* verified vs kernel dump 2026-11-03 */
    long want_seconds = 0;
    int have_bright = 0, have_contrast = 0, have_sat = 0, have_hue = 0,
        have_sharp = 0;
    int bright = 0, contrast = 0, sat = 0, hue = 0, sharp = 0;
    struct v4l2_format fmt;
    struct v4l2_streamparm parm;
    gvusb2_stats st;
    time_t t_start, t_last_report;
    int r, w, h, fps;
    int opt;

    while ((opt = getopt_long(argc, argv, "m:s:i:d:f:t:h", opts, NULL)) != -1) {
        switch (opt) {
        case 'm': {
            unsigned mi;
            for (mi = 0; mi < sizeof(g_modes) / sizeof(g_modes[0]); mi++) {
                if (!strcmp(optarg, g_modes[mi].name)) {
                    g_mode = &g_modes[mi];
                    break;
                }
            }
            if (g_mode->name == NULL || strcmp(g_mode->name, optarg)) {
                fprintf(stderr, "bad --mode '%s' (valid: 640x480 720x480 "
                                "720x486 720x576 720x512 720x608)\n",
                        optarg);
                return 2;
            }
            break;
        }
        case 's':
            if (!strcmp(optarg, "pal")) std = GVUSB2_PAL;
            else if (!strcmp(optarg, "ntsc")) std = GVUSB2_NTSC;
            else { fprintf(stderr, "bad --standard\n"); return 2; }
            break;
        case 7:  std = GVUSB2_PAL;  break;   /* --pal */
        case 8:  std = GVUSB2_NTSC; break;   /* --ntsc */
        case 'i':
            if (!strcmp(optarg, "composite")) input = GVUSB2_COMPOSITE;
            else if (!strcmp(optarg, "svideo")) input = GVUSB2_SVIDEO;
            else { fprintf(stderr, "bad --input\n"); return 2; }
            break;
        case 'd': loopdev = optarg; break;
        case 'f':
            if (!strcmp(optarg, "uyvy")) fourcc = V4L2_PIX_FMT_UYVY;
            else if (!strcmp(optarg, "yuyv")) fourcc = V4L2_PIX_FMT_YUYV;
            else { fprintf(stderr, "bad --fourcc\n"); return 2; }
            break;
        case 't': want_seconds = atol(optarg); break;
        case 10: /* --sink */
            if (!strcmp(optarg, "akvcam")) g_sink = SINK_AKVCAM;
            else if (!strcmp(optarg, "loopback")) g_sink = SINK_LOOPBACK;
            else { fprintf(stderr, "bad --sink (loopback|akvcam)\n"); return 2; }
            break;
        case 11: /* --output-node */
            loopdev = optarg;   /* reused: the write target node */
            break;
        case 1:  have_bright = 1;    bright = atoi(optarg); break;
        case 2:  have_contrast = 1;  contrast = atoi(optarg); break;
        case 3:  have_sat = 1;       sat = atoi(optarg); break;
        case 4:  have_hue = 1;       hue = atoi(optarg); break;
        case 5:  have_sharp = 1;     sharp = atoi(optarg); break;
        case 'h': usage(stdout); return 0;
        default:  usage(stderr); return 2;
        }
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    /* --mode drives the standard (mode wins over --standard) */
    std = g_mode->ntsc ? GVUSB2_NTSC : GVUSB2_PAL;

    /*
     * Sink auto-detection: if the akvcam output node exists, use the
     * akvcam sink (ONE device with the full native format menu);
     * otherwise fall back to the per-mode v4l2loopback devices.
     */
    if (g_sink == SINK_LOOPBACK && access("/dev/video10", W_OK) == 0)
        g_sink = SINK_AKVCAM;

    if (g_sink == SINK_AKVCAM) {
        if (!loopdev || strstr(loopdev, "video") == NULL)
            loopdev = "/dev/video10";   /* akvcam producer node */
    } else if (!loopdev) {
        static char devbuf[16];
        snprintf(devbuf, sizeof(devbuf), "/dev/video%d", g_mode->dev_nr);
        loopdev = devbuf;
    }

    r = gvusb2_open(&ctx);
    if (r) {
        fprintf(stderr, "gvusb2-webcam: open failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        return 1;
    }
    r = gvusb2_setup(ctx, std, input);
    if (r) {
        fprintf(stderr, "gvusb2-webcam: setup failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }
    if (have_bright)   gvusb2_set_brightness(ctx, bright);
    if (have_contrast) gvusb2_set_contrast(ctx, contrast);
    if (have_sat)      gvusb2_set_saturation(ctx, sat);
    if (have_hue)      gvusb2_set_hue(ctx, hue);
    if (have_sharp)    gvusb2_set_sharpness(ctx, sharp);

    gvusb2_get_format(ctx, &w, &h, &fps);

    /* the OUTPUT format is the mode's, not the capture-side native */
    w = g_mode->w;
    h = g_mode->h;

    /* --- open the loopback device and announce our format --- */
    g_fd = open(loopdev, O_RDWR | O_NONBLOCK);
    if (g_fd < 0) {
        fprintf(stderr, "gvusb2-webcam: cannot open %s: %s\n"
                        "(create it first: sudo modprobe v4l2loopback "
                        "video_nr=9 card_label=\"GV-USB2\" exclusive_caps=1)\n",
                loopdev, strerror(errno));
        gvusb2_close(ctx);
        return 1;
    }

    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    fmt.fmt.pix.width = w;
    fmt.fmt.pix.height = h;
    if (g_sink == SINK_AKVCAM) {
        /* akvcam output side takes RGB24 (progressive frames) */
        fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_RGB24;
        fmt.fmt.pix.bytesperline = w * 3;
        fmt.fmt.pix.sizeimage = w * h * 3;
        fmt.fmt.pix.field = V4L2_FIELD_NONE;
    } else {
        fmt.fmt.pix.pixelformat = fourcc;
        fmt.fmt.pix.bytesperline = w * 2;
        fmt.fmt.pix.sizeimage = w * h * 2;
        fmt.fmt.pix.field = V4L2_FIELD_INTERLACED;
    }
    fmt.fmt.pix.colorspace = V4L2_COLORSPACE_SMPTE170M;
    if (ioctl(g_fd, VIDIOC_S_FMT, &fmt) < 0) {
        fprintf(stderr, "gvusb2-webcam: VIDIOC_S_FMT(%s): %s\n", loopdev,
                strerror(errno));
        close(g_fd);
        gvusb2_close(ctx);
        return 1;
    }
    if (fmt.fmt.pix.pixelformat != fourcc ||
        (int)fmt.fmt.pix.width != w || (int)fmt.fmt.pix.height != h) {
        fprintf(stderr, "gvusb2-webcam: WARNING loopback adjusted format "
                        "to %dx%d fourcc %08x\n",
                fmt.fmt.pix.width, fmt.fmt.pix.height,
                fmt.fmt.pix.pixelformat);
    }

    /* best-effort: announce the frame rate to consumers */
    memset(&parm, 0, sizeof(parm));
    parm.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    if (std == GVUSB2_PAL) {
        parm.parm.output.timeperframe.numerator = 1;
        parm.parm.output.timeperframe.denominator = 25;
    } else {
        parm.parm.output.timeperframe.numerator = 1001;
        parm.parm.output.timeperframe.denominator = 30000;
    }
    if (ioctl(g_fd, VIDIOC_S_PARM, &parm) < 0)
        /* older v4l2loopback versions may not support this: ignore */
        fprintf(stderr, "gvusb2-webcam: note: S_PARM not supported "
                        "(fps hint not announced)\n");

    /* akvcam sink: set up frame-atomic mmap output streaming */
    if (g_sink == SINK_AKVCAM && akvcam_output_init(g_fd) < 0) {
        fprintf(stderr, "gvusb2-webcam: akvcam mmap output setup failed: %s\n",
                strerror(errno));
        close(g_fd);
        gvusb2_close(ctx);
        return 1;
    }

    r = gvusb2_start_streaming(ctx, frame_cb, NULL);
    if (r) {
        fprintf(stderr, "gvusb2-webcam: streaming failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        if (g_sink == SINK_AKVCAM)
            akvcam_output_fini(g_fd);
        close(g_fd);
        gvusb2_close(ctx);
        return 1;
    }

    fprintf(stderr, "gvusb2-webcam: GV-USB2 -> %s (\"GV-USB2 %s\"), "
                    "%dx%d, fourcc %c%c%c%c, %s input (Ctrl-C to stop)\n",
            loopdev, g_mode->name, w, h,
            (char)(fourcc & 0xff), (char)((fourcc >> 8) & 0xff),
            (char)((fourcc >> 16) & 0xff), (char)((fourcc >> 24) & 0xff),
            input == GVUSB2_SVIDEO ? "S-Video" : "composite");
    if (g_mode->vbi)
        fprintf(stderr, "  note: %s needs the VBI window — extra lines "
                        "carry black until the VBI work lands\n",
                g_mode->name);
    if (g_mode->h == 576)
        fprintf(stderr, "  note: PAL currently delivers 480 of 576 live "
                        "lines (tail black) — full delivery with VBI\n");

    t_start = t_last_report = time(NULL);

    while (!g_stop) {
        time_t now = time(NULL);

        if (want_seconds > 0 && (long)(now - t_start) >= want_seconds)
            break;
        usleep(500000);
        if (now - t_last_report >= 10) {
            gvusb2_get_stats(ctx, &st);
            fprintf(stderr, "  frames=%llu (written %llu, dropped %llu) "
                            "desyncs=%llu iso_err=%llu urb_err=%llu\n",
                    (unsigned long long)st.frames,
                    (unsigned long long)g_written,
                    (unsigned long long)g_dropped,
                    (unsigned long long)st.desyncs,
                    (unsigned long long)st.iso_errors,
                    (unsigned long long)st.urb_errors);
            t_last_report = now;
        }
    }

    gvusb2_stop_streaming(ctx);
    gvusb2_get_stats(ctx, &st);
    if (g_sink == SINK_AKVCAM)
        akvcam_output_fini(g_fd);
    close(g_fd);

    fprintf(stderr,
            "gvusb2-webcam: stopped — %llu frames written to %s, "
            "%llu dropped (no consumer), device frames=%llu\n",
            (unsigned long long)g_written, loopdev,
            (unsigned long long)g_dropped,
            (unsigned long long)st.frames);

    gvusb2_close(ctx);
    return 0;
}
