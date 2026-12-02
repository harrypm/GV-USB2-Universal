/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-tune — interactive TW9910 tuning console with LIVE preview.
 *
 * Starts the GV-USB2 -> v4l2loopback feed (watch it in OBS/ffplay while
 * you type), then reads commands from stdin. Every register write
 * applies instantly — the next frame in your preview shows the change.
 *
 * Commands:
 *   w REG VAL     write TW9910 register    (hex, e.g. "w 1c 04")
 *   r REG         read  TW9910 register     (e.g. "r 1d")
 *   sat VAL       set both saturation regs 0x13/0x14 (e.g. "sat c0")
 *   kill VAL      set colour-killer 0x2a
 *   ac2 VAL       set ACNTL2 0x1a
 *   ckill/minor aliases are case-insensitive; q or EOF to quit.
 *
 * Typical session (second terminal):
 *   ./gvusb2-tune --pal --input composite
 *   ffplay /dev/video9
 *   w 1c 04
 *   sat c0
 *   ...tell the agent what you see after each change...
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

#include "../libgvusb2/gvusb2.h"

static int g_fd = -1;
static volatile sig_atomic_t g_stop = 0;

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
        return; /* EAGAIN: no consumer — drop */
    }
}

static void usage(FILE *f)
{
    fprintf(f,
"Usage: gvusb2-tune [--pal|--ntsc] [--input composite|svideo]\n"
"                   [--loopback /dev/video9]\n"
"\n"
"Interactive register console with live preview. Open OBS or\n"
"'ffplay /dev/video9' in another window, then type commands here:\n"
"  w REG VAL   write register (hex)      r REG   read register (hex)\n"
"  sat VAL     set 0x13/0x14             kill VAL  set 0x2a\n"
"  ac2 VAL     set 0x1a                  q        quit\n");
}

int main(int argc, char **argv)
{
    gvusb2_ctx *ctx = NULL;
    gvusb2_standard std = GVUSB2_PAL;
    gvusb2_input input = GVUSB2_COMPOSITE;
    const char *loopdev = "/dev/video9";
    struct v4l2_format fmt;
    gvusb2_stats st;
    time_t t_last;
    char line[256];
    gvusb2_format vf;
    int r, w, h;
    int i;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--pal")) std = GVUSB2_PAL;
        else if (!strcmp(argv[i], "--ntsc")) std = GVUSB2_NTSC;
        else if (!strcmp(argv[i], "--input") && i + 1 < argc) {
            if (!strcmp(argv[++i], "svideo")) input = GVUSB2_SVIDEO;
            else input = GVUSB2_COMPOSITE;
        } else if (!strcmp(argv[i], "--loopback") && i + 1 < argc)
            loopdev = argv[++i];
        else {
            usage(stderr);
            return 2;
        }
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    r = gvusb2_open(&ctx);
    if (r) {
        fprintf(stderr, "gvusb2-tune: open failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        return 1;
    }
    r = gvusb2_setup(ctx, std, input);
    if (r) {
        fprintf(stderr, "gvusb2-tune: setup failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }
    gvusb2_get_format(ctx, &vf);
    w = vf.width;
    h = vf.height;

    g_fd = open(loopdev, O_RDWR | O_NONBLOCK);
    if (g_fd < 0) {
        fprintf(stderr, "gvusb2-tune: cannot open %s: %s\n",
                loopdev, strerror(errno));
        gvusb2_close(ctx);
        return 1;
    }
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    fmt.fmt.pix.width = w;
    fmt.fmt.pix.height = h;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_UYVY;
    fmt.fmt.pix.field = V4L2_FIELD_INTERLACED;
    fmt.fmt.pix.bytesperline = w * 2;
    fmt.fmt.pix.sizeimage = w * h * 2;
    fmt.fmt.pix.colorspace = V4L2_COLORSPACE_SMPTE170M;
    if (ioctl(g_fd, VIDIOC_S_FMT, &fmt) < 0) {
        fprintf(stderr, "gvusb2-tune: S_FMT(%s): %s\n",
                loopdev, strerror(errno));
        close(g_fd);
        gvusb2_close(ctx);
        return 1;
    }

    r = gvusb2_start_streaming(ctx, frame_cb, NULL);
    if (r) {
        fprintf(stderr, "gvusb2-tune: streaming failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        close(g_fd);
        gvusb2_close(ctx);
        return 1;
    }

    fprintf(stderr,
"gvusb2-tune: LIVE feed running -> %s (%dx%d). Open OBS/ffplay on it.\n"
"Register commands on stdin ('w 1c 04', 'sat c0', 'r 1d', 'q').\n",
            loopdev, w, h);

    t_last = time(NULL);
    while (!g_stop && fgets(line, sizeof(line), stdin)) {
        char cmd[32], arg1[32], arg2[32];
        int nw;
        unsigned reg, val;
        uint8_t cur;

        nw = sscanf(line, "%31s %31s %31s", cmd, arg1, arg2);
        if (nw <= 0)
            continue;
        if (!strcmp(cmd, "q") || !strcmp(cmd, "quit"))
            break;

        if (!strcmp(cmd, "w") && nw >= 3 &&
            sscanf(arg1, "%x", &reg) == 1 &&
            sscanf(arg2, "%x", &val) == 1) {
            r = gvusb2_tw_reg_write_live(ctx, reg, val);
            fprintf(stderr, "w 0x%02x = 0x%02x: %s\n", reg, val,
                    r ? gvusb2_last_error(ctx) : "ok");
        } else if (!strcmp(cmd, "r") && nw >= 2 &&
                   sscanf(arg1, "%x", &reg) == 1 &&
                   gvusb2_tw_reg_read(ctx, reg, &cur) == 0) {
            fprintf(stderr, "r 0x%02x = 0x%02x\n", reg, cur);
        } else if (!strcmp(cmd, "sat") && nw >= 2 &&
                   sscanf(arg1, "%x", &val) == 1) {
            gvusb2_tw_reg_write_live(ctx, 0x13, val);
            r = gvusb2_tw_reg_write_live(ctx, 0x14, val);
            fprintf(stderr, "sat 0x%02x (0x13/0x14): %s\n", val,
                    r ? gvusb2_last_error(ctx) : "ok");
        } else if (!strcmp(cmd, "kill") && nw >= 2 &&
                   sscanf(arg1, "%x", &val) == 1) {
            r = gvusb2_tw_reg_write_live(ctx, 0x2a, val);
            fprintf(stderr, "ckill 0x%02x: %s\n", val,
                    r ? gvusb2_last_error(ctx) : "ok");
        } else if (!strcmp(cmd, "ac2") && nw >= 2 &&
                   sscanf(arg1, "%x", &val) == 1) {
            r = gvusb2_tw_reg_write_live(ctx, 0x1a, val);
            fprintf(stderr, "acntl2 0x%02x: %s\n", val,
                    r ? gvusb2_last_error(ctx) : "ok");
        } else {
            fprintf(stderr, "unrecognised: %s", line);
        }

        if (time(NULL) - t_last >= 10) {
            gvusb2_get_stats(ctx, &st);
            fprintf(stderr, "  [frames=%llu]\n",
                    (unsigned long long)st.frames);
            t_last = time(NULL);
        }
    }

    gvusb2_stop_streaming(ctx);
    gvusb2_get_stats(ctx, &st);
    fprintf(stderr, "gvusb2-tune: stopped (device frames=%llu)\n",
            (unsigned long long)st.frames);
    close(g_fd);
    gvusb2_close(ctx);
    return 0;
}
