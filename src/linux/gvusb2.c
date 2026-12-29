// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * gvusb2 — native V4L2 driver for the I-O DATA GV-USB2 analog capture
 * stick (USB 04bb:0532: STK1150 bridge + TW9910 decoder at I2C 0x44).
 *
 * The device appears as an ordinary V4L2 camera ("GV-USB2"), like a UVC
 * webcam: no loopback module or userspace feeder needed.
 *
 * Programming sequence: the hardware-verified one from GV-USB2-Universal's
 * libgvusb2 (src/libgvusb2/), which in turn derives from the 2019 driver by
 * Isaac Lozano (Isaac-Lozano/GV-USB2-Driver, dual BSD-3/GPL-2) and the
 * mainline tw9910 driver. Structure follows the mainline stk1160 driver.
 *
 * Differences from the 2019 driver (all from hardware findings, see
 * dev-notes/DEV-NOTES.md):
 *  - TW9910 programmed directly (no tw9910 subdev): we need STATUS1 for
 *    standard detection, which the subdev cannot report
 *  - bounded I2C busy-wait (the original could spin forever)
 *  - 16 x 64-packet URBs (192 KB; SWIOTLB hosts cannot map 768 KB)
 *  - no register dumps at probe (they wedged the bridge after streaming)
 *  - stream start waits for sync lock + settle; NTSC needs the crop
 *    override, PAL must not get it
 *  - automatic PAL/NTSC: detected at probe and followed while open, with
 *    V4L2_EVENT_SOURCE_CHANGE so apps can reconfigure
 *  - frame size/interval enumeration, exact 30000/1001 and 25 fps
 *  - UYVY (native) and YUYV (byte-swapped) formats
 *  - audio in the same module: interface 2 is claimed by the video probe
 *    and exposed as an ALSA capture card ("GVUSB2", S16LE 48 kHz stereo)
 */
#include <linux/delay.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/usb.h>
#include <linux/workqueue.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-ioctl.h>
#include <media/videobuf2-v4l2.h>
#include <media/videobuf2-vmalloc.h>
#include <sound/core.h>
#include <sound/initval.h>
#include <sound/pcm.h>

#define DRV_NAME "gvusb2"

static bool auto_std = true;
module_param(auto_std, bool, 0644);
MODULE_PARM_DESC(auto_std, "Detect and follow PAL/NTSC automatically (default: on)");

static bool debug_regs;
module_param(debug_regs, bool, 0444);
MODULE_PARM_DESC(debug_regs, "Expose sysfs regs (read/write) and bridge register dumps (default: off)");

/*
 * The VBI output frame mode's windows (see tw_set_std_vbi()), for tuning
 * on hardware: TW9910 vdelay, vactive; bridge V start, end. Read at every
 * standard / mode change; a set that cannot make the frame is refused and
 * the default used (kernel log).
 */
static int vbi_pal[4] = { 7, 305, 2, 306 };
module_param_array(vbi_pal, int, NULL, 0644);
MODULE_PARM_DESC(vbi_pal, "VBI frame mode window, PAL: vdelay,vactive,vstart,vend (default 7,305,2,306)");
static int vbi_ntsc[4] = { 4, 258, 2, 258 };
module_param_array(vbi_ntsc, int, NULL, 0644);
MODULE_PARM_DESC(vbi_ntsc, "VBI frame mode window, NTSC: vdelay,vactive,vstart,vend (default 4,258,2,258)");

#define GVUSB2_VID 0x04bb
#define GVUSB2_PID 0x0532

#define EP_VIDEO        0x82
#define EP_VIDEO_WMAXP  0x1400          /* 1024 x 3 transactions */
#define NUM_URBS        16
#define NUM_PACKETS     64
#define TW9910_ADDR     0x44
/* audio: interface 2, isoc IN 0x84, raw S16LE 48 kHz stereo, no headers */
#define AUDIO_IFNUM     2
#define EP_AUDIO        0x84
#define AUD_PKT_SIZE    256
#define AUD_URBS        8
#define AUD_PACKETS     8               /* 8 ms per URB at 1 ms per packet */

#define WIDTH           720
#define BPL             (WIDTH * 2)

/* TW9910 registers */
#define TW_ID           0x00
#define TW_STATUS1      0x01
#define TW_INFORM       0x02
#define TW_OPFORM       0x03
#define TW_ACNTL1       0x06
#define TW_CROP_HI      0x07
#define TW_VDELAY_LO    0x08
#define TW_VACTIVE_LO   0x09
#define TW_HDELAY_LO    0x0a
#define TW_HACTIVE_LO   0x0b
#define TW_BRIGHT       0x10
#define TW_CONTRAST     0x11
#define TW_SHARPNESS    0x12
#define TW_SAT_U        0x13
#define TW_SAT_V        0x14
#define TW_HUE          0x15
#define TW_ACNTL2       0x1a
#define TW_SDT          0x1c            /* [3] ATREG, [2:0] standard */
#define TW_VVBI         0x55

/* STATUS1 bits (verified live: 0x69 = locked PAL, 0x68 = locked NTSC) */
#define ST1_VDLOSS      0x80
#define ST1_HLOCK       0x40
#define ST1_VLOCK       0x08
#define ST1_DET50       0x01

/* STK1150 I2C master block */
#define I2C_CTRL        0x0200
#define I2C_STATUS      0x0201
#define I2C_ADDR_W      0x0203
#define I2C_SUBADDR_W   0x0204
#define I2C_DATA_W      0x0205
#define I2C_SUBADDR_R   0x0208
#define I2C_DATA_R      0x0209

struct gvusb2_buf {
	struct vb2_v4l2_buffer vb;
	struct list_head list;
};

struct gvusb2 {
	struct usb_device *udev;
	struct usb_interface *intf;
	int ifnum;
	int alt;
	unsigned int pkt_size;
	unsigned int interval;

	struct mutex hw_lock;           /* control transfers + I2C sequences */
	u8 *ctrlbuf;                    /* DMA-safe control transfer buffer */
	int tw_rev;

	/* lock order: lock -> hw_lock */
	struct mutex lock;              /* vdev + vb2 queue */
	struct v4l2_device v4l2_dev;
	struct video_device vdev;
	struct v4l2_ctrl_handler ctrl;
	struct vb2_queue queue;

	v4l2_std_id std;                /* what the decoder is set to */
	v4l2_std_id fmt_std;            /* geometry of the buffers in use */
	bool vbi;                       /* VBI output frame mode (S_FMT
					 * 720x608 / 720x512) */
	bool tw_vbi_dirty;              /* a VBI window is in the decoder's
					 * VACTIVE copies */
	u32 pixfmt;                     /* UYVY or YUYV */
	unsigned int input;
	u8 st1;                         /* last STATUS1 read */
	int mismatches;

	struct delayed_work status_work;
	bool disconnected;

	/* streaming (URB completion context, guarded by slock) */
	spinlock_t slock;
	struct list_head bufs;
	struct gvusb2_buf *cur;
	bool streaming;
	unsigned int pos, line, field;
	unsigned int got[2];            /* bytes stored per field, this frame */
	unsigned int skipped;           /* status packets since a whole frame */
	u8 counter;
	u32 sequence;
	struct urb *urbs[NUM_URBS];

	/* stats, reported at stream stop */
	u64 frames, no_buf, desyncs, overflows, iso_errs, urb_errs, partial;

	/* audio: ALSA capture on interface 2 (optional; absent if setup
	 * failed). aintf/card are set at probe and cleared by aud_teardown()
	 * under hw_lock; the card holds a v4l2_dev reference */
	struct usb_interface *aintf;
	int aalt;
	unsigned int ainterval;
	struct snd_card *card;
	struct urb *aurbs[AUD_URBS];
	bool aud_on;                    /* URBs in flight (PCM open) */
	spinlock_t aslock;              /* asub, arunning, apos, aperiod */
	struct snd_pcm_substream *asub;
	bool arunning;
	unsigned int apos;              /* write position in the ring, bytes */
	unsigned int aperiod;           /* bytes since the last period */
	u64 aud_bytes, aud_errs;
};

static struct usb_driver gvusb2_driver;

static inline bool is_pal(v4l2_std_id std)
{
	return std & V4L2_STD_625_50;
}

static inline unsigned int std_height(v4l2_std_id std)
{
	return is_pal(std) ? 576 : 480;
}

/* VBI output frame mode: the 16 VBI lines of each field on top */
#define VBI_ROWS 32

static inline unsigned int frame_height(v4l2_std_id std, bool vbi)
{
	return std_height(std) + (vbi ? VBI_ROWS : 0);
}

/* ---------------------------------------------------------------------- */
/* register access (hw_lock held)                                          */
/* ---------------------------------------------------------------------- */

static int reg_read(struct gvusb2 *dev, u16 reg, u8 *val)
{
	int r;

	if (dev->disconnected)
		return -ENODEV;
	r = usb_control_msg(dev->udev, usb_rcvctrlpipe(dev->udev, 0), 0x00,
			    USB_DIR_IN | USB_TYPE_VENDOR | USB_RECIP_DEVICE,
			    0x0000, reg, dev->ctrlbuf, 1, 1000);
	if (r < 0)
		return r;
	if (r != 1)
		return -EIO;
	*val = dev->ctrlbuf[0];
	return 0;
}

/* the STK1150 takes the data byte in wValue with an empty body */
static int reg_write(struct gvusb2 *dev, u16 reg, u8 val)
{
	int r;

	if (dev->disconnected)
		return -ENODEV;
	r = usb_control_msg(dev->udev, usb_sndctrlpipe(dev->udev, 0), 0x01,
			    USB_DIR_OUT | USB_TYPE_VENDOR | USB_RECIP_DEVICE,
			    val, reg, NULL, 0, 1000);
	return r < 0 ? r : 0;
}

static int reg_mask(struct gvusb2 *dev, u16 reg, u8 mask, u8 val)
{
	u8 old;
	int r = reg_read(dev, reg, &old);

	if (r)
		return r;
	return reg_write(dev, reg, (old & ~mask) | (val & mask));
}

/* bounded (the 2019 driver's loop never advanced its counter) */
static int i2c_wait(struct gvusb2 *dev, u8 flag)
{
	int i, r;
	u8 st;

	for (i = 0; i < 100; i++) {
		r = reg_read(dev, I2C_STATUS, &st);
		if (r)
			return r;
		if (st & flag)
			return 0;
		usleep_range(200, 300);
	}
	return -ETIMEDOUT;
}

