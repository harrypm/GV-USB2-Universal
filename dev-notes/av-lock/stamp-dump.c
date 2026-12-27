/*
 * stamp-dump: the bus time stamps libgvusb2 gives its frames and audio chunks,
 * written out for a look at their real jitter (what docs/AV-LOCK.md's
 * simulation had to assume).
 *
 * usage: stamp-dump pal|ntsc SECONDS frames.csv chunks.csv
 *
 *   frames.csv  seq, t_ns - t0, (time the callback ran) - t0
 *   chunks.csv  pos + frames in the chunk, t_ns - t0, (time the callback ran) - t0
 *
 * Lock off (GVUSB2_AUDIO_LOCK is cleared): the audio as the stick sends it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#define sleep_ms(ms) Sleep(ms)
#else
#include <unistd.h>
#define sleep_ms(ms) usleep((ms) * 1000)
#endif
#include "gvusb2.h"

typedef struct { uint64_t n; int64_t t, cb; } rec;
static rec *g_fr, *g_ch;
static size_t g_nfr, g_nch, g_cap_fr, g_cap_ch;

static void on_frame(const gvusb2_frame *f, void *user)
{
    (void)user;
    if (g_nfr < g_cap_fr) {
        g_fr[g_nfr].n = f->seq;
        g_fr[g_nfr].t = f->t_ns;
        g_fr[g_nfr].cb = gvusb2_now_ns();
        g_nfr++;
    }
}

static void on_audio(const gvusb2_audio_chunk *a, void *user)
{
    (void)user;
    if (g_nch < g_cap_ch) {
        g_ch[g_nch].n = a->pos + a->len / GVUSB2_AUDIO_FRAME;
        g_ch[g_nch].t = a->t_ns;
        g_ch[g_nch].cb = gvusb2_now_ns();
        g_nch++;
    }
}

static int dump(const char *path, const rec *r, size_t n, int64_t t0)
{
    FILE *f = fopen(path, "w");
    if (!f) { perror(path); return 1; }
    for (size_t i = 0; i < n; i++)
        fprintf(f, "%llu,%lld,%lld\n", (unsigned long long)r[i].n,
                (long long)(r[i].t ? r[i].t - t0 : -1), (long long)(r[i].cb - t0));
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr, "usage: %s pal|ntsc SECONDS frames.csv chunks.csv\n", argv[0]);
        return 2;
    }
    const gvusb2_standard std = strcmp(argv[1], "ntsc") == 0 ? GVUSB2_NTSC : GVUSB2_PAL;
    const int seconds = atoi(argv[2]);
    gvusb2_ctx *ctx = NULL;
    int r;

#ifdef _WIN32
    _putenv("GVUSB2_AUDIO_LOCK=off");
#else
    setenv("GVUSB2_AUDIO_LOCK", "off", 1);
#endif
    g_cap_fr = (size_t)seconds * 31 + 64;
    g_cap_ch = (size_t)seconds * 101 + 64;
    g_fr = calloc(g_cap_fr, sizeof *g_fr);
    g_ch = calloc(g_cap_ch, sizeof *g_ch);
    if (!g_fr || !g_ch) return 1;

    if ((r = gvusb2_open(&ctx)) != GVUSB2_OK) {
        fprintf(stderr, "open: %s\n", gvusb2_strerror(r));
        return 1;
    }
    if ((r = gvusb2_setup(ctx, std, GVUSB2_COMPOSITE)) != GVUSB2_OK) {
        fprintf(stderr, "setup: %s\n", gvusb2_last_error(ctx));
        gvusb2_close(ctx);
        return 1;
    }
    const int64_t t0 = gvusb2_now_ns();
    if ((r = gvusb2_audio_start(ctx, 0, on_audio, NULL)) != GVUSB2_OK)
        fprintf(stderr, "audio: %s\n", gvusb2_last_error(ctx));
    if ((r = gvusb2_start_streaming_ex(ctx, on_frame, NULL)) != GVUSB2_OK) {
        fprintf(stderr, "stream: %s\n", gvusb2_last_error(ctx));
        gvusb2_audio_stop(ctx);
        gvusb2_close(ctx);
        return 1;
    }
    for (int i = 0; i < seconds * 10; i++) {
        sleep_ms(100);
        if (gvusb2_check_stream(ctx) != GVUSB2_OK) {
            fprintf(stderr, "stream died: %s\n", gvusb2_last_error(ctx));
            break;
        }
    }
    gvusb2_stats st;
    gvusb2_audio_stats as;
    gvusb2_stop_streaming(ctx);
    gvusb2_audio_stop(ctx);
    gvusb2_get_stats(ctx, &st);
    gvusb2_get_audio_stats(ctx, &as);
    gvusb2_close(ctx);
    fprintf(stderr, "stamp-dump: %zu frames (dropped %llu, partial %llu, iso_err %llu), %zu chunks (iso_err %llu, overruns %llu)\n",
            g_nfr, (unsigned long long)st.cb_dropped, (unsigned long long)st.partial,
            (unsigned long long)st.iso_errors, g_nch, (unsigned long long)as.iso_errors,
            (unsigned long long)as.overruns);
    return dump(argv[3], g_fr, g_nfr, t0) | dump(argv[4], g_ch, g_nch, t0);
}
