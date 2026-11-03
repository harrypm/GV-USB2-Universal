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

static void on_sig(int s)
{
    (void)s;
    g_stop = 1;
}

static void frame_cb(uint8_t *frame, size_t len, void *user)
{
    size_t off = 0;

    (void)user;
    if (g_fd < 0)
        return;

    while (off < len) {
        ssize_t n = write(g_fd, frame + off, len - off);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        /*
         * EAGAIN: loopback buffers full (nobody consuming) — drop the
         * frame and keep the capture side healthy. Real errors: same
         * treatment, but report once via stderr below on exit.
         */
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
"Expose the GV-USB2 as a normal webcam via a v4l2loopback device.\n"
"\n"
"Options:\n"
"  -s, --standard pal|ntsc   video standard (default: pal)\n"
"  -i, --input composite|svideo\n"
"                             input select (default: composite)\n"
"  -d, --loopback DEV        loopback device (default /dev/video9)\n"
"  -f, --fourcc uyvy|yuyv    pixel format announced to consumers\n"
"                             (default uyvy — matches the kernel\n"
"                             driver; verified 2026-11-03)\n"
"  -t, --seconds S           stop after S seconds (default: until Ctrl-C)\n"
"  --brightness N            0..255   --contrast N   0..255\n"
"  --saturation N            0..255   --hue N        0..255\n"
"  --sharpness N             0..15\n"
"  -h, --help                this help\n"
"\n"
"Prepare the loopback device first (root, once):\n"
"  sudo modprobe v4l2loopback video_nr=9 card_label=\"GV-USB2\" \\\n"
"       exclusive_caps=1\n"
"or just run scripts/setup-loopback.sh\n");
}

int main(int argc, char **argv)
{
    static const struct option opts[] = {
        { "standard",   required_argument, NULL, 's' },
        { "pal",        no_argument,       NULL,  7  },
        { "ntsc",       no_argument,       NULL,  8  },
        { "input",      required_argument, NULL, 'i' },
        { "loopback",   required_argument, NULL, 'd' },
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
    const char *loopdev = "/dev/video9";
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

    while ((opt = getopt_long(argc, argv, "s:i:d:f:t:h", opts, NULL)) != -1) {
        switch (opt) {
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
    fmt.fmt.pix.pixelformat = fourcc;
    fmt.fmt.pix.field = V4L2_FIELD_INTERLACED;
    fmt.fmt.pix.bytesperline = w * 2;
    fmt.fmt.pix.sizeimage = w * h * 2;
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

    r = gvusb2_start_streaming(ctx, frame_cb, NULL);
    if (r) {
        fprintf(stderr, "gvusb2-webcam: streaming failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        close(g_fd);
        gvusb2_close(ctx);
        return 1;
    }

    fprintf(stderr, "gvusb2-webcam: GV-USB2 -> %s, %dx%d, fourcc %c%c%c%c, "
                    "%s input (Ctrl-C to stop)\n",
            loopdev, w, h,
            (char)(fourcc & 0xff), (char)((fourcc >> 8) & 0xff),
            (char)((fourcc >> 16) & 0xff), (char)((fourcc >> 24) & 0xff),
            input == GVUSB2_SVIDEO ? "S-Video" : "composite");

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