static int tw_write(struct gvusb2 *dev, u8 reg, u8 val)
{
	int r;

	r = reg_write(dev, I2C_ADDR_W, TW9910_ADDR << 1);
	if (!r)
		r = reg_write(dev, I2C_SUBADDR_W, reg);
	if (!r)
		r = reg_write(dev, I2C_DATA_W, val);
	if (!r)
		r = reg_write(dev, I2C_CTRL, 0x05);
	if (!r)
		r = i2c_wait(dev, 0x04);
	return r;
}

static int tw_read(struct gvusb2 *dev, u8 reg, u8 *val)
{
	int r;

	r = reg_write(dev, I2C_ADDR_W, (TW9910_ADDR << 1) | 1);
	if (!r)
		r = reg_write(dev, I2C_SUBADDR_R, reg);
	if (!r)
		r = reg_write(dev, I2C_CTRL, 0x60);
	if (!r)
		r = i2c_wait(dev, 0x01);
	if (!r)
		r = reg_read(dev, I2C_DATA_R, val);
	return r;
}

static int tw_mask(struct gvusb2 *dev, u8 reg, u8 mask, u8 val)
{
	u8 old;
	int r = tw_read(dev, reg, &old);

	if (r)
		return r;
	return tw_write(dev, reg, (old & ~mask) | (val & mask));
}

struct regval16 { u16 reg; u8 val; };
struct regval8 { u8 reg; u8 val; };

static int write16_table(struct gvusb2 *dev, const struct regval16 *t, int n)
{
	int i, r;

	for (i = 0; i < n; i++) {
		r = reg_write(dev, t[i].reg, t[i].val);
		if (r)
			return r;
	}
	return 0;
}

static int tw_table(struct gvusb2 *dev, const struct regval8 *t, int n)
{
	int i, r;

	for (i = 0; i < n; i++) {
		r = tw_write(dev, t[i].reg, t[i].val);
		if (r)
			return r;
	}
	return 0;
}

/* ---------------------------------------------------------------------- */
/* hardware sequences (hw_lock held)                                        */
/* ---------------------------------------------------------------------- */

static const struct regval16 stk1150_init_table[] = {
	{ 0x000d, 0x00 }, { 0x000f, 0x00 }, { 0x0018, 0x10 },
	{ 0x001b, 0x0e }, { 0x001c, 0x46 }, { 0x001a, 0x14 },
	{ 0x0019, 0x00 }, { 0x0300, 0x12 }, { 0x0350, 0x41 },
	{ 0x0351, 0x00 }, { 0x0352, 0x00 }, { 0x0353, 0x00 },
	{ 0x0300, 0x80 }, { 0x0018, 0x10 }, { 0x0103, 0x00 },
	{ 0x0100, 0x33 }, { 0x0202, 0x08 }, { 0x02ff, 0x00 },
};

/* bridge H/V window, in the order the 2019 driver's probe wrote them;
 * the V end (0x0116/0x0117) is set per standard by tw_set_std() */
static const struct regval16 bridge_crop[] = {
	{ 0x0112, 0x02 }, { 0x0113, 0x00 }, { 0x0116, 0xf2 }, { 0x0117, 0x00 },
	{ 0x0110, 0x04 }, { 0x0111, 0x00 }, { 0x0114, 0xa4 }, { 0x0115, 0x05 },
};

static const struct regval8 tw_phase6[] = {
	{ 0x06, 0x00 }, { 0x03, 0xa2 }, { 0x05, 0x01 }, { 0x19, 0xde },
	{ 0x1a, 0x0f }, { 0x1b, 0x00 }, { 0x6e, 0x28 },
	{ 0x06, 0x80 },                 /* SRESET, self-clearing */
};

/* NTSC needs the 2019 driver's stream-start crop; PAL must not get it */
static const struct regval8 tw_ntsc_crop[] = {
	{ TW_VDELAY_LO, 0x13 }, { TW_VACTIVE_LO, 0xf4 },
	{ TW_HDELAY_LO, 0x12 }, { TW_HACTIVE_LO, 0xd2 },
};

/*
 * Standard selection: decoder window (mainline tw9910_s_std(): hact 720,
 * hdelay 15) AND the bridge's vertical harvest window.
 *
 * The bridge V window (0x0112 start .. 0x0116/0x0117 end, in lines per
 * field) was fixed at 2..0xf2 = 240 lines for both standards — the real
 * cause of "PAL delivers 480 of 576 lines". The mainline stk1160 driver
 * (same bridge family) uses end 0x0121 for PAL and 0x00f3 for NTSC.
 * 0x0121 is also a hard ceiling on this device: any end past it (0x0122+,
 * including 2 + 288 = 0x0122) stops the bridge sending video at all, so
 * no frames ever complete (measured 2026-12-02: 0x0121 -> ~286 lines per
 * field and 25 fps, 0x0122 -> 0 frames).
 */
#define BRIDGE_VEND_MAX 0x0121

/*
 * VBI output frame mode (2026-12-23; libgvusb2/tw9910.c has the same code
 * and the full derivation). The 0x0121 ceiling above is the decoder's
 * VACTIVE + 1, not a bridge limit: the bridge waits for active line
 * vend - 1, so a field never completes past the decoder's window. Every
 * zero-frame case in the notes fits that (PAL VACTIVE 240 with end 0xf2,
 * NTSC 240 until the 244-line stream-start window). The VBI windows start
 * 16 lines higher and keep the BT.656 bottom edge (TW9910 data sheet
 * Table 4: VDELAY 24 / VACTIVE 288 = lines 23-310; VDELAY 18 / VACTIVE
 * 244 = lines 20-263):
 *   PAL  VDELAY 7, VACTIVE 305, bridge 2..306: lines 7-310 / 320-623
 *   NTSC VDELAY 4, VACTIVE 258, bridge 2..258: lines 7-262 / 270-525
 * VACTIVE has a second copy for 50 Hz sources while SDT ATREG is 0,
 * reached while a 50 Hz standard is selected (data sheet, Reg0x09): the
 * window goes in with the standard selected explicitly, and the plain
 * mode writes its own windows back the same way afterwards.
 */
struct vwin {
	unsigned int vdelay, vactive, vstart, vend;
};

static const char *vwin_problem(v4l2_std_id std, const struct vwin *w)
{
	unsigned int lines = std_height(std) / 2 + VBI_ROWS / 2;
	unsigned int field = is_pal(std) ? 312 : 262;

	if (w->vdelay > 1023 || w->vactive > 1023)
		return "vdelay / vactive past 10 bits";
	if (w->vend <= w->vstart || w->vend > 0xffff)
		return "bridge window empty";
	if (w->vend - w->vstart > lines)
		return "bridge window longer than the frame";
	if (w->vactive + 1 < w->vend)
		return "bridge window ends past the decoder's active lines";
	if (w->vdelay + w->vactive > field)
		return "vdelay + vactive past the field";
	return NULL;
}

static void vbi_window(struct gvusb2 *dev, v4l2_std_id std, struct vwin *w)
{
	static const struct vwin def_pal = { 7, 305, 2, 306 };
	static const struct vwin def_ntsc = { 4, 258, 2, 258 };
	const int *p = is_pal(std) ? vbi_pal : vbi_ntsc;
	const char *why;
	int i;

	for (i = 0; i < 4; i++)
		if (p[i] < 0)
			break;
	if (i == 4) {
		w->vdelay = p[0];
		w->vactive = p[1];
		w->vstart = p[2];
		w->vend = p[3];
		why = vwin_problem(std, w);
	} else {
		why = "negative value";
	}
	if (why) {
		dev_warn(&dev->intf->dev, "vbi_%s ignored (%s), default used\n",
			 is_pal(std) ? "pal" : "ntsc", why);
		*w = is_pal(std) ? def_pal : def_ntsc;
	}
}

static int bridge_vwindow(struct gvusb2 *dev, unsigned int vstart,
			  unsigned int vend)
{
	int r = reg_write(dev, 0x0112, vstart & 0xff);

	if (!r)
		r = reg_write(dev, 0x0113, vstart >> 8);
	if (!r)
		r = reg_write(dev, 0x0116, vend & 0xff);
	if (!r)
		r = reg_write(dev, 0x0117, vend >> 8);
	return r;
}

/* the decoder's V window into the VACTIVE copy 'std' uses */
static int tw_vwindow(struct gvusb2 *dev, v4l2_std_id std,
		      unsigned int vdelay, unsigned int vact)
{
	const unsigned int hact = 720, hdelay = 15;
	u8 sdt;
	int r, r2;

	r = tw_read(dev, TW_SDT, &sdt);
	if (r)
		return r;
	r = tw_write(dev, TW_SDT, (sdt & 0x08) | (is_pal(std) ? 0x01 : 0x00));
	if (!r)
		r = tw_write(dev, TW_CROP_HI, ((vdelay >> 2) & 0xc0) |
			     ((vact >> 4) & 0x30) | ((hdelay >> 6) & 0x0c) |
			     ((hact >> 8) & 0x03));
	if (!r)
		r = tw_write(dev, TW_VDELAY_LO, vdelay & 0xff);
	if (!r)
		r = tw_write(dev, TW_VACTIVE_LO, vact & 0xff);
	r2 = tw_write(dev, TW_SDT, sdt & 0x0f);
	return r ? r : r2;
}

static int tw_set_std_vbi(struct gvusb2 *dev, v4l2_std_id std)
{
	struct vwin w;
	int r;

	vbi_window(dev, std, &w);
	r = tw_mask(dev, TW_VVBI, 0x10, is_pal(std) ? 0x00 : 0x10);
	if (!r)
		r = bridge_vwindow(dev, w.vstart, w.vend);
	if (r)
		return r;
	dev->tw_vbi_dirty = true;
	r = tw_vwindow(dev, std, w.vdelay, w.vactive);
	dev_dbg(&dev->intf->dev,
		"VBI window %s: vdelay %u vactive %u, bridge %u..%u\n",
		is_pal(std) ? "PAL" : "NTSC", w.vdelay, w.vactive, w.vstart,
		w.vend);
	return r;
}

/* back from the VBI mode: both VACTIVE copies as the plain mode has them
 * (50 Hz 288: PAL delivers only with the bridge end at exactly 0x0121;
 * 60 Hz 240, raised to 244 at stream start as always), V start 2 */
