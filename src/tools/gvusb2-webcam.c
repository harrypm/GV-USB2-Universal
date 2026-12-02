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
"                             720x512 | 720x608  (default 720x576).\n"
"                             Routes to the matching device and sets\n"
"                             the capture standard automatically.\n"
"  -s, --standard pal|ntsc   shorthand for --mode 720x576 / 720x480\n"
"  --pal / --ntsc            same\n"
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
            if (!(g_mode = find_mode(optarg))) {
                fprintf(stderr, "bad --mode '%s' (valid: " MODE_NAMES ")\n",
                        optarg);
                return 2;
            }
            break;
        case 's':
            if (!strcmp(optarg, "pal")) g_mode = find_mode("720x576");
            else if (!strcmp(optarg, "ntsc")) g_mode = find_mode("720x480");
            else { fprintf(stderr, "bad --standard\n"); return 2; }
            break;
        case 7:  g_mode = find_mode("720x576"); break;   /* --pal */
        case 8:  g_mode = find_mode("720x480"); break;   /* --ntsc */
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
            sink_forced = 1;
            break;
        case 11: /* --output-node */
            loopdev = optarg;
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

    /* the mode determines the capture standard */
    std = g_mode->ntsc ? GVUSB2_NTSC : GVUSB2_PAL;
    loopdev = sink_route(sink_forced, loopdev);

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
    if (g_sink == SINK_AKVCAM)
        fourcc = V4L2_PIX_FMT_RGB24;

    fprintf(stderr, "gvusb2-webcam: GV-USB2 -> %s (\"GV-USB2 %s\"), "
                    "%dx%d @ %s fps (%s), fourcc %c%c%c%c, %s input "
                    "(Ctrl-C to stop)\n",
            loopdev, g_mode->name, g_mode->w, g_mode->h,
            g_mode->ntsc ? "29.97" : "25", g_mode->ntsc ? "59.94i" : "50i",
            (char)(fourcc & 0xff), (char)((fourcc >> 8) & 0xff),
            (char)((fourcc >> 16) & 0xff), (char)((fourcc >> 24) & 0xff),
            input == GVUSB2_SVIDEO ? "S-Video" : "composite");
    if (g_mode->vbi)
        fprintf(stderr, "  note: %s needs the VBI window — extra lines "
                        "carry black until the VBI work lands\n",
                g_mode->name);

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
