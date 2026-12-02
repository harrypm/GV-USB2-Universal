/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-webcam — feed GV-USB2 frames into a virtual camera so the
 * capture stick appears as a normal webcam to every V4L2 application
 * (OBS, Zoom, browsers, ffplay, ...).
 *
 * Sinks (see webcam-shared.h):
 *   - akvcam: one "GV-USB2" device with the full native mode menu
 *     (scripts/load-akvcam.sh) — used automatically when present
 *   - v4l2loopback: one device per native mode
 *     (scripts/reload-loopback.sh)
 *
 * Run as your user and pick "GV-USB2" as camera in any application.
 * Sink writes are non-blocking: if no application is consuming, frames
 * are counted as dropped so USB streaming never stalls.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include <getopt.h>

#include "../libgvusb2/gvusb2.h"
#include "webcam-shared.h"
#include "tool-common.h"

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int s)
{
    (void)s;
    g_stop = 1;
}

static const struct mode_def *native_mode(gvusb2_standard s)
{
    return find_mode(s == GVUSB2_NTSC ? "720x480" : "720x576");
}

static void banner(const char *dev, uint32_t fourcc, gvusb2_input input)
{
    if (g_sink == SINK_AKVCAM)
        fourcc = V4L2_PIX_FMT_RGB24;
    fprintf(stderr, "gvusb2-webcam: GV-USB2 -> %s (\"GV-USB2 %s\"), "
                    "%dx%d @ %s fps (%s), fourcc %c%c%c%c, %s input\n",
            dev, g_mode->name, g_mode->w, g_mode->h,
            g_mode->ntsc ? "29.97" : "25", g_mode->ntsc ? "59.94i" : "50i",
            (char)(fourcc & 0xff), (char)((fourcc >> 8) & 0xff),
            (char)((fourcc >> 16) & 0xff), (char)((fourcc >> 24) & 0xff),
            input == GVUSB2_SVIDEO ? "S-Video" : "composite");
    if (g_mode->vbi)
        fprintf(stderr, "  note: %s needs the VBI window — extra lines "
                        "carry black until the VBI work lands\n",
                g_mode->name);
}

/*
 * Auto-switch: the source changed standard mid-stream. Stop, retune the
 * device, move to the matching mode's sink (a v4l2loopback device has a
 * fixed geometry while consumers hold it, so NTSC and PAL live on
 * different devices; akvcam keeps its one node and is re-formatted),
 * and restart. Returns 0 or -1.
 */