static int restore_plain_windows(struct gvusb2 *dev)
{
	int r = tw_vwindow(dev, V4L2_STD_PAL_B, 24, 288);

	if (!r)
		r = tw_vwindow(dev, V4L2_STD_NTSC_M, 18, 240);
	if (!r)
		r = reg_write(dev, 0x0112, 0x02);
	if (!r)
		r = reg_write(dev, 0x0113, 0x00);
	if (!r)
		dev->tw_vbi_dirty = false;
	return r;
}

static int tw_set_std(struct gvusb2 *dev, v4l2_std_id std)
{
	const unsigned int hact = 720, hdelay = 15;
	unsigned int vact = is_pal(std) ? 288 : 240;
	unsigned int vdelay = is_pal(std) ? 24 : 18;
	unsigned int vend = min(0x02 + vact, BRIDGE_VEND_MAX); /* start 0x02 */
	int r;

	if (dev->vbi)
		return tw_set_std_vbi(dev, std);
	if (dev->tw_vbi_dirty) {
		r = restore_plain_windows(dev);
		if (r)
			return r;
	}

	r = reg_write(dev, 0x0116, vend & 0xff);
	if (!r)
		r = reg_write(dev, 0x0117, vend >> 8);
	if (!r)
		r = tw_mask(dev, TW_VVBI, 0x10, is_pal(std) ? 0x00 : 0x10);
	if (!r)
		r = tw_write(dev, TW_CROP_HI, ((vdelay >> 2) & 0xc0) |
			     ((vact >> 4) & 0x30) | ((hdelay >> 6) & 0x0c) |
			     ((hact >> 8) & 0x03));
	if (!r)
		r = tw_write(dev, TW_VDELAY_LO, vdelay & 0xff);
	if (!r)
		r = tw_write(dev, TW_VACTIVE_LO, vact & 0xff);
	return r;
}

static int tw_ntsc_window(struct gvusb2 *dev)
{
	int r = tw_mask(dev, TW_CROP_HI, 0xf0, 0x00);

	return r ? r : tw_table(dev, tw_ntsc_crop, ARRAY_SIZE(tw_ntsc_crop));
}

static int tw_set_input(struct gvusb2 *dev, unsigned int input)
{
	return tw_mask(dev, TW_INFORM, 0x3c, input ? 0x14 : 0x00);
}

static int hw_init(struct gvusb2 *dev)
{
	u8 r0, id;
	int r;

	/* GPIO: decoder reset pin -> output, high; then pulse it low */
	r = reg_mask(dev, 0x0002, 0x08, 0x08);
	if (!r)
		r = reg_mask(dev, 0x0000, 0x08, 0x08);
	if (!r)
		r = reg_read(dev, 0x0000, &r0);
	if (!r)
		r = reg_write(dev, 0x0000, r0 & ~0x08);
	if (r)
		return r;
	usleep_range(15000, 20000);
	r = reg_write(dev, 0x0000, (r0 & 0xf7) | 0x08);
	if (r)
		return r;
	usleep_range(15000, 20000);

	r = write16_table(dev, stk1150_init_table,
			  ARRAY_SIZE(stk1150_init_table));
	if (!r)
		r = write16_table(dev, bridge_crop, ARRAY_SIZE(bridge_crop));
	if (r)
		return r;

	/* procamp defaults (the controls' setup re-applies them) */
	r = tw_write(dev, TW_BRIGHT, 0x00);
	if (!r)
		r = tw_write(dev, TW_CONTRAST, 0x80);
	if (!r)
		r = tw_write(dev, TW_SAT_U, 0x80);
	if (!r)
		r = tw_write(dev, TW_SAT_V, 0x80);
	if (!r)
		r = tw_write(dev, TW_HUE, 0x00);
	if (!r)
		r = tw_write(dev, TW_SHARPNESS, 0x50);
	if (!r)
		r = tw_table(dev, tw_phase6, ARRAY_SIZE(tw_phase6));
	if (r)
		return r;
	usleep_range(2000, 3000);
	dev->tw_vbi_dirty = false;      /* SRESET: both VACTIVE copies reset */

	r = tw_read(dev, TW_ID, &id);
	if (r)
		return r;
	if ((id >> 3) != 0x0b || (id & 0x07) > 1) {
		dev_err(&dev->intf->dev, "unexpected TW9910 ID 0x%02x\n", id);
		return -ENODEV;
	}
	dev->tw_rev = id & 0x07;

	/* bridge "always double word" */
	r = reg_mask(dev, 0x05f0, 0x08, 0x08);
	if (!r)
		r = tw_set_std(dev, dev->std);
	if (!r)
		r = tw_set_input(dev, dev->input);
	return r;
}

/* wait for sync lock; returns STATUS1 (or <0), locked or not */
static int wait_lock(struct gvusb2 *dev, unsigned int timeout_ms)
{
	unsigned int waited;
	u8 st = 0;
	int r;

	for (waited = 0;; waited += 10) {
		r = tw_read(dev, TW_STATUS1, &st);
		if (r)
			return r;
		if (!(st & ST1_VDLOSS) &&
		    (st & (ST1_HLOCK | ST1_VLOCK)) == (ST1_HLOCK | ST1_VLOCK))
			break;
		if (waited >= timeout_ms)
			break;
		msleep(10);
	}
	dev->st1 = st;
	return st;
}

static bool st1_locked(u8 st)
{
	return !(st & ST1_VDLOSS) &&
	       (st & (ST1_HLOCK | ST1_VLOCK)) == (ST1_HLOCK | ST1_VLOCK);
}

static int hw_stream_on(struct gvusb2 *dev)
{
	int r;

	/* lock + standard-detect settle (chroma dies if we start early) */
	r = wait_lock(dev, 1000);
	if (r < 0)
		return r;
	msleep(700);

	/* the VBI window (tw_set_std_vbi) already holds its lines */
	if (!is_pal(dev->std) && !dev->vbi) {
		r = tw_ntsc_window(dev);
		if (r)
			return r;
	}
	r = tw_mask(dev, TW_OPFORM, 0x07, 0x00);
	if (!r)
		r = tw_mask(dev, TW_ACNTL1, 0x0e, 0x00);
	if (!r)
		r = tw_mask(dev, TW_ACNTL2, 0x40, 0x00);
	if (!r)
		r = reg_write(dev, 0x0100, 0xb3);       /* capture on */
	if (!r)
		r = reg_write(dev, 0x0103, 0x00);
	return r;
}

static void hw_stream_off(struct gvusb2 *dev)
{
	reg_write(dev, 0x0100, 0x33);
	reg_write(dev, 0x0103, 0x00);
	tw_mask(dev, TW_OPFORM, 0x07, dev->tw_rev == 1 ? 0x07 : 0x06);
	tw_mask(dev, TW_ACNTL1, 0x0e, 0x0e);
	tw_mask(dev, TW_ACNTL2, 0x40, 0x40);
}

/* ---------------------------------------------------------------------- */
/* frame assembly (URB completion, slock held)                              */
/* ---------------------------------------------------------------------- */

/* UYVY black: lines the device does not deliver (PAL tail) stay black
 * instead of showing a stale frame */
static void blank_buf(struct gvusb2_buf *b)
{
	memset32(vb2_plane_vaddr(&b->vb.vb2_buf, 0), 0x10801080,
		 vb2_plane_size(&b->vb.vb2_buf, 0) / 4);
}

static struct gvusb2_buf *next_buf(struct gvusb2 *dev)
{
	struct gvusb2_buf *b;

	if (list_empty(&dev->bufs))
		return NULL;
	b = list_first_entry(&dev->bufs, struct gvusb2_buf, list);
	list_del(&b->list);
	blank_buf(b);
	return b;
}

/* UYVY -> YUYV in place (swab16_array() only exists from 5.16) */
static void swap_pairs(u16 *p, size_t n)
{
	while (n--) {
		*p = swab16(*p);
		p++;
	}
}

static void start_frame(struct gvusb2 *dev)
{
	dev->pos = 0;
	dev->line = 0;
	dev->field = 0;
	dev->got[0] = dev->got[1] = 0;
}

static void finish_frame(struct gvusb2 *dev)
{
	struct vb2_buffer *vb = &dev->cur->vb.vb2_buf;
	unsigned long size = vb2_plane_size(vb, 0);

	if (dev->pixfmt == V4L2_PIX_FMT_YUYV)
		swap_pairs(vb2_plane_vaddr(vb, 0), size / 2);
	vb2_set_plane_payload(vb, 0, size);
	dev->cur->vb.sequence = dev->sequence++;
	dev->cur->vb.field = V4L2_FIELD_INTERLACED_TB;
	vb->timestamp = ktime_get_ns();
	vb2_buffer_done(vb, VB2_BUF_STATE_DONE);
	dev->frames++;

	dev->cur = next_buf(dev);
	if (!dev->cur)
		dev->no_buf++;
	start_frame(dev);
}

static void copy_video(struct gvusb2 *dev, const u8 *src, int len)
{
	u8 *dst = vb2_plane_vaddr(&dev->cur->vb.vb2_buf, 0);
	unsigned long size = vb2_plane_size(&dev->cur->vb.vb2_buf, 0);

	while (len > 0) {
		unsigned int n = min_t(unsigned int, len, BPL - dev->line);

		if (dev->pos + n > size) {
			dev->overflows++;
			return;         /* drop the rest of the packet */
		}
		memcpy(dst + dev->pos, src, n);
		dev->got[dev->field] += n;
		dev->pos += n;
		dev->line += n;
		src += n;
		len -= n;
		if (dev->line == BPL) {
			/* interlace: this field's next line is 2 down */
			dev->pos += BPL;
			dev->line = 0;
		}
	}
}

/*
 * Status packets mark the field boundaries: bit 0x40 set ends a frame (the
 * first field follows), clear starts the second field.
 *
 * Only whole frames are delivered. A stream starts at an arbitrary point,
 * and while the decoder settles the marker sequence can hiccup: a frame is
 * begun only at a frame end, and one that did not receive both fields is
 * dropped (its buffer is reused). Measured before this rule: frames 0 and 5
 * of a PAL capture carried one field only.
 *
 * Safety net: after RESYNC_MAX status packets without a whole frame, start
 * or deliver anyway, so a device that never sends the expected sequence
 * cannot leave an application waiting for a frame forever.
 */
