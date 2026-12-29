/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * libgvusb2 - userspace capture core for the I-O DATA GV-USB2
 * (USB 04bb:0532, STK1150 bridge + TW9910 video decoder).
 *
 * Device protocol derived from Isaac-Lozano/GV-USB2-Driver
 * (dual BSD-3/GPL-2, (c) 2019 Isaac Lozano) and the mainline Linux
 * tw9910 driver (GPL-2.0, (c) Renesas / Kuninori Morimoto / Jacopo Mondi).
 * See docs/hardware/usb-protocol-notes.md for the register-level details.
 */
#ifndef GVUSB2_H
#define GVUSB2_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GVUSB2_VID 0x04bb
#define GVUSB2_PID 0x0532

/* error codes */
#define GVUSB2_OK               0
#define GVUSB2_ERR             -1   /* generic; see gvusb2_last_error() */
#define GVUSB2_ERR_NOT_FOUND   -2
#define GVUSB2_ERR_BUSY        -3
#define GVUSB2_ERR_NO_PERM     -4
#define GVUSB2_ERR_I2C_TIMEOUT -5
#define GVUSB2_ERR_USB         -6
#define GVUSB2_ERR_INVALID     -7
#define GVUSB2_ERR_DISCONNECTED -8  /* device unplugged / gone */
#define GVUSB2_ERR_NO_SIGNAL   -9   /* no locked video on the input */
#define GVUSB2_ERR_NO_DRIVER   -10  /* plugged in, but no usable USB driver
                                       (Windows: no libusbK / WinUSB driver
                                       started on the interface) */

typedef struct gvusb2_ctx gvusb2_ctx;

typedef enum {
    GVUSB2_NTSC = 0,   /* 720x480, 29.97 fps interlaced (59.94i) */
    GVUSB2_PAL  = 1,   /* 720x576, 25 fps interlaced (50i) */
} gvusb2_standard;

/*
 * Output format. Frames are two woven fields (interlaced): the frame
 * rate is fps_num/fps_den, the field rate twice that.
 *   NTSC: 30000/1001 = 29.97 fps, 59.94 fields/s  ("59.94i")
 *   PAL :    25/1    = 25 fps,    50 fields/s     ("50i")
 */
typedef struct {
    int         width, height;
    int         fps_num, fps_den;     /* exact frame rate */
    int         interlaced;           /* always 1 for this device */
    const char *rate_label;           /* "29.97" or "25" */
    const char *scan_label;           /* "59.94i" or "50i" */
    int         vbi_rows;             /* rows of VBI lines above the
                                         picture: 0, or GVUSB2_VBI_ROWS in
                                         the VBI output frame mode */
} gvusb2_format;

/*
 * VBI output frame mode ("VBI pin mode"; the D-10 / IMX rasters, the
 * stick's own Windows driver's "VBI mix mode"): every frame also carries
 * the 16 vertical-blanking lines above each field's picture, decoded like
 * the picture, as GVUSB2_VBI_ROWS rows on top:
 *
 *   PAL  720x608: rows 0-31 lines 7-22 / 320-335, then lines 23-310 / 336-623
 *   NTSC 720x512: rows 0-31 lines 7-22 / 270-285, then lines 23-262 / 286-525
 *
 * The VBI lines carry what the source puts there (VITC, closed captions,
 * teletext, WSS, VPS ...), for decoders that read them from the picture.
 * Line numbers are computed from the TW9910 data sheet's ITU-R BT.656
 * window; docs/hardware/usb-protocol-notes.md has the derivation and what
 * a source with known VBI content still has to confirm.
 */
#define GVUSB2_VBI_ROWS 32

/*
 * The decoder (TW9910) and bridge (STK1150) vertical windows that make a
 * VBI frame. vdelay / vactive: TW9910 lines from the vertical sync edge to
 * the first active line, and active lines per field. vstart / vend: the
 * bridge's line window, vend - vstart lines per field delivered; the
 * bridge waits for line vend - 1 of the decoder's active lines, so
 * vactive >= vend - 1 or no field ever completes.
 */
