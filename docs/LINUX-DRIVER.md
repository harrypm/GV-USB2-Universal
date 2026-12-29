# gvusb2: Linux native driver, technical description

This describes `src/linux/gvusb2.c` as of 2026-12-03 (DKMS package version 0.1.0,
declared stable; released as 1.0.0 on 2026-12-29 with only its licence lines changed). It is for people maintaining or reviewing the driver. Install and
usage are in [INSTALL-LINUX.md](INSTALL-LINUX.md). The wire protocol is in
[hardware/usb-protocol-notes.md](hardware/usb-protocol-notes.md), and the evidence
behind each hardware decision is in [../dev-notes/DEV-NOTES.md](../dev-notes/DEV-NOTES.md).

## 1. Overview

`gvusb2` is one out-of-tree kernel module (about 1,960 lines, one C file,
GPL-2.0-or-later) that binds the I-O DATA GV-USB2 (`04bb:0532`) and exposes:

| Interface | Node | What it is |
|---|---|---|
| V4L2 video capture | `/dev/videoN`, card "GV-USB2", driver `gvusb2` | 720x576 @ 25 fps (PAL) or 720x480 @ 30000/1001 (NTSC), UYVY or YUYV, `V4L2_FIELD_INTERLACED_TB` |
| ALSA capture | card id `GVUSB2`, one PCM "GV-USB2 Analog Audio" | S16_LE, 48 kHz, 2 channels |

The hardware is an STK1150 USB bridge (register-compatible with the STK1160) driving a
Techwell/Intersil TW9910 video decoder at I2C address `0x44`, plus an I2S audio ADC
behind the bridge.

It replaces the 2019 Isaac-Lozano driver (`gvusb2-video` + `gvusb2-sound`). Its
structure follows mainline `stk1160`. The register sequence is the one proven on
hardware by this project's userspace library (`src/libgvusb2`). Differences from
the 2019 driver, each backed by a hardware finding:

- The TW9910 is programmed directly, not through the mainline `tw9910` subdev.
  The driver needs STATUS1 for lock and standard detection, which the subdev doesn't
  report.
- The I2C busy-wait is bounded (the 2019 loop never advanced its counter and could
  spin forever).
- 16 URBs x 64 packets (192 KB each) instead of 4 x 256 (768 KB). Hosts that bounce
  USB DMA through SWIOTLB can't map 768 KB in one URB.
- No register dump at probe. Dumps after streaming wedged the bridge's control path.
- Stream start waits for sync lock plus a settle delay. NTSC gets the 2019 crop
  override; PAL must not.
- PAL/NTSC is detected automatically at probe and followed while streaming (§13:
  the decoder is powered down between streams).
- The bridge's vertical window is set per standard. This is what fixed PAL
  delivering 480 of 576 lines.
- Audio lives in the same module.

## 2. Data path

```
 analog in            GV-USB2 stick                         host kernel (gvusb2.ko)                user space
 ─────────            ─────────────                         ───────────────────────                ──────────

 Composite ─┐      ┌──────────┐  BT.656   ┌──────────┐  isoc IN 0x82, intf 0 alt 5   ┌───────────────────┐
 S-Video ───┼────▶ │  TW9910  │ ────────▶ │ STK1150  │ ═══════════════════════════▶ │ isoc_complete()   │
            │      │ decoder  │           │  bridge  │  3072 B/µframe, 16x64 URBs   │  process_packet() │
            │      └────▲─────┘           │          │                              │  status_packet()  │
            │           │ I2C 0x44        │          │                              │  copy_video()     │──▶ vb2 ──▶ /dev/videoN
            │           └──── regs 0x0200─┤          │                              └───────────────────┘    (mmap / read)
            │                  ..0x0209   │          │
 Line L/R ──┴───────▶ I2S audio ADC ────▶ │          │  isoc IN 0x84, intf 2 alt 1   ┌───────────────────┐
                      (GPIO 0x30)         └────▲─────┘ ═══════════════════════════▶ │ aud_complete()    │──▶ ALSA ring ──▶ hw:GVUSB2
                                               │        192 B/ms, 8x8 URBs           │  aud_copy()       │       (PipeWire "GV-USB2")
                                               │                                     └───────────────────┘
                                               └─ vendor control transfers (EP0): reg_read / reg_write
                                                  status_work polls STATUS1 every 500 ms
```