#define RESYNC_MAX 8                    /* status packets = 4 frames */

static void status_packet(struct gvusb2 *dev, u8 status)
{
	bool frame_end = status & 0x40;

	if (!dev->cur) {
		if (!frame_end && ++dev->skipped < RESYNC_MAX)
			return;
		dev->skipped = 0;
		dev->cur = next_buf(dev);
		start_frame(dev);
		return;
	}
	if (!frame_end) {
		dev->pos = BPL;                 /* 2nd field at line 1 */
		dev->line = 0;
		if (dev->field == 1)
			finish_frame(dev);      /* a frame end went missing */
		else
			dev->field = 1;
		return;
	}
	if ((dev->field == 1 && dev->got[0] && dev->got[1]) ||
	    ++dev->skipped >= RESYNC_MAX) {
		dev->skipped = 0;
		finish_frame(dev);
		return;
	}
	/* a field is missing: drop the frame, reuse its buffer */
	dev->partial++;
	blank_buf(dev->cur);
	start_frame(dev);
}

static void process_packet(struct gvusb2 *dev, const u8 *buf, int len)
{
	if (len < 4)
		return;
	if (buf[0] & 0x80) {
		dev->counter = (dev->counter + 1) % 64;
		status_packet(dev, buf[0]);
	} else {
		if (dev->counter != buf[1])
			dev->desyncs++;
		dev->counter = (buf[1] + 1) % 64;
		if (dev->cur)
			copy_video(dev, buf + 4, len - 4);
	}
}

static void isoc_complete(struct urb *urb)
{
	struct gvusb2 *dev = urb->context;
	unsigned long flags;
	int i, r;

	switch (urb->status) {
	case 0:
		break;
	case -ECONNRESET:
	case -ENOENT:
	case -ESHUTDOWN:
	case -ENODEV:
		return;                         /* killed or gone */
	default:
		dev->urb_errs++;
		goto resubmit;
	}

	spin_lock_irqsave(&dev->slock, flags);
	for (i = 0; i < urb->number_of_packets; i++) {
		struct usb_iso_packet_descriptor *d = &urb->iso_frame_desc[i];

		if (d->status < 0) {
			dev->iso_errs++;
			continue;
		}
		process_packet(dev, urb->transfer_buffer + d->offset,
			       d->actual_length);
	}
	spin_unlock_irqrestore(&dev->slock, flags);

resubmit:
	if (!READ_ONCE(dev->streaming) || dev->disconnected)
		return;
	for (i = 0; i < urb->number_of_packets; i++) {
		urb->iso_frame_desc[i].status = 0;
		urb->iso_frame_desc[i].actual_length = 0;
	}
	r = usb_submit_urb(urb, GFP_ATOMIC);
	if (r && r != -EPERM)
		dev_dbg(&dev->intf->dev, "urb resubmit failed (%d)\n", r);
}

static void free_urbs(struct gvusb2 *dev)
{
	int i;

	for (i = 0; i < NUM_URBS; i++) {
		if (!dev->urbs[i])
			continue;
		kfree(dev->urbs[i]->transfer_buffer);
		usb_free_urb(dev->urbs[i]);
		dev->urbs[i] = NULL;
	}
}

static int alloc_urbs(struct gvusb2 *dev)
{
	int i, p;

	for (i = 0; i < NUM_URBS; i++) {
		struct urb *urb = usb_alloc_urb(NUM_PACKETS, GFP_KERNEL);

		if (!urb)
			goto fail;
		dev->urbs[i] = urb;
		urb->transfer_buffer = kzalloc(NUM_PACKETS * dev->pkt_size,
					       GFP_KERNEL);
		if (!urb->transfer_buffer)
			goto fail;
		urb->dev = dev->udev;
		urb->pipe = usb_rcvisocpipe(dev->udev, EP_VIDEO);
		urb->transfer_buffer_length = NUM_PACKETS * dev->pkt_size;
		urb->complete = isoc_complete;
		urb->context = dev;
		urb->interval = dev->interval;
		urb->number_of_packets = NUM_PACKETS;
		urb->transfer_flags = URB_ISO_ASAP;
		for (p = 0; p < NUM_PACKETS; p++) {
			urb->iso_frame_desc[p].offset = p * dev->pkt_size;
			urb->iso_frame_desc[p].length = dev->pkt_size;
		}
	}
	return 0;
fail:
	free_urbs(dev);
	return -ENOMEM;
}

static void kill_urbs(struct gvusb2 *dev)
{
	int i;

	for (i = 0; i < NUM_URBS; i++)
		usb_kill_urb(dev->urbs[i]);
}

/* return every queued/in-progress buffer to vb2 */
static void return_buffers(struct gvusb2 *dev, enum vb2_buffer_state state)
{
	struct gvusb2_buf *b, *tmp;
	unsigned long flags;

	spin_lock_irqsave(&dev->slock, flags);
	list_for_each_entry_safe(b, tmp, &dev->bufs, list) {
		list_del(&b->list);
		vb2_buffer_done(&b->vb.vb2_buf, state);
	}
	if (dev->cur) {
		vb2_buffer_done(&dev->cur->vb.vb2_buf, state);
		dev->cur = NULL;
	}
	spin_unlock_irqrestore(&dev->slock, flags);
}

/* ---------------------------------------------------------------------- */
/* vb2                                                                      */
/* ---------------------------------------------------------------------- */

static int queue_setup(struct vb2_queue *q, unsigned int *nbufs,
		       unsigned int *nplanes, unsigned int sizes[],
		       struct device *alloc_devs[])
{
	struct gvusb2 *dev = vb2_get_drv_priv(q);
	unsigned int size = BPL * frame_height(dev->fmt_std, dev->vbi);

	if (*nbufs < 4)
		*nbufs = 4;
	if (*nplanes)
		return (*nplanes != 1 || sizes[0] < size) ? -EINVAL : 0;
	*nplanes = 1;
	sizes[0] = size;
	return 0;
}

static int buf_prepare(struct vb2_buffer *vb)
{
	struct gvusb2 *dev = vb2_get_drv_priv(vb->vb2_queue);

	if (vb2_plane_size(vb, 0) < BPL * frame_height(dev->fmt_std, dev->vbi))
		return -EINVAL;
	return 0;
}

static void buf_queue(struct vb2_buffer *vb)
{
	struct gvusb2 *dev = vb2_get_drv_priv(vb->vb2_queue);
	struct gvusb2_buf *b = container_of(to_vb2_v4l2_buffer(vb),
					    struct gvusb2_buf, vb);
	unsigned long flags;

	spin_lock_irqsave(&dev->slock, flags);
	list_add_tail(&b->list, &dev->bufs);
	spin_unlock_irqrestore(&dev->slock, flags);
}

static int start_streaming(struct vb2_queue *q, unsigned int count)
{
	struct gvusb2 *dev = vb2_get_drv_priv(q);
	int i, r;

	mutex_lock(&dev->hw_lock);
	r = usb_set_interface(dev->udev, dev->ifnum, dev->alt);
	if (!r)
		r = hw_stream_on(dev);
	if (r) {
		dev_err(&dev->intf->dev, "stream start failed (%d)\n", r);
		goto fail;
	}
	if (!st1_locked(dev->st1))
		dev_info(&dev->intf->dev,
			 "no locked video signal (STATUS1=0x%02x)\n", dev->st1);

	dev->counter = 0;
	dev->sequence = 0;
	dev->frames = dev->no_buf = dev->desyncs = 0;
	dev->overflows = dev->iso_errs = dev->urb_errs = dev->partial = 0;
	dev->skipped = 0;
	dev->cur = NULL;
	WRITE_ONCE(dev->streaming, true);
	for (i = 0; i < NUM_URBS; i++) {
		r = usb_submit_urb(dev->urbs[i], GFP_KERNEL);
		if (r) {
			dev_err(&dev->intf->dev, "urb submit failed (%d)\n", r);
			WRITE_ONCE(dev->streaming, false);
			kill_urbs(dev);
			hw_stream_off(dev);
			goto fail;
		}
	}
	mutex_unlock(&dev->hw_lock);
	return 0;

fail:
	usb_set_interface(dev->udev, dev->ifnum, 0);
	mutex_unlock(&dev->hw_lock);
	return_buffers(dev, VB2_BUF_STATE_QUEUED);
	return r;
}

static void stop_streaming(struct vb2_queue *q)
{
	struct gvusb2 *dev = vb2_get_drv_priv(q);

	mutex_lock(&dev->hw_lock);
	WRITE_ONCE(dev->streaming, false);
	kill_urbs(dev);
	if (!dev->disconnected) {
		hw_stream_off(dev);
		/* release the isochronous bandwidth while idle */
		usb_set_interface(dev->udev, dev->ifnum, 0);
	}
	mutex_unlock(&dev->hw_lock);
	return_buffers(dev, VB2_BUF_STATE_ERROR);

	dev_info(&dev->intf->dev,
		 "stream stopped: frames=%llu no_buffer=%llu desyncs=%llu overflows=%llu iso_err=%llu urb_err=%llu partial=%llu\n",
		 dev->frames, dev->no_buf, dev->desyncs, dev->overflows,
		 dev->iso_errs, dev->urb_errs, dev->partial);

	/* the source may have changed standard while we streamed */
	dev->fmt_std = dev->std;
}

static const struct vb2_ops gvusb2_vb2_ops = {
	.queue_setup     = queue_setup,
	.buf_prepare     = buf_prepare,
	.buf_queue       = buf_queue,
	.start_streaming = start_streaming,
	.stop_streaming  = stop_streaming,
	.wait_prepare    = vb2_ops_wait_prepare,
	.wait_finish     = vb2_ops_wait_finish,
};

/* ---------------------------------------------------------------------- */
/* automatic standard (delayed work, every 500 ms)                          */
/* ---------------------------------------------------------------------- */

static void queue_source_change(struct gvusb2 *dev)
{
	static const struct v4l2_event ev = {
		.type = V4L2_EVENT_SOURCE_CHANGE,
		.u.src_change.changes = V4L2_EVENT_SRC_CH_RESOLUTION,
	};

	v4l2_event_queue(&dev->vdev, &ev);
}

