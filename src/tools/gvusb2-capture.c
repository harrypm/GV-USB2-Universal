/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
/*
 * gvusb2-capture — capture raw frames from the GV-USB2 to a file or
 * stdout, with periodic streaming statistics.
 *
 * The dump is headerless packed UYVY 4:2:2 (byte order verified
 * against the kernel driver's register dump on live bars
 * 2026-11-03), two woven fields per frame: 720x480 at 29.97 fps
 * (NTSC, 59.94i) or 720x576 at 25 fps (PAL, 50i).
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <getopt.h>

#include "../libgvusb2/gvusb2.h"
#include "tool-common.h"

static volatile sig_atomic_t g_stop = 0;
static FILE *g_out = NULL;
static uint64_t g_written = 0;
static int g_out_failed = 0;

static void on_sig(int s)
{
    (void)s;
    g_stop = 1;
}

static void frame_cb(uint8_t *frame, size_t len, void *user)
{
    (void)user;
    if (!g_out || g_out_failed)
        return;
    if (fwrite(frame, 1, len, g_out) != len) {
        fprintf(stderr, "gvusb2-capture: write failed — stopping\n");
        g_out_failed = 1;
        g_stop = 1;
        return;
    }
    g_written++;
}

static void usage(FILE *f)
{
    fprintf(f,
"Usage: gvusb2-capture [options]\n"
"\n"
"Capture raw packed-4:2:2 frames from the I-O DATA GV-USB2.\n"
"\n"
"Options:\n"
"  -s, --standard auto|pal|ntsc\n"
"                             video standard (default: auto = detect the\n"
"                             source; stops if it changes mid-capture,\n"
"                             since a raw dump cannot change frame size)\n"
"  --pal / --ntsc            shorthand for --standard\n"
"  -i, --input composite|svideo\n"
"                             input select (default: composite)\n"
"  -o, --output PATH         output file, or '-' for stdout\n"
"                             (default '-', refused on a terminal)\n"
"  -n, --frames N            stop after N frames\n"
"  -t, --seconds S           stop after S seconds\n"
"  --brightness N            0..255, default 128 (device default)\n"
"  --contrast N              0..255, default 128\n"
"  --saturation N            0..255, default 128\n"
"  --hue N                   0..255, default 128\n"
"  --sharpness N             0..15, default 0\n"
"  --stats-interval S        stats line every S seconds (0 = off, default 5)\n"
"  -h, --help                this help\n"
"\n"
"Examples:\n"
"  gvusb2-capture --frames 750 -o captures/clip.yuv\n"
"  gvusb2-capture --ntsc -t 10 | ffplay -f rawvideo -pixel_format uyvy422 \\\n"
"      -video_size 720x480 -framerate 30000/1001 -vf yadif -\n"
"\n"
"Output is interlaced: NTSC 29.97 fps (59.94i), PAL 25 fps (50i).\n");
}

int main(int argc, char **argv)
{
    static const struct option opts[] = {
        { "standard",       required_argument, NULL, 's' },
        { "pal",            no_argument,       NULL,  7  },
        { "ntsc",           no_argument,       NULL,  8  },
        { "input",          required_argument, NULL, 'i' },
        { "output",         required_argument, NULL, 'o' },
        { "frames",         required_argument, NULL, 'n' },
        { "seconds",        required_argument, NULL, 't' },
        { "brightness",     required_argument, NULL,  1  },
        { "contrast",       required_argument, NULL,  2  },
        { "saturation",     required_argument, NULL,  3  },
        { "hue",            required_argument, NULL,  4  },
        { "sharpness",      required_argument, NULL,  5  },
        { "stats-interval", required_argument, NULL,  6  },
        { "help",           no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };

    gvusb2_ctx *ctx = NULL;
    gvusb2_standard std = GVUSB2_PAL, now_std;
    gvusb2_input input = GVUSB2_COMPOSITE;
    struct std_watch watch = { 0 };
    int auto_std = 1;
    const char *outpath = "-";
    long want_frames = 0, want_seconds = 0, stats_interval = 5;
    int have_bright = 0, have_contrast = 0, have_sat = 0, have_hue = 0,
        have_sharp = 0;
    int bright = 0, contrast = 0, sat = 0, hue = 0, sharp = 0;
    gvusb2_format vf;
    gvusb2_signal sig;
    size_t frame_size;
    int r, dead = 0;
    gvusb2_stats st;
    time_t t_start, t_last_stats;
    int opt;

    while ((opt = getopt_long(argc, argv, "s:i:o:n:t:h", opts, NULL)) != -1) {
        switch (opt) {
        case 's':
            auto_std = 0;
            if (!strcmp(optarg, "pal")) std = GVUSB2_PAL;
            else if (!strcmp(optarg, "ntsc")) std = GVUSB2_NTSC;
            else if (!strcmp(optarg, "auto")) auto_std = 1;
            else { fprintf(stderr, "bad --standard '%s'\n", optarg); return 2; }
            break;
        case 7:  std = GVUSB2_PAL;  auto_std = 0; break;   /* --pal */
        case 8:  std = GVUSB2_NTSC; auto_std = 0; break;   /* --ntsc */
        case 'i':
            if (!strcmp(optarg, "composite")) input = GVUSB2_COMPOSITE;
            else if (!strcmp(optarg, "svideo")) input = GVUSB2_SVIDEO;
            else { fprintf(stderr, "bad --input '%s'\n", optarg); return 2; }
            break;
        case 'o': outpath = optarg; break;
        case 'n': want_frames = atol(optarg); break;
        case 't': want_seconds = atol(optarg); break;
        case 1:  have_bright = 1;    bright = atoi(optarg); break;
        case 2:  have_contrast = 1;  contrast = atoi(optarg); break;
        case 3:  have_sat = 1;       sat = atoi(optarg); break;
        case 4:  have_hue = 1;       hue = atoi(optarg); break;
        case 5:  have_sharp = 1;     sharp = atoi(optarg); break;
        case 6:  stats_interval = atol(optarg); break;
        case 'h': usage(stdout); return 0;
        default:  usage(stderr); return 2;
        }
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGPIPE, SIG_IGN);

    r = gvusb2_open(&ctx);
    if (r) {
        fprintf(stderr, "gvusb2-capture: open failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        return 1;
    }

    r = gvusb2_setup(ctx, std, input);
    if (r) {
        fprintf(stderr, "gvusb2-capture: setup failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }

    if (auto_std && auto_standard("gvusb2-capture", ctx, &std) < 0) {
        gvusb2_close(ctx);
        return 1;
    }

    if (have_bright)   gvusb2_set_brightness(ctx, bright);
    if (have_contrast) gvusb2_set_contrast(ctx, contrast);
    if (have_sat)      gvusb2_set_saturation(ctx, sat);
    if (have_hue)      gvusb2_set_hue(ctx, hue);
    if (have_sharp)    gvusb2_set_sharpness(ctx, sharp);

    gvusb2_get_format(ctx, &vf);
    frame_size = (size_t)vf.width * (size_t)vf.height * 2;
    fprintf(stderr, "gvusb2-capture: %dx%d @ %s fps (%s, %d/%d), %s input, "
                    "frame size %zu bytes\n",
            vf.width, vf.height, vf.rate_label, vf.scan_label, vf.fps_num,
            vf.fps_den, input == GVUSB2_SVIDEO ? "S-Video" : "composite",
            frame_size);

    if (!strcmp(outpath, "-")) {
        if (isatty(fileno(stdout))) {
            fprintf(stderr, "gvusb2-capture: refusing to write raw video "
                            "to a terminal — use -o FILE or pipe to a "
                            "player\n");
            gvusb2_close(ctx);
            return 2;
        }
        g_out = stdout;
    } else {
        g_out = fopen(outpath, "wb");
        if (!g_out) {
            perror(outpath);
            gvusb2_close(ctx);
            return 1;
        }
    }

    r = gvusb2_start_streaming(ctx, frame_cb, NULL);
    if (r) {
        fprintf(stderr, "gvusb2-capture: streaming failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        fclose(g_out);
        gvusb2_close(ctx);
        return 1;
    }

    t_start = t_last_stats = time(NULL);
    warn_signal("gvusb2-capture", ctx, std);
    fprintf(stderr, "gvusb2-capture: streaming (Ctrl-C to stop)...\n");

    while (!g_stop) {
        time_t now;

        usleep(250000);
        if (stream_dead("gvusb2-capture", ctx)) {
            dead = 1;
            break;
        }
        /* ~1 s of a locked source of the other standard */
        if (std_changed(ctx, std, &watch, 4, &now_std)) {
            if (auto_std) {
                fprintf(stderr, "gvusb2-capture: source changed to %s — "
                                "stopping (a raw dump cannot change frame "
                                "size; rerun to capture it)\n",
                        std_name(now_std));
                dead = 1;
                break;
            }
            fprintf(stderr, "gvusb2-capture: WARNING: source is now %s but "
                            "capture is forced to %s\n",
                    std_name(now_std), std_name(std));
        }
        gvusb2_get_stats(ctx, &st);

        if (want_frames > 0 && (long)st.frames >= want_frames)
            break;
        now = time(NULL);
        if (want_seconds > 0 &&
            (long)(now - t_start) >= want_seconds)
            break;
        if (stats_interval > 0 && now - t_last_stats >= stats_interval) {
            fprintf(stderr,
                    "  frames=%llu dropped=%llu desyncs=%llu "
                    "overflows=%llu iso_err=%llu urb_err=%llu signal=%s\n",
                    (unsigned long long)st.frames,
                    (unsigned long long)st.cb_dropped,
                    (unsigned long long)st.desyncs,
                    (unsigned long long)st.overflows,
                    (unsigned long long)st.iso_errors,
                    (unsigned long long)st.urb_errors,
                    signal_word(ctx, &sig));
            t_last_stats = now;
        }
    }

    gvusb2_stop_streaming(ctx);
    gvusb2_get_stats(ctx, &st);

    if (g_out != stdout)
        fclose(g_out);
    else
        fflush(stdout);

    fprintf(stderr,
            "gvusb2-capture: done — %llu frames (%llu bytes) written, "
            "frame size %zu\n"
            "  stats: frames=%llu dropped=%llu desyncs=%llu overflows=%llu "
            "iso_err=%llu urb_err=%llu\n",
            (unsigned long long)g_written,
            (unsigned long long)(g_written * frame_size),
            frame_size,
            (unsigned long long)st.frames,
            (unsigned long long)st.cb_dropped,
            (unsigned long long)st.desyncs,
            (unsigned long long)st.overflows,
            (unsigned long long)st.iso_errors,
            (unsigned long long)st.urb_errors);

    if (g_written == 0 && !dead)
        fprintf(stderr, "gvusb2-capture: WARNING: no frames captured — "
                        "device issue?\n");

    gvusb2_close(ctx);
    return (g_out_failed || dead) ? 1 : 0;
}