## 3. Source layout

The file is ordered bottom-up. Each section is marked by a banner comment.

| Section | Main functions | Purpose |
|---|---|---|
| Register access | `reg_read`, `reg_write`, `reg_mask`, `tw_read`, `tw_write`, `tw_mask`, `i2c_wait` | Bridge registers over EP0; TW9910 over the bridge's I2C master |
| Hardware sequences | `hw_init`, `tw_set_std`, `tw_ntsc_window`, `tw_set_input`, `wait_lock`, `hw_stream_on`, `hw_stream_off` | Init, standard and input changes, stream start/stop |
| Frame assembly | `isoc_complete`, `process_packet`, `status_packet`, `copy_video`, `finish_frame`, `next_buf` | Iso packets → woven interlaced frames |
| vb2 | `queue_setup`, `buf_prepare`, `buf_queue`, `start_streaming`, `stop_streaming` | Buffer queue |
| Automatic standard | `status_work`, `queue_source_change` | 500 ms STATUS1 poll |
| V4L2 ioctls | `vidioc_*`, `fill_pix` | Format, input, standard, enumeration |
| Controls | `s_ctrl` | Procamp |
| Audio | `adc_init`, `aud_*` | ALSA card, PCM ops, audio URBs |
| USB driver | `gvusb2_probe`, `gvusb2_disconnect`, `gvusb2_release`, `find_video_alt`, `find_audio_alt` | Lifecycle |
| Debug sysfs | `regs_show`, `regs_store`, `bridge_show` | Only with `debug_regs=1` |

## 4. Register access

**Bridge (STK1150)** registers are 16-bit addresses holding one byte each, accessed
with vendor control transfers on EP0 (1 s timeout):

| Operation | bmRequestType | bRequest | wValue | wIndex | Data |
|---|---|---|---|---|---|
| read | `0xC0` | `0x00` | 0 | register | 1 byte IN |
| write | `0x40` | `0x01` | **value** | register | none |

The write carries its data byte in `wValue` with an empty body. Control data goes
through the heap-allocated `ctrlbuf` (DMA-safe), not the stack. Every access returns
`-ENODEV` once `disconnected` is set.

**Decoder (TW9910)** registers go through the bridge's I2C master:

- write: `0x0203 = 0x88` (addr << 1), `0x0204 = reg`, `0x0205 = val`, `0x0200 = 0x05`,
  then poll `0x0201` for bit `0x04`
- read: `0x0203 = 0x89`, `0x0208 = reg`, `0x0200 = 0x60`, poll `0x0201` for bit `0x01`,
  then read `0x0209`

`i2c_wait()` polls at most 100 times with a 200–300 µs sleep between polls (about
30 ms worst case), then returns `-ETIMEDOUT`. All multi-transfer sequences run
under `hw_lock` (§9).

## 5. Hardware sequences

### 5.1 Probe-time init (`hw_init`)

1. **Decoder reset:** bridge GPIO `0x0002 |= 0x08` (pin to output), `0x0000 |= 0x08`
   (high), then pulse `0x0000` bit 3 low for 15–20 ms and release it.
2. **Bridge table** (`stk1150_init_table`, in this order): `000d=00 000f=00 0018=10
   001b=0e 001c=46 001a=14 0019=00 0300=12 0350=41 0351=00 0352=00 0353=00 0300=80
   0018=10 0103=00 0100=33 0202=08 02ff=00`. The last two set the I2C clock divider
   and disable the alternate I2C path.
3. **Bridge capture window** (`bridge_crop`): H start `0x0110/11 = 0x0004`,
   H end `0x0114/15 = 0x05a4`, V start `0x0112/13 = 0x0002`, V end `0x0116/17`
   (set per standard in step 6).
4. **Procamp defaults:** `10=00 11=80 13=80 14=80 15=00 12=50`. The V4L2 control
   setup then applies the control values over them.
5. **TW9910 table** (`tw_phase6`): `06=00 03=a2 05=01 19=de 1a=0f 1b=00 6e=28`, then
   `06=80` (soft reset, self-clearing). Wait 2–3 ms.