typedef struct {
    unsigned vdelay, vactive;
    unsigned vstart, vend;
} gvusb2_window;

/* Input signal state from the decoder's status register. */
typedef struct {
    int     present;   /* video detected on the selected input */
    int     locked;    /* horizontal + vertical sync locked */
    int     is_50hz;   /* source field rate is 50 Hz (PAL-family) */
    uint8_t raw;       /* TW9910 STATUS1 */
} gvusb2_signal;

typedef enum {
    GVUSB2_COMPOSITE = 0,
    GVUSB2_SVIDEO    = 1,
} gvusb2_input;

typedef struct {
    uint64_t frames;      /* completed frames emitted to the callback */
    uint64_t desyncs;     /* iso packet sequence-counter desyncs */
    uint64_t overflows;   /* frame-buffer overflow events */
    uint64_t iso_errors;  /* iso packets completed with an error status */
    uint64_t urb_errors;  /* transfers failed at URB level */
    uint64_t data_bytes;  /* total video payload bytes received on the wire */
    uint64_t status_pkts; /* total status packets received */
    uint64_t cb_dropped;  /* frames skipped because the callback was
                             still busy with an earlier frame */
    uint64_t partial;     /* frames dropped because one field was missing
                             (normal once or twice at stream start) */
} gvusb2_stats;

/*
 * Called from the library's delivery thread for completed frames.
 * 'frame' holds frame_len bytes of packed UYVY 4:2:2 (two woven fields).
 * The buffer is owned by the library and valid until the callback
 * returns; copy it if you need to keep it. USB capture continues while
 * the callback runs: if it is still busy when the next frame completes,
 * only the newest frame is kept (counted in stats.cb_dropped). Do not
 * call gvusb2_stop_streaming() from inside the callback.
 */
typedef void (*gvusb2_frame_cb)(uint8_t *frame, size_t frame_len, void *user);

/*
 * The same, with the frame's place in the stream. 'seq' counts frame
 * periods since stream start: it advances for every frame the device
 * completed, including ones the consumer never got (cb_dropped) and
 * ones dropped for a missing field (partial). A consumer that needs
 * gap-free timestamps uses seq x frame period; a jump in seq is a real
 * loss. Delivered only whole frames (both fields), first in time on the
 * even (top) rows.
 *
 * 't_ns' is when the frame's last packet was on the bus, on the clock of
 * gvusb2_now_ns(): the completion time of the USB transfer that carried
 * it, taken back by the packets that followed it in that transfer. It does
 * not depend on when the callback runs. 0 = not known.
 */
typedef struct {
    uint8_t  *data;       /* packed UYVY, valid during the callback */
    size_t    len;
    uint64_t  seq;
    int64_t   t_ns;
} gvusb2_frame;

typedef void (*gvusb2_frame_ex_cb)(const gvusb2_frame *f, void *user);

/* Sticks plugged in (0..n), without opening any; < 0 = a GVUSB2_ERR. */
int  gvusb2_count_devices(void);

/* Open the first GV-USB2 found (claims the video interface). */
int  gvusb2_open(gvusb2_ctx **out);
void gvusb2_close(gvusb2_ctx *ctx);

/*
 * Full device bring-up: STK1150 init (GPIO reset + register table + I2C
 * bus setup), TW9910 init (procamp defaults + phase6 table), bridge crop
 * defaults, standard and input select. Call once after gvusb2_open(),
 * before streaming.
 */
int gvusb2_setup(gvusb2_ctx *ctx, gvusb2_standard std, gvusb2_input input);

/* Runtime changes. The standard requires streaming to be stopped (the
 * raster changes); the input can change while streaming (as the kernel
 * driver's VIDIOC_S_INPUT): the decoder relocks to the other input. */