static void status_work(struct work_struct *work)
{
	struct gvusb2 *dev = container_of(to_delayed_work(work),
					  struct gvusb2, status_work);
	v4l2_std_id want;
	bool changed = false;
	u8 st;

	if (dev->disconnected)
		return;

	mutex_lock(&dev->lock);
	mutex_lock(&dev->hw_lock);
	if (tw_read(dev, TW_STATUS1, &st))
		goto out;
	dev->st1 = st;
	if (!auto_std || !st1_locked(st)) {
		dev->mismatches = 0;
		goto out;
	}
	want = (st & ST1_DET50) ? V4L2_STD_PAL_B : V4L2_STD_NTSC_M;
	if (is_pal(want) == is_pal(dev->std)) {
		dev->mismatches = 0;
		goto out;
	}
	if (++dev->mismatches < 2)          /* ~1 s debounce */
		goto out;
	dev->mismatches = 0;

	dev_info(&dev->intf->dev, "source changed to %s\n",
		 is_pal(want) ? "PAL" : "NTSC");
	dev->std = want;
	if (!tw_set_std(dev, want) && dev->streaming && !is_pal(want) &&
	    !dev->vbi)
		tw_ntsc_window(dev);
	/* while streaming the buffers keep their size: the picture keeps
	 * flowing (cropped or black-padded) until the app restarts */
	if (!vb2_is_busy(&dev->queue))
		dev->fmt_std = want;
	changed = true;
out:
	mutex_unlock(&dev->hw_lock);
	mutex_unlock(&dev->lock);
	if (changed)
		queue_source_change(dev);
	if (!dev->disconnected)
		schedule_delayed_work(&dev->status_work, msecs_to_jiffies(500));
}

/* ---------------------------------------------------------------------- */
/* V4L2 ioctls                                                              */
/* ---------------------------------------------------------------------- */

static void fill_pix(struct gvusb2 *dev, struct v4l2_pix_format *pix,
		     u32 pixfmt, bool vbi)
{
	pix->width = WIDTH;
	pix->height = frame_height(dev->fmt_std, vbi);
	pix->pixelformat = pixfmt;
	/* the first field received lands on the even (top) lines: always
	 * top field first in time, for NTSC too (plain INTERLACED would
	 * tell apps NTSC is bottom first) */
	pix->field = V4L2_FIELD_INTERLACED_TB;
	pix->bytesperline = BPL;
	pix->sizeimage = BPL * pix->height;
	pix->colorspace = V4L2_COLORSPACE_SMPTE170M;
	pix->ycbcr_enc = V4L2_YCBCR_ENC_601;
	pix->quantization = V4L2_QUANTIZATION_LIM_RANGE;
	pix->xfer_func = V4L2_XFER_FUNC_709;
}

static int vidioc_querycap(struct file *file, void *fh,
			   struct v4l2_capability *cap)
{
	struct gvusb2 *dev = video_drvdata(file);

	strscpy(cap->driver, DRV_NAME, sizeof(cap->driver));
	strscpy(cap->card, "GV-USB2", sizeof(cap->card));
	usb_make_path(dev->udev, cap->bus_info, sizeof(cap->bus_info));
	return 0;
}

static int vidioc_enum_fmt(struct file *file, void *fh,
			   struct v4l2_fmtdesc *f)
{
	static const u32 fmts[] = { V4L2_PIX_FMT_UYVY, V4L2_PIX_FMT_YUYV };

	if (f->index >= ARRAY_SIZE(fmts))
		return -EINVAL;
	f->pixelformat = fmts[f->index];
	return 0;
}

static int vidioc_g_fmt(struct file *file, void *fh, struct v4l2_format *f)
{
	struct gvusb2 *dev = video_drvdata(file);

	fill_pix(dev, &f->fmt.pix, dev->pixfmt, dev->vbi);
	return 0;
}

/* a height above the standard's picture asks for the VBI frame */
static bool wants_vbi(struct gvusb2 *dev, const struct v4l2_pix_format *pix)
{
	return pix->height > std_height(dev->fmt_std);
}

static int vidioc_try_fmt(struct file *file, void *fh, struct v4l2_format *f)
{
	struct gvusb2 *dev = video_drvdata(file);
	u32 pf = f->fmt.pix.pixelformat;

	if (pf != V4L2_PIX_FMT_UYVY && pf != V4L2_PIX_FMT_YUYV)
		pf = V4L2_PIX_FMT_UYVY;
	fill_pix(dev, &f->fmt.pix, pf, wants_vbi(dev, &f->fmt.pix));
	return 0;
}

static int vidioc_s_fmt(struct file *file, void *fh, struct v4l2_format *f)
{
	struct gvusb2 *dev = video_drvdata(file);
	bool vbi;
	int r = 0;

	if (vb2_is_busy(&dev->queue))
		return -EBUSY;
	vbi = wants_vbi(dev, &f->fmt.pix);
	vidioc_try_fmt(file, fh, f);
	dev->pixfmt = f->fmt.pix.pixelformat;
	if (vbi != dev->vbi) {
		dev->vbi = vbi;
		mutex_lock(&dev->hw_lock);
		r = tw_set_std(dev, dev->std);
		mutex_unlock(&dev->hw_lock);
		dev_info(&dev->intf->dev, "VBI frame mode %s (720x%u)\n",
			 vbi ? "on" : "off", frame_height(dev->fmt_std, vbi));
	}
	return r;
}

static int vidioc_enum_framesizes(struct file *file, void *fh,
				  struct v4l2_frmsizeenum *fs)
{
	struct gvusb2 *dev = video_drvdata(file);

	/* 0: the picture; 1: the VBI output frame (32 rows more) */
	if (fs->index > 1 || (fs->pixel_format != V4L2_PIX_FMT_UYVY &&
			      fs->pixel_format != V4L2_PIX_FMT_YUYV))
		return -EINVAL;
	fs->type = V4L2_FRMSIZE_TYPE_DISCRETE;
	fs->discrete.width = WIDTH;
	fs->discrete.height = frame_height(dev->fmt_std, fs->index == 1);
	return 0;
}

static void frame_period(v4l2_std_id std, struct v4l2_fract *t)
{
	t->numerator = is_pal(std) ? 1 : 1001;
	t->denominator = is_pal(std) ? 25 : 30000;
}

static int vidioc_enum_frameintervals(struct file *file, void *fh,
				      struct v4l2_frmivalenum *fi)
{
	struct gvusb2 *dev = video_drvdata(file);

	if (fi->index != 0 || fi->width != WIDTH ||
	    (fi->height != frame_height(dev->fmt_std, false) &&
	     fi->height != frame_height(dev->fmt_std, true)) ||
	    (fi->pixel_format != V4L2_PIX_FMT_UYVY &&
	     fi->pixel_format != V4L2_PIX_FMT_YUYV))
		return -EINVAL;
	fi->type = V4L2_FRMIVAL_TYPE_DISCRETE;
	frame_period(dev->fmt_std, &fi->discrete);
	return 0;
}

static int vidioc_g_parm(struct file *file, void *fh,
			 struct v4l2_streamparm *p)
{
	struct gvusb2 *dev = video_drvdata(file);

	if (p->type != V4L2_BUF_TYPE_VIDEO_CAPTURE)
		return -EINVAL;
	p->parm.capture.capability = V4L2_CAP_TIMEPERFRAME;
	p->parm.capture.readbuffers = 4;
	frame_period(dev->fmt_std, &p->parm.capture.timeperframe);
	return 0;
}

static int vidioc_enum_input(struct file *file, void *fh,
			     struct v4l2_input *i)
{
	struct gvusb2 *dev = video_drvdata(file);
	u8 st = dev->st1;

	if (i->index > 1)
		return -EINVAL;
	strscpy(i->name, i->index ? "S-Video" : "Composite", sizeof(i->name));
	i->type = V4L2_INPUT_TYPE_CAMERA;
	i->std = V4L2_STD_525_60 | V4L2_STD_625_50;
	i->capabilities = V4L2_IN_CAP_STD;
	if (i->index == dev->input) {
		if (st & ST1_VDLOSS)
			i->status |= V4L2_IN_ST_NO_SIGNAL;
		if (!(st & ST1_HLOCK))
			i->status |= V4L2_IN_ST_NO_H_LOCK;
	}
	return 0;
}

static int vidioc_g_input(struct file *file, void *fh, unsigned int *i)
{
	struct gvusb2 *dev = video_drvdata(file);

	*i = dev->input;
	return 0;
}

static int vidioc_s_input(struct file *file, void *fh, unsigned int i)
{
	struct gvusb2 *dev = video_drvdata(file);
	int r;

	if (i > 1)
		return -EINVAL;
	mutex_lock(&dev->hw_lock);
	r = tw_set_input(dev, i);
	if (!r && i != dev->input) {
		dev->input = i;
		/* the cached STATUS1 belongs to the old input: report no
		 * signal until the status poll (rescheduled now) re-reads it */
		dev->st1 = ST1_VDLOSS;
	}
	mutex_unlock(&dev->hw_lock);
	if (!r && !dev->disconnected)
		mod_delayed_work(system_wq, &dev->status_work,
				 msecs_to_jiffies(100));
	return r;
}

static int vidioc_querystd(struct file *file, void *fh, v4l2_std_id *std)
{
	struct gvusb2 *dev = video_drvdata(file);
	int r;

	mutex_lock(&dev->hw_lock);
	r = wait_lock(dev, 300);
	mutex_unlock(&dev->hw_lock);
	if (r < 0)
		return r;
	if (!st1_locked(r))
		*std = V4L2_STD_UNKNOWN;
	else
		*std &= (r & ST1_DET50) ? V4L2_STD_625_50 : V4L2_STD_525_60;
	return 0;
}

static int vidioc_g_std(struct file *file, void *fh, v4l2_std_id *std)
{
	struct gvusb2 *dev = video_drvdata(file);

	*std = dev->std;
	return 0;
}

static int vidioc_s_std(struct file *file, void *fh, v4l2_std_id std)
{
	struct gvusb2 *dev = video_drvdata(file);
	int r;

	if (!(std & (V4L2_STD_525_60 | V4L2_STD_625_50)))
		return -EINVAL;
	if (vb2_is_busy(&dev->queue))
		return is_pal(std) == is_pal(dev->std) ? 0 : -EBUSY;
	std = is_pal(std) ? V4L2_STD_PAL_B : V4L2_STD_NTSC_M;
	mutex_lock(&dev->hw_lock);
	r = tw_set_std(dev, std);
	mutex_unlock(&dev->hw_lock);
	if (r)
		return r;
	dev->std = dev->fmt_std = std;
	return 0;
}

