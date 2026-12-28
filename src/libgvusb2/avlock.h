/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * avlock - locks the GV-USB2's line audio to its video clock.
 *
 * The stick samples audio on its own crystal; the picture follows the
 * source's sync. Counted on their own, the two drift apart (measured:
 * 80 to 117 ms per hour, docs/WINDOWS-DRIVER.md 7, docs/MACOS-DRIVER.md).
 * avlock measures both clocks against the host's and converts the audio so
 * that a frame period always carries its nominal number of samples (PAL
 * 1920, NTSC 1601.6): the audio's own sample count then is the video clock,
 * as with a capture card's embedded audio.
 *
 * How: each stream's arrival times go through a time filter (a delay-locked
 * loop: jittery (count, time) pairs in, a smooth count-against-time line
 * out). At every audio chunk the two lines give the audio's distance from
 * the video; a slow PI loop turns that into the conversion ratio.
 *
 * Pure arithmetic: no USB, no threads, no clock of its own. libgvusb2 runs
 * it when asked to (gvusb2_audio_set_lock(), audio.c); tests/test-avlock.c
 * drives it with simulated clocks.
 *
 * Not thread-safe: the caller serialises gvusb2_avlock_video() and
 * gvusb2_avlock_audio() (they come from two threads in libgvusb2).
 */
#ifndef GVUSB2_AVLOCK_H
#define GVUSB2_AVLOCK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct gvusb2_avlock gvusb2_avlock;

typedef enum {
    /* windowed-sinc interpolation at a continuously variable ratio */
    GVUSB2_AVLOCK_RESAMPLE = 0,
    /* nearest sample: every sample is an input sample, one is dropped or
     * repeated whenever the clocks have moved a whole sample apart */
    GVUSB2_AVLOCK_SLIP = 1,
} gvusb2_avlock_mode;

enum {
    GVUSB2_AVLOCK_WARMUP = 0,     /* measuring the starting offset, ratio 1 */
    GVUSB2_AVLOCK_ACQUIRING = 1,  /* fast loop */
    GVUSB2_AVLOCK_LOCKED = 2,     /* slow loop */
    GVUSB2_AVLOCK_MANUAL = 3,     /* fixed ratio, see _set_manual() */
};

typedef struct {
    int      state;
    double   error_ms;    /* audio behind (+) or ahead (-) of the video clock,
                             against the offset they started with; smoothed */
    double   ratio_ppm;   /* correction in use: (output per input - 1) x 1e6 */
    uint64_t in_frames;   /* sample frames taken in (with gap silence) */
    uint64_t out_frames;  /* sample frames given out */
    uint64_t slips;       /* SLIP mode: samples dropped or repeated */
    uint64_t resyncs;     /* times the offset was taken anew (> 0.5 s jump) */
    uint64_t vlost;       /* video frames counted in that never arrived: lost
                             while the host held the stream up (the frames
                             after them came a whole number of periods late
                             for their seq) */
} gvusb2_avlock_stats;

/*
 * fps_num / fps_den: the nominal frame rate (25/1, 30000/1001).
 * Returns NULL when out of memory or for a zero rate.
 */
gvusb2_avlock *gvusb2_avlock_new(unsigned fps_num, unsigned fps_den,
                                 gvusb2_avlock_mode mode);
void gvusb2_avlock_free(gvusb2_avlock *a);

/*
 * A frame arrived. seq is gvusb2_frame.seq (frame periods since stream
 * start: lost frames leave gaps, which is what keeps it a clock). t_ns is
 * a monotonic host time for the frame's end: the closer to the moment the
 * frame ended on the bus, the tighter the lock (see the test's results).
 * Frames lost without seq moving (the stream stopped on the bus while the
 * host was held up) are found from the times of those after them and
 * counted in, up to 0.5 s of them (stats.vlost).
 */
void gvusb2_avlock_video(gvusb2_avlock *a, uint64_t seq, int64_t t_ns);

/*
 * The video stream stopped, or starts again (seq counts from 0 again,
 * perhaps at another frame rate). The ratio in use is held; when frames
 * and audio both arrive again the offset is measured anew, as at the
 * start. The audio goes on without a break.
 */
void gvusb2_avlock_video_reset(gvusb2_avlock *a, unsigned fps_num,
                               unsigned fps_den);

/*
 * An audio chunk arrived: 'frames' stereo S16 frames at sample position
 * 'pos' (gvusb2_audio_chunk.pos; a jump ahead is filled with silence),
 * t_ns the host time for the end of the chunk. Writes the converted audio
 * to 'out' (room for out_cap frames) and returns the frames written. With
 * gvusb2_avlock_max_out(frames) of room nothing is held back, except after
 * a jump in pos: then gvusb2_avlock_read() gives the rest.
 *
 * in == NULL runs the clocks and the counting without touching samples
 * (out is not written): what the long simulations use. A run is either all
 * with samples or all without.
 */
size_t gvusb2_avlock_audio(gvusb2_avlock *a, const int16_t *in, size_t frames,
                           uint64_t pos, int64_t t_ns,
                           int16_t *out, size_t out_cap);

/* The most frames one call can produce for 'frames' of input. */
size_t gvusb2_avlock_max_out(size_t frames);

/* Converted audio that did not fit the last call's 'out'; 0 when none. */
size_t gvusb2_avlock_read(gvusb2_avlock *a, int16_t *out, size_t out_cap);

/*
 * Fix the ratio (output frames per input frame) and switch the loop off,
 * e.g. for a ratio measured beforehand. 1.0 with RESAMPLE or SLIP gives the
 * input back bit for bit.
 */
void gvusb2_avlock_set_manual(gvusb2_avlock *a, double ratio);

void gvusb2_avlock_get_stats(const gvusb2_avlock *a, gvusb2_avlock_stats *s);

/*
 * Where the converter stands: the next output frame is number *out_frames
 * and sits at input position *in_pos (in input frames since the first one,
 * with a fraction); *step is the input advance per output frame in use.
 * For tests and measurements.
 */
void gvusb2_avlock_position(const gvusb2_avlock *a, uint64_t *out_frames,
                            double *in_pos, double *step);

#ifdef __cplusplus
}
#endif

#endif /* GVUSB2_AVLOCK_H */
