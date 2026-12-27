/* holetest: libgvusb2 alone; the audio's sample count against its bus time, chunk by chunk.
 * usage: holetest off|resample|slip pal|ntsc SECONDS chunks.csv   (stderr: STALL lines, the stats) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "gvusb2.h"
typedef struct { int64_t t; uint64_t end; int e0, e1; } rec;
static rec *recs; static volatile long nrec; static long cap; static volatile long frames;
static void on_frame(const gvusb2_frame *f, void *u) { (void)f; (void)u; InterlockedIncrement(&frames); }
static void on_audio(const gvusb2_audio_chunk *a, void *u) { long i = InterlockedIncrement(&nrec) - 1; (void)u; if (i < cap) { const int16_t *s = (const int16_t *)(const void *)a->data; size_t n = a->len / 4, k; long e0 = 0, e1 = 0; for (k = 0; k < n; k++) { e0 += labs((long)s[2 * k]); e1 += labs((long)s[2 * k + 1]); } recs[i].t = a->t_ns; recs[i].end = a->pos + n; recs[i].e0 = (int)(e0 / (long)n); recs[i].e1 = (int)(e1 / (long)n); } }
int main(int argc, char **argv)
{
    if (argc != 5) return 2;
    gvusb2_audio_lock mode = !strcmp(argv[1], "resample") ? GVUSB2_AUDIO_LOCK_RESAMPLE : !strcmp(argv[1], "slip") ? GVUSB2_AUDIO_LOCK_SLIP : GVUSB2_AUDIO_LOCK_OFF;
    gvusb2_standard std = !strcmp(argv[2], "ntsc") ? GVUSB2_NTSC : GVUSB2_PAL;
    int seconds = atoi(argv[3]), i, r;
    gvusb2_ctx *ctx = NULL;
    cap = (long)seconds * 110 + 1000; recs = calloc((size_t)cap, sizeof *recs);
    _putenv("GVUSB2_AUDIO_LOCK=");
    if ((r = gvusb2_open(&ctx)) != GVUSB2_OK) { fprintf(stderr, "open: %s\n", gvusb2_strerror(r)); return 1; }
    if ((r = gvusb2_setup(ctx, std, GVUSB2_COMPOSITE)) != GVUSB2_OK) { fprintf(stderr, "setup: %s\n", gvusb2_last_error(ctx)); return 1; }
    gvusb2_audio_set_lock(ctx, mode);
    if ((r = gvusb2_audio_start(ctx, 0, on_audio, NULL)) != GVUSB2_OK) { fprintf(stderr, "audio: %s\n", gvusb2_last_error(ctx)); return 1; }
    if ((r = gvusb2_start_streaming_ex(ctx, on_frame, NULL)) != GVUSB2_OK) { fprintf(stderr, "stream: %s\n", gvusb2_last_error(ctx)); return 1; }
    for (i = 0; i < seconds; i++) Sleep(1000);
    gvusb2_audio_lock_stats lk; gvusb2_audio_stats as; gvusb2_stats st;
    gvusb2_get_audio_lock_stats(ctx, &lk); gvusb2_get_audio_stats(ctx, &as); gvusb2_get_stats(ctx, &st);
    gvusb2_stop_streaming(ctx); gvusb2_audio_stop(ctx); gvusb2_close(ctx);
    fprintf(stderr, "holetest %s: frames %llu (dropped %llu, partial %llu), audio bytes %llu, iso_err %llu, overruns %llu, holes %llu, silence put in %.2f ms\n",
            argv[1], (unsigned long long)st.frames, (unsigned long long)st.cb_dropped, (unsigned long long)st.partial, (unsigned long long)as.bytes,
            (unsigned long long)as.iso_errors, (unsigned long long)as.overruns, (unsigned long long)as.holes, as.hole_frames * 1000.0 / GVUSB2_AUDIO_RATE);
    fprintf(stderr, "lock: mode %d state %d ratio %+.1f ppm error %+.3f ms in %llu out %llu slips %llu resyncs %llu\n", (int)lk.mode, lk.state, lk.ratio_ppm, lk.error_ms,
            (unsigned long long)lk.in_frames, (unsigned long long)lk.out_frames, (unsigned long long)lk.slips, (unsigned long long)lk.resyncs);
    FILE *f = fopen(argv[4], "w"); long n = nrec < cap ? nrec : cap;
    for (long k = 0; k < n; k++) fprintf(f, "%lld,%llu,%d,%d\n", (long long)recs[k].t, (unsigned long long)recs[k].end, recs[k].e0, recs[k].e1);
    fclose(f);
    return 0;
}