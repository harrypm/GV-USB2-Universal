/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-webcam-kernel — hybrid capture path using the kernel driver
 * as the frame source (delivers the full 576-line PAL / 480-line NTSC
 * frame) and the userspace tools for processing, mode transform, and
 * the akvcam/loopback sink (native mode menu, OBS presentation).
 *
 * The kernel driver claims the USB device directly (usb_submit_urb
 * from kernel space); this tool reads completed frames from its V4L2
 * capture device via mmap streaming.
 *
 * Requires the kernel module to be loaded:
 *   sudo insmod reference/gvusb2-kernel/gvusb2-sound.ko || true
 *   sudo insmod reference/gvusb2-kernel/gvusb2-video.ko
 *
 * Usage:
 *   ./gvusb2-webcam-kernel --mode 720x576 --input composite
 *   ./gvusb2-webcam-kernel --mode 720x608   (VBI-pending, black tail)
 *   ./gvusb2-webcam-kernel --mode 720x480   (NTSC)
 */
#include <stdint.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <getopt.h>

/* shared mode set and transform code with gvusb2-webcam */
#include "webcam-shared.h"

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int s)
{
    (void)s;
    g_stop = 1;
}

/* ---- kernel-driver V4L2 capture (mmap) ---- */
#define SRC_NBUFS 4
static int g_src_fd = -1;
static void *g_src_map[SRC_NBUFS];
static int g_src_count = 0;

static int src_open(const char *srcdev, int width, int height)
{
    struct v4l2_format fmt;
    struct v4l2_requestbuffers req;
    struct v4l2_buffer buf;
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    int i;

    g_src_fd = open(srcdev, O_RDWR | O_NONBLOCK);
    if (g_src_fd < 0) {
        fprintf(stderr, "gvusb2-webcam-kernel: cannot open %s: %s\n"
                        "(is the kernel module loaded? insmod "
                        "gvusb2-video.ko)\n",
                srcdev, strerror(errno));
        return -1;
    }

    /* set the standard on the kernel device (probe default is NTSC) */
    {
        v4l2_std_id std = height > 481 ? V4L2_STD_PAL_B : V4L2_STD_NTSC_M;
        if (ioctl(g_src_fd, VIDIOC_S_STD, &std) < 0)
            fprintf(stderr, "S_STD failed: %s (continuing)\n",
                    strerror(errno));
        sleep(1);  /* let the chip re-lock to the new standard */
    }

    /* verify the format matches */
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(g_src_fd, VIDIOC_G_FMT, &fmt) < 0) {
        fprintf(stderr, "G_FMT failed: %s\n", strerror(errno));
        close(g_src_fd);
        g_src_fd = -1;
        return -1;
    }
    if ((int)fmt.fmt.pix.width != width || (int)fmt.fmt.pix.height != height) {
        fprintf(stderr, "kernel driver format %dx%d does not match "
                        "expected %dx%d\n",
                fmt.fmt.pix.width, fmt.fmt.pix.height, width, height);
        close(g_src_fd);
        g_src_fd = -1;
        return -1;
    }
    fprintf(stderr, "gvusb2-webcam-kernel: source %s: %dx%d, fourcc "
                    "%c%c%c%c\n",
            srcdev, fmt.fmt.pix.width, fmt.fmt.pix.height,
            (char)(fmt.fmt.pix.pixelformat & 0xff),
            (char)((fmt.fmt.pix.pixelformat >> 8) & 0xff),
            (char)((fmt.fmt.pix.pixelformat >> 16) & 0xff),
            (char)((fmt.fmt.pix.pixelformat >> 24) & 0xff));

    /* set up mmap capture */
    memset(&req, 0, sizeof(req));
    req.count = SRC_NBUFS;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(g_src_fd, VIDIOC_REQBUFS, &req) < 0) {
        fprintf(stderr, "REQBUFS failed: %s\n", strerror(errno));
        close(g_src_fd);
        g_src_fd = -1;
        return -1;
    }
    g_src_count = (int)req.count;

    for (i = 0; i < g_src_count && i < SRC_NBUFS; i++) {
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (ioctl(g_src_fd, VIDIOC_QUERYBUF, &buf) < 0) {
            fprintf(stderr, "QUERYBUF %d failed: %s\n", i, strerror(errno));
            goto fail;
        }
        g_src_map[i] = mmap(NULL, buf.length, PROT_READ, MAP_SHARED,
                            g_src_fd, buf.m.offset);
        if (g_src_map[i] == MAP_FAILED) {
            fprintf(stderr, "mmap %d failed: %s\n", i, strerror(errno));
            goto fail;
        }
        /* queue for capture */
        memset(&buf, 0, sizeof(buf));
        buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index = i;
        if (ioctl(g_src_fd, VIDIOC_QBUF, &buf) < 0) {
            fprintf(stderr, "QBUF %d failed: %s\n", i, strerror(errno));
            goto fail;
        }
    }

    if (ioctl(g_src_fd, VIDIOC_STREAMON, &type) < 0) {
        fprintf(stderr, "STREAMON failed: %s\n", strerror(errno));
        goto fail;
    }

    return 0;

