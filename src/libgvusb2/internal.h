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

struct gvusb2_ctx {
    libusb_context       *usb;
    libusb_device_handle *dh;
    int                   video_if;      /* discovered via descriptors */
    int                   video_alt;
    int                   audio_if;      /* discovered via descriptors */
    int                   audio_alt;
    int                   audio_claimed; /* interface 2 claimed + alt set */

    int                   width, height, fps;
    gvusb2_standard       std;
    gvusb2_input          input;
    int                   tw9910_rev;    /* TW9910 silicon revision, 0 or 1 */
    int                   debug;         /* GVUSB2_DEBUG set at open time */

    /* streaming state (fields guarded by 'lock' where noted) */
    int                   streaming;
    int                   live_transfers;
    pthread_t             event_thread;
    int                   thread_started;
    pthread_mutex_t       lock;
    int                   n_xfers;       /* runtime URB geometry */
    int                   n_pkts;
    struct libusb_transfer *xfers[GVUSB2_MAX_TRANSFERS];
    uint8_t               *bufs[GVUSB2_MAX_TRANSFERS];
    gvusb2_frame_cb       cb;            /* event thread only */
    void                 *cb_user;       /* event thread only */

    /* frame assembler — faithful port of the kernel driver's logic;
     * touched only from the event thread while streaming */
    uint8_t              *frame;
    size_t                frame_len;
    size_t                f_pos;
    size_t                f_line;
    int                   f_field;
    int                   f_active;
    int                   counter;       /* mod-64 packet counter */

    gvusb2_stats          stats;         /* guarded by 'lock' */
    gvusb2_stats          pend;          /* event thread only; folded into
                                            'stats' once per transfer */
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

/* stream.c */
int  gvusb2_stream_submit_all(gvusb2_ctx *c);
void gvusb2_stream_free_all(gvusb2_ctx *c);

void gvusb2_set_err(gvusb2_ctx *c, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

/* map a negative libusb error code onto the GVUSB2_ERR_* space */
int gvusb2_map_usb_err(int libusb_err);

#endif /* GVUSB2_INTERNAL_H */