static int vidioc_subscribe_event(struct v4l2_fh *fh,
				  const struct v4l2_event_subscription *sub)
{
	if (sub->type == V4L2_EVENT_SOURCE_CHANGE)
		return v4l2_src_change_event_subscribe(fh, sub);
	return v4l2_ctrl_subscribe_event(fh, sub);
}

static const struct v4l2_ioctl_ops gvusb2_ioctl_ops = {
	.vidioc_querycap             = vidioc_querycap,
	.vidioc_enum_fmt_vid_cap     = vidioc_enum_fmt,
	.vidioc_g_fmt_vid_cap        = vidioc_g_fmt,
	.vidioc_try_fmt_vid_cap      = vidioc_try_fmt,
	.vidioc_s_fmt_vid_cap        = vidioc_s_fmt,
	.vidioc_enum_framesizes      = vidioc_enum_framesizes,
	.vidioc_enum_frameintervals  = vidioc_enum_frameintervals,
	.vidioc_g_parm               = vidioc_g_parm,
	.vidioc_s_parm               = vidioc_g_parm,   /* fixed rate */
	.vidioc_enum_input           = vidioc_enum_input,
	.vidioc_g_input              = vidioc_g_input,
	.vidioc_s_input              = vidioc_s_input,
	.vidioc_querystd             = vidioc_querystd,
	.vidioc_g_std                = vidioc_g_std,
	.vidioc_s_std                = vidioc_s_std,

	.vidioc_reqbufs              = vb2_ioctl_reqbufs,
	.vidioc_create_bufs          = vb2_ioctl_create_bufs,
	.vidioc_prepare_buf          = vb2_ioctl_prepare_buf,
	.vidioc_querybuf             = vb2_ioctl_querybuf,
	.vidioc_qbuf                 = vb2_ioctl_qbuf,
	.vidioc_dqbuf                = vb2_ioctl_dqbuf,
	.vidioc_expbuf               = vb2_ioctl_expbuf,
	.vidioc_streamon             = vb2_ioctl_streamon,
	.vidioc_streamoff            = vb2_ioctl_streamoff,

	.vidioc_log_status           = v4l2_ctrl_log_status,
	.vidioc_subscribe_event      = vidioc_subscribe_event,
	.vidioc_unsubscribe_event    = v4l2_event_unsubscribe,
};

static const struct v4l2_file_operations gvusb2_fops = {
	.owner          = THIS_MODULE,
	.open           = v4l2_fh_open,
	.release        = vb2_fop_release,
	.read           = vb2_fop_read,
	.poll           = vb2_fop_poll,
	.mmap           = vb2_fop_mmap,
	.unlocked_ioctl = video_ioctl2,
};

/* ---------------------------------------------------------------------- */
/* controls                                                                 */
/* ---------------------------------------------------------------------- */

static int s_ctrl(struct v4l2_ctrl *c)
{
	struct gvusb2 *dev = container_of(c->handler, struct gvusb2, ctrl);
	int r;

	mutex_lock(&dev->hw_lock);
	switch (c->id) {
	case V4L2_CID_BRIGHTNESS:
		r = tw_write(dev, TW_BRIGHT, (c->val + 0x80) & 0xff);
		break;
	case V4L2_CID_CONTRAST:
		r = tw_write(dev, TW_CONTRAST, c->val);
		break;
	case V4L2_CID_SATURATION:
		r = tw_write(dev, TW_SAT_U, c->val);
		if (!r)
			r = tw_write(dev, TW_SAT_V, c->val);
		break;
	case V4L2_CID_HUE:
		r = tw_write(dev, TW_HUE, (c->val + 0x80) & 0xff);
		break;
	case V4L2_CID_SHARPNESS:
		r = tw_write(dev, TW_SHARPNESS, (c->val & 0x0f) | 0x50);
		break;
	default:
		r = -EINVAL;
	}
	mutex_unlock(&dev->hw_lock);
	return r;
}

static const struct v4l2_ctrl_ops gvusb2_ctrl_ops = { .s_ctrl = s_ctrl };

/* ---------------------------------------------------------------------- */
/* audio: ALSA capture, raw S16LE 48 kHz stereo on isoc 0x84                */
/* ---------------------------------------------------------------------- */

/* audio ADC: GPIO 4/5 outputs, AC97 off, I2S on (2019 driver's reset_adc) */
static int adc_init(struct gvusb2 *dev)
{
	int r = reg_mask(dev, 0x0002, 0x30, 0x30);

	if (!r)
		r = reg_mask(dev, 0x0000, 0x30, 0x10);
	if (!r)
		r = reg_write(dev, 0x0500, 0x00);
	if (!r)
		r = reg_write(dev, 0x050c, 0x01);
	return r;
}

/* copy into the ring (aslock held); true if a period boundary passed */
static bool aud_copy(struct gvusb2 *dev, const u8 *src, unsigned int len)
{
	struct snd_pcm_runtime *rt = dev->asub->runtime;
	unsigned int size = frames_to_bytes(rt, rt->buffer_size);
	unsigned int psize = frames_to_bytes(rt, rt->period_size);

	dev->aperiod += len;
	while (len) {
		unsigned int n = min(len, size - dev->apos);

		memcpy(rt->dma_area + dev->apos, src, n);
		dev->apos += n;
		if (dev->apos >= size)
			dev->apos = 0;
		src += n;
		len -= n;
	}
	if (dev->aperiod < psize)
		return false;
	dev->aperiod %= psize;
	return true;
}

static void aud_complete(struct urb *urb)
{
	struct gvusb2 *dev = urb->context;
	struct snd_pcm_substream *elapsed = NULL;
	unsigned long flags;
	int i, r;

	switch (urb->status) {
	case 0:
		break;
	case -ECONNRESET:
	case -ENOENT:
	case -ESHUTDOWN:
	case -ENODEV:
		return;
	default:
		dev->aud_errs++;
		goto resubmit;
	}

	spin_lock_irqsave(&dev->aslock, flags);
	for (i = 0; i < urb->number_of_packets; i++) {
		struct usb_iso_packet_descriptor *d = &urb->iso_frame_desc[i];

		if (d->status < 0) {
			dev->aud_errs++;
			continue;
		}
		dev->aud_bytes += d->actual_length;
		if (dev->arunning && dev->asub && d->actual_length &&
		    aud_copy(dev, urb->transfer_buffer + d->offset,
			     d->actual_length))
			elapsed = dev->asub;
	}
	spin_unlock_irqrestore(&dev->aslock, flags);
	if (elapsed)
		snd_pcm_period_elapsed(elapsed);

resubmit:
	if (!READ_ONCE(dev->aud_on) || dev->disconnected)
		return;
	for (i = 0; i < urb->number_of_packets; i++) {
		urb->iso_frame_desc[i].status = 0;
		urb->iso_frame_desc[i].actual_length = 0;
	}
	r = usb_submit_urb(urb, GFP_ATOMIC);
	if (r && r != -EPERM)
		dev_dbg(&dev->intf->dev, "audio urb resubmit failed (%d)\n", r);
}

static void aud_free_urbs(struct gvusb2 *dev)
{
	int i;

	for (i = 0; i < AUD_URBS; i++) {
		if (!dev->aurbs[i])
			continue;
		kfree(dev->aurbs[i]->transfer_buffer);
		usb_free_urb(dev->aurbs[i]);
		dev->aurbs[i] = NULL;
	}
}

static int aud_alloc_urbs(struct gvusb2 *dev)
{
	int i, p;

	for (i = 0; i < AUD_URBS; i++) {
		struct urb *urb = usb_alloc_urb(AUD_PACKETS, GFP_KERNEL);

		if (!urb)
			goto fail;
		dev->aurbs[i] = urb;
		urb->transfer_buffer = kzalloc(AUD_PACKETS * AUD_PKT_SIZE,
					       GFP_KERNEL);
		if (!urb->transfer_buffer)
			goto fail;
		urb->dev = dev->udev;
		urb->pipe = usb_rcvisocpipe(dev->udev, EP_AUDIO);
		urb->transfer_buffer_length = AUD_PACKETS * AUD_PKT_SIZE;
		urb->complete = aud_complete;
		urb->context = dev;
		urb->interval = dev->ainterval;
		urb->number_of_packets = AUD_PACKETS;
		urb->transfer_flags = URB_ISO_ASAP;
		for (p = 0; p < AUD_PACKETS; p++) {
			urb->iso_frame_desc[p].offset = p * AUD_PKT_SIZE;
			urb->iso_frame_desc[p].length = AUD_PKT_SIZE;
		}
	}
	return 0;
fail:
	aud_free_urbs(dev);
	return -ENOMEM;
}

static void aud_kill_urbs(struct gvusb2 *dev)
{
	int i;

	WRITE_ONCE(dev->aud_on, false);
	for (i = 0; i < AUD_URBS; i++)
		usb_kill_urb(dev->aurbs[i]);
}

static const struct snd_pcm_hardware aud_hw = {
	.info = SNDRV_PCM_INFO_MMAP | SNDRV_PCM_INFO_MMAP_VALID |
		SNDRV_PCM_INFO_INTERLEAVED | SNDRV_PCM_INFO_BLOCK_TRANSFER |
		SNDRV_PCM_INFO_BATCH,
	.formats = SNDRV_PCM_FMTBIT_S16_LE,
	.rates = SNDRV_PCM_RATE_48000,
	.rate_min = 48000,
	.rate_max = 48000,
	.channels_min = 2,
	.channels_max = 2,
	.buffer_bytes_max = 256 * 1024,
	.period_bytes_min = 192 * AUD_PACKETS,  /* one URB */
	.period_bytes_max = 64 * 1024,
	.periods_min = 2,
	.periods_max = 1024,
};

