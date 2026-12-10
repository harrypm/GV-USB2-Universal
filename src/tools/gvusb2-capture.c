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

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "../libgvusb2/gvusb2.h"
#include "tool-common.h"

static volatile sig_atomic_t g_stop = 0;
static FILE *g_out = NULL;
static uint64_t g_written = 0;
static uint64_t g_want_frames = 0;   /* --frames: 0 = no limit */
static int g_out_failed = 0;

/* audio: a WAV file (sizes patched at the end) */
static FILE *g_wav = NULL;
static uint64_t g_wav_bytes = 0;
static uint64_t g_wav_next_pos = 0;   /* expected chunk pos (gap check) */
static uint64_t g_wav_gaps = 0;

static void on_sig(int s)
{
    (void)s;
    g_stop = 1;
}

static void put_le(uint8_t *p, uint32_t v, int n)
{
    int i;

    for (i = 0; i < n; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

/* 44-byte PCM WAV header: S16LE, 48 kHz, stereo */
static void wav_header(FILE *f, uint32_t data_bytes)
{
    uint8_t h[44];

    memcpy(h, "RIFF", 4);
    put_le(h + 4, 36 + data_bytes, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    put_le(h + 16, 16, 4);                          /* fmt chunk size */
    put_le(h + 20, 1, 2);                           /* PCM */
    put_le(h + 22, GVUSB2_AUDIO_CHANNELS, 2);
    put_le(h + 24, GVUSB2_AUDIO_RATE, 4);
    put_le(h + 28, GVUSB2_AUDIO_RATE * GVUSB2_AUDIO_FRAME, 4);
    put_le(h + 32, GVUSB2_AUDIO_FRAME, 2);          /* block align */
    put_le(h + 34, 16, 2);                          /* bits */
    memcpy(h + 36, "data", 4);
    put_le(h + 40, data_bytes, 4);
    fwrite(h, 1, sizeof(h), f);
}

static void audio_cb(const gvusb2_audio_chunk *a, void *user)
{
    (void)user;
    if (!g_wav)
        return;
    if (a->pos != g_wav_next_pos)
        g_wav_gaps++;
    g_wav_next_pos = a->pos + a->len / GVUSB2_AUDIO_FRAME;
    if (fwrite(a->data, 1, a->len, g_wav) == a->len)
        g_wav_bytes += a->len;
}

static void frame_cb(uint8_t *frame, size_t len, void *user)
{
    (void)user;
    if (!g_out || g_out_failed)
        return;
    /* the limit is exact: the main loop only polls every 250 ms */
    if (g_want_frames && g_written >= g_want_frames)
        return;
    if (fwrite(frame, 1, len, g_out) != len) {
        fprintf(stderr, "gvusb2-capture: write failed — stopping\n");
        g_out_failed = 1;
        g_stop = 1;
        return;
    }
    g_written++;
    if (g_want_frames && g_written >= g_want_frames)
        g_stop = 1;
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
"  -a, --audio PATH          also capture the line input to a WAV file\n"
"                             (S16LE, 48 kHz, stereo)\n"
"  --audio-only              audio only: no video stream (-o ignored)\n"
"  -n, --frames N            stop after N frames\n"
"  -t, --seconds S           stop after S seconds\n"
"  --brightness N            0..255, default 128 (calibrated level)\n"
"  --contrast N              0..255 = x 1/100 of the calibrated gain,\n"
"                             default 100 (Rec. 601: black 16, white 235)\n"
"  --saturation N            0..255, default 128 (calibrated)\n"
"  --hue N                   0..255, default 128\n"
"  --sharpness N             0..15, default 0\n"
"  --tw REG=VAL              write a TW9910 register after setup (hex or\n"
"                             decimal, repeatable; read back and printed) -\n"
"                             for level calibration, e.g. --tw 0x0c=0xdc\n"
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
        { "tw",             required_argument, NULL, 10  },
        { "audio",          required_argument, NULL, 'a' },
        { "audio-only",     no_argument,       NULL,  9  },
        { "help",           no_argument,       NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };

    gvusb2_ctx *ctx = NULL;
    gvusb2_standard std = GVUSB2_PAL, now_std;
    gvusb2_input input = GVUSB2_COMPOSITE;
    struct std_watch watch = { 0 };
    int auto_std = 1;
    const char *outpath = "-";
    const char *wavpath = NULL;
    int audio_only = 0, audio_running = 0;
    long want_frames = 0, want_seconds = 0, stats_interval = 5;
    int have_bright = 0, have_contrast = 0, have_sat = 0, have_hue = 0,
        have_sharp = 0;
    int bright = 0, contrast = 0, sat = 0, hue = 0, sharp = 0;
    /* --tw REG=VAL, applied after the procamp options */
    unsigned tw_reg[32], tw_val[32];
    int tw_count = 0;
    gvusb2_format vf;
    gvusb2_signal sig;
    size_t frame_size;
    int r, dead = 0;
    gvusb2_stats st;
    time_t t_start, t_last_stats;
    int opt;

    while ((opt = getopt_long(argc, argv, "s:i:o:a:n:t:h", opts, NULL)) != -1) {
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
        case 'n': want_frames = atol(optarg);
                  g_want_frames = want_frames > 0 ? (uint64_t)want_frames : 0;
                  break;
        case 't': want_seconds = atol(optarg); break;
        case 1:  have_bright = 1;    bright = atoi(optarg); break;
        case 2:  have_contrast = 1;  contrast = atoi(optarg); break;
        case 3:  have_sat = 1;       sat = atoi(optarg); break;
        case 4:  have_hue = 1;       hue = atoi(optarg); break;
        case 5:  have_sharp = 1;     sharp = atoi(optarg); break;
        case 6:  stats_interval = atol(optarg); break;
        case 10: {
            char *eq = strchr(optarg, '=');
            if (!eq || tw_count >= 32) {
                fprintf(stderr, "bad --tw '%s' (REG=VAL)\n", optarg);
                return 2;
            }
            tw_reg[tw_count] = (unsigned)strtoul(optarg, NULL, 0);
            tw_val[tw_count] = (unsigned)strtoul(eq + 1, NULL, 0);
            if (tw_reg[tw_count] > 0xff || tw_val[tw_count] > 0xff) {
                fprintf(stderr, "bad --tw '%s' (0..0xff)\n", optarg);
                return 2;
            }
            tw_count++;
            break;
        }
        case 'a': wavpath = optarg; break;
        case 9:  audio_only = 1; break;
        case 'h': usage(stdout); return 0;
        default:  usage(stderr); return 2;
        }
    }
    if (audio_only && !wavpath) {
        fprintf(stderr, "gvusb2-capture: --audio-only needs -a FILE.wav\n");
        return 2;
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
#ifdef _WIN32
    /* raw video on stdout: no CRLF translation */
    _setmode(_fileno(stdout), _O_BINARY);
#endif

    r = gvusb2_open(&ctx);
    if (r) {
        /* no context on failure: the code says it all */
        fprintf(stderr, "gvusb2-capture: open failed: %s\n",
                gvusb2_strerror(r));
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
    for (int i = 0; i < tw_count; i++) {
        uint8_t back = 0;
        r = gvusb2_tw_reg_write(ctx, tw_reg[i], tw_val[i]);
        if (!r)
            r = gvusb2_tw_reg_read(ctx, tw_reg[i], &back);
        fprintf(stderr, "gvusb2-capture: TW9910 0x%02x = 0x%02x -> read back 0x%02x%s\n",
                tw_reg[i], tw_val[i], back, r ? " (I2C error)" : "");
    }

    gvusb2_get_format(ctx, &vf);
    frame_size = (size_t)vf.width * (size_t)vf.height * 2;
    fprintf(stderr, "gvusb2-capture: %dx%d @ %s fps (%s, %d/%d), %s input, "
                    "frame size %zu bytes\n",
            vf.width, vf.height, vf.rate_label, vf.scan_label, vf.fps_num,
            vf.fps_den, input == GVUSB2_SVIDEO ? "S-Video" : "composite",
            frame_size);

    if (audio_only) {
        g_out = NULL;
    } else if (!strcmp(outpath, "-")) {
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

    if (wavpath) {
        g_wav = fopen(wavpath, "wb");
        if (!g_wav) {
            perror(wavpath);
            if (g_out && g_out != stdout)
                fclose(g_out);
            gvusb2_close(ctx);
            return 1;
        }
        wav_header(g_wav, 0);
        r = gvusb2_audio_start(ctx, 0, audio_cb, NULL);
        if (r) {
            fprintf(stderr, "gvusb2-capture: audio failed: %s (%s)\n",
                    gvusb2_strerror(r), gvusb2_last_error(ctx));
            fclose(g_wav);
            if (g_out && g_out != stdout)
                fclose(g_out);
            gvusb2_close(ctx);
            return 1;
        }
        audio_running = 1;
        fprintf(stderr, "gvusb2-capture: audio -> %s (S16LE 48 kHz "
                        "stereo)\n", wavpath);
    }

    if (!audio_only) {
        r = gvusb2_start_streaming(ctx, frame_cb, NULL);
        if (r) {
            fprintf(stderr, "gvusb2-capture: streaming failed: %s (%s)\n",
                    gvusb2_strerror(r), gvusb2_last_error(ctx));
            if (g_out && g_out != stdout)
                fclose(g_out);
            gvusb2_close(ctx);      /* stops audio too */
            if (g_wav)
                fclose(g_wav);
            return 1;
        }
        warn_signal("gvusb2-capture", ctx, std);
    }

    t_start = t_last_stats = time(NULL);
    fprintf(stderr, "gvusb2-capture: streaming (Ctrl-C to stop)...\n");

    while (!g_stop) {
        time_t now;

        usleep(250000);
        if (stream_dead("gvusb2-capture", ctx)) {
            dead = 1;
            break;
        }
        if (audio_only) {
            now = time(NULL);
            if (want_seconds > 0 && (long)(now - t_start) >= want_seconds)
                break;
            continue;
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
    if (audio_running) {
        gvusb2_audio_stats as;

        gvusb2_audio_stop(ctx);
        gvusb2_get_audio_stats(ctx, &as);
        /* patch the RIFF / data sizes now that the length is known */
        if (g_wav_bytes > 0xffffffffull - 36)
            fprintf(stderr, "gvusb2-capture: WARNING: WAV over 4 GB — "
                            "header sizes are not valid\n");
        fseek(g_wav, 0, SEEK_SET);
        wav_header(g_wav, (uint32_t)g_wav_bytes);
        fclose(g_wav);
        fprintf(stderr,
                "gvusb2-capture: audio — %llu bytes written (%.3f s); "
                "device bytes=%llu iso_err=%llu overruns=%llu odd=%llu "
                "gaps=%llu\n",
                (unsigned long long)g_wav_bytes,
                (double)g_wav_bytes / (GVUSB2_AUDIO_RATE * GVUSB2_AUDIO_FRAME),
                (unsigned long long)as.bytes,
                (unsigned long long)as.iso_errors,
                (unsigned long long)as.overruns,
                (unsigned long long)as.odd_packets,
                (unsigned long long)g_wav_gaps);
    }
    if (audio_only) {
        gvusb2_close(ctx);
        return dead ? 1 : 0;
    }

    if (g_out != stdout)
        fclose(g_out);
    else
        fflush(stdout);

    fprintf(stderr,
            "gvusb2-capture: done — %llu frames (%llu bytes) written, "
            "frame size %zu\n"
            "  stats: frames=%llu dropped=%llu desyncs=%llu overflows=%llu "
            "iso_err=%llu urb_err=%llu partial=%llu\n",
            (unsigned long long)g_written,
            (unsigned long long)(g_written * frame_size),
            frame_size,
            (unsigned long long)st.frames,
            (unsigned long long)st.cb_dropped,
            (unsigned long long)st.desyncs,
            (unsigned long long)st.overflows,
            (unsigned long long)st.iso_errors,
            (unsigned long long)st.urb_errors,
            (unsigned long long)st.partial);

    if (g_written == 0 && !dead)
        fprintf(stderr, "gvusb2-capture: WARNING: no frames captured — "
                        "device issue?\n");

    gvusb2_close(ctx);
    return (g_out_failed || dead) ? 1 : 0;
}
