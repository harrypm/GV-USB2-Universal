/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * gvusb2-capture — capture raw frames from the GV-USB2 to a file or
 * stdout, with periodic streaming statistics.
 *
 * The dump is headerless packed UYVY 4:2:2 (byte order verified
 * against the kernel driver's register dump on live bars
 * 2026-11-03), two woven fields per frame: 720x480 at 29.97 fps
 * (NTSC, 59.94i) or 720x576 at 25 fps (PAL, 50i).
 *
 * --mkv writes a live Matroska stream instead: the picture and the line
 * input together, timestamped (mkv-live.h) - what a recorder reads from
 * a pipe, e.g. vrecord's direct GV-USB2 input on macOS.
 *
 * The input and the picture controls come from the shared controls file
 * (shared-controls.h), re-read while capturing, so another program's
 * Device controls panel adjusts a running capture; the signal status goes
 * the other way. Options given here win over the file.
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
#include "mkv-live.h"
#include "shared-controls.h"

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

/* --mkv: the live Matroska stream (video + audio) */
static struct mkv_live g_mkv;
static int g_mkv_on = 0;

static void mkv_frame_cb(const gvusb2_frame *f, void *user)
{
    (void)user;
    if (g_want_frames && g_mkv.frames >= g_want_frames)
        return;
    mkv_live_video(&g_mkv, f);
    if (mkv_live_failed(&g_mkv)) {
        g_out_failed = 1;
        g_stop = 1;
        return;
    }
    g_written = g_mkv.frames;
    if (g_want_frames && g_written >= g_want_frames)
        g_stop = 1;
}

static void mkv_audio_cb(const gvusb2_audio_chunk *a, void *user)
{
    (void)user;
    mkv_live_audio(&g_mkv, a);
}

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

/*
 * Apply what changed in the shared controls file since the last poll,
 * except what an option set. Logged, so the recorder's log shows it.
 */
static void follow_shared(gvusb2_ctx *ctx, struct shared_controls *applied,
                          int have_input, const int *have)
{
    struct shared_controls now;
    int r;

    if (sc_load(&now))
        return;     /* no file (yet): keep what is applied */
    if (!have_input && now.input != applied->input) {
        r = gvusb2_set_input(ctx, now.input);
        fprintf(stderr, "gvusb2-capture: input %s%s\n",
                now.input == GVUSB2_SVIDEO ? "S-Video" : "composite",
                r ? " (refused)" : "");
        if (!r)
            applied->input = now.input;
    }
    for (int i = 0; i < SC_COUNT; i++) {
        if (have[i] || now.v[i] == applied->v[i])
            continue;
        r = sc_apply(ctx, i, now.v[i]);
        fprintf(stderr, "gvusb2-capture: %s %d%s\n", sc_names[i], now.v[i],
                r ? " (refused)" : "");
        if (!r)
            applied->v[i] = now.v[i];
    }
}

/* the signal status for other programs (shared-controls.h) */
static void publish_status(gvusb2_ctx *ctx, int streaming,
                           gvusb2_standard std, gvusb2_input input,
                           const gvusb2_stats *st)
{
    struct sc_status s;
    gvusb2_signal sig;

    memset(&s, 0, sizeof(s));
    s.streaming = streaming;
    s.standard_pal = std == GVUSB2_PAL;
    s.input_svideo = input == GVUSB2_SVIDEO;
    if (gvusb2_get_signal(ctx, &sig) == GVUSB2_OK) {
        s.present = sig.present;
        s.locked = sig.locked;
        s.is50hz = sig.is_50hz;
        s.raw = sig.raw;
    }
    if (g_mkv_on) {
        s.frames = g_mkv.frames;
        s.missing = g_mkv.dropped;
    } else {
        s.frames = st->frames;
        s.missing = st->cb_dropped;
    }
    sc_publish(&s);
}

/* The lock's figures as they were while the capture still ran: stopping the
 * video puts the lock back to measuring, so asking afterwards would always
 * read "not locked". Taken just before gvusb2_stop_streaming(). */
static gvusb2_audio_lock_stats g_lock_end;

