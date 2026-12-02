/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
#ifndef GVUSB2_INTERNAL_H
#define GVUSB2_INTERNAL_H

#include <pthread.h>
#include <libusb-1.0/libusb.h>

#include "gvusb2.h"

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

struct gvusb2_ctx {
    libusb_context       *usb;
    libusb_device_handle *dh;
    int                   video_if;      /* discovered via descriptors */
    int                   video_alt;
    int                   audio_if;      /* discovered via descriptors */
    int                   audio_alt;
    int                   audio_claimed; /* interface 2 claimed + alt set */

    gvusb2_format         fmt;
    gvusb2_standard       std;
    gvusb2_input          input;
    int                   tw9910_rev;    /* TW9910 silicon revision, 0 or 1 */
    int                   debug;         /* GVUSB2_DEBUG set at open time */

    /* 'lock' guards: streaming, live_transfers, disconnected, stats,
     * and the delivery hand-off fields below */
    pthread_mutex_t       lock;
    pthread_mutex_t       i2c_lock;      /* serialises multi-step I2C ops */

    /* USB streaming */
    int                   streaming;
    int                   live_transfers;
    int                   disconnected;  /* a transfer saw NO_DEVICE */
    pthread_t             event_thread;
    int                   thread_started;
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
    void                 *cb_user;

    /* frame assembler — faithful port of the kernel driver's logic;
     * touched only from the event thread while streaming */
    uint8_t              *frame;         /* == fbuf[asm_idx] */
    size_t                frame_len;
    size_t                f_pos;
    size_t                f_line;
    int                   f_field;
    int                   f_active;
    int                   counter;       /* mod-64 packet counter */

    gvusb2_stats          stats;         /* guarded by 'lock' */
    gvusb2_stats          pend;          /* event thread only; folded into
                                            'stats' by gvusb2_stats_flush */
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

/* stream.c */
int  gvusb2_stream_submit_all(gvusb2_ctx *c);
void gvusb2_stream_free_all(gvusb2_ctx *c);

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

void gvusb2_set_err(gvusb2_ctx *c, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

/* map a negative libusb error code onto the GVUSB2_ERR_* space */
int gvusb2_map_usb_err(int libusb_err);

#endif /* GVUSB2_INTERNAL_H */
