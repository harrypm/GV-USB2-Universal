/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * audgap: finds the places where the audio stream stopped on the bus.
 *
 * An isochronous stream is a row of transfers, each covering a fixed time
 * on the bus. When the host has none queued, the device's audio for that
 * time is not fetched and nothing says so: no packet is flagged, the next
 * transfers just come later. Measured on Windows 2026-12-27 (WinUSB through
 * libusb): a pause of the event thread longer than the transfers in flight
 * loses that time, and each transfer queued after it starts about 5 frames
 * late on top (libusb's ContinueStream fallback); the same happens to every
 * transfer of the first round at the start of a stream.
 *
 * The sample count is the audio's clock (gvusb2_audio_chunk.pos), so a stop
 * has to be put back as silence. It shows in the callback times: a callback
 * can be late, but once the stream has stopped for h every later callback
 * is at least h later than the row of transfers predicts.
 *
 * No USB, no threads: fed with callback times, tested in
 * tests/test-audgap.c.
 */
#ifndef GVUSB2_AUDGAP_H
#define GVUSB2_AUDGAP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GVUSB2_AUDGAP_WIN_MAX 64

typedef struct {
    int     win;            /* callbacks that must all be late */
    int     n, i;           /* entries in late[], next slot */
    int     started;
    int64_t bus_ns;         /* when the last transfer ended on the bus
                               (estimate, host clock) */
    int64_t late[GVUSB2_AUDGAP_WIN_MAX];
    int64_t filled_ns;      /* silence asked for that can still be taken
                               back */
    int64_t filled_at_ns;
    int64_t carry_ns;       /* less than one frame, kept for the next */
} gvusb2_audgap;

/*
 * win: how many callbacks in a row must be late before it counts as a stop.
 * More than the transfers in flight, or a pause of the event thread that
 * lost nothing (their callbacks all run late, one after the other) would
 * look like one.
 */
void gvusb2_audgap_reset(gvusb2_audgap *g, int win);

/*
 * One transfer covering dur_ns on the bus, whose callback runs at now_ns.
 * Returns sample frames at 'rate':
 *   > 0  the stream stopped for that long somewhere in the last 'win'
 *        transfers: put that much silence in before this transfer's data;
 *   < 0  silence asked for earlier was not a stop after all (a callback
 *        came earlier than a stopped stream allows): drop that many frames;
 *     0  nothing.
 */
int64_t gvusb2_audgap_transfer(gvusb2_audgap *g, int64_t now_ns,
                               int64_t dur_ns, unsigned rate);

#ifdef __cplusplus
}
#endif

#endif /* GVUSB2_AUDGAP_H */
