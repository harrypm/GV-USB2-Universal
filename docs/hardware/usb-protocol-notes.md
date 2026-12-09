# GV-USB2 USB protocol notes (source-verified)

Extracted: 2026-11-01, from the Isaac-Lozano/GV-USB2-Driver source (dual
BSD-3/GPL-2, © 2019 Isaac Lozano) at
<https://github.com/Isaac-Lozano/GV-USB2-Driver> — specifically `gvusb2.h`,
`gvusb2-regs.h`, `gvusb2-core.c`, `gvusb2-vid.c`, `gvusb2-v4l2.c`, `gvusb2-i2c.c`,
`gvusb2-snd.c` — cross-checked against a real dmesg log (NixOS/nixpkgs#109560) and
the 2026 Rust kernel RFC (Colin Braun). These are the hard facts the userspace
driver (`libgvusb2`) is built on.

**Updated 2026-12-03** with hardware findings from the native driver; corrections are
marked *(2026-12-03)*. How `src/linux/gvusb2.c` uses all this is described in
[../LINUX-DRIVER.md](../LINUX-DRIVER.md).

Register values below are byte writes to 16-bit bridge (STK1150) register addresses,
unless stated otherwise. Items marked **[verify on HW]** are the few things only
real-hardware bring-up can confirm (Phase 1).

## 1. USB identity & topology

- VID/PID: `04bb:0532` (I-O DATA). bcdDevice 0.05. Strings: Manufacturer "I-O DATA",
  Product "I-O DATA GV-USB2", SerialNumber e.g. "000000000000001". Vendor class
  (`ff-ff-ff`), USB 2.0 high-speed.
- Real dmesg (NixOS PR): `gvusb2-vid 1-3:1.0: found video at altsetting 5 endpoint 1`
  — i.e. **video = interface 0, altsetting 5**, isochronous IN endpoint **0x82**.
  Note: altsetting 0 carries an `0x81` endpoint with wMaxPacketSize 0 (reported by
  the kernel as invalid) — scan descriptors, don't assume. *(2026-12-08)* It is an
  **interrupt** endpoint (0x81 interrupt, 2 B in alts 1–5): a zero-size interrupt
  endpoint is invalid USB, and **WinUSB refuses to start** on interface 0 because of it
  (code 10, STATUS_INVALID_PARAMETER); libusbK accepts it. Full map in
  [../WINDOWS-DRIVER.md](../WINDOWS-DRIVER.md) §2.
- **Audio = interface 2, altsetting 1**, isochronous IN endpoint **0x84**
  (Rust RFC: "Matches only audio interface 2 (isochronous endpoint 4). Switches to
  altsetting 1").
- Descriptor map **VERIFIED on real hardware** (`lsusb -v -d 04bb:0532`,
  2026-11-02): interface 0 has altsettings 0-5, isochronous IN `0x82`;
  altsetting 5 carries wMaxPacketSize `0x1400` (3x1024 = 3072 B).
  Interface 2 has altsettings 0-1, isochronous IN `0x84`; altsetting 1
  carries wMaxPacketSize `0x0100` (256 B). Matches the kernel driver's
  expectations exactly. Interface 1 sits between them; its role is not
  needed for video/audio streaming.

## 2. Control transfers — bridge register access (STK1150)

From `gvusb2-core.c`:

- **Read register** (1 byte):
  `bmRequestType 0xC0` (IN | VENDOR | DEVICE), `bRequest 0x00`,
  `wValue 0x0000`, `wIndex = register (16-bit)`, `wLength 1`.
- **Write register**:
  `bmRequestType 0x40` (OUT | VENDOR | DEVICE), `bRequest 0x01`,
  `wValue = value byte`, `wIndex = register`, `wLength 0`.
  (Note the quirk: the data byte travels in `wValue` with zero-length body.)
- Read-modify-write helper (`set_reg_mask`) = read, then
  `(old & ~mask) | value`.

## 3. STK1150 bridge initialization (video path)

From `gvusb2-vid.c`:

1. GPIO setup: reg `0x0002` |= `0x08` (video-decoder reset pin → output);
   reg `0x0000` |= `0x08` (pin high).
2. Slave-IC reset: read reg `0x0000`, write `reg & ~0x08` (assert, active-low),
   sleep 10–20 ms, write `(reg & 0xf7) | 0x08` (deassert), sleep 10–20 ms.
3. Register table (exact order, from source):
   `0x000d=0x00, 0x000f=0x00, 0x0018=0x10, 0x001b=0x0e, 0x001c=0x46, 0x001a=0x14,
   0x0019=0x00, 0x0300=0x12, 0x0350=0x41, 0x0351=0x00, 0x0352=0x00, 0x0353=0x00,
   0x0300=0x80, 0x0018=0x10, 0x0103=0x00, 0x0100=0x33, 0x0202=0x08`.
   (Source comments show optional crop regs `0x0110..0x0117` disabled.)

GPIO bits (`gvusb2-regs.h`): `0x08` VDEC_RESET (active low), `0x10` SDA_RESET
(active low), `0x20` SOUND_ENABLE.

## 4. I2C-over-USB block (bridge regs 0x0200–0x0209)

From `gvusb2-i2c.c`. Setup: reg `0x0202 = 0x08` (clock divider), `0x02ff = 0x00`
(disable alternate I2C).

- **Write** to I2C addr A, register R, value V:
  `0x0203 = A<<1`, `0x0204 = R`, `0x0205 = V`, `0x0200 = 0x05` (start),
  poll `0x0201` until bit `0x04` set.
- **Read** from I2C addr A, register R:
  `0x0203 = (A<<1)|1`, `0x0208 = R`, `0x0200 = 0x60` (start),
  poll `0x0201` until bit `0x01` set, value read from `0x0209`.
- **Upstream bug to avoid**: the kernel driver's busy-wait never increments its
  attempt counter (infinite loop risk). Implement a bounded poll (e.g. 100 attempts
  with a short sleep between reads).

## 5. TW9910 video decoder (I2C address 0x44)

From `gvusb2-v4l2.c` (+ in-tree tw9910 subdev driver for standard/stream ops):

- Input select, reg `0x02`: composite = `0x00`, S-Video = `0x14`
  (applied as `(reg & 0xc3) | val`).
- Crop registers written at stream start:
  `0x07 = old & 0x0f`, `0x08 = 0x13`, `0x09 = 0xf4`, `0x0a = 0x12`, `0x0b = 0xd2`.
  *(2026-12-03)* **NTSC only.** Required for a real NTSC source (without it the
  bridge sends one status packet, then empty packets); applying it to PAL breaks PAL.
  Write it only after the decoder has locked plus a ~700 ms settle: writing crop
  values before lock kills chroma or the window.
- Procamp:
  brightness `0x10` = `(val+0x80)&0xff`; contrast `0x11`; sharpness `0x12` =
  `(val&0x0f)|0x50`; saturation `0x13` and `0x14`; hue `0x15` = `(val+0x80)&0xff`.
- *(2026-12-08, measured)* **Contrast 0x11 is luma gain × 100: `0x64` = unity.** The
  2019 driver's `0x80` (gain 1.28) on PAL 75 % SMPTE bars from a DeckLink: grey 221.8
  (ref 180), 100 % white clipped at 254 (ref 235). With `0x64`: grey 176.8, white 231.6,
  black 15.5, every bar within 4 codes, chroma unchanged. Saturation `0x80` is unity
  (U/V within 3 codes of reference). libgvusb2 now uses `0x64`; the native Linux driver
  still writes `0x80`.
- *(2026-12-08, measured)* **Right edge**: with the bridge H window below (start `0x0004`,
  end `0x05a4`) columns 718–719 read U = 255, V = 0 on PAL bars — likely the start of
  the BT.656 EAV (FF 00 00 XY) caught by a window that ends a few bytes late. Columns
  0–3 are the analog picture edge (Y 31, 133, then full level). Not fixed yet.
- Custom bridge crop controls (V4L2 driver): vertical start → bridge
  `0x0112=v, 0x0113=0, 0x0116=v+0xf0, 0x0117=0`; horizontal start → bridge
  `0x0110=v, 0x0111=0, 0x0114=v+0xa0, 0x0115=0x05`.
- *(2026-12-03)* **Bridge vertical window = delivered lines per field.**
  `0x0112/0x0113` is the V start (2), `0x0116/0x0117` the V end. The 2019 driver's
  fixed end `0x00f2` (240 lines) is why PAL delivered only 480 of 576 lines. PAL needs
  end `0x0121` (the mainline stk1160 PAL value); NTSC keeps `0x00f2`. **`0x0121` is a
  hard ceiling:** any end of `0x0122` or more (including 2 + 288) makes the bridge send
  no video at all. With `0x0121` a locked PAL source delivers exactly 287 lines per
  field (measured 2026-12-03; rows 574–575 of the frame stay empty).
- Status, reg `0x01` (STATUS1) — bit layout verified live 2026-12-02 (`0x69` on
  a locked PAL source, bit4 toggling):
  bit7 VDLOSS (no video) · bit6 HLOCK · bit5 SLOCK (subcarrier) · bit4 FIELD ·
  bit3 VLOCK · bit1 MONO · bit0 DET50 (50 Hz source). Note bit0 is **not**
  HLOCK (an earlier assumption in our code; see dev notes).
- Standards: NTSC-M (720x480) and PAL-B (720x576) both supported by the driver;
  official I-O DATA spec lists NTSC only — PAL works in practice
  (AmaRecTV/aaproductions PAL users). **[verify on HW]** for this unit.

## 6. Video streaming

- Stream control (bridge): reg `0x0100 = 0xb3` start, `0x0100 = 0x33` stop;
  `0x0103 = 0x00` (no VBI).
- Endpoint: isoc IN `0x82`, video altsetting (5), wMaxPacketSize `0x1400` =
  1024 bytes x 3 transactions/microframe = **3072 bytes per (micro)frame**
  (high-bandwidth isochronous). The driver selects the altsetting by scanning for
  the isoc-IN `0x82` endpoint with exactly this wMaxPacketSize.
- URB geometry (`gvusb2.h` + `gvusb2-vid.c`): **4 URBs** in flight, each with
  **256 iso packets** of 3072 bytes, interval 1, ISO_ASAP, resubmitted from the
  completion handler. *(2026-12-03)* That geometry fails on SWIOTLB hosts (next
  item); the native driver and libgvusb2 both use **16 x 64 packets** (192 KB per URB).
- **usbfs/SWIOTLB host constraint (VERIFIED 2026-11-03)**: on hosts whose USB
  DMA is bounced through SWIOTLB (this bring-up host: xhci 0000:07:00.0), a
  single usbfs iso URB cannot exceed the 256 KB contiguous mapping limit —
  the kernel driver's 768 KB (4x256) URBs fail submission ("swiotlb buffer
  is full", `usb_submit_urb -11`), which is also why the 2026-11-02 kernel
  oracle captured 0 bytes. Userspace default therefore: 16 transfers x 64
  packets (192 KB/URB, same 3 MB in flight); tunable via GVUSB2_TRANSFERS /
  GVUSB2_ISO_PACKETS.
- Packet framing (from `gvusb2_vid_process_data`):
  - If `data[0] & 0x80` → **status packet**:
    - `data[0] & 0x40` set → odd field → **frame complete**;
    - else → even field → write pointer moves to byte offset `width*2`
      (second field interleave starts after line 0).
  - Else → **data packet**: `data[1]` = rolling counter (mod 64) for
    drop/desync detection; **4-byte header**; payload = `data[4 .. len)` —
    continuous YUYV scanline bytes (line-based, no per-packet alignment).
- Frame format: **UYVY** 4:2:2, two woven fields per frame:
  NTSC `720*480*2` bytes @ 30000/1001 = 29.97 fps (59.94 fields/s, "59.94i");
  PAL `720*576*2` bytes @ 25 fps (50 fields/s, "50i"). Kernel driver reports
  `V4L2_FIELD_INTERLACED`. *(2026-12-03)* The first field in time fills the
  even (top) rows for **both** standards, so the correct field value is
  `V4L2_FIELD_INTERLACED_TB` (plain `INTERLACED` tells apps NTSC is bottom-first).
  Byte order: UYVY, verified on live colour bars
  2026-11-03 (the Isaac-Lozano label is right). An earlier "YUYV" verdict
  came from free-run data with dead chroma and was wrong.
- Bandwidth: ~21 MB/s payload — nearly the whole practical hi-speed isochronous
  budget; device must be on a (root) hi-speed port, not a shared hub.

## 7. Audio streaming

From `gvusb2-snd.c` + `gvusb2-core.c` + Rust RFC:

- Endpoint: isoc IN `0x84`, audio interface altsetting 1, max packet **256 bytes**,
  same 4-URB x 256-packet geometry, interval 1. *(2026-12-03, verified)* The
  endpoint's bInterval is 4, i.e. one packet per **1 ms** (8 microframes) carrying
  **192 bytes**. The native driver uses 8 URBs x 8 packets (8 ms per URB). Verified:
  20 s capture = 20.03 s wall clock, 0 errors, also with video running.
- Payload: **raw S16LE, 48 kHz, 2 channels** (no headers — kernel feeds it straight
  into ALSA; 192 B/ms actual vs 256 B/ms capacity).
- ADC init (`gvusb2_snd_reset_adc`): reg `0x0002` mask `0x30` val `0x30`,
  reg `0x0000` mask `0x30` val `0x10` (GPIO), `0x0500 = 0x00` (disable AC97),
  `0x050c = 0x01` (enable I2S).
- *(2026-12-08, Windows, measured)* **A byte stream, not whole frames per packet**:
  5032 packets in 5 s were mostly 192 B but also 190 / 194 / 128 / 126 / 226 B;
  concatenated unchanged they give a clean 1 kHz tone. Never trim or realign a packet.
- *(2026-12-08, measured)* **The ADC clock is the stick's own**, not locked to the video
  decoder: against a DeckLink reference this unit sampled ≈ 22 ppm slow (≈ 47 998.9 Hz),
  so audio timestamped by sample count drifts against video timestamped by frame count
  (≈ 80 ms per hour). Details: [../WINDOWS-DRIVER.md](../WINDOWS-DRIVER.md) §7.
- *(2026-12-08, measured)* Level: a −12 dBFS 1 kHz sine from a DeckLink analog out
  reads −17.1 dBFS peak (≈ 5 dB lower through that analog chain).

## 8. Userspace implementation checklist derived from the above

1. `libusb_open` on `04bb:0532`; detach/unbind any kernel driver claiming it.
2. Claim video interface (0); `libusb_set_interface_alt_setting(iface, 5)` — or
   the scanned altsetting carrying isoc-IN `0x82` @ `0x1400`.
3. Run STK1150 init sequence (§3), I2C setup (§4), TW9910 input/standard/procamp (§5).
4. Start: bridge `0x0100=0xb3`; submit 4 isoc transfers (3072 x N packets each)
   on `0x82`; parse framing (§6); assemble YUYV frames.
5. Stop: `0x0100=0x33`, cancel transfers, release interface.
6. Optional audio: claim audio interface (2), altsetting 1, ADC init (§7), isoc on
   `0x84`, raw S16LE 48k stereo.

Verified on hardware (2026-11-03, free-run capture):

- Descriptor map: interface 0 alt 5 (ep 0x82, 0x1400), interface 2 alt 1
  (ep 0x84, 256 B) — exact match
- Free-run (no input signal): the device still streams complete frames
  at exactly 25 fps (PAL setting) — 500/500 frames over 20 s with zero
  desyncs / overflows / iso errors. Content is a synthetic pattern:
  uniform mid-gray (Y=128) luma, chroma stuck near 0 (no colour burst),
  and only ~480 of the 576 PAL lines delivered (frame tail stays zero;
  (480/576) x 128 = 106.67 = measured mean). The earlier "no signal =
  no frames" theory was wrong — the 0-byte kernel oracle was the
  SWIOTLB URB failure.

Open hardware questions (need a real signal source). *(2026-12-03)* Mostly
answered: PAL geometry is set by the bridge V window (§5), NTSC timing is verified on
a real source, field order is top-first; a locked PAL source gives 287 lines per field; open: long-capture stability on
the native driver.

- PAL geometry with a real signal: the kernel driver's fixed
  stream-start crop override (VDELAY 0x13, VACTIVE 0xf4 = 244 lines per
  field, ~488/frame) may truncate real PAL (576) — compare against the
  source and make the crop standard-dependent if needed (mainline
  tw9910 s_std uses vact 240/288)
- Real-signal chroma levels and interlace field order
- NTSC timing (30000/1001) with a real NTSC source
- Long-capture stability (the 20 s soak was error-free)