static int switch_standard(gvusb2_ctx *ctx, gvusb2_standard to,
                           int sink_forced, const char *user_dev,
                           uint32_t fourcc, const char **dev)
{
    int r;

    gvusb2_stop_streaming(ctx);
    sink_close();

    r = gvusb2_set_standard(ctx, to);
    if (r) {
        fprintf(stderr, "gvusb2-webcam: switch to %s failed: %s (%s)\n",
                std_name(to), gvusb2_strerror(r), gvusb2_last_error(ctx));
        return -1;
    }
    g_mode = native_mode(to);
    *dev = sink_route(sink_forced, user_dev);
    if (sink_open("gvusb2-webcam", *dev, fourcc) < 0)
        return -1;
    r = gvusb2_start_streaming(ctx, frame_cb, NULL);
    if (r) {
        fprintf(stderr, "gvusb2-webcam: restart failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        return -1;
    }
    return 0;
}

static void usage(FILE *f)
{
    fprintf(f,
"Usage: gvusb2-webcam [options]\n"
"\n"
"Expose the GV-USB2 as a normal webcam: via akvcam (one device, full\n"
"mode menu) when loaded, else via labeled v4l2loopback devices — one\n"
"per native SD mode (OBS lists them by name).\n"
"\n"
"Options:\n"
"  -m, --mode RES            640x480 | 720x480 | 720x486 | 720x576 |\n"
"                             720x512 | 720x608. Routes to the matching\n"
"                             device and fixes the capture standard.\n"
"  -s, --standard auto|pal|ntsc\n"
"                             default auto: detect the source (720x480\n"
"                             NTSC / 720x576 PAL) and follow it if it\n"
"                             changes mid-stream. pal/ntsc = --mode\n"
"                             720x576 / 720x480, no switching.\n"
"  --pal / --ntsc            same as --standard pal / ntsc\n"
"  -i, --input composite|svideo\n"
"                             input select (default: composite)\n"
"  --sink akvcam|loopback    force the sink (default: akvcam if\n"
"                             " AKVCAM_OUTPUT_NODE " is writable)\n"
"  -d, --loopback DEV        override the auto-routed sink device\n"
"                             (alias: --output-node)\n"
"  -f, --fourcc uyvy|yuyv    loopback pixel format (default uyvy,\n"
"                             verified; akvcam always takes RGB24)\n"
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
    gvusb2_standard std;
    gvusb2_input input = GVUSB2_COMPOSITE;
    const char *loopdev = NULL;   /* default: auto-route by mode/sink */
    const char *user_dev = NULL;  /* -d / --output-node override */
    int auto_std = 1;
    struct std_watch watch = { 0 };
    gvusb2_standard now_std;
    uint32_t fourcc = V4L2_PIX_FMT_UYVY;   /* verified vs kernel dump 2026-11-03 */
    int sink_forced = 0;
    long want_seconds = 0;
    int have_bright = 0, have_contrast = 0, have_sat = 0, have_hue = 0,
        have_sharp = 0;
    int bright = 0, contrast = 0, sat = 0, hue = 0, sharp = 0;
    gvusb2_stats st;
    time_t t_start, t_last_report;
    int r, dead = 0;
    int opt;

    while ((opt = getopt_long(argc, argv, "m:s:i:d:f:t:h", opts, NULL)) != -1) {
        switch (opt) {
        case 'm':
            auto_std = 0;
            if (!(g_mode = find_mode(optarg))) {
                fprintf(stderr, "bad --mode '%s' (valid: " MODE_NAMES ")\n",
                        optarg);
                return 2;
            }
            break;
        case 's':
            auto_std = 0;
            if (!strcmp(optarg, "pal")) g_mode = find_mode("720x576");
            else if (!strcmp(optarg, "ntsc")) g_mode = find_mode("720x480");
            else if (!strcmp(optarg, "auto")) auto_std = 1;
            else { fprintf(stderr, "bad --standard\n"); return 2; }
            break;
        case 7:  g_mode = find_mode("720x576"); auto_std = 0; break;
        case 8:  g_mode = find_mode("720x480"); auto_std = 0; break;
        case 'i':
            if (!strcmp(optarg, "composite")) input = GVUSB2_COMPOSITE;
            else if (!strcmp(optarg, "svideo")) input = GVUSB2_SVIDEO;
            else { fprintf(stderr, "bad --input\n"); return 2; }
            break;
        case 'd': user_dev = optarg; break;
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
            sink_forced = 1;
            break;
        case 11: /* --output-node */
            user_dev = optarg;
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

    /* the mode determines the capture standard (auto may change it) */
    std = g_mode->ntsc ? GVUSB2_NTSC : GVUSB2_PAL;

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
    if (auto_std) {
        if (auto_standard("gvusb2-webcam", ctx, &std) < 0) {
            gvusb2_close(ctx);
            return 1;
        }
        g_mode = native_mode(std);
    }
    loopdev = sink_route(sink_forced, user_dev);

    if (have_bright)   gvusb2_set_brightness(ctx, bright);
    if (have_contrast) gvusb2_set_contrast(ctx, contrast);
    if (have_sat)      gvusb2_set_saturation(ctx, sat);
    if (have_hue)      gvusb2_set_hue(ctx, hue);
    if (have_sharp)    gvusb2_set_sharpness(ctx, sharp);

    if (sink_open("gvusb2-webcam", loopdev, fourcc) < 0) {
        gvusb2_close(ctx);
        return 1;
    }

    r = gvusb2_start_streaming(ctx, frame_cb, NULL);
    if (r) {
        fprintf(stderr, "gvusb2-webcam: streaming failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        sink_close();
        gvusb2_close(ctx);
        return 1;
    }
    banner(loopdev, fourcc, input);
    if (auto_std)
        fprintf(stderr, "  auto standard: will follow the source "
                        "(Ctrl-C to stop)\n");

    warn_signal("gvusb2-webcam", ctx, std);
    t_start = t_last_report = time(NULL);

    while (!g_stop) {
        time_t now = time(NULL);

        if (want_seconds > 0 && (long)(now - t_start) >= want_seconds)
            break;
        usleep(500000);
        if (stream_dead("gvusb2-webcam", ctx)) {
            dead = 1;
            break;
        }
        /* ~1 s (2 polls) of a locked source of the other standard */
        if (std_changed(ctx, std, &watch, 2, &now_std)) {
            if (!auto_std) {
                fprintf(stderr, "gvusb2-webcam: WARNING: source is now %s "
                                "but the mode is fixed to %s\n",
                        std_name(now_std), g_mode->name);
            } else {
                fprintf(stderr, "gvusb2-webcam: source changed to %s — "
                                "switching\n", std_name(now_std));
                if (switch_standard(ctx, now_std, sink_forced, user_dev,
                                    fourcc, &loopdev) < 0) {
                    dead = 1;
                    break;
                }
                std = now_std;
                banner(loopdev, fourcc, input);
            }
        }
        if (now - t_last_report >= 10) {
            gvusb2_signal sig;

            gvusb2_get_stats(ctx, &st);
            fprintf(stderr, "  frames=%llu (written %llu, sink-dropped %llu, "
                            "busy-dropped %llu) desyncs=%llu iso_err=%llu "
                            "urb_err=%llu signal=%s\n",
                    (unsigned long long)st.frames,
                    (unsigned long long)g_written,
                    (unsigned long long)g_dropped,
                    (unsigned long long)st.cb_dropped,
                    (unsigned long long)st.desyncs,
                    (unsigned long long)st.iso_errors,
                    (unsigned long long)st.urb_errors,
                    signal_word(ctx, &sig));
            t_last_report = now;
        }
    }

    gvusb2_stop_streaming(ctx);
    gvusb2_get_stats(ctx, &st);
    sink_close();

    fprintf(stderr,
            "gvusb2-webcam: stopped — %llu frames written to %s, "
            "%llu dropped (no consumer), device frames=%llu\n",
            (unsigned long long)g_written, loopdev,
            (unsigned long long)g_dropped,
            (unsigned long long)st.frames);

    gvusb2_close(ctx);
    return dead ? 1 : 0;
}