fail:
    for (i = 0; i < SRC_NBUFS; i++) {
        if (g_src_map[i] && g_src_map[i] != MAP_FAILED)
            munmap(g_src_map[i], 0);
        g_src_map[i] = NULL;
    }
    close(g_src_fd);
    g_src_fd = -1;
    g_src_count = 0;
    return -1;
}

static void src_close(void)
{
    enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    int i;

    if (g_src_fd < 0)
        return;
    ioctl(g_src_fd, VIDIOC_STREAMOFF, &type);
    for (i = 0; i < SRC_NBUFS; i++) {
        if (g_src_map[i] && g_src_map[i] != MAP_FAILED)
            munmap(g_src_map[i], 0);
        g_src_map[i] = NULL;
    }
    close(g_src_fd);
    g_src_fd = -1;
    g_src_count = 0;
}

/* dequeue one frame from the kernel source */
static struct v4l2_buffer g_last_vbuf;

static uint8_t *src_get_frame2(size_t *out_len)
{
    if (ioctl(g_src_fd, VIDIOC_DQBUF, &g_last_vbuf) < 0) {
        if (errno == EAGAIN)
            return NULL;
        fprintf(stderr, "DQBUF failed: %s\n", strerror(errno));
        return NULL;
    }
    if ((size_t)g_last_vbuf.index >= SRC_NBUFS ||
        !g_src_map[g_last_vbuf.index])
        return NULL;

    *out_len = g_last_vbuf.bytesused;
    return (uint8_t *)g_src_map[g_last_vbuf.index];
}

static void src_requeue(void)
{
    struct v4l2_buffer buf;
    memset(&buf, 0, sizeof(buf));
    buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    buf.memory = V4L2_MEMORY_MMAP;
    buf.index = g_last_vbuf.index;
    ioctl(g_src_fd, VIDIOC_QBUF, &buf);
}

/* ---- main ---- */
static void usage(FILE *f)
{
    fprintf(f,
"Usage: gvusb2-webcam-kernel [options]\n"
"\n"
"Hybrid capture: the kernel driver captures (full 576/480 lines),\n"
"this tool processes and routes to the akvcam/loopback sink.\n"
"\n"
"Options:\n"
"  -m, --mode RES            640x480 | 720x480 | 720x486 | 720x576 |\n"
"                             720x512 | 720x608  (default 720x576)\n"
"  -i, --input composite|svideo\n"
"                             input select on the KERNEL V4L2 device\n"
"  -s, --source DEV          kernel driver V4L2 device (auto-detected)\n"
"  -d, --loopback DEV        output device override\n"
"  -t, --seconds S           stop after S seconds (default: Ctrl-C)\n"
"  -h, --help                this help\n"
"\n"
"Requires the kernel module loaded (reference/gvusb2-kernel/):\n"
"  sudo insmod reference/gvusb2-kernel/gvusb2-sound.ko || true\n"
"  sudo insmod reference/gvusb2-kernel/gvusb2-video.ko\n");
}