/* open: altsetting + ADC + URBs (the stream runs until close) */
static int aud_open(struct snd_pcm_substream *sub)
{
	struct gvusb2 *dev = snd_pcm_substream_chip(sub);
	unsigned long flags;
	int i, r;

	sub->runtime->hw = aud_hw;

	mutex_lock(&dev->hw_lock);
	if (dev->disconnected || !dev->aintf) {
		r = -ENODEV;
		goto out;
	}
	r = usb_set_interface(dev->udev, AUDIO_IFNUM, dev->aalt);
	if (!r)
		r = adc_init(dev);
	if (r)
		goto fail;

	spin_lock_irqsave(&dev->aslock, flags);
	dev->asub = sub;
	dev->arunning = false;
	spin_unlock_irqrestore(&dev->aslock, flags);
	dev->aud_bytes = dev->aud_errs = 0;

	WRITE_ONCE(dev->aud_on, true);
	for (i = 0; i < AUD_URBS; i++) {
		r = usb_submit_urb(dev->aurbs[i], GFP_KERNEL);
		if (r) {
			dev_err(&dev->intf->dev, "audio urb submit failed (%d)\n", r);
			aud_kill_urbs(dev);
			spin_lock_irqsave(&dev->aslock, flags);
			dev->asub = NULL;
			spin_unlock_irqrestore(&dev->aslock, flags);
			goto fail;
		}
	}
	goto out;
fail:
	usb_set_interface(dev->udev, AUDIO_IFNUM, 0);
out:
	mutex_unlock(&dev->hw_lock);
	return r;
}

static int aud_close(struct snd_pcm_substream *sub)
{
	struct gvusb2 *dev = snd_pcm_substream_chip(sub);
	unsigned long flags;

	mutex_lock(&dev->hw_lock);
	aud_kill_urbs(dev);
	if (!dev->disconnected && dev->aintf)
		usb_set_interface(dev->udev, AUDIO_IFNUM, 0);   /* free bandwidth */
	mutex_unlock(&dev->hw_lock);

	spin_lock_irqsave(&dev->aslock, flags);
	dev->asub = NULL;
	dev->arunning = false;
	spin_unlock_irqrestore(&dev->aslock, flags);

	dev_info(&dev->intf->dev, "audio stopped: bytes=%llu errors=%llu\n",
		 dev->aud_bytes, dev->aud_errs);
	return 0;
}

static int aud_prepare(struct snd_pcm_substream *sub)
{
	struct gvusb2 *dev = snd_pcm_substream_chip(sub);
	unsigned long flags;

	spin_lock_irqsave(&dev->aslock, flags);
	dev->apos = 0;
	dev->aperiod = 0;
	spin_unlock_irqrestore(&dev->aslock, flags);
	return 0;
}

static int aud_trigger(struct snd_pcm_substream *sub, int cmd)
{
	struct gvusb2 *dev = snd_pcm_substream_chip(sub);
	bool run;

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
	case SNDRV_PCM_TRIGGER_RESUME:
		run = true;
		break;
	case SNDRV_PCM_TRIGGER_STOP:
	case SNDRV_PCM_TRIGGER_SUSPEND:
		run = false;
		break;
	default:
		return -EINVAL;
	}
	spin_lock(&dev->aslock);
	dev->arunning = run;
	spin_unlock(&dev->aslock);
	return 0;
}

static snd_pcm_uframes_t aud_pointer(struct snd_pcm_substream *sub)
{
	struct gvusb2 *dev = snd_pcm_substream_chip(sub);

	return bytes_to_frames(sub->runtime, READ_ONCE(dev->apos));
}

static const struct snd_pcm_ops aud_ops = {
	.open    = aud_open,
	.close   = aud_close,
	.prepare = aud_prepare,
	.trigger = aud_trigger,
	.pointer = aud_pointer,
};

static void aud_card_free(struct snd_card *card)
{
	struct gvusb2 *dev = card->private_data;

	v4l2_device_put(&dev->v4l2_dev);
}

/* the altsetting carrying the 256-byte audio endpoint */
static int find_audio_alt(struct usb_interface *intf, unsigned int *interval)
{
	int a, e;

	for (a = 0; a < intf->num_altsetting; a++) {
		struct usb_host_interface *alt = &intf->altsetting[a];

		for (e = 0; e < alt->desc.bNumEndpoints; e++) {
			struct usb_endpoint_descriptor *ep = &alt->endpoint[e].desc;

			if (ep->bEndpointAddress == EP_AUDIO &&
			    usb_endpoint_xfer_isoc(ep) &&
			    le16_to_cpu(ep->wMaxPacketSize) == AUD_PKT_SIZE) {
				*interval = 1 << (max_t(int, ep->bInterval, 1) - 1);
				return alt->desc.bAlternateSetting;
			}
		}
	}
	return -ENODEV;
}

/* claim interface 2 and register the ALSA card; failure is not fatal */
static void aud_setup(struct gvusb2 *dev)
{
	struct usb_interface *aintf = usb_ifnum_to_if(dev->udev, AUDIO_IFNUM);
	struct snd_card *card;
	struct snd_pcm *pcm;
	int alt, r;

	if (!aintf)
		return;
	alt = find_audio_alt(aintf, &dev->ainterval);
	if (alt < 0)
		return;
	r = usb_driver_claim_interface(&gvusb2_driver, aintf, dev);
	if (r) {
		dev_warn(&dev->intf->dev, "audio interface busy (%d): no audio\n", r);
		return;
	}
	dev->aintf = aintf;
	dev->aalt = alt;

	r = aud_alloc_urbs(dev);
	if (r)
		goto release;
	r = snd_card_new(&dev->intf->dev, SNDRV_DEFAULT_IDX1, "GVUSB2",
			 THIS_MODULE, 0, &card);
	if (r)
		goto release;
	strscpy(card->driver, DRV_NAME, sizeof(card->driver));
	strscpy(card->shortname, "GV-USB2", sizeof(card->shortname));
	snprintf(card->longname, sizeof(card->longname),
		 "I-O DATA GV-USB2 at usb-%s-%s", dev->udev->bus->bus_name,
		 dev->udev->devpath);

	r = snd_pcm_new(card, "GV-USB2", 0, 0, 1, &pcm);
	if (r) {
		snd_card_free(card);
		goto release;
	}
	pcm->private_data = dev;
	strscpy(pcm->name, "GV-USB2 Analog Audio", sizeof(pcm->name));
	snd_pcm_set_ops(pcm, SNDRV_PCM_STREAM_CAPTURE, &aud_ops);
	snd_pcm_set_managed_buffer_all(pcm, SNDRV_DMA_TYPE_VMALLOC, NULL, 0, 0);

	/* the card (and any open PCM) keeps dev alive */
	v4l2_device_get(&dev->v4l2_dev);
	card->private_data = dev;
	card->private_free = aud_card_free;

	r = snd_card_register(card);
	if (r) {
		snd_card_free(card);            /* -> aud_card_free */
		goto release;
	}
	dev->card = card;
	return;

release:
	dev_warn(&dev->intf->dev, "audio setup failed (%d): no audio\n", r);
	dev->aintf = NULL;
	usb_set_intfdata(aintf, NULL);
	usb_driver_release_interface(&gvusb2_driver, aintf);
}

/* stop audio and drop the card; from either interface's disconnect */
static void aud_teardown(struct gvusb2 *dev)
{
	struct usb_interface *aintf;
	struct snd_card *card;

	mutex_lock(&dev->hw_lock);
	aintf = dev->aintf;
	card = dev->card;
	dev->aintf = NULL;
	dev->card = NULL;
	aud_kill_urbs(dev);
	mutex_unlock(&dev->hw_lock);

	if (card)
		snd_card_free_when_closed(card);
	/* from the video interface's disconnect: let go of interface 2 too
	 * (its own disconnect then sees no intfdata and returns) */
	if (aintf && usb_get_intfdata(aintf)) {
		usb_set_intfdata(aintf, NULL);
		usb_driver_release_interface(&gvusb2_driver, aintf);
	}
}

/* ---------------------------------------------------------------------- */
/* USB driver                                                               */
/* ---------------------------------------------------------------------- */

static void gvusb2_release(struct v4l2_device *v4l2_dev)
{
	struct gvusb2 *dev = container_of(v4l2_dev, struct gvusb2, v4l2_dev);

	free_urbs(dev);
	aud_free_urbs(dev);
	v4l2_ctrl_handler_free(&dev->ctrl);
	v4l2_device_unregister(&dev->v4l2_dev);
	usb_put_dev(dev->udev);
	kfree(dev->ctrlbuf);
	kfree(dev);
}

/* find the altsetting carrying the 3 x 1024-byte video endpoint */
static int find_video_alt(struct usb_interface *intf, unsigned int *interval)
{
	int a, e;

	for (a = 0; a < intf->num_altsetting; a++) {
		struct usb_host_interface *alt = &intf->altsetting[a];

		for (e = 0; e < alt->desc.bNumEndpoints; e++) {
			struct usb_endpoint_descriptor *ep = &alt->endpoint[e].desc;

			if (ep->bEndpointAddress == EP_VIDEO &&
			    usb_endpoint_xfer_isoc(ep) &&
			    le16_to_cpu(ep->wMaxPacketSize) == EP_VIDEO_WMAXP) {
				*interval = 1 << (max_t(int, ep->bInterval, 1) - 1);
				return alt->desc.bAlternateSetting;
			}
		}
	}
	return -ENODEV;
}

/* debug_regs=1 only. /sys/bus/usb/devices/<dev>:1.0/regs: live bridge + TW9910 registers.
 * Read: dump. Write (root): "br <reg> <val>" or "tw <reg> <val>", hex.
 * (the kernel's V4L2 debug-register ioctls need CONFIG_VIDEO_ADV_DEBUG) */
static const u16 regs_bridge[][2] = {
	{ 0x0000, 0x001f }, { 0x0100, 0x011f }, { 0x0202, 0x0202 },
	{ 0x02ff, 0x02ff }, { 0x0300, 0x0300 }, { 0x0350, 0x0353 },
	{ 0x0500, 0x050f }, { 0x05f0, 0x05f0 },
};