int gvusb2_set_standard(gvusb2_ctx *ctx, gvusb2_standard std);
int gvusb2_set_input(gvusb2_ctx *ctx, gvusb2_input input);

/*
 * VBI output frame mode on (1) or off (0, the default). Not while
 * streaming: the frame size changes. Before or after gvusb2_setup(); it
 * holds across standard changes (PAL 720x608 <-> NTSC 720x512).
 * gvusb2_get_format() gives the frame size and vbi_rows.
 */
int gvusb2_set_vbi(gvusb2_ctx *ctx, int on);
int gvusb2_get_vbi(const gvusb2_ctx *ctx);

/*
 * The windows the VBI frame mode programs for a standard. Defaults:
 * PAL vdelay 7, vactive 305, bridge 2..306 (304 lines per field);
 * NTSC vdelay 4, vactive 258, bridge 2..258 (256 lines per field).
 * The environment variables GVUSB2_VBI_PAL / GVUSB2_VBI_NTSC
 * ("vdelay,vactive,vstart,vend", decimal or 0x hex) replace them, for
 * tuning on hardware (gvusb2-vbi-probe); a value that cannot make the
 * frame is refused with a warning and the default is used. Returns 1 when
 * the override was used, 0 for the default.
 */
int gvusb2_vbi_window(gvusb2_standard std, gvusb2_window *out);

/*
 * Diagnostic: write the TW9910 INFORM input-select bits (mask 0x3c)
 * directly — used by gvusb2-mux-scan to discover the physical input
 * wiring. 0x00/0x04/0x08/0x0c = composite decode Mux0-3,
 * 0x10/0x14/0x18/0x1c = S-Video decode Mux0-3.
 */
int gvusb2_set_inform_raw(gvusb2_ctx *ctx, unsigned inform_val);

/* Diagnostic: direct TW9910 register access over the I2C bridge. */
int gvusb2_tw_reg_write(gvusb2_ctx *ctx, unsigned reg, unsigned val);
int gvusb2_tw_reg_read(gvusb2_ctx *ctx, unsigned reg, uint8_t *val);

/* Debug helper: dump all TW9910 registers to stderr (GVUSB2_DEBUG=1). */
void gvusb2_tw_reg_dump(gvusb2_ctx *ctx, const char *when);

/* Debug helper: dump all STK1150 bridge registers to stderr
 * (GVUSB2_DEBUG=1). Write-only regs may be absent. */
void gvusb2_bridge_reg_dump(gvusb2_ctx *ctx, const char *when);

/*
 * Live-safe register write for the webcam tuning console: no streaming
 * check, so it can be applied while a stream is running and the change
 * shows in the next frame.
 */
int gvusb2_tw_reg_write_live(gvusb2_ctx *ctx, unsigned reg, unsigned val);

/* Diagnostic: direct STK1150 BRIDGE register access (control transfers). */
int gvusb2_bridge_reg_write_live(gvusb2_ctx *ctx, unsigned reg, unsigned val);
int gvusb2_bridge_reg_read(gvusb2_ctx *ctx, unsigned reg, uint8_t *val);

/*
 * Procamp controls: trims around the level calibration (2026-12-09).
 * Brightness 128, contrast 100, saturation 128 and hue 128 give Rec. 601
 * levels (black 16, white 235, colour bars within 1-2 codes) on PAL and on
 * NTSC with 7.5 IRE setup (removed); each standard has its own calibrated
 * registers and a standard change writes them with the same trims.
 * Brightness / hue 0..255 (128 = none), contrast 0..255 (x 1/100 of the
 * calibrated gain), saturation 0..255 (x 1/128), sharpness 0..15 (raw,
 * default 0). Set any time after gvusb2_setup(); also while streaming.
 */
int gvusb2_set_brightness(gvusb2_ctx *ctx, int v);
int gvusb2_set_contrast(gvusb2_ctx *ctx, int v);
int gvusb2_set_saturation(gvusb2_ctx *ctx, int v);
int gvusb2_set_hue(gvusb2_ctx *ctx, int v);
int gvusb2_set_sharpness(gvusb2_ctx *ctx, int v);

int gvusb2_start_streaming(gvusb2_ctx *ctx, gvusb2_frame_cb cb, void *user);
int gvusb2_start_streaming_ex(gvusb2_ctx *ctx, gvusb2_frame_ex_cb cb,
                              void *user);
int gvusb2_stop_streaming(gvusb2_ctx *ctx);

/*
 * Audio: the stick's line input, raw S16LE, 48 kHz, 2 channels
 * (interface 2, isochronous endpoint 0x84, 192 bytes per 1 ms packet).
 * Independent of video: either can run alone or both together.
 */
#define GVUSB2_AUDIO_RATE      48000
#define GVUSB2_AUDIO_CHANNELS  2
#define GVUSB2_AUDIO_FRAME     4        /* bytes per sample frame */

typedef struct {
    const uint8_t *data;   /* interleaved S16LE L/R, valid during the call */
    size_t         len;    /* bytes, a multiple of GVUSB2_AUDIO_FRAME */
    uint64_t       pos;    /* sample frames before this chunk since audio
                              start, counting silence filled in for lost
                              packets and data lost to overruns: pos /
                              48000 is the chunk's place in time */
    int64_t        t_ns;   /* when the chunk's last sample was on the bus,
                              on the clock of gvusb2_now_ns() (transfer
                              completion time, taken back by the samples
                              that followed); 0 = not known. With the
                              audio lock on the same, taken through the
                              conversion */
} gvusb2_audio_chunk;

typedef void (*gvusb2_audio_cb)(const gvusb2_audio_chunk *a, void *user);

typedef struct {
    uint64_t bytes;        /* payload bytes received from the device (from
                              the second round of transfers on: the first
                              is not used) */
    uint64_t iso_errors;   /* packets lost on the bus (each filled with
                              1 ms of silence) */
    uint64_t overruns;     /* sample frames dropped because the consumer
                              fell more than ~1 s behind */
    uint64_t odd_packets;  /* packets whose length was not a whole number
                              of sample frames (normal: the device sends a
                              byte stream, e.g. 190 / 194-byte packets) */
    uint64_t holes;        /* Windows only (0 elsewhere, not measured there):
                              times the stream was found to have stopped on
                              the bus (the host had no transfer queued:
                              the event thread was held up for longer than
                              the transfers in flight cover) */
    uint64_t hole_frames;  /* sample frames of silence put in for them (and
                              for the transfers that came back short), so
                              the sample count stays a clock. Read after
                              gvusb2_audio_stop() it includes 4 to 6 ms from
                              the stop itself (stopping the video holds up
                              the audio's transfers), which is in no file. */
} gvusb2_audio_stats;

/*
 * Start audio capture. The callback runs on the library's audio
 * delivery thread with chunks of chunk_bytes (rounded to whole sample
 * frames; 0 = 10 ms). It may block briefly: up to ~1 s is buffered.
 * Returns GVUSB2_ERR_NO_DRIVER when the audio interface cannot be
 * claimed (Windows: no libusbK / WinUSB driver on Interface 2).
 */
int  gvusb2_audio_start(gvusb2_ctx *ctx, size_t chunk_bytes,
                        gvusb2_audio_cb cb, void *user);
int  gvusb2_audio_stop(gvusb2_ctx *ctx);
int  gvusb2_has_audio(const gvusb2_ctx *ctx);   /* audio interface found */
void gvusb2_get_audio_stats(const gvusb2_ctx *ctx, gvusb2_audio_stats *out);

/*
 * Audio locked to the video clock (docs/AV-LOCK.md). The stick samples
 * audio on its own crystal while the picture follows the source, so their
 * counts drift apart. With the lock on, the library converts the audio so
 * that a frame period carries its nominal number of samples (PAL 1920,
 * NTSC 1601.6): the chunks' 'pos' then runs on the video clock and a
 * consumer that counts samples stays in sync with one that counts frames.
 *
 *   RESAMPLE  interpolates at a slowly varying ratio near 1
 *   SLIP      keeps every sample as captured, and drops or repeats one
 *             when the clocks have moved a whole sample apart
 *
 * Default: RESAMPLE on Windows, where it has been measured on a stick and
 * the stops of the audio stream are filled in (audio.c); OFF on the other
 * systems until it has been measured there. Set before gvusb2_audio_start()
 * (GVUSB2_ERR_BUSY while audio runs). The environment variable
 * GVUSB2_AUDIO_LOCK (off, resample, slip) overrides it at audio start.
 * While no video streams, and for the
 * first seconds, the audio passes at ratio 1 (RESAMPLE and SLIP: bit for
 * bit). Starting or stopping video does not interrupt the audio.
 */
typedef enum {
    GVUSB2_AUDIO_LOCK_OFF      = 0,
    GVUSB2_AUDIO_LOCK_RESAMPLE = 1,
    GVUSB2_AUDIO_LOCK_SLIP     = 2,
} gvusb2_audio_lock;

int  gvusb2_audio_set_lock(gvusb2_ctx *ctx, gvusb2_audio_lock mode);

typedef struct {
    gvusb2_audio_lock mode;  /* in use (after GVUSB2_AUDIO_LOCK); OFF = the
                                rest is 0 */
    int      state;          /* 0 measuring the starting offset or waiting
                                for video, 1 acquiring, 2 locked */
    double   error_ms;       /* audio behind (+) or ahead (-) of the video
                                clock, against the offset at the start */
    double   ratio_ppm;      /* correction in use: the stick's audio clock
                                against the source, (out / in - 1) x 1e6 */
    uint64_t in_frames;      /* sample frames from the stick */
    uint64_t out_frames;     /* sample frames converted */
    uint64_t slips;          /* SLIP: samples dropped or repeated */
    uint64_t resyncs;        /* times the offset jumped by more than 0.5 s
                                and was taken anew */
} gvusb2_audio_lock_stats;

/* While audio runs, the present state; after a stop, the last one. */
void gvusb2_get_audio_lock_stats(const gvusb2_ctx *ctx,
                                 gvusb2_audio_lock_stats *out);

/* The monotonic clock of the t_ns fields, nanoseconds. */
int64_t gvusb2_now_ns(void);

/*
 * Health check for a running stream; call periodically from the app.
 * GVUSB2_OK while healthy, GVUSB2_ERR_DISCONNECTED once the device is
 * gone, GVUSB2_ERR_USB if every transfer has died. Either error means
 * no more frames will arrive: stop streaming and close.
 */
int  gvusb2_check_stream(gvusb2_ctx *ctx);

/* Read the decoder's input-signal status (works while streaming). */
int  gvusb2_get_signal(gvusb2_ctx *ctx, gvusb2_signal *out);

/*
 * Detect the source's standard: waits up to timeout_ms for sync lock,
 * then reports PAL for a 50 Hz source, NTSC for 60 Hz. The decoder's
 * own standard detection runs whatever standard is currently set, so
 * call it after gvusb2_setup() with either standard. Returns
 * GVUSB2_ERR_NO_SIGNAL if nothing locked in time.
 */
int  gvusb2_detect_standard(gvusb2_ctx *ctx, int timeout_ms,
                            gvusb2_standard *out);

void gvusb2_get_stats(const gvusb2_ctx *ctx, gvusb2_stats *out);
void gvusb2_get_format(const gvusb2_ctx *ctx, gvusb2_format *out);
const char *gvusb2_last_error(const gvusb2_ctx *ctx);
const char *gvusb2_strerror(int code);

#ifdef __cplusplus
}
#endif
#endif /* GVUSB2_H */