/* in the end summary: what the lock did, when it was on */
static void print_audio_lock(void)
{
    const gvusb2_audio_lock_stats lk = g_lock_end;

    if (lk.mode == GVUSB2_AUDIO_LOCK_OFF)
        return;
    fprintf(stderr,
            "  audio lock (%s): %s at the end, ratio %+.1f ppm, error "
            "%+.3f ms, in=%llu out=%llu frames, slips=%llu, resyncs=%llu\n",
            lk.mode == GVUSB2_AUDIO_LOCK_SLIP ? "slip" : "resample",
            lk.state == 2 ? "locked" : lk.state == 1 ? "acquiring"
                                                     : "measuring / no video",
            lk.ratio_ppm, lk.error_ms,
            (unsigned long long)lk.in_frames,
            (unsigned long long)lk.out_frames,
            (unsigned long long)lk.slips, (unsigned long long)lk.resyncs);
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
"  --mkv                     write a live Matroska stream to -o: the\n"
"                             picture (rawvideo UYVY, interlaced, top field\n"
"                             first) and the line input (PCM 48 kHz stereo)\n"
"                             with timestamps - for ffmpeg -f matroska -i -\n"
"  --no-audio                with --mkv: the picture only\n"
"  --audio-lock off|resample|slip\n"
"                            lock the audio to the video clock, so their\n"
"                             counts do not drift apart (docs/AV-LOCK.md);\n"
"                             default resample on Windows, off on the\n"
"                             other systems; GVUSB2_AUDIO_LOCK overrides\n"
"  --vbi                     VBI output frame mode: 32 more rows on top\n"
"                             carrying the 16 VBI lines of each field\n"
"                             (PAL 720x608, lines 7-22 / 320-335; NTSC\n"
"                             720x512, lines 7-22 / 270-285), the picture\n"
"                             below - the D-10 / IMX rasters\n"
"  --list                    print one line per GV-USB2 plugged in, without\n"
"                             opening it (also while another program\n"
"                             captures), and exit\n"
"  --detect                  open the stick, print the source's standard\n"
"                             (PAL, NTSC, or none: no signal) and exit\n"
"  -n, --frames N            stop after N frames\n"
"  -t, --seconds S           stop after S seconds\n"
"  --brightness N            0..255, default 128 (calibrated level)\n"
"  --contrast N              0..255 = x 1/100 of the calibrated gain,\n"
"                             default 100 (Rec. 601: black 16, white 235)\n"
"  --saturation N            0..255, default 128 (calibrated)\n"
"  --hue N                   0..255, default 128\n"
"  --sharpness N             0..15, default 0\n"
"                             (without these options, the input and the\n"
"                             picture controls come from the shared\n"
"                             controls file, and changes to it apply while\n"
"                             capturing - see --no-shared)\n"
"  --no-shared               neither read the shared controls file nor\n"
"                             publish the signal status\n"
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
"  gvusb2-capture --mkv | ffplay -f matroska -vf yadif -\n"
"  gvusb2-capture --vbi --mkv -t 10 -o vbi.mkv      (720x608 / 720x512)\n"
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
        { "mkv",            no_argument,       NULL, 11  },
        { "no-audio",       no_argument,       NULL, 12  },
        { "list",           no_argument,       NULL, 13  },
        { "detect",         no_argument,       NULL, 14  },
        { "no-shared",      no_argument,       NULL, 15  },
        { "audio-lock",     required_argument, NULL, 16  },
        { "vbi",            no_argument,       NULL, 17  },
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
    int mkv = 0, no_audio = 0, list_only = 0, detect_only = 0;
    gvusb2_audio_lock audio_lock = GVUSB2_AUDIO_LOCK_OFF;
    int audio_lock_given = 0;   /* else the library's default */
    int vbi = 0;
    long want_frames = 0, want_seconds = 0, stats_interval = 5;
    /* per control (shared-controls.h order): set by an option here */
    int have[SC_COUNT] = { 0 }, have_input = 0, shared = 1;
    int value[SC_COUNT] = { 0 };
    /* the shared controls file, and what was last applied from it */
    struct shared_controls shc, applied;
    gvusb2_standard warned_std = GVUSB2_PAL;
    int warned = 0;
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
            have_input = 1;
            break;
        case 'o': outpath = optarg; break;
        case 'n': want_frames = atol(optarg);
                  g_want_frames = want_frames > 0 ? (uint64_t)want_frames : 0;
                  break;
        case 't': want_seconds = atol(optarg); break;
        case 1: case 2: case 3: case 4: case 5:   /* procamp */
            have[opt - 1] = 1;
            value[opt - 1] = atoi(optarg);
            break;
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
        case 11: mkv = 1; break;
        case 12: no_audio = 1; break;
        case 13: list_only = 1; break;
        case 14: detect_only = 1; break;
        case 15: shared = 0; break;
        case 16:
            audio_lock_given = 1;
            if (!strcmp(optarg, "off")) audio_lock = GVUSB2_AUDIO_LOCK_OFF;
            else if (!strcmp(optarg, "resample")) audio_lock = GVUSB2_AUDIO_LOCK_RESAMPLE;
            else if (!strcmp(optarg, "slip")) audio_lock = GVUSB2_AUDIO_LOCK_SLIP;
            else {
                fprintf(stderr, "bad --audio-lock '%s' (off, resample, slip)\n", optarg);
                return 2;
            }
            break;
        case 17: vbi = 1; break;
        case 'h': usage(stdout); return 0;
        default:  usage(stderr); return 2;
        }
    }
    if (audio_only && !wavpath) {
        fprintf(stderr, "gvusb2-capture: --audio-only needs -a FILE.wav\n");
        return 2;
    }
    if (mkv && (audio_only || wavpath)) {
        fprintf(stderr, "gvusb2-capture: --mkv carries the audio itself "
                        "(no -a / --audio-only; --no-audio for none)\n");
        return 2;
    }

    if (list_only) {
        int n = gvusb2_count_devices();

        if (n < 0) {
            fprintf(stderr, "gvusb2-capture: cannot list USB devices: %s\n",
                    gvusb2_strerror(n));
            return 1;
        }
        for (int i = 0; i < n; i++)
            printf("GV-USB2 %d\n", i + 1);
        return 0;
    }

    /* the shared controls under the options given here */
    sc_set_defaults(&shc);
    if (shared)
        sc_load(&shc);
    if (have_input)
        shc.input = input;
    else
        input = shc.input;
    for (int i = 0; i < SC_COUNT; i++)
        if (have[i])
            shc.v[i] = value[i];
    applied = shc;

