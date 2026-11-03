/* SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause */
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

typedef struct gvusb2_ctx gvusb2_ctx;

typedef enum {
    GVUSB2_NTSC = 0,   /* 720x480, 30000/1001 fps */
    GVUSB2_PAL  = 1,   /* 720x576, 25 fps */
} gvusb2_standard;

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
} gvusb2_stats;

/*
 * Called from the library's event thread for every completed frame.
 * 'frame' holds frame_len bytes of packed 4:2:2 (two interlaced fields).
 * The buffer is owned by the library and reused for the next frame;
 * copy it if you need to keep it.
 */
typedef void (*gvusb2_frame_cb)(uint8_t *frame, size_t frame_len, void *user);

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

/* Runtime changes; require streaming to be stopped. */
int gvusb2_set_standard(gvusb2_ctx *ctx, gvusb2_standard std);
int gvusb2_set_input(gvusb2_ctx *ctx, gvusb2_input input);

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
 * Procamp controls (TW9910 registers). Ranges and defaults mirror the
 * kernel driver's V4L2 controls: 0..255 default 128 for the first four,
 * 0..15 default 0 for sharpness. Set any time after gvusb2_setup().
 */
int gvusb2_set_brightness(gvusb2_ctx *ctx, int v);
int gvusb2_set_contrast(gvusb2_ctx *ctx, int v);
int gvusb2_set_saturation(gvusb2_ctx *ctx, int v);
int gvusb2_set_hue(gvusb2_ctx *ctx, int v);
int gvusb2_set_sharpness(gvusb2_ctx *ctx, int v);

int gvusb2_start_streaming(gvusb2_ctx *ctx, gvusb2_frame_cb cb, void *user);
int gvusb2_stop_streaming(gvusb2_ctx *ctx);

void gvusb2_get_stats(const gvusb2_ctx *ctx, gvusb2_stats *out);
void gvusb2_get_format(const gvusb2_ctx *ctx, int *width, int *height, int *fps);
const char *gvusb2_last_error(const gvusb2_ctx *ctx);
const char *gvusb2_strerror(int code);

#ifdef __cplusplus
}
#endif
#endif /* GVUSB2_H */