6. **Identity check:** `ID (0x00) >> 3` must be `0x0b`, with revision 0 or 1;
   otherwise probe fails with `-ENODEV`. Then bridge `0x05f0 |= 0x08` ("always double
   word"), `tw_set_std()` and `tw_set_input()`.

### 5.2 Standard (`tw_set_std`)

| | PAL (625/50) | NTSC (525/60) |
|---|---|---|
| Decoder VACTIVE / VDELAY | 288 / 24 | 240 / 18 |
| Decoder HACTIVE / HDELAY | 720 / 15 | 720 / 15 |
| `VVBI (0x55)` bit 4 | 0 | 1 |
| Bridge V end `0x0116/0x0117` | `0x0121` | `0x00f2` |
| Frame | 720x576, 25/1 fps | 720x480, 30000/1001 fps |

**The bridge V end is the line-count control.** It is written as
`min(2 + VACTIVE, 0x0121)`. `0x0121` is a hard ceiling on this device: any value
of `0x0122` or more (including the "exact" PAL value 2 + 288) makes the bridge send
no video at all. With `0x0121` the window is 287 lines. Measured on a locked PAL
source (2026-12-03, 40 frames): **287 lines per field in both fields**, so rows 0–573
carry picture and rows 574–575 of the 576-row buffer stay black (§6.3).

Internally every standard collapses to `V4L2_STD_PAL_B` or `V4L2_STD_NTSC_M`.
Only the 50/60 Hz split matters to the hardware.

### 5.3 Input (`tw_set_input`)

`INFORM (0x02)`, mask `0x3c`: `0x00` = Composite (input 0), `0x14` = S-Video
(input 1).

### 5.4 Stream start and stop

`start_streaming` (vb2), under `hw_lock`:

1. `usb_set_interface(intf 0, video altsetting)`. The isochronous bandwidth is
   reserved only while streaming.
2. `hw_stream_on`:
   - `wait_lock(1000 ms)`: poll STATUS1 every 10 ms for no VDLOSS plus HLOCK plus VLOCK.
   - **Settle 700 ms.** Starting before the decoder settles kills the chroma.
   - **NTSC only:** `tw_ntsc_window` sets `CROP_HI &= 0x0f`, `08=13 09=f4 0a=12 0b=d2`.
     Without it, a real NTSC source streams one status packet and then empty
     packets. PAL must not get these values.
   - Enable outputs: `OPFORM (0x03) &= ~0x07`, `ACNTL1 (0x06) &= ~0x0e`,
     `ACNTL2 (0x1a) &= ~0x40`.
   - Bridge `0x0100 = 0xb3` (capture on), `0x0103 = 0x00` (no VBI).
3. Reset counters and submit all 16 URBs.

A start with no signal isn't an error. The driver logs
`no locked video signal (STATUS1=0x..)` and streams whatever the decoder produces
(free-running grey).

`stop_streaming`: clear `streaming`, kill the URBs, `0x0100 = 0x33`, power the outputs
back down (`OPFORM` to `0x07` on rev 1, `0x06` on rev 0; `ACNTL1 |= 0x0e`;
`ACNTL2 |= 0x40`), return to altsetting 0, return all buffers as ERROR, and log
`stream stopped: frames=… no_buffer=… desyncs=… overflows=… iso_err=… urb_err=…`.

The start costs at least 0.7 s, and up to about 1.7 s without a signal, because of
the lock wait and settle. Apps with short start timeouts should allow for that.

## 6. Video streaming and frame assembly

### 6.1 Transfers

| | Value |
|---|---|
| Endpoint | isoc IN `0x82`, interface 0, the altsetting with wMaxPacketSize `0x1400` (found by `find_video_alt`, altsetting 5 in practice) |
| Packet | 3072 B (3 x 1024 per microframe), interval from bInterval |
| URBs | `NUM_URBS` 16 x `NUM_PACKETS` 64 = 192 KB per URB, 3 MB in flight, about 128 ms of buffering at 8 packets/ms |
| Resubmit | from the completion handler (`GFP_ATOMIC`) while `streaming` and not `disconnected` |

### 6.2 Packet format

Every packet starts with a 4-byte header:

- `data[0] & 0x80` set: a **status packet** (field boundary). `data[0] & 0x40` set
  means the odd field has ended, which ends the frame. Clear means the second field
  starts here.
- Otherwise a **data packet**: `data[1]` is a 6-bit rolling counter, and the payload
  `data[4..len)` is raw UYVY scanline bytes, continuing across packet boundaries.

### 6.3 Assembly (`process_packet`, under `slock`)

- Packets shorter than 4 bytes are ignored.
- A counter mismatch increments `desyncs` and resynchronises; data isn't discarded.
- The first frame-end status packet after start takes a buffer and begins a frame.
- `copy_video` writes 1440-byte lines (`BPL`). After each completed line, the write
  position skips one line (`pos += BPL`), so each field fills alternate rows.
- The first field starts at row 0. An "even" status packet moves the position to
  row 1 for the second field. So the first field in time occupies the **top** rows,
  which is why the format reports `V4L2_FIELD_INTERLACED_TB` for both standards.
  Plain `INTERLACED` would tell apps NTSC is bottom-first.
- A frame-end ("odd") status packet completes the frame if it is whole (see below);
  a second "even" one in the same frame also completes it (`finish_frame`): YUYV byte-swap if selected, set payload, sequence number
  and monotonic timestamp, `vb2_buffer_done(DONE)`, then take the next buffer.
- Each new buffer is pre-filled with UYVY black (`0x10801080`), so rows the device
  doesn't deliver (the PAL tail, §5.2) are black, not stale.
- Data beyond the buffer end is dropped and counted as `overflows`.
- If no buffer is queued, the frame is skipped and counted as `no_buf`.

**Whole frames only** (added 2026-12-03). A stream starts at an arbitrary point in
the field sequence, and while the decoder settles after its outputs are enabled the
marker sequence can hiccup. `status_packet` therefore applies two rules:

- A frame begins only at a frame-end marker (the first field follows it).
- At a frame-end marker the frame is delivered only if a second-field marker was seen
  and both fields stored data (`got[0]`, `got[1]`). Otherwise it is dropped, counted
  as `partial`, and its buffer is blanked and reused.

Safety net: after `RESYNC_MAX` (8) status packets without a whole frame, the driver
starts or delivers anyway, so a device that never sends the expected sequence can't
leave an application waiting in `DQBUF` forever.

Measured on a locked PAL source, ten stream starts of 12 frames each:

| | Incomplete frames | Starts affected |
|---|---|---|
| Before (frame began at the first status packet) | 5 of 120 (frame 0, 3 or 5) | 5 of 10 |
| After | 0 of 120 | 0 of 10 |

After the change the driver dropped one partial frame internally in 9 of the 10
starts; start-up takes about 0.07 s longer. Also checked: YUYV output, audio
alongside, and an unlocked input (`STATUS1=0x83`), where whole frames still flow
(about 9 per second in that test) with `partial=0`.

NTSC was tested on 2026-12-04 with a locked colour-bar source (720x480): 20 starts of
12 frames (10 YUYV, 10 UYVY) gave 0 incomplete frames of 240, no blank rows in the
frame, a mean frame interval of 33.365 ms over 300 frames, and a 300-frame capture
with audio alongside ran with 0 errors.

## 7. Automatic standard and signal status

`status_work` runs every 500 ms from probe until disconnect, under `lock` then
`hw_lock`:

1. Read STATUS1 into `st1`. Bits: 7 VDLOSS, 6 HLOCK, 5 SLOCK, 4 FIELD, 3 VLOCK,
   1 MONO, 0 DET50. `0x69` = locked PAL, `0x68` = locked NTSC.
2. If `auto_std` is on and the decoder is locked, compare DET50 with the current
   standard. A mismatch seen on two polls in a row (about 1 s debounce) switches the
   standard:
   - `tw_set_std()`. If streaming and switching to NTSC, also apply the NTSC crop.
   - Not streaming: the format geometry (`fmt_std`) follows at once.
   - Streaming: buffers keep their size, so the picture continues cropped or
     black-padded, and `fmt_std` follows at the next `stop_streaming`.
   - Queue `V4L2_EVENT_SOURCE_CHANGE` (`SRC_CH_RESOLUTION`) so apps can restart.

`std` is what the decoder is set to. `fmt_std` is the geometry of the buffers in use.
Format, frame size and frame interval answers always come from `fmt_std`.

The cached `st1` feeds `ENUM_INPUT`: `V4L2_IN_ST_NO_SIGNAL` for VDLOSS and
`V4L2_IN_ST_NO_H_LOCK` for no HLOCK, on the current input only. `S_INPUT` sets
`st1 = VDLOSS` (because the cache describes the old input) and reschedules the poll
for 100 ms, so status is correct within about 0.1 s of a switch.

At probe, with `auto_std` on, the driver waits up to 1.5 s for lock and starts in
NTSC if the source is 60 Hz. Otherwise it starts in PAL. The first `G_FMT` is
therefore already right.

## 8. V4L2 interface

| Item | Behaviour |
|---|---|
| Capabilities | `VIDEO_CAPTURE`, `STREAMING`, `READWRITE` |
| I/O | vb2 vmalloc; `MMAP`, `READ`, and `EXPBUF` export. No `USERPTR`: the copy needs a kernel address. Minimum 4 buffers. |
| Formats | `UYVY` (native, default) and `YUYV` (swapped per frame on completion). One size: 720 x (576 or 480). |
| Colour | `SMPTE170M`, `YCBCR_ENC_601`, limited range, xfer `709` |
| `S_FMT` | `-EBUSY` while buffers are allocated. Only the pixel format is settable; size follows the standard. |
| `G_PARM` / `S_PARM` | Fixed rate. `S_PARM` just returns the current period. |
| Inputs | 0 Composite, 1 S-Video, both `INPUT_TYPE_CAMERA` with `CAP_STD`. `S_INPUT` works while streaming. |
| `S_STD` | Must be 525/60 or 625/50. While busy, the same family returns 0 and a different family returns `-EBUSY`. |
| `QUERYSTD` | Waits up to 300 ms for lock. Returns `UNKNOWN` without lock, else narrows to 625/50 or 525/60. |
| Events | `SOURCE_CHANGE` and control events |
| Controls | see below |

| Control | Range / default | TW9910 register |
|---|---|---|
| Brightness | 0–255 / 128 | `0x10 = (v + 0x80) & 0xff` (128 → 0x00, signed offset) |
| Contrast | 0–255 / 128 | `0x11 = v` |
| Saturation | 0–255 / 128 | `0x13 = 0x14 = v` (U and V gain together) |
| Hue | 0–255 / 128 | `0x15 = (v + 0x80) & 0xff` |
| Sharpness | 0–15 / 0 | `0x12 = 0x50 \| v` |

`VIDIOC_LOG_STATUS` logs the control values only.

## 9. Audio (ALSA)

**Binding.** The USB core probes each interface. `gvusb2_probe` returns `-ENODEV`
for any interface without the video endpoint. The video probe then claims interface
2 itself with `usb_driver_claim_interface()`, so one `struct gvusb2` serves both.
If interface 2 is already taken, or anything in audio setup fails, the driver logs
`no audio` and video carries on.

**Card.** `snd_card_new(id "GVUSB2")`: one capture PCM with a vmalloc managed
buffer. Hardware constraints: S16_LE, 48 kHz, 2 channels, buffer up to 256 KB,
periods 1536 B (one URB) to 64 KB, 2–1024 periods, `BATCH`.

**Transfers.** Isoc IN `0x84` on the altsetting with wMaxPacketSize 256
(altsetting 1). 8 URBs x 8 packets of 256 B; the interval comes from bInterval
(4 → 8 microframes = 1 ms), so each URB covers 8 ms and 64 ms are in flight.
Packets carry 192 B per ms of raw S16LE stereo with no header, copied straight into
the ring.

**PCM lifecycle.**

- `open`: set interface 2 to the audio altsetting, `adc_init` (GPIO `0x0002 |= 0x30`,
  `0x0000` bits `0x30 = 0x10`, `0x0500 = 0` AC97 off, `0x050c = 1` I2S on), submit URBs.
  The stream runs from open to close.
- `trigger START/STOP`: only flips `arunning`. Data arriving while stopped is
  discarded.
- `pointer`: byte position `apos` in the ring. `snd_pcm_period_elapsed` is called
  from the completion handler whenever a period's worth of bytes has arrived.
- `close`: kill URBs, return to altsetting 0, log `audio stopped: bytes=… errors=…`.

The audio ADC registers (`0x0000`/`0x0002` bits 4–5, `0x0500`, `0x050c`) don't
overlap anything the video path writes. Audio and video run independently and
together.

## 10. Locking and lifetime

| Lock | Type | Protects |
|---|---|---|
| `lock` | mutex | `video_device` and vb2 queue (it is `vdev.lock` and `queue.lock`); taken by `status_work` |
| `hw_lock` | mutex | every register and I2C sequence, URB submit and kill, interface switches, `aintf`/`card` |
| `slock` | spinlock | frame assembly state and the buffer list (URB completion context) |
| `aslock` | spinlock | `asub`, `arunning`, `apos`, `aperiod` |

Lock order: `lock`, then `hw_lock`. The spinlocks are innermost and never held
across USB calls.

**Reference counting.** `struct gvusb2` is freed by `gvusb2_release()` when the
`v4l2_device` refcount reaches zero. The probe holds one reference, and the ALSA card
takes another (`v4l2_device_get`, dropped in the card's `private_free`). So an
application that keeps the video node or PCM open across an unplug never touches
freed memory.

**Disconnect** (video interface):

1. Remove the debug sysfs files if present.
2. Set `disconnected` (all register access now returns `-ENODEV`), then cancel the
   status work and wait for it.
3. Under `lock` + `hw_lock`: stop streaming and kill the video URBs. Then
   `v4l2_device_disconnect` and `video_unregister_device`.
4. `aud_teardown`: kill audio URBs, `snd_card_free_when_closed`, release interface 2.
5. Drop the probe's reference.

If interface 2 is unbound on its own, only `aud_teardown` runs. After an unplug,
an open PCM gets "No such device" and an open video fd gets errors; both close
normally. Verified: a port reset mid-recording re-probes cleanly with no kernel
warnings.

## 11. Module parameters and diagnostics

| Parameter | Perm | Default | Effect |
|---|---|---|---|
| `auto_std` | 0644 | `1` | Detect PAL/NTSC at probe and follow changes (§7). Writable at runtime via `/sys/module/gvusb2/parameters/auto_std`. |
| `debug_regs` | 0444 | `0` | Create the debug sysfs files below. Load-time only. |

With `debug_regs=1`, under `/sys/bus/usb/devices/<port>:1.0/`:

- `regs` (read/write): reading dumps the bridge ranges `0000–001f`, `0100–011f`,
  `0202`, `02ff`, `0300`, `0350–0353`, `0500–050f`, `05f0`, plus all 256 TW9910
  registers. Root can write `br <reg> <val>` or `tw <reg> <val>` (hex); each write is
  logged.
- `bridge` (read): all bridge registers `0x0000–0x03ff` and `0x0500–0x05ff`, 32 per
  line.

Avoid large dumps right after heavy streaming. Earlier probe-time dumps wedged the
bridge's control path until a power cycle.

**Kernel log messages** (`dmesg | grep gvusb2`):

| Message | Meaning |
|---|---|
| `GV-USB2 ready as videoN (TW9910 rev R, PAL, auto standard), audio GVUSB2` | Probe succeeded |
| `no locked video signal (STATUS1=0x83)` | Stream started without sync (0x80 = VDLOSS) |
| `source changed to PAL/NTSC` | Automatic standard switched |
| `stream stopped: frames=… no_buffer=… desyncs=… overflows=… iso_err=… urb_err=… partial=…` | Per-stream statistics. `partial` counts frames dropped because a field was missing; 0 or 1 per start is normal. `overflows` counts packets whose data didn't fit the buffer: expected in bulk when the source standard differs from the buffer size (for example a PAL source captured at 720x480), and in small bursts when the source's field timing is irregular. A clean capture reads 0 in every field except `frames` and `partial`. |
| `audio stopped: bytes=… errors=…` | Per-PCM-session statistics |
| `unexpected TW9910 ID 0x..` / `hardware init failed (…)` | Probe failed: decoder not answering |
| `audio interface busy (…): no audio` | Interface 2 claimed by something else |

## 12. Build and packaging

- `src/linux/Kbuild` (`obj-m := gvusb2.o`) and `src/linux/Makefile`
  (`make [KVER=…]` against `/lib/modules/$KVER/build`).
- `src/linux/dkms.conf`: package `gvusb2`, version `1.0.0`, installed to
  `/updates/dkms`, `AUTOINSTALL=yes`.
- `MODULE_DEVICE_TABLE(usb, …)` gives the alias
  `usb:v04BBp0532d*dc*dsc*dp*ic*isc*ip*in*`, so udev loads the module on plug-in.
- Installer: `scripts/setup-linux.sh` (see INSTALL-LINUX.md). It also blacklists the
  old `gvusb2_video` / `gvusb2_sound` modules, which claim the same device.
- **Unloading.** While the stick is plugged in, the sound server (PulseAudio/PipeWire)
  holds the card's control device, which pins the module: `rmmod`/`modprobe -r` fail
  with "in use" although nothing is capturing. The installer therefore unbinds the
  interfaces through `/sys/bus/usb/drivers/gvusb2/unbind` (the card is freed, the
  sound server closes it), waits for the use count to reach 0, then runs `rmmod`.
  The module use count is not a "capturing" indicator; open file descriptors on the
  video node and the PCM `status` file are.
- The `/dev/videoN` number is not stable across reloads (seen: `video2`, then
  `video0`). udev provides
  `/dev/v4l/by-id/usb-I-O_DATA_I-O_DATA_GV-USB2_<serial>-video-index0`.
- Builds without warnings on 5.15. Compatibility shims: `swap_pairs()` replaces
  `swab16_array()` (5.16+). The code uses `sysfs_emit_at` (5.10+) and
  `snd_pcm_set_managed_buffer_all` (5.6+).

## 13. Known limits

- **PAL line count:** 287 of 288 lines per field (bridge ceiling `0x0121`), measured
  on a locked source. Rows 574–575 are black.
- **Signal status is only live while streaming** (confirmed 2026-12-04, NTSC source,
  repeatable). `hw_stream_off` powers the decoder's clock and ADCs down
  (`ACNTL1 |= 0x0e`), so `STATUS1` keeps the value it had when the last stream
  stopped. The 500 ms status poll then re-reads that stale value. Effects seen:
  - After a locked Composite stream, the idle switch to S-Video (nothing connected)
    reads "ok" and `QUERYSTD` reports 525/60.
  - After a stream on the dead S-Video input, Composite reads "no signal" and
    `QUERYSTD` reports unknown for as long as the device is idle, with the source
    playing. The next stream reads "ok" again.
  - After a stream of 2–3 frames the frozen value is often `0x60` (no VLOCK yet).
    `ENUM_INPUT` still says "ok", because it only reports VDLOSS and HLOCK.
  - A stream start from a stale unlocked value takes about 3.3 s longer (4.5 s
    instead of 1.2 s for 12 frames) and logs `no locked video signal`, although the
    frames it delivers are complete and correct. `wait_lock()` polls the
    powered-down decoder, and its "1000 ms" budget counts 10 ms per poll while a
    poll really costs about 33 ms.
  - By the same cause, automatic PAL/NTSC detection should also be frozen while
    idle. This wasn't tested directly.

  This replaces the 2026-12-03 entries "input switch can leave no signal" and
  "S-Video sometimes reports lock", which were this effect. Proposed fix, not
  applied: leave the decoder powered while idle (tri-state the outputs only), or
  power it up before `wait_lock()` in `hw_stream_on`, and make `wait_lock()` count
  real time.
- **No VBI capture.** The hardware is reported to support 720x608 (PAL) and 720x512
  (NTSC) with VBI lines. The bridge control for it isn't known yet.
- **Fixed geometry:** one size per standard, no scaling or cropping controls, no
  `USERPTR`.
- **Standard change while streaming** keeps the old buffer size until the app restarts
  (`SOURCE_CHANGE` is signalled).
- **Audio level:** the ADC has no gain control. Professional (+4 dBu) sources clip.
- **Stream start latency** of 0.7–1.7 s (§5.4).
- **Suspend/resume:** the driver has no suspend or resume handlers, so the USB core
  unbinds it at system suspend and probes it again at resume. A capture running across
  a suspend ends with an error. Not tested.
- **Standard change without reallocating buffers:** after a PAL→NTSC change, buffers
  allocated for PAL stay valid and frames report the larger PAL size as `bytesused`
  until the app calls `REQBUFS` again. Found by reading the code; not observed.
- **Disconnect race (theoretical):** `S_INPUT` reschedules the status work. An
  `S_INPUT` running at the exact moment of an unplug can queue the work after
  disconnect cancelled it, and the work could then run after the last close freed the
  device. Fix: cancel the work in `gvusb2_release()` as well. Found by reading the
  code; never observed.
- **Unrecoverable no-sync state:** once, the decoder reported no sync on every input
  while every register matched a known-good dump; a full USB power cycle was needed.
  Cause unknown.