#ifdef _WIN32
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
#else
    {
        /* no SA_RESTART: Ctrl-C / SIGTERM also end an -o FIFO open that
           is still waiting for its reader */
        struct sigaction sa;

        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = on_sig;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
    }
#endif
#ifdef SIGPIPE
    signal(SIGPIPE, SIG_IGN);
#endif
#ifdef _WIN32
    /* raw video on stdout: no CRLF translation */
    _setmode(_fileno(stdout), _O_BINARY);
#endif

    /*
     * --mkv to a path: open it before the device. A FIFO blocks here until
     * its reader opens it, and the stick is only taken once someone reads
     * (a recorder that starts this ahead of its own ffmpeg).
     */
    if (mkv && !detect_only && strcmp(outpath, "-")) {
        g_out = fopen(outpath, "wb");
        if (!g_out) {
            perror(outpath);
            return 1;
        }
    }

    r = gvusb2_open(&ctx);
    if (r) {
        if (g_out)
            fclose(g_out);
        /* no context on failure: the code says it all */
        fprintf(stderr, "gvusb2-capture: open failed: %s\n",
                gvusb2_strerror(r));
        return 1;
    }

    /* before setup: the setup then programs the VBI window directly */
    if (vbi && !detect_only)
        gvusb2_set_vbi(ctx, 1);

    r = gvusb2_setup(ctx, std, input);
    if (r) {
        fprintf(stderr, "gvusb2-capture: setup failed: %s (%s)\n",
                gvusb2_strerror(r), gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }

    if (detect_only) {
        gvusb2_standard found;

        r = gvusb2_detect_standard(ctx, 1500, &found);
        if (r == GVUSB2_ERR_NO_SIGNAL) {
            printf("none\n");
            r = GVUSB2_OK;
        } else if (r == GVUSB2_OK) {
            printf("%s\n", std_name(found));
        } else {
            fprintf(stderr, "gvusb2-capture: detection failed: %s (%s)\n",
                    gvusb2_strerror(r), gvusb2_last_error(ctx));
        }
        gvusb2_close(ctx);
        return r ? 1 : 0;
    }

    if (auto_std && auto_standard("gvusb2-capture", ctx, &std) < 0) {
        gvusb2_close(ctx);
        return 1;
    }

    for (int i = 0; i < SC_COUNT; i++) {
        if (shc.v[i] == sc_defaults[i])
            continue;               /* setup left the default */
        r = sc_apply(ctx, i, shc.v[i]);
        fprintf(stderr, "gvusb2-capture: %s %d%s\n", sc_names[i], shc.v[i],
                r ? " (refused)" : "");
    }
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
                    "frame size %zu bytes%s\n",
            vf.width, vf.height, vf.rate_label, vf.scan_label, vf.fps_num,
            vf.fps_den, input == GVUSB2_SVIDEO ? "S-Video" : "composite",
            frame_size, vf.vbi_rows ? ", VBI lines in the top 32 rows" : "");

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
    } else if (!g_out) {
        g_out = fopen(outpath, "wb");
        if (!g_out) {
            perror(outpath);
            gvusb2_close(ctx);
            return 1;
        }
    }

    if (mkv) {
        /* a large buffer: a frame goes out in a few writes, then a flush */
        setvbuf(g_out, NULL, _IOFBF, 1 << 20);
        mkv_live_init(&g_mkv, g_out, &vf);
        g_mkv_on = 1;
        if (!no_audio) {
            g_mkv.audio = 1;
            if (audio_lock_given)
                gvusb2_audio_set_lock(ctx, audio_lock);
            r = gvusb2_audio_start(ctx, 0, mkv_audio_cb, NULL);
            if (r) {
                g_mkv.audio = 0;
                fprintf(stderr, "gvusb2-capture: WARNING: audio failed: %s "
                                "(%s) — the stream has the picture only\n",
                        gvusb2_strerror(r), gvusb2_last_error(ctx));
            } else {
                audio_running = 1;
            }
        }
        if (mkv_live_header(&g_mkv) < 0) {
            fprintf(stderr, "gvusb2-capture: cannot write the stream "
                            "header\n");
            if (g_out != stdout)
                fclose(g_out);
            gvusb2_close(ctx);
            return 1;
        }
        fprintf(stderr, "gvusb2-capture: Matroska stream -> %s (%s)\n",
                strcmp(outpath, "-") ? outpath : "stdout",
                g_mkv.audio ? "picture + line input 48 kHz stereo"
                            : "picture only");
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
        if (audio_lock_given)
            gvusb2_audio_set_lock(ctx, audio_lock);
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
        r = mkv ? gvusb2_start_streaming_ex(ctx, mkv_frame_cb, NULL)
                : gvusb2_start_streaming(ctx, frame_cb, NULL);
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
                                "stopping (the stream cannot change frame "
                                "size; rerun to capture it)\n",
                        std_name(now_std));
                dead = 1;
                break;
            }
            if (!warned || warned_std != now_std)   /* once per change */
                fprintf(stderr, "gvusb2-capture: WARNING: source is now %s "
                                "but capture is forced to %s\n",
                        std_name(now_std), std_name(std));
            warned = 1;
            warned_std = now_std;
        }
        gvusb2_get_stats(ctx, &st);
        if (shared) {
            follow_shared(ctx, &applied, have_input, have);
            input = applied.input;
            publish_status(ctx, 1, std, input, &st);
        }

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

    gvusb2_get_audio_lock_stats(ctx, &g_lock_end);
    gvusb2_stop_streaming(ctx);
    gvusb2_get_stats(ctx, &st);
    if (shared && !audio_only)
        publish_status(ctx, 0, std, input, &st);
    if (mkv) {
        gvusb2_audio_stats as = { 0 };
        int reader_gone;

        if (audio_running) {
            gvusb2_audio_stop(ctx);
            gvusb2_get_audio_stats(ctx, &as);
        }
        mkv_live_finish(&g_mkv);        /* what is still queued */
        reader_gone = mkv_live_failed(&g_mkv);
        if (g_out != stdout)
            fclose(g_out);
        else
            fflush(stdout);
        fprintf(stderr,
                "gvusb2-capture: done — %llu frames, %llu missing (seq "
                "gaps), %.3f s of audio%s\n"
                "  queue: up to %.1f MB of %u MB; not queued (reader too "
                "slow): %llu frames, %llu audio chunks\n"
                "  stats: frames=%llu dropped=%llu partial=%llu "
                "iso_err=%llu urb_err=%llu; audio iso_err=%llu "
                "overruns=%llu holes=%llu (%.1f ms of silence put in)\n",
                (unsigned long long)g_mkv.frames,
                (unsigned long long)g_mkv.dropped,
                (double)g_mkv.samples / GVUSB2_AUDIO_RATE,
                reader_gone ? " (the reader closed the stream)" : "",
                (double)g_mkv.queued_max / (1 << 20),
                MKV_QUEUE_BYTES >> 20,
                (unsigned long long)g_mkv.overflow_frames,
                (unsigned long long)g_mkv.overflow_chunks,
                (unsigned long long)st.frames,
                (unsigned long long)st.cb_dropped,
                (unsigned long long)st.partial,
                (unsigned long long)st.iso_errors,
                (unsigned long long)st.urb_errors,
                (unsigned long long)as.iso_errors,
                (unsigned long long)as.overruns,
                (unsigned long long)as.holes,
                (double)as.hole_frames * 1000.0 / GVUSB2_AUDIO_RATE);
        print_audio_lock();
        gvusb2_close(ctx);
        /* the reader closing the stream is how a recorder ends it */
        return dead ? 1 : 0;
    }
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
        print_audio_lock();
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