int main(int argc, char **argv)
{
    static const struct option opts[] = {
        { "mode",     required_argument, NULL, 'm' },
        { "input",    required_argument, NULL, 'i' },
        { "source",   required_argument, NULL, 's' },
        { "loopback", required_argument, NULL, 'd' },
        { "seconds",  required_argument, NULL, 't' },
        { "help",     no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };

    const char *srcdev = NULL;
    const char *loopdev = NULL;
    const char *input_arg = "composite";
    long want_seconds = 0;
    int opt;
    int src_w, src_h;
    uint8_t *frame;
    size_t frame_len;
    time_t t_start, t_last;
    uint64_t total_in = 0;

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    while ((opt = getopt_long(argc, argv, "m:i:s:d:t:h", opts, NULL)) != -1) {
        switch (opt) {
        case 'm': {
            unsigned mi;
            for (mi = 0; mi < sizeof(g_modes) / sizeof(g_modes[0]); mi++) {
                if (!strcmp(optarg, g_modes[mi].name)) {
                    g_mode = &g_modes[mi];
                    break;
                }
            }
            if (!g_mode->name || strcmp(g_mode->name, optarg)) {
                fprintf(stderr, "bad --mode '%s'\n", optarg);
                return 2;
            }
            break;
        }
        case 'i':
            input_arg = optarg;
            break;
        case 's':
            srcdev = optarg;
            break;
        case 'd':
            loopdev = optarg;
            break;
        case 't':
            want_seconds = atol(optarg);
            break;
        case 'h':
            usage(stdout);
            return 0;
        default:
            usage(stderr);
            return 2;
        }
    }

    /* auto-detect the kernel driver's V4L2 device if not specified */
    if (!srcdev) {
        FILE *fp;
        char line[256], dev[64];
        fp = popen("v4l2-ctl --list-devices 2>/dev/null", "r");
        if (fp) {
            while (fgets(line, sizeof(line), fp)) {
                if (strstr(line, "gvusb2")) {
                    if (fgets(line, sizeof(line), fp)) {
                        if (sscanf(line, " %63s", dev) == 1) {
                            srcdev = strdup(dev);
                            break;
                        }
                    }
                }
            }
            pclose(fp);
        }
        if (!srcdev) {
            fprintf(stderr, "gvusb2-webcam-kernel: no gvusb2 kernel "
                            "V4L2 device found (is the module loaded?)\n");
            return 1;
        }
    }

    /* source dimensions from the mode's standard */
    src_w = 720;
    src_h = g_mode->ntsc ? 480 : 576;

    /* open the kernel source */
    fprintf(stderr, "gvusb2-webcam-kernel: opening source %s...\n", srcdev);
    if (src_open(srcdev, src_w, src_h) < 0)
        return 1;

    /* set the input on the kernel V4L2 device */
    {
        int input_idx = strcmp(input_arg, "svideo") ? 0 : 1;
        if (ioctl(g_src_fd, VIDIOC_S_INPUT, &input_idx) < 0)
            fprintf(stderr, "  note: S_INPUT failed: %s\n", strerror(errno));
    }

    /* sink: use akvcam if available, else loopback */
    if (access("/dev/video10", W_OK) == 0) {
        g_sink = SINK_AKVCAM;
        if (!loopdev)
            loopdev = "/dev/video10";
    } else {
        g_sink = SINK_LOOPBACK;
        if (!loopdev) {
            static char devbuf[16];
            snprintf(devbuf, sizeof(devbuf), "/dev/video%d",
                     g_mode->dev_nr);
            loopdev = devbuf;
        }
    }

    /* open the sink (same logic as gvusb2-webcam) */
    {
        struct v4l2_format fmt;
        struct v4l2_streamparm parm;
        int out_w = g_mode->w;
        int out_h = g_mode->h;

        g_fd = open(loopdev, O_RDWR | O_NONBLOCK);
        if (g_fd < 0) {
            fprintf(stderr, "gvusb2-webcam-kernel: cannot open %s: %s\n",
                    loopdev, strerror(errno));
            src_close();
            return 1;
        }

        memset(&fmt, 0, sizeof(fmt));
        fmt.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        fmt.fmt.pix.width = out_w;
        fmt.fmt.pix.height = out_h;
        if (g_sink == SINK_AKVCAM) {
            fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_RGB24;
            fmt.fmt.pix.bytesperline = out_w * 3;
            fmt.fmt.pix.sizeimage = out_w * out_h * 3;
            fmt.fmt.pix.field = V4L2_FIELD_NONE;
        } else {
            fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_UYVY;
            fmt.fmt.pix.bytesperline = out_w * 2;
            fmt.fmt.pix.sizeimage = out_w * out_h * 2;
            fmt.fmt.pix.field = V4L2_FIELD_INTERLACED;
        }
        fmt.fmt.pix.colorspace = V4L2_COLORSPACE_SMPTE170M;
        if (ioctl(g_fd, VIDIOC_S_FMT, &fmt) < 0) {
            fprintf(stderr, "S_FMT(%s) failed: %s\n", loopdev,
                    strerror(errno));
            close(g_fd);
            g_fd = -1;
            src_close();
            return 1;
        }

        memset(&parm, 0, sizeof(parm));
        parm.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
        if (!g_mode->ntsc) {
            parm.parm.output.timeperframe.numerator = 1;
            parm.parm.output.timeperframe.denominator = 25;
        } else {
            parm.parm.output.timeperframe.numerator = 1001;
            parm.parm.output.timeperframe.denominator = 30000;
        }
        ioctl(g_fd, VIDIOC_S_PARM, &parm);

        if (g_sink == SINK_AKVCAM && akvcam_output_init(g_fd) < 0) {
            fprintf(stderr, "akvcam output setup failed: %s\n",
                    strerror(errno));
            close(g_fd);
            g_fd = -1;
            src_close();
            return 1;
        }
    }

    fprintf(stderr, "gvusb2-webcam-kernel: %s (kernel, full frame) -> "
                    "%s (\"GV-USB2 %s\"), %dx%d, %s input\n",
            srcdev, loopdev, g_mode->name, g_mode->w, g_mode->h,
            input_arg);
    if (g_mode->vbi)
        fprintf(stderr, "  note: %s needs VBI — extra lines black "
                        "until VBI work lands\n", g_mode->name);

    /* main loop: dequeue from source, transform, write to sink */
    t_start = t_last = time(NULL);
    memset(&g_last_vbuf, 0, sizeof(g_last_vbuf));
    g_last_vbuf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    g_last_vbuf.memory = V4L2_MEMORY_MMAP;

    while (!g_stop) {
        time_t now = time(NULL);

        if (want_seconds > 0 && (long)(now - t_start) >= want_seconds)
            break;

        /* get a frame from the kernel source */
        frame = src_get_frame2(&frame_len);
        if (frame) {
            total_in++;

            /* process and write to the sink */
            frame_cb(frame, frame_len, NULL);
            src_requeue();
        }

        /* pace ourselves if no frame is ready */
        if (!frame)
            usleep(1000);  /* 1 ms poll */

        /* periodic stats */
        if (now - t_last >= 10) {
            fprintf(stderr, "  in=%llu out=%llu drop=%llu\n",
                    (unsigned long long)total_in,
                    (unsigned long long)g_written,
                    (unsigned long long)g_dropped);
            t_last = now;
        }
    }

    /* cleanup */
    if (g_sink == SINK_AKVCAM && g_fd >= 0)
        akvcam_output_fini(g_fd);
    if (g_fd >= 0)
        close(g_fd);
    src_close();

    fprintf(stderr, "gvusb2-webcam-kernel: done — in=%llu out=%llu "
                    "drop=%llu\n",
            (unsigned long long)total_in,
            (unsigned long long)g_written,
            (unsigned long long)g_dropped);
    return 0;
}
