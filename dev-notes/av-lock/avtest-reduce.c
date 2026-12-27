/*
 * avtest-reduce: reduces a captured test recording's audio to two small tables.
 *
 *   stdin      signed 16-bit little endian, stereo, 48 kHz
 *   left       a short beep every 2 s (frame-aligned with a white flash)
 *   right      a continuous tone of TONE_HZ
 *
 *   beeps.csv  one line per beep: index, onset sample, energy centroid (samples), peak
 *   tone.csv   one line per 0.1 s block: index, centre sample, amplitude,
 *              unwrapped phase against TONE_HZ (rad), residual rms, residual peak
 *
 * The phase of the tone against its nominal frequency is the audio sample clock
 * measured against the source's clock, to a fraction of a sample.
 *
 * usage: avtest-reduce TONE_HZ beeps.csv tone.csv < audio.s16le
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#define FS 48000.0
#define NB 4800 /* 0.1 s */
#define TWO_PI 6.283185307179586476925286766559

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: %s TONE_HZ beeps.csv tone.csv < s16le stereo 48 kHz\n", argv[0]);
        return 2;
    }
    const double f = atof(argv[1]);
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    size_t cap = (size_t)1 << 24, n = 0;
    int16_t *buf = malloc(cap * sizeof *buf);
    if (!buf) return 1;
    for (;;) {
        if (n == cap) {
            cap *= 2;
            int16_t *nb = realloc(buf, cap * sizeof *buf);
            if (!nb) { fprintf(stderr, "out of memory\n"); return 1; }
            buf = nb;
        }
        size_t r = fread(buf + n, sizeof *buf, cap - n, stdin);
        if (!r) break;
        n += r;
    }
    const long long frames = (long long)(n / 2);
    if (frames < 2 * NB) { fprintf(stderr, "too little audio (%lld frames)\n", frames); return 1; }

    /* ---- left: beeps */
    double dcl = 0;
    for (long long i = 0; i < frames; i++) dcl += buf[2 * i];
    dcl /= (double)frames;
    double peak = 0;
    for (long long i = 0; i < frames; i++) {
        double v = fabs(buf[2 * i] - dcl);
        if (v > peak) peak = v;
    }
    const double thr = 0.25 * peak;
    FILE *fb = fopen(argv[2], "w");
    if (!fb) { perror(argv[2]); return 1; }
    fprintf(fb, "# left: dc %.2f peak %.1f threshold %.1f frames %lld\n", dcl, peak, thr, frames);
    long long quiet = 0;
    int k = 0;
    for (long long i = 0; i < frames; i++) {
        double v = fabs(buf[2 * i] - dcl);
        if (v > thr) {
            if (quiet >= 24000 && i >= 480 && i + 2880 <= frames) {
                double se = 0, sei = 0, pk = 0;
                for (long long j = i - 480; j < i + 2880; j++) {
                    double x = buf[2 * j] - dcl, e = x * x;
                    se += e;
                    sei += e * (double)(j - i);
                    if (fabs(x) > pk) pk = fabs(x);
                }
                fprintf(fb, "%d,%lld,%.3f,%.0f\n", k++, i, (double)i + sei / se, pk);
            }
            quiet = 0;
        } else {
            quiet++;
        }
    }
    fclose(fb);

    /* ---- right: tone phase per block */
    const long long nblk = frames / NB;
    double *phi = malloc((size_t)nblk * sizeof *phi), *amp = malloc((size_t)nblk * sizeof *amp),
           *dcv = malloc((size_t)nblk * sizeof *dcv), *win = malloc(NB * sizeof *win);
    if (!phi || !amp || !dcv || !win) return 1;
    double sw = 0;
    for (int i = 0; i < NB; i++) {
        win[i] = 0.5 - 0.5 * cos(TWO_PI * (i + 0.5) / NB);
        sw += win[i];
    }
    for (long long b = 0; b < nblk; b++) {
        const int16_t *p = buf + 2 * b * NB + 1;
        double dc = 0;
        for (int i = 0; i < NB; i++) dc += win[i] * p[2 * i];
        dc /= sw;
        double si = 0, sq = 0;
        for (int i = 0; i < NB; i++) {
            double th = TWO_PI * fmod((double)(b * NB + i) * f / FS, 1.0);
            double x = win[i] * (p[2 * i] - dc);
            si += x * cos(th);
            sq += x * sin(th);
        }
        /* x = A cos(th + phi)  ->  si = A/2 sw cos(phi), sq = -A/2 sw sin(phi) */
        phi[b] = atan2(-sq, si);
        amp[b] = 2.0 * sqrt(si * si + sq * sq) / sw;
        dcv[b] = dc;
    }
    for (long long b = 1; b < nblk; b++) { /* unwrap */
        double d = phi[b] - phi[b - 1];
        d -= TWO_PI * floor(d / TWO_PI + 0.5);
        phi[b] = phi[b - 1] + d;
    }
    FILE *ft = fopen(argv[3], "w");
    if (!ft) { perror(argv[3]); return 1; }
    fprintf(ft, "# right: tone %.3f Hz, blocks of %d samples\n", f, NB);
    for (long long b = 0; b < nblk; b++) {
        const int16_t *p = buf + 2 * b * NB + 1;
        long long b0 = b > 0 ? b - 1 : b, b1 = b + 1 < nblk ? b + 1 : b;
        double slope = b1 > b0 ? (phi[b1] - phi[b0]) / ((double)(b1 - b0) * NB) : 0.0;
        double se = 0, pk = 0;
        for (int i = 0; i < NB; i++) {
            double th = TWO_PI * fmod((double)(b * NB + i) * f / FS, 1.0);
            double ph = phi[b] + slope * (i - (NB - 1) / 2.0);
            double r = p[2 * i] - dcv[b] - amp[b] * cos(th + ph);
            se += r * r;
            if (fabs(r) > pk) pk = fabs(r);
        }
        fprintf(ft, "%lld,%lld,%.2f,%.7f,%.3f,%.1f\n", b, b * NB + NB / 2, amp[b], phi[b], sqrt(se / NB), pk);
    }
    fclose(ft);
    fprintf(stderr, "avtest-reduce: %lld frames (%.2f s), %d beeps, %lld tone blocks\n", frames, frames / FS, k, nblk);
    return 0;
}
