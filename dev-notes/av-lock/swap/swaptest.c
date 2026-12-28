/* swaptest: open, PAL, audio + video for a few seconds, stop, close; again and again.
 * Per cycle: which channel carries the steady tone (right = as sent), in the first and
 * the second half, from the audio chunks' mean levels.
 * usage: swaptest CYCLES SECONDS_EACH IDLE_MS     (GVUSB2_DBG_STOPMODE picks the stop) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "gvusb2.h"
static volatile LONG64 s0[2], s1[2]; static volatile LONG nch; static volatile LONG half; static volatile LONG frames;
static void on_frame(const gvusb2_frame *f, void *u) { (void)f; (void)u; InterlockedIncrement(&frames); }
static void on_audio(const gvusb2_audio_chunk *a, void *u)
{
    const int16_t *s = (const int16_t *)(const void *)a->data; size_t n = a->len / 4, k; LONG64 e0 = 0, e1 = 0; int h = half ? 1 : 0; (void)u;
    for (k = 0; k < n; k++) { e0 += labs((long)s[2 * k]); e1 += labs((long)s[2 * k + 1]); }
    if (n) { InterlockedAdd64(&s0[h], e0 / (LONG64)n); InterlockedAdd64(&s1[h], e1 / (LONG64)n); }
    InterlockedIncrement(&nch);
}
static const char *order(LONG64 a, LONG64 b) { return b > 3 * a ? "right" : a > 3 * b ? "SWAPPED" : "unclear"; }
int main(int argc, char **argv)
{
    int cycles, ms, idle, i, nright = 0, nswap = 0, changes = 0, inrun = 0; const char *prev = NULL;
    if (argc != 4) return 2;
    cycles = atoi(argv[1]); ms = (int)(atof(argv[2]) * 1000); idle = atoi(argv[3]);
    _putenv("GVUSB2_AUDIO_LOCK=");
    printf("swaptest: %d cycles of %d ms, %d ms idle, stop mode %s\n", cycles, ms, idle, getenv("GVUSB2_DBG_STOPMODE") ? getenv("GVUSB2_DBG_STOPMODE") : "0");
    for (i = 1; i <= cycles; i++) {
        gvusb2_ctx *ctx = NULL; int r; gvusb2_audio_stats as; const char *o1, *o2;
        s0[0] = s0[1] = s1[0] = s1[1] = 0; nch = 0; half = 0; frames = 0;
        if ((r = gvusb2_open(&ctx)) != GVUSB2_OK) { printf("%3d open: %s\n", i, gvusb2_strerror(r)); Sleep(2000); continue; }
        if ((r = gvusb2_setup(ctx, GVUSB2_PAL, GVUSB2_COMPOSITE)) != GVUSB2_OK) { printf("%3d setup: %s\n", i, gvusb2_last_error(ctx)); gvusb2_close(ctx); continue; }
        if ((r = gvusb2_audio_start(ctx, 0, on_audio, NULL)) != GVUSB2_OK) { printf("%3d audio: %s\n", i, gvusb2_last_error(ctx)); gvusb2_close(ctx); continue; }
        if ((r = gvusb2_start_streaming_ex(ctx, on_frame, NULL)) != GVUSB2_OK) { printf("%3d stream: %s\n", i, gvusb2_last_error(ctx)); gvusb2_audio_stop(ctx); gvusb2_close(ctx); continue; }
        Sleep(ms / 2); half = 1; Sleep(ms - ms / 2);
        gvusb2_get_audio_stats(ctx, &as);
        gvusb2_stop_streaming(ctx); gvusb2_audio_stop(ctx); gvusb2_close(ctx);
        o1 = order(s0[0], s1[0]); o2 = order(s0[1], s1[1]);
        if (!strcmp(o2, "right")) nright++; else if (!strcmp(o2, "SWAPPED")) nswap++;
        if (prev && strcmp(o1, "unclear") && strcmp(prev, o1)) changes++;           /* between cycles */
        if (strcmp(o1, "unclear") && strcmp(o2, "unclear") && strcmp(o1, o2)) inrun++; /* within one */
        printf("%3d %-7s %-7s | L %5lld %5lld  R %5lld %5lld | chunks %ld frames %ld odd %llu holes %llu (%.1f ms)\n", i, o1, o2,
               (long long)s0[0], (long long)s0[1], (long long)s1[0], (long long)s1[1], (long)nch, (long)frames,
               (unsigned long long)as.odd_packets, (unsigned long long)as.holes, as.hole_frames * 1000.0 / GVUSB2_AUDIO_RATE);
        fflush(stdout);
        if (strcmp(o2, "unclear")) prev = o2;
        Sleep(idle);
    }
    printf("summary: right %d, swapped %d, changes between cycles %d, within a cycle %d\n", nright, nswap, changes, inrun);
    return 0;
}