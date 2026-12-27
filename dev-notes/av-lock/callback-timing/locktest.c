/* locktest: libgvusb2 alone (no DirectShow, no ffmpeg), consumers that do nothing.
 * usage: locktest off|resample|slip pal|ntsc SECONDS callbacks.csv */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "internal.h"
dbg_rec *dbg_recs; volatile long dbg_n; long dbg_cap;
static void on_frame(const gvusb2_frame *f, void *u) { (void)f; (void)u; }
static void on_audio(const gvusb2_audio_chunk *a, void *u) { (void)a; (void)u; }
int main(int argc, char **argv)
{
    if (argc != 5) return 2;
    gvusb2_audio_lock mode = !strcmp(argv[1], "resample") ? GVUSB2_AUDIO_LOCK_RESAMPLE : !strcmp(argv[1], "slip") ? GVUSB2_AUDIO_LOCK_SLIP : GVUSB2_AUDIO_LOCK_OFF;
    gvusb2_standard std = !strcmp(argv[2], "ntsc") ? GVUSB2_NTSC : GVUSB2_PAL;
    int seconds = atoi(argv[3]), i, r;
    gvusb2_ctx *ctx = NULL;
    dbg_cap = (long)seconds * 300 + 4096; dbg_recs = calloc((size_t)dbg_cap, sizeof *dbg_recs);
    _putenv("GVUSB2_AUDIO_LOCK=");
    if ((r = gvusb2_open(&ctx)) != GVUSB2_OK) { fprintf(stderr, "open: %s\n", gvusb2_strerror(r)); return 1; }
    if ((r = gvusb2_setup(ctx, std, GVUSB2_COMPOSITE)) != GVUSB2_OK) { fprintf(stderr, "setup: %s\n", gvusb2_last_error(ctx)); return 1; }
    gvusb2_audio_set_lock(ctx, mode);
    int64_t t0 = gvusb2_now_ns();
    if ((r = gvusb2_audio_start(ctx, 0, on_audio, NULL)) != GVUSB2_OK) { fprintf(stderr, "audio: %s\n", gvusb2_last_error(ctx)); return 1; }
    if ((r = gvusb2_start_streaming_ex(ctx, on_frame, NULL)) != GVUSB2_OK) { fprintf(stderr, "stream: %s\n", gvusb2_last_error(ctx)); return 1; }
    for (i = 0; i < seconds; i++) Sleep(1000);
    gvusb2_audio_lock_stats lk; gvusb2_audio_stats as; gvusb2_stats st;
    gvusb2_get_audio_lock_stats(ctx, &lk); gvusb2_get_audio_stats(ctx, &as); gvusb2_get_stats(ctx, &st);
    double el = (gvusb2_now_ns() - t0) * 1e-9;
    gvusb2_stop_streaming(ctx); gvusb2_audio_stop(ctx); gvusb2_close(ctx);
    fprintf(stderr, "locktest %s %.1f s: frames %llu, audio bytes %llu (%.1f ms short of 47998.9 Hz x time), lock state %d ratio %+.1f ppm error %+.3f ms in %llu out %llu resyncs %llu; iso_err v %llu a %llu, desyncs %llu, partial %llu, dropped %llu\n",
            argv[1], el, (unsigned long long)st.frames, (unsigned long long)as.bytes, (el * 47998.91 - as.bytes / 4.0) / 48.0, lk.state, lk.ratio_ppm, lk.error_ms,
            (unsigned long long)lk.in_frames, (unsigned long long)lk.out_frames, (unsigned long long)lk.resyncs, (unsigned long long)st.iso_errors, (unsigned long long)as.iso_errors,
            (unsigned long long)st.desyncs, (unsigned long long)st.partial, (unsigned long long)st.cb_dropped);
    FILE *f = fopen(argv[4], "w"); long n = dbg_n < dbg_cap ? dbg_n : dbg_cap;
    for (long k = 0; k < n; k++) { dbg_rec *q = &dbg_recs[k]; fprintf(f, "%d,%lld,%lld,%lld,%d,%d,%d,%d\n", q->kind, (long long)(q->t0 - t0), (long long)(q->t1 - q->t0), (long long)(q->t2 - q->t0), q->bytes, q->zero, q->bad, q->status); }
    fclose(f);
    return 0;
}