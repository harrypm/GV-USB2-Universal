/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef GVUSB2_INTERNAL_H
#define GVUSB2_INTERNAL_H

#include <pthread.h>
#include <libusb-1.0/libusb.h>

#include "gvusb2.h"
#include "audgap.h"

/*
 * URB geometry. The kernel driver used 4 transfers x 256 packets
 * (768 KB per URB) from kernel context. Over usbfs on a host whose
 * USB DMA goes through SWIOTLB (observed on the bring-up host,
 * xhci 0000:07:00.0, kernel 5.15: "swiotlb buffer is full (sz: 393216
 * bytes)" + usb_submit_urb -11), a single DMA mapping must stay under
 * SWIOTLB's 256 KB contiguous-segment limit or submission fails with
 * LIBUSB_ERROR_IO. Defaults therefore: 16 transfers x 64 packets
 * (192 KB per URB, same 3 MB in flight as the kernel driver).
 * Tunable for experiments: GVUSB2_TRANSFERS, GVUSB2_ISO_PACKETS.
 */
#define GVUSB2_MAX_TRANSFERS   32
#define GVUSB2_DEF_TRANSFERS   16
#define GVUSB2_DEF_ISO_PACKETS 64
#define GVUSB2_VIDEO_PKT_SIZE  3072   /* wMaxPacketSize 0x1400 = 1024 x 3 */

/* endpoints */
#define GVUSB2_EP_VIDEO        0x82
#define GVUSB2_EP_AUDIO        0x84
#define GVUSB2_VIDEO_WMAXPKT   0x1400
#define GVUSB2_AUDIO_WMAXPKT   0x0100

/* TW9910 I2C address */
#define GVUSB2_TW9910_ADDR     0x44

/* frame buffers rotated between assembler, ready slot and consumer */
#define GVUSB2_NBUF 3

/*
 * Whole frames only (port of the native driver's rule, 371a8d6): a frame
 * begins at a frame-end marker and is delivered only with both fields.
 * Safety net: after this many status packets without a whole frame,
 * start / deliver anyway so a consumer never waits forever.
 */
#define GVUSB2_RESYNC_MAX      8        /* status packets = 4 frames */

/*
 * Audio geometry (native driver): endpoint bInterval 4 = one packet per
 * 1 ms carrying 192 bytes (48 kHz x 2 ch x 2 bytes); 8 packets = 8 ms per
 * transfer.
 *
 * 8 transfers in flight = 64 ms. When the event thread is held up for
 * longer than that, the stream stops on the bus and that audio is gone
 * without an error; audio.c finds and fills those stops (audgap.h).
 * Measured on Windows: pauses of 20 to 40 ms about once a second on a busy
 * PC, 77 ms at most.
 *
 * 16 were tried (Windows, 2026-12-27): no better against the stops, and
 * the stick delivered left and right swapped from the second capture on.
 * It does that with 8 too (the 12th capture after an unplug, 2026-12-28),
 * and a stop on the bus once swapped them back in the middle of a capture:
 * the swap is a state the stick keeps until it is unplugged, not a matter
 * of this number as far as is known (dev-notes/av-lock). 8 is what has the
 * most captures behind it.
 */
#ifndef GVUSB2_AUD_TRANSFERS
#define GVUSB2_AUD_TRANSFERS   8
#endif
#define GVUSB2_AUD_PACKETS     8
#define GVUSB2_AUD_PKT_SIZE    256      /* wMaxPacketSize */
#define GVUSB2_AUD_PKT_BYTES   192      /* payload of one 1 ms packet */
#define GVUSB2_AUD_SHORT       32       /* a transfer this many bytes under
                                           its 8 x 192 lost audio */
#define GVUSB2_AUD_RING        (192u * 1000u)   /* ~1 s */

struct gvusb2_ctx {
    libusb_context       *usb;
    libusb_device_handle *dh;
    int                   video_if;      /* discovered via descriptors */
    int                   video_alt;
    int                   audio_if;      /* discovered via descriptors */
    int                   audio_alt;
    int                   audio_claimed; /* interface 2 claimed + alt set */
    int64_t               video_pkt_ns;  /* one video packet on the bus (the
                                            endpoint's bInterval) */

    gvusb2_format         fmt;
    gvusb2_standard       std;
    gvusb2_input          input;
    int                   tw9910_rev;    /* TW9910 silicon revision, 0 or 1 */
    int                   debug;         /* GVUSB2_DEBUG set at open time */
    /* the decoder's last configuration change (setup, standard, input,
     * power-up from power-down), gvusb2_now_ms(); 0 = never. Stream start
     * lets the decoder settle 700 ms after it, not after every start */
    uint64_t              decoder_cfg_ms;
    int                   tw_powered_down; /* stream stop powered it down */
    /* VBI output frame mode (gvusb2_set_vbi): the frame is 32 rows taller
     * and the decoder / bridge windows start 16 lines higher */
    int                   vbi;
    /* a VBI window was written to the decoder's VACTIVE register copies
     * (one per field rate): the plain mode writes its own back first */
    int                   tw_vbi_dirty;
    /* the procamp as the application set it (gvusb2_set_brightness ...):
     * trims around the standard's level calibration (core.c), written
     * again with the new standard's calibration when the standard changes.
     * 128 / 100 / 128 / 128 = calibrated (Rec. 601 levels) */
    int                   pa_bright, pa_contrast, pa_sat, pa_hue;

    /* 'lock' guards: streaming, live_transfers, disconnected, stats,
     * and the delivery hand-off fields below */
    pthread_mutex_t       lock;
    pthread_mutex_t       i2c_lock;      /* serialises multi-step I2C ops */

    /* libusb event thread, shared by video and audio: started by the
     * first user, stopped by the last (stream.c gvusb2_events_get/put) */
    pthread_mutex_t       ev_lock;       /* serialises events_get/put */
    pthread_t             event_thread;
    int                   thread_started;
    int                   ev_users;
    volatile int          ev_quit;
    pthread_cond_t        drain;         /* a transfer retired ('lock') */

    /* USB streaming */
    int                   streaming;
    int                   video_running; /* transfers submitted: only then
                                            does 0 live transfers mean dead
                                            (start sets 'streaming' ~1 s
                                            earlier, before the lock wait) */
    int                   audio_running; /* the same for audio */
    int                   live_transfers;
    int                   disconnected;  /* a transfer saw NO_DEVICE */
    int                   n_xfers;       /* runtime URB geometry */
    int                   n_pkts;
    struct libusb_transfer *xfers[GVUSB2_MAX_TRANSFERS];
    uint8_t               *bufs[GVUSB2_MAX_TRANSFERS];

    /* delivery (deliver.c): the event thread assembles into
     * fbuf[asm_idx]; a finished frame is swapped into the ready slot
     * and the worker thread swaps it out to call the user callback.
     * A slow consumer therefore never blocks USB event handling. */
    uint8_t              *fbuf[GVUSB2_NBUF];
    int                   asm_idx, ready_idx, work_idx;
    int                   ready_pending;
    int                   worker_quit;
    int                   worker_started;
    pthread_t             worker;
    pthread_cond_t        cond;
    gvusb2_frame_cb       cb;
    gvusb2_frame_ex_cb    cb_ex;
    void                 *cb_user;
    uint64_t              fseq[GVUSB2_NBUF]; /* seq of the frame in fbuf[i] */
    int64_t               ft[GVUSB2_NBUF];   /* its t_ns */
    uint64_t              asm_seq;       /* next frame period's seq */
    int64_t               pkt_t_ns;      /* event thread: when the packet
                                            now in the assembler was on the
                                            bus (stream.c); 0 = not known */

    /* frame assembler — port of the native driver's logic;
     * touched only from the event thread while streaming */
    uint8_t              *frame;         /* == fbuf[asm_idx] */
    size_t                frame_len;
    size_t                f_pos;
    size_t                f_line;
    int                   f_field;
    int                   f_active;
    size_t                f_got[2];      /* bytes stored per field */
    int                   f_skipped;     /* status packets since the last
                                            whole frame (resync net) */
    int                   counter;       /* mod-64 packet counter */

    gvusb2_stats          stats;         /* guarded by 'lock' */
    gvusb2_stats          pend;          /* event thread only; folded into
                                            'stats' by gvusb2_stats_flush */

    /* audio (audio.c). 'alock' guards the ring, the stats and the
     * worker hand-off; audio_on / audio_live are under 'lock' like the
     * video transfer counts (the event thread's exit and drain waits use
     * them). */
    int                   audio_on;
    int                   audio_live;    /* audio transfers in flight */
    struct libusb_transfer *axfers[GVUSB2_AUD_TRANSFERS];
    uint8_t               *abufs[GVUSB2_AUD_TRANSFERS];
    pthread_mutex_t       alock;
    pthread_cond_t        acond;
    uint8_t              *aring;         /* GVUSB2_AUD_RING bytes */
    size_t                ahead, afill;  /* write index, bytes queued */
    uint64_t              askip;         /* frames lost to overruns, not
                                            yet folded into apos */
    size_t                adropped;      /* bytes of an overrun not yet a
                                            whole number of frames */
    uint64_t              apos;          /* frames handed to the consumer */
    size_t                achunk;        /* bytes per callback */
    int                   aworker_quit;
    int                   aworker_started;
    pthread_t             aworker;
    gvusb2_audio_cb       acb;
    void                 *acb_user;
    gvusb2_audio_stats    astats;        /* guarded by 'alock' */
    int64_t               a_t_ns;        /* 'alock': when the newest data
                                            put in the ring was on the bus;
                                            0 = none yet */
    /* event thread only (reset under 'alock' before the transfers go) */
    int                   a_round;       /* transfers of the first round
                                            seen (their data is not used) */
    gvusb2_audgap         agap;          /* where the stream stopped */
    size_t                a_cut;         /* bytes still to drop: silence
                                            put in that was not a stop */

    /* audio locked to the video clock (audio.c, avlock.c). 'lk_lock'
     * guards alk and every call into it (frames come from the event
     * thread, audio from the audio delivery thread); it is taken last and
     * never held across a callback. */
    pthread_mutex_t       lk_lock;
    struct gvusb2_avlock *alk;           /* NULL = off */
    int                   alk_mode;      /* gvusb2_audio_set_lock() */
    gvusb2_audio_lock_stats alk_last;    /* 'lk_lock': at the last stop */
    int16_t              *alk_out;       /* delivery thread: converted
                                            audio not yet a whole chunk */
    size_t                alk_fill, alk_cap;   /* sample frames */
    uint64_t              alk_opos;      /* output frames delivered */
    char                  err[256];
};

/* reg.c — STK1150 bridge registers over vendor control transfers */
int gvusb2_reg_read(gvusb2_ctx *c, uint16_t reg, uint8_t *val);
int gvusb2_reg_write(gvusb2_ctx *c, uint16_t reg, uint8_t val);
int gvusb2_reg_set_mask(gvusb2_ctx *c, uint16_t reg, uint8_t mask, uint8_t val);

/* i2c.c — the bridge's I2C master block (regs 0x0200-0x0209) */
int gvusb2_i2c_write(gvusb2_ctx *c, uint8_t addr, uint8_t reg, uint8_t val);
int gvusb2_i2c_read(gvusb2_ctx *c, uint8_t addr, uint8_t reg, uint8_t *val);
int gvusb2_tw_write(gvusb2_ctx *c, uint8_t reg, uint8_t val);
int gvusb2_tw_read(gvusb2_ctx *c, uint8_t reg, uint8_t *val);
int gvusb2_tw_set_mask(gvusb2_ctx *c, uint8_t reg, uint8_t mask, uint8_t val);

/* stk1150.c */
int gvusb2_stk1150_init(gvusb2_ctx *c);
int gvusb2_stk1150_stream_start(gvusb2_ctx *c);
int gvusb2_stk1150_stream_stop(gvusb2_ctx *c);

/* tw9910.c */
int gvusb2_tw9910_init(gvusb2_ctx *c);
int gvusb2_tw9910_set_std(gvusb2_ctx *c, gvusb2_standard std);
int gvusb2_tw9910_set_input(gvusb2_ctx *c, gvusb2_input in);
int gvusb2_tw9910_stream_start(gvusb2_ctx *c);
int gvusb2_tw9910_stream_stop(gvusb2_ctx *c);

/* tw9910.c — STATUS1 (0x01) bits, verified live 2026-12-02 (0x69 on a
 * locked PAL source: HLOCK|SLOCK|VLOCK|DET50, FIELD toggling) */
#define TW_ST1_VDLOSS  0x80   /* no video input */
#define TW_ST1_HLOCK   0x40
#define TW_ST1_SLOCK   0x20   /* subcarrier lock */
#define TW_ST1_FIELD   0x10
#define TW_ST1_VLOCK   0x08
#define TW_ST1_MONO    0x02
#define TW_ST1_DET50   0x01   /* 50 Hz source detected */

/* tw9910.c — decoder analog power (ACNTL1/ACNTL2) without touching the
 * output tri-state; status (STATUS1) is frozen while powered down */
int gvusb2_tw9910_power_up(gvusb2_ctx *c);

/* stream.c */
int  gvusb2_stream_submit_all(gvusb2_ctx *c);
void gvusb2_stream_free_all(gvusb2_ctx *c);
/* shared libusb event thread: get before submitting transfers, put after
 * they have all retired (the last put joins the thread) */
int  gvusb2_events_get(gvusb2_ctx *c);
void gvusb2_events_put(gvusb2_ctx *c);
/* wait (lock NOT held) until *live reaches 0; 0 = drained, -1 = timeout */
int  gvusb2_wait_drained(gvusb2_ctx *c, const int *live, int timeout_ms);

/* audio.c */
void gvusb2_audio_init_state(gvusb2_ctx *c);
void gvusb2_audio_free_state(gvusb2_ctx *c);
/* the data path between the USB callback and the consumer, without USB or
 * threads, so tests/test-audio-lock.c can drive it:
 *   ring_put  'alock' held: one packet's payload (NULL = silence) in
 *   take      'alock' held: cuts the next chunk into buf (achunk bytes);
 *             0 = not enough queued
 *   deliver   no lock held: to the consumer, through the lock if on */
void gvusb2_audio_ring_put(gvusb2_ctx *c, const uint8_t *src, size_t n);
int  gvusb2_audio_take(gvusb2_ctx *c, uint8_t *buf, gvusb2_audio_chunk *a);
void gvusb2_audio_deliver(gvusb2_ctx *c, const gvusb2_audio_chunk *a);
/* the lock: open at audio start (mode from alk_mode / GVUSB2_AUDIO_LOCK),
 * close at audio stop; a frame's time from the event thread; video
 * started or stopped */
int  gvusb2_audio_lock_open(gvusb2_ctx *c);
void gvusb2_audio_lock_close(gvusb2_ctx *c);
void gvusb2_audio_lock_frame(gvusb2_ctx *c, uint64_t seq, int64_t t_ns);
void gvusb2_audio_lock_video_reset(gvusb2_ctx *c);

/*
 * Portable sleep in microseconds. On Windows a sub-millisecond request
 * returns at once: Sleep(1) lasts up to 15.6 ms at the default timer
 * resolution, and every caller of a short sleep is a poll loop whose
 * each step is already a USB control round trip.
 */
void gvusb2_sleep_us(unsigned us);

/* monotonic milliseconds, for time-based waits */
uint64_t gvusb2_now_ms(void);

/* assemble.c — iso payload -> frames (event thread) */
void gvusb2_asm_reset(gvusb2_ctx *c);
void gvusb2_asm_packet(gvusb2_ctx *c, const uint8_t *buf, int len);
void gvusb2_stats_flush(gvusb2_ctx *c);
void gvusb2_fill_black(uint8_t *p, size_t len);

/* deliver.c — triple-buffered hand-off to the consumer thread */
int  gvusb2_bufs_alloc(gvusb2_ctx *c, size_t len);
void gvusb2_bufs_free(gvusb2_ctx *c);
void gvusb2_frame_ready(gvusb2_ctx *c);           /* event thread */
int  gvusb2_worker_start(gvusb2_ctx *c);
void gvusb2_worker_stop(gvusb2_ctx *c);

#if defined(__GNUC__)
void gvusb2_set_err(gvusb2_ctx *c, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
#else
void gvusb2_set_err(gvusb2_ctx *c, const char *fmt, ...);
#endif

/* map a negative libusb error code onto the GVUSB2_ERR_* space */
int gvusb2_map_usb_err(int libusb_err);

#endif /* GVUSB2_INTERNAL_H */