static ssize_t regs_show(struct device *d, struct device_attribute *attr,
			 char *buf)
{
	struct gvusb2 *dev = usb_get_intfdata(to_usb_interface(d));
	int i, len = 0;
	unsigned int r;
	u8 v;

	if (!dev)
		return -ENODEV;
	mutex_lock(&dev->hw_lock);
	for (i = 0; i < ARRAY_SIZE(regs_bridge); i++) {
		len += sysfs_emit_at(buf, len, "br %04x:", regs_bridge[i][0]);
		for (r = regs_bridge[i][0]; r <= regs_bridge[i][1]; r++)
			len += reg_read(dev, r, &v) ?
			       sysfs_emit_at(buf, len, " --") :
			       sysfs_emit_at(buf, len, " %02x", v);
		len += sysfs_emit_at(buf, len, "\n");
	}
	for (r = 0; r < 0x100; r++) {
		if (!(r & 15))
			len += sysfs_emit_at(buf, len, "tw %02x:", r);
		len += tw_read(dev, r, &v) ? sysfs_emit_at(buf, len, " --") :
					     sysfs_emit_at(buf, len, " %02x", v);
		if ((r & 15) == 15)
			len += sysfs_emit_at(buf, len, "\n");
	}
	mutex_unlock(&dev->hw_lock);
	return len;
}
static ssize_t regs_store(struct device *d, struct device_attribute *attr,
			  const char *buf, size_t count)
{
	struct gvusb2 *dev = usb_get_intfdata(to_usb_interface(d));
	unsigned int reg, val;
	char chip[3];
	int r;

	if (!dev)
		return -ENODEV;
	if (sscanf(buf, "%2s %x %x", chip, &reg, &val) != 3 || val > 0xff)
		return -EINVAL;
	mutex_lock(&dev->hw_lock);
	if (!strcmp(chip, "br") && reg <= 0xffff)
		r = reg_write(dev, reg, val);
	else if (!strcmp(chip, "tw") && reg <= 0xff)
		r = tw_write(dev, reg, val);
	else
		r = -EINVAL;
	mutex_unlock(&dev->hw_lock);
	if (!r)
		dev_info(&dev->intf->dev, "debug write %s[%x]=%02x\n", chip, reg, val);
	return r ? r : count;
}
static DEVICE_ATTR_RW(regs);

/* .../bridge: every bridge register 0x0000-0x03ff and 0x0500-0x05ff,
 * 32 per line ("--" = read failed); compare with captures/ dumps */
static ssize_t bridge_show(struct device *d, struct device_attribute *attr,
			   char *buf)
{
	struct gvusb2 *dev = usb_get_intfdata(to_usb_interface(d));
	unsigned int r;
	int len = 0;
	u8 v;

	if (!dev)
		return -ENODEV;
	mutex_lock(&dev->hw_lock);
	for (r = 0; r < 0x0600; r++) {
		if (r == 0x0400)
			r = 0x0500;
		if (!(r & 31))
			len += sysfs_emit_at(buf, len, "%04x:", r);
		len += reg_read(dev, r, &v) ? sysfs_emit_at(buf, len, "--") :
					      sysfs_emit_at(buf, len, "%02x", v);
		if ((r & 31) == 31)
			len += sysfs_emit_at(buf, len, "\n");
	}
	mutex_unlock(&dev->hw_lock);
	return len;
}
static DEVICE_ATTR_RO(bridge);

static int gvusb2_probe(struct usb_interface *intf,
			const struct usb_device_id *id)
{
	struct gvusb2 *dev;
	unsigned int interval = 1;
	int alt, r;

	alt = find_video_alt(intf, &interval);
	if (alt < 0)
		return -ENODEV;     /* not the video interface (e.g. audio) */

	dev = kzalloc(sizeof(*dev), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;
	dev->ctrlbuf = kmalloc(8, GFP_KERNEL);
	if (!dev->ctrlbuf) {
		kfree(dev);
		return -ENOMEM;
	}
	dev->udev = usb_get_dev(interface_to_usbdev(intf));
	dev->intf = intf;
	dev->ifnum = intf->cur_altsetting->desc.bInterfaceNumber;
	dev->alt = alt;
	dev->interval = interval;
	dev->pkt_size = 3 * 1024;
	dev->std = dev->fmt_std = V4L2_STD_PAL_B;
	dev->pixfmt = V4L2_PIX_FMT_UYVY;
	mutex_init(&dev->hw_lock);
	mutex_init(&dev->lock);
	spin_lock_init(&dev->slock);
	spin_lock_init(&dev->aslock);
	INIT_LIST_HEAD(&dev->bufs);
	INIT_DELAYED_WORK(&dev->status_work, status_work);

	mutex_lock(&dev->hw_lock);
	r = usb_set_interface(dev->udev, dev->ifnum, alt);
	if (!r)
		r = hw_init(dev);
	if (!r && auto_std) {
		/* detect the source so the first G_FMT is already right */
		int st = wait_lock(dev, 1500);

		if (st >= 0 && st1_locked(st) && !(st & ST1_DET50)) {
			dev->std = dev->fmt_std = V4L2_STD_NTSC_M;
			r = tw_set_std(dev, dev->std);
		}
	}
	if (!r)
		usb_set_interface(dev->udev, dev->ifnum, 0);    /* idle */
	mutex_unlock(&dev->hw_lock);
	if (r) {
		dev_err(&intf->dev, "hardware init failed (%d)\n", r);
		goto fail_free;
	}

	r = alloc_urbs(dev);
	if (r)
		goto fail_free;

	r = v4l2_device_register(&intf->dev, &dev->v4l2_dev);
	if (r)
		goto fail_urbs;
	dev->v4l2_dev.release = gvusb2_release;

	v4l2_ctrl_handler_init(&dev->ctrl, 5);
	v4l2_ctrl_new_std(&dev->ctrl, &gvusb2_ctrl_ops, V4L2_CID_BRIGHTNESS,
			  0, 255, 1, 128);
	v4l2_ctrl_new_std(&dev->ctrl, &gvusb2_ctrl_ops, V4L2_CID_CONTRAST,
			  0, 255, 1, 128);
	v4l2_ctrl_new_std(&dev->ctrl, &gvusb2_ctrl_ops, V4L2_CID_SATURATION,
			  0, 255, 1, 128);
	v4l2_ctrl_new_std(&dev->ctrl, &gvusb2_ctrl_ops, V4L2_CID_HUE,
			  0, 255, 1, 128);
	v4l2_ctrl_new_std(&dev->ctrl, &gvusb2_ctrl_ops, V4L2_CID_SHARPNESS,
			  0, 15, 1, 0);
	if (dev->ctrl.error) {
		r = dev->ctrl.error;
		goto fail_v4l2;
	}
	v4l2_ctrl_handler_setup(&dev->ctrl);
	dev->v4l2_dev.ctrl_handler = &dev->ctrl;

	dev->queue.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	dev->queue.io_modes = VB2_MMAP | VB2_READ;   /* no USERPTR: copy needs a kernel vaddr */
	dev->queue.drv_priv = dev;
	dev->queue.buf_struct_size = sizeof(struct gvusb2_buf);
	dev->queue.ops = &gvusb2_vb2_ops;
	dev->queue.mem_ops = &vb2_vmalloc_memops;
	dev->queue.lock = &dev->lock;
	dev->queue.timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC;
	r = vb2_queue_init(&dev->queue);
	if (r)
		goto fail_v4l2;

	strscpy(dev->vdev.name, "GV-USB2", sizeof(dev->vdev.name));
	dev->vdev.v4l2_dev = &dev->v4l2_dev;
	dev->vdev.fops = &gvusb2_fops;
	dev->vdev.ioctl_ops = &gvusb2_ioctl_ops;
	dev->vdev.release = video_device_release_empty;
	dev->vdev.lock = &dev->lock;
	dev->vdev.queue = &dev->queue;
	dev->vdev.tvnorms = V4L2_STD_525_60 | V4L2_STD_625_50;
	dev->vdev.vfl_dir = VFL_DIR_RX;
	dev->vdev.device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING |
				V4L2_CAP_READWRITE;
	video_set_drvdata(&dev->vdev, dev);

	usb_set_intfdata(intf, dev);
	r = video_register_device(&dev->vdev, VFL_TYPE_VIDEO, -1);
	if (r)
		goto fail_v4l2;

	aud_setup(dev);
	if (debug_regs &&
	    (device_create_file(&intf->dev, &dev_attr_regs) ||
	     device_create_file(&intf->dev, &dev_attr_bridge)))
		dev_warn(&intf->dev, "no regs sysfs files\n");
	schedule_delayed_work(&dev->status_work, msecs_to_jiffies(500));
	dev_info(&intf->dev, "GV-USB2 ready as %s (TW9910 rev %d, %s%s)%s%s\n",
		 video_device_node_name(&dev->vdev), dev->tw_rev,
		 is_pal(dev->std) ? "PAL" : "NTSC",
		 auto_std ? ", auto standard" : "",
		 dev->card ? ", audio " : ", no audio",
		 dev->card ? dev->card->id : "");
	return 0;

fail_v4l2:
	usb_set_intfdata(intf, NULL);
	v4l2_device_put(&dev->v4l2_dev);    /* -> gvusb2_release */
	return r;
fail_urbs:
	free_urbs(dev);
fail_free:
	usb_put_dev(dev->udev);
	kfree(dev->ctrlbuf);
	kfree(dev);
	return r;
}

static void gvusb2_disconnect(struct usb_interface *intf)
{
	struct gvusb2 *dev = usb_get_intfdata(intf);

	if (!dev)
		return;
	usb_set_intfdata(intf, NULL);
	if (intf != dev->intf) {        /* interface 2 unbound on its own */
		aud_teardown(dev);
		return;
	}
	if (debug_regs) {
		device_remove_file(&intf->dev, &dev_attr_regs);
		device_remove_file(&intf->dev, &dev_attr_bridge);
	}

	/* stop the status poller first: it takes dev->lock */
	dev->disconnected = true;
	cancel_delayed_work_sync(&dev->status_work);

	mutex_lock(&dev->lock);
	mutex_lock(&dev->hw_lock);
	WRITE_ONCE(dev->streaming, false);
	kill_urbs(dev);
	mutex_unlock(&dev->hw_lock);
	v4l2_device_disconnect(&dev->v4l2_dev);
	video_unregister_device(&dev->vdev);
	mutex_unlock(&dev->lock);

	aud_teardown(dev);
	v4l2_device_put(&dev->v4l2_dev);
}

static const struct usb_device_id gvusb2_ids[] = {
	{ USB_DEVICE(GVUSB2_VID, GVUSB2_PID) },
	{ }
};
MODULE_DEVICE_TABLE(usb, gvusb2_ids);

static struct usb_driver gvusb2_driver = {
	.name       = DRV_NAME,
	.probe      = gvusb2_probe,
	.disconnect = gvusb2_disconnect,
	.id_table   = gvusb2_ids,
};
module_usb_driver(gvusb2_driver);

MODULE_DESCRIPTION("I-O DATA GV-USB2 analog video capture (native V4L2)");
MODULE_AUTHOR("GV-USB2-Universal contributors; based on work by Isaac Lozano");
MODULE_LICENSE("GPL");
