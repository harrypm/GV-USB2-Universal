# GV-USB2 on Windows — how the driver works

Written 2026-12-08 alongside the first working build (branch `windows-port`). Install
and use: [INSTALL-WINDOWS.md](INSTALL-WINDOWS.md). Device protocol:
[hardware/usb-protocol-notes.md](hardware/usb-protocol-notes.md).

## 1. Shape

```
 DirectShow application (ffmpeg -f dshow / Vrecord / OBS ...)
   |  "GV-USB2" (inputs Composite / S-Video)      "GV-USB2 Audio"
   v
 gvusb2-dshow.dll  (src/windows/dshow, in-process COM server, no base classes)
   |  one process-wide Session per open stick (session.cpp)
   v
 libgvusb2         (src/libgvusb2, C11, the same core the Linux tools use)
   v
 libusb 1.0.30 + patch (static)  ->  libusbK.sys (Interface 0)  +  WinUSB / libusbK (Interface 2)
```

No kernel code of our own: the two USB drivers are Microsoft's (WinUSB) and the signed
libusbK driver, bound once per stick with Zadig. Everything else runs inside the
application that captures, while it captures.

Why not softcam (PLAN.md Phase 3): softcam is a virtual camera fed by a separate host
process, RGB24 only, video only. An archival capture needs the stick's own UYVY 4:2:2
untouched and a PCM audio track, so the DLL is a real capture source filter pair.

## 2. USB drivers — why libusbK on Interface 0

`descdump` (libusb, no open needed), 2026-12-08:

| Interface | Alt | Endpoints |
|---|---|---|
| 0 | 0 | 0x81 **interrupt, wMaxPacketSize 0**; 0x82 isoc 0 |
| 0 | 1–5 | 0x81 interrupt 2 B; 0x82 isoc 768 / 1020 / 1024 / 2x1024 / 3x1024 |
| 1 | 0 | none |
| 2 | 0 | 0x84 isoc 0 |
| 2 | 1 | 0x84 isoc 256, bInterval 4 (1 ms) |

A zero-size *isochronous* endpoint in a default setting is normal; a zero-size
*interrupt* endpoint is not valid USB. WinUSB opens the default setting's pipes when it
starts and fails: Device Manager code 10, problem status 0xC000000D
(STATUS_INVALID_PARAMETER), Kernel-PnP event 411. Linux and libusbK tolerate it, so
Interface 0 uses libusbK. Interface 2 has only the (valid) zero-size isochronous endpoint
and starts under WinUSB.

## 3. The libusb patch

`packaging/windows/libusb-1.0.30-composite-subapi.patch`, built by
`scripts/windows/build-libusb.sh`.

libusb's Windows backend opens a composite device by calling `winusbx_open()` once per
WinUSB-like driver in use (libusbK, WinUSB, libusb0). Each call opened *every*
WinUSB-like interface, whatever its driver. With libusbK on Interface 0 and WinUSB on
Interface 2 the WinUSB interface is opened twice; WinUSB allows one handle, so the
second open fails `ERROR_ACCESS_DENIED` and `libusb_open` returns
`LIBUSB_ERROR_ACCESS` — the stick looked "in use" with nothing else running (libusb
debug log: `could not open device ... (interface 2): [5] Access is denied.`). The patch
makes each pass open and close only its own driver's interfaces. Present in 1.0.30 and in
master as of 2026-12-08; worth sending upstream.

## 4. libgvusb2 changes for Windows (also used by the Linux userspace tools)

- Explicit enumerate + open, so a plugged-in stick without a usable driver
  (`libusb_open` → NOT_FOUND on Windows) reports `GVUSB2_ERR_NO_DRIVER` with the Zadig
  step, not "not found".
- **Altsetting per stream**: altsetting 0 then the video altsetting at stream start,
  altsetting 0 at stop (as the native Linux driver does). Starting on an endpoint a
  previous stream left at altsetting 5 gave 0.5–1.3 s of transfers failing
  `ERROR_INVALID_PARAMETER` (141..18 988 per start) and a packet desync; with the reset:
  0 errors, 0 desyncs, also right after a capture process was killed.
- Whole frames only (the native driver's rule): start at a frame-end marker, deliver
  only with both fields, `stats.partial`, resync safety net after 8 status packets.
- Frame sequence numbers (`gvusb2_start_streaming_ex`, `gvusb2_frame.seq`): one per frame
  period the device completed, including frames the consumer did not take.
- Time stamps (`gvusb2_frame.t_ns`, `gvusb2_audio_chunk.t_ns`, 2026-12-25): when the
  frame's or the chunk's end was on the bus, from the transfer's completion time and the
  place in the transfer; independent of when the callback runs. The audio lock runs on
  them, and the DirectShow pins place their first sample with them (2026-12-27, see 7);
  after that the sample times stay seq x frame period and sample count.
- Audio (`audio.c`): interface 2, altsetting with 0x84, ADC init, 8 × 8 iso transfers
  (16 were tried 2026-12-27: no gain; the stick swapped left and right with them, and
  later with 8 too, a state it keeps until unplugged, see
  [AV-LOCK.md](AV-LOCK.md#27-december-where-the-audio-went)), ~1 s ring, delivery
  thread. **The stream stops on the bus when no
  transfer is queued** (the event thread held up for longer than the 64 ms in
  flight), and that audio is gone with no packet flagged; transfers queued after a stop,
  and the whole first round of a stream, start 5.3 ms apart with a short first packet
  (libusb's fallback when WinUSB cannot continue the stream). So the first round is not
  used, and a stop is found from the callback times and filled with silence
  (`audgap.c`; stats `holes`, `hole_frames`). Measured 2026-12-27, see 7 and
  [AV-LOCK.md](AV-LOCK.md#27-december-where-the-audio-went). **The audio is a byte stream**: packets are mostly 192 B
  but also 190 / 194 / 126 / 128 / 226 (measured); samples straddle packets, so packets
  are never trimmed. A lost packet becomes 1 ms of silence (the sample count stays a
  clock); an overrun drops whole frames only.
- One libusb event thread shared by video and audio (refcounted), stop = cancel + wait
  for the transfers to retire.
- `gvusb2_check_stream()` reports "every transfer died" only once a stream's transfers
  were submitted (`video_running` / `audio_running`), and covers audio too. Before, a
  check during the video start (≈ 0.9 s lock wait with `streaming` already set and no
  transfers yet) read as dead: the filter's monitor ended a capture that way
  (2026-12-08, found by the post-install check; fixed, 3 × 6 s captures clean).
- Decoder analog power is switched on before the lock wait and before standard
  detection (STATUS1 is frozen while powered down — the Linux "+3.3 s start" finding).
- **Settle after the last decoder change, not after every start** (2026-12-09): stream
  start used to sleep 700 ms after the lock wait every time ("standard-detect settle",
  2026-11-03: streaming right after setup killed chroma / gave NTSC geometry). The
  context now records the decoder's last configuration change (`decoder_cfg_ms`: setup,
  `gvusb2_set_standard`, `gvusb2_set_input`, power-up from power-down) and settles only
  the rest of 700 ms after it when the decoder is locked at the first read. A capture
  process opens, detects and starts ~1 s later, so its start drops from ≈ 930 ms to
  140–280 ms; a start right after a standard switch or a power-up still waits the full
  700 ms (measured 828–954 ms), and so does a start that had to wait for lock.
  Checked on bars, old vs new driver, PAL and NTSC, the first capture after each change
  and the one after it: SATAVG / YAVG of the first frames equal to the steady values
  (new: within 0.3 in all 8 captures). The old driver's first NTSC frame after a change
  was off once in 2 rounds (SAT 52.2 vs 53.6, 1 desync) — not new.
- Time-based waits, and no sub-millisecond sleeps on Windows (`Sleep(1)` can last
  15.6 ms).
- **Contrast default 0x64** (was 0x80, see §9).
- **Level calibration** (2026-12-09, `dev-notes/levels/`): per standard, the TW9910
  registers that give Rec. 601 levels from a reference analog source (Intensity Pro 4K):
  PAL brightness +1, contrast 101, SAT_U 126, SAT_V 124; NTSC CNTRL1 0xdc (`SET7`,
  7.5 IRE setup removed), brightness +1, contrast 108, SAT_U 137, SAT_V 134. Before it,
  0x00 / 0x64 / 0x80 read PAL 1-3 % off and NTSC with its setup in the picture (black at
  code 34, gain 0.925, chroma -5 %). After: black 16 / white 235 within 0.5 code on both,
  bars within ~1 code of luma and 1-2 of chroma. The procamp setters keep the
  application's value (`pa_bright` ...) and write it as a trim around the current
  standard's calibration; `gvusb2_setup` and `gvusb2_set_standard` (also the live
  PAL/NTSC switch) apply it, so 128 / 100 / 128 means calibrated for either standard.
  `gvusb2-capture --tw REG=VAL` writes a raw decoder register for such measurements.

## 5. The DirectShow filters (src/windows/dshow)

- `CaptureFilter` (IBaseFilter, IAMFilterMiscFlags = source, IPersistPropertyBag) with one
  `CapturePin` (IPin, IAMStreamConfig, IKsPropertySet → PIN_CATEGORY_CAPTURE). Written
  against the raw interfaces, following ffmpeg's dshow contract
  (`libavdevice/dshow*.c`, ffmpeg 9.0.1).
- **One video device with two inputs** (2026-12-09), as on Linux (V4L2 inputs
  Composite / S-Video): "GV-USB2", plus "GV-USB2 Audio". Before, each input was a
  device of its own ("GV-USB2 Composite", "GV-USB2 S-Video", one CLSID registered twice
  with `GVUSB2Input` in the property bag); registering this build deletes the S-Video
  instance and renames the Composite one (same instance key, so a moniker saved by an
  application still resolves). The input is a setting (§ Controls below).
- Video caps (8): 720x576 @ 25 and 720x480 @ 29.97, UYVY and YUY2, each as
  VIDEOINFOHEADER2 (interlaced, field 1 first, 4:3, colour info: limited range, BT.601
  matrix, PAL / SMPTE-C primaries, BT.709 transfer, MPEG-2 chroma siting) and as
  VIDEOINFOHEADER. NTSC frame interval range 333666–333667: ffmpeg turns
  `-framerate 30000/1001` into 333666 (integer division), "29.97" into 333667.
- **Cap order follows the input** (2026-12-08): `GetStreamCaps` returns each PAL/NTSC
  pair with the detected standard first. ffmpeg given a pixel format but no size
  (Vrecord: format uyvy422, size Auto) skips `GetFormat` and takes the *first*
  matching cap; with a fixed order that was always PAL, so an NTSC source opened as PAL
  and the standard monitor ended it at once (seen in harrypm's session at 22:42 and
  23:52: `SetFormat: PAL` with no detection before it).
- Default format (`GetFormat`, used when the application chooses nothing): the standard
  detected on the input (lock wait ≤ 1.5 s), remembered in
  `HKCU\Software\GV-USB2-Universal\LastStandard`. `EnumMediaTypes` never touches the
  stick: `ffmpeg -list_devices` enumerates every device's media types. (`-list_options`
  does open the device: ffmpeg 9 connects the pin to list crossbar options.)
- Streaming starts at Pause (open, set up, start video or audio), samples are delivered
  only while Running, everything stops at Stop. The allocator is the receiver's or
  quartz's CLSID_MemoryAllocator (ffmpeg has none).
- Timestamps: video = clock at the first frame − one frame period, then exactly
  seq × frame period (constant frame rate; a jump in seq is a real loss). Audio = clock at
  the first chunk − its duration, then sample position / 48000. 10 ms audio samples.
- A video and an audio filter in one process share one `Session` (WinUSB/libusbK give
  one process the device); opening and closing are serialised.
- Log: `%LOCALAPPDATA%\GV-USB2-Universal\gvusb2-dshow.log` (rotated at 2 MB).
- Registration: HKCU (no admin) or HKLM (elevated), with FilterData from quartz's
  IAMFilterData. Per-user registration is enumerated by the system device enumerator
  (verified with ffmpeg). The locally declared IAMFilterData must have external linkage:
  in an anonymous namespace GCC -O3 devirtualised the call to `__cxa_pure_virtual` and
  regsvr32 crashed.

### Controls and signal status (2026-12-09)

The video filter exposes **IAMCrossbar**, **IAMVideoProcAmp** and
**IAMAnalogVideoDecoder**, so a
control panel (Vrecord's UVC "Device controls", AMCap, OBS's "Configure Video") can
set the picture and read the signal while another process captures. The panel process
**never opens the stick**: binding the filter only creates the COM object.

| Property | Range | Default | TW9910 register |
|---|---|---|---|
| Brightness | −128 … 127 | 0 | 0x10 BRIGHT, signed byte (`gvusb2_set_brightness(v + 128)`) |
| Contrast | 0 … 255 | 100 | 0x11 CONTRAST (100 = unity gain; 128 clips white) |
| Hue | −128 … 127 | 0 | 0x15 HUE, signed byte (`gvusb2_set_hue(v + 128)`) |
| Saturation | 0 … 255 | 128 | 0x13 SAT_U and 0x14 SAT_V |
| Sharpness | 0 … 15 | 0 | 0x12 SHARPNESS low 4 bits (high bits 0x50 kept) |

- **Input** (IAMCrossbar on the capture filter itself): input pins 0 Composite
  (`PhysConn_Video_Composite`), 1 S-Video (`PhysConn_Video_SVideo`), output pin 0 the
  decoder (`PhysConn_Video_VideoDecoder`). `Route(0, n)` saves
  `HKCU\Software\GV-USB2-Universal` value `Input` (0 / 1); every open uses it, and a
  running capture switches within 200 ms (500 ms before 2026-12-09): libgvusb2's `gvusb2_set_input()` now works
  while streaming, as the kernel driver's `VIDIOC_S_INPUT` does (only the TW9910 INFORM
  mux bits change; the raster stays). ffmpeg's `-crossbar_video_input_pin_number` looks
  for a separate crossbar filter *upstream* of the device and does not find this one:
  with plain ffmpeg the last chosen input applies.
- Measured (no source on either input): capture opened on S-Video (saved), Composite
  chosen from a second process (Vrecord CLI) at 8 s → "input switched to Composite
  while capturing" 0.22 s later; 302 frames delivered, 0 gaps, frame times constant;
  the assembler counted 1 desync and 2 overflows at the switch (the decoder relocks).
  Picture from a real source on each input: not tested yet.
- Manual only (`VideoProcAmp_Flags_Auto` is refused). Values are saved per user in
  `HKCU\Software\GV-USB2-Universal\Controls` (DWORDs named as above) and apply to every
  application: at open, and while capturing.
- **Live, across processes**: each streaming pin's monitor (every 200 ms since
  2026-12-09, was 500 ms) reads the saved values and writes the ones that changed. A `Set`
  in the capturing process applies at once.
- **Status**: the monitor publishes `HKCU\Software\GV-USB2-Universal\Status\Signal`
  (REG_BINARY: tick, pid, streaming, standard, present, locked, 50 Hz, STATUS1) on every
  poll and once more at stop. A status older than 3 s counts as unknown. A capture its
  application killed (Vrecord stops a preview that way) never publishes its stop:
  readers treat "streaming" from a process that is gone as not streaming (2026-12-09;
  before, for 3 s, `put_TVFormat` refused and Vrecord compared the source with the
  killed capture's standard and restarted a preview that was opening correctly).
- `get_TVFormat`: the standard a capture is running in (this or another process); when
  none runs, the one the next open starts in (`LastStandard`: last detection, the
  monitor's follow, `put_TVFormat`). Before 2026-12-09 an ended capture's standard was
  reported for 3 s, so after the filter ended a stream for a PAL/NTSC change an
  application saw the old standard and switched a second time.
  `get_HorizontalLocked` → locked / not locked, or `ERROR_NOT_READY` when no capture
  has reported for 3 s. `get_NumberOfLines` → 525 / 625 with `S_OK` only while locked
  (the source's rate), else `S_FALSE` and the standard's.
- **Standard**: `get_AvailableTVFormats` = NTSC_M | PAL_B. `get_TVFormat` = the capturing
  standard, else the last published one, else `LastStandard`. `put_TVFormat` stores
  `LastStandard` (the next open without a chosen mode uses it when no signal is
  detected) and publishes it; it returns `VFW_E_NOT_STOPPED` when this filter or another
  process captures in the other standard.
- Measured (no source connected, NTSC free-run black Y 15.0): brightness +60 → Y 75.0;
  set to −10 from a second process (Vrecord CLI) mid-capture → driver log
  "control Brightness = -10" 0.26 s after the CLI returned, next frame Y 4.7, one mixed
  frame between. Contrast / saturation / hue on a real picture: not measured yet.

## 6. Field order and aspect

Measured with ffmpeg `idet` on moving 50p / 59.94p content interlaced by the source:
**top field first for both standards** (PAL 524/524 frames, NTSC 629/629, the NTSC
source being 486-line bottom-field-first). Vrecord: scan "Interlaced (top field
first)". ffmpeg's dshow input ignores the interlace flags of VIDEOINFOHEADER2, so the
field order comes from the application (vrecord's `setparams`).

## 7. A/V timing, offset and drift

### How the filters timestamp

All times are DirectShow stream times (100 ns units) on the graph's reference clock,
relative to the graph start `tStart` that ffmpeg adds back.

- **Video**: at the first frame, `anchor = now − age − one frame period`, where `age` is
  how long ago the frame's end was on the bus (from its `t_ns`); every frame
  then gets `t0 = anchor + (seq − seq0) × period`, `t1 = t0 + period`, with the period kept
  exact as a rational (PAL 1/25 s, NTSC 1001/30000 s; integer maths, no accumulated
  rounding). `seq` is libgvusb2's frame counter: it counts every frame period the device
  completed, so a frame the consumer did not take leaves a gap of exactly one period and
  nothing else moves. Result: constant frame rate in the file (MediaInfo "Constant").
- **Audio**: at the first 10 ms chunk, `anchor = now − age − 10 ms`, `age` from the
  chunk's `t_ns`; every chunk then gets
  `t0 = anchor + (pos − pos0) / 48000`. `pos` is the sample position since audio start;
  a lost USB packet is replaced by 1 ms of silence, so `pos` stays a clock.
- Both anchors come from the same graph clock and from where the data was on the bus.
  A sample that would start before the stream's time zero is not delivered (counted as
  `before_start` in the log) instead of moving the anchor. After the start, **video time
  follows the source's frame clock and audio time follows the stick's audio sample
  clock**.
- **Until 2026-12-27 the anchors were `now − one frame period` and `now − 10 ms` at the
  moment the sample reached the pin.** That moved the two against each other from one
  capture start to the next: measured 2026-12-26 over 20 starts, audio about 16 ms early
  when the video started at once, about 18 ms late when the stick had to lock first
  (700 ms), single starts 7 ms either side
  ([dev-notes/av-lock](../dev-notes/av-lock/README.md)).
- **Measured 2026-12-27.** The bus-time anchoring alone still gave two groups (-32 to
  -27 ms on a quick start, 0 to +1 ms on a slow one): the audio pin had anchored in the
  first round of audio transfers, which lacks 38 ms (see 3). With that round not used
  as well: **-0.8 to +1.3 ms** over 30 starts (11 with 8 audio transfers, 19 with 16), PAL and
  NTSC, quick and slow, no frame missing. The cost: on a quick start the audio in the
  file begins up to 38 ms after the picture. The 8 December figures below are from
  before both changes.

### Why there is drift

The GV-USB2's audio ADC is clocked by the stick, not locked to the video decoder (which
follows the source's sync). Nothing in the hardware relates the two, so any difference
between the source's real frame rate and the ADC's real sample rate shows up as a slowly
growing A/V offset when both are timestamped by their own counts. A DeckLink, by
contrast, embeds audio locked to video. This is device behaviour, not a Windows-driver
artefact; the Linux driver's timestamps follow other rules (V4L2 arrival time, ALSA) and
have not been measured.

### Measured (PAL, 2026-12-08)

Reference: DeckLink Intensity Pro 4K analog out, white box + 40 ms 1 kHz beep every
2 s, frame-aligned (PAL frames are exactly 40 ms, so beep and flash coincide in the
source). Capture through the DirectShow filters with ffmpeg; flash = first frame whose
box luma > 128, beep = `silencedetect` end.

| Event (s) | 1.72 | 3.72 | 5.72 | 7.72 | 9.72 | 11.72 | 13.72 | 15.72 | 17.72 | 19.72 |
|---|---|---|---|---|---|---|---|---|---|---|
| audio − video (ms) | +14.1 | +14.1 | +14.0 | +14.0 | +13.9 | +13.9 | +13.8 | +13.8 | +13.7 | +13.7 |

- **Constant offset**: audio about **+14 ms after video** at the start. The split between
  the DeckLink's own analog A/V alignment and the capture path is not known (no
  independent reference). Inside EBU R37 (audio no more than 40 ms early, 60 ms late).
- **Drift**: −0.4 ms over 18 s. The beep timestamps advanced 17.9996 s for 18.0000 s of
  source time: this stick's ADC runs **≈ 22 ppm slow against the DeckLink clock**
  (≈ 47 998.9 Hz). Audio therefore moves toward **leading** the video:

  | Capture length | 10 min | 30 min | 1 h | 2 h | 3 h | 4 h |
  |---|---|---|---|---|---|---|
  | drift (ms) | −13 | −40 | −80 | −160 | −240 | −320 |
  | offset (ms, from +14) | +1 | −26 | −66 | −146 | −226 | −306 |

  At this rate the offset passes the EBU 40 ms audio-lead limit after about **41 min**.
- NTSC: the same test pattern is not frame-aligned at 29.97 fps (the flash snaps to
  1001/30000 s frames, the beep does not), so its offsets form a sawtooth (+10 … +42 ms)
  and give no drift figure; not a capture fault.
- One stick, one reference, one room temperature, 20 s: the ppm value is per unit and
  will move with temperature. With a VCR the video rate itself follows the tape, so the
  drift is (ADC error − source frame-rate error), not a fixed number.
- **Measured again 2026-12-26, same stick and reference, up to 20 min:** 22.7 ppm slow
  (five runs, PAL and NTSC, −22.63 to −22.77 ppm; −81.6 ms per hour), by the beep
  against the flash and by the phase of a continuous tone, which agree. With a pattern
  that is frame-aligned at 29.97 fps, NTSC gives a figure too. The fixed offset read
  about 15 ms the other way (audio before the picture) on a quick start with that
  pattern, with the driver of 8 December as well: the two test patterns differ, and
  which is right is open. In those runs a lost USB packet was not the only way to lose
  audio: see [AV-LOCK.md](AV-LOCK.md#on-a-stick-2026-12-26).

### What to do about it

- **Measure per stick** with the flash + beep pattern over a long run (≥ 10 min) to get a
  real ppm figure; the 20 s figure above is ±~3 ppm.
- **Post-correct** a file by resampling the audio by the measured ratio, e.g. for −22 ppm:
  `-af "asetrate=47998.94,aresample=48000"` (stretches the audio to the video clock).
  `aresample=async` does **not** help here: the audio timestamps are sample counts, so
  they show no drift to correct.
- **Fix at capture (in the library, on by default on Windows since 2026-12-28; an hour
  each in PAL and NTSC held 0.18 and 0.016 ms peak to peak, see AV-LOCK.md)**:
  libgvusb2 locks the audio to the video clock, so the file's audio ends up locked to
  the video as a DeckLink's is. Setting `AudioLock` (DWORD) under
  `HKCU\Software\GV-USB2-Universal`: 0 = off, 1 or absent = resample, 2 = slip; read
  when the audio starts; the log shows the lock's state and the ratio it applies.
  Method, simulation results and what is still open: [AV-LOCK.md](AV-LOCK.md).

## 8. Known limits

- One application at a time (exclusive USB access). The devices stay listed while the
  stick is unplugged; opening then fails with "not found" in the log.
- **Standard change mid-stream** (2026-12-08): a connected DirectShow format changes
  size only if the receiver accepts it, and stock ffmpeg's dshow input does not (for
  ffmpeg-ma with `allow_format_change` see *Live switch* below). Before:
  the filter kept the old format and the picture tore (seen in Vrecord: PAL preview
  of an NTSC source, 23.19 fps, repeated bands). Now each streaming pin runs a monitor
  (every 200 ms): a *locked* source of the other line rate on 3 polls in a row
  (0.4–0.6 s; was 500 ms × 2 until 2026-12-09) → log "the source changed to …", remember
  the new standard (`LastStandard`), post **EC_ERRORABORT** to the graph; ffmpeg 9's dshow
  input ends on it (EOF → I/O error). The application restarts the capture; with no mode
  chosen (vrecord: UVC size and rate Auto) it opens in the new standard. A recording
  therefore ends at a standard change instead of recording a torn picture.
  **Switch timing, measured 2026-12-09** (Intensity playout of bars switched by script;
  times from the new playout process's start, which itself takes a few 100 ms to put the
  new signal on the wire; scripts and logs in `dev-notes/switch-timing/`):

  | | stream ended | new standard streaming / first frame |
  |---|---|---|
  | old driver, ffmpeg loop restarting at once | 1.16–1.41 s | 3.36–3.68 s (stream started) |
  | new driver, same loop | 0.95–1.07 s | 2.50–2.69 s (stream started) |
  | new driver + Vrecord preview (7 switches) | 0.91–1.18 s | 3.32–3.58 s (first frame shown) |
  | before, by hand in Vrecord (harrypm, 01:53) | — | ≈ 8.3 s, two wrong restarts |

  What is left, per switch through Vrecord (~3.4 s): playout start → signal
  ~0.3–0.5 s (test rig); relock + 3 polls ~0.5–0.7 s; ffmpeg stopping the graph after
  EC_ERRORABORT ~0.3 s; restart delay 0.15 s; restart → first frame ~1.95 s, of which
  `gvusb2_setup` ≈ 450 ms (each TW9910 register write is ≥ 5 USB control transfers),
  ffmpeg building the video + audio graph ~1.0 s, stream start ~0.2 s.
  Vrecord side (C:\Users\user\vrecord, uncommitted, scratch build): restarts a UVC
  preview that ended by itself after streaming when size + rate are Auto, after 150 ms
  (was 1 s; at most 3 restarts in 30 s of streams shorter than 3 s); on Windows with
  size + rate Auto a detected change no longer pins the size (that made the next change
  reopen in the old standard) and a preview still starting is left alone; an SD → SD
  raster change no longer relaunches the preview, and the learned raster is kept across
  runs (no relaunch at start-up); choosing GV-USB2 selects GV-USB2 Audio
  (`Uvc::pairedAudioDevice`, also pairs same-name devices and "<kind> (<video>)"
  endpoints).
- **Live switch** (2026-12-09): before ending the stream the monitor tries a DirectShow
  *dynamic format change* (`CapturePin::switchStandardLive`): it builds the media type of
  the new standard (same subtype and header kind), checks the allocator's buffers hold it
  (video buffers are now always sized for PAL, 829,440 bytes) and asks the receiver with
  `IPin::QueryAccept`. On S_OK it stops the device stream (`stopVideo`, joins the delivery
  thread), updates the connection type, starts the stream in the new standard (the TW9910
  settle applies: ~1 s in all) and attaches the new type to the first sample
  (`IMediaSample::SetMediaType`); the graph never stops and the audio pin keeps
  delivering. Anything but S_OK (stock ffmpeg answers S_FALSE) → the stream ends as above.
  ffmpeg side: vrecord's patch `Release/vendor/ffmpeg-ma/0102-dshow-allow-format-change.patch`
  (dshow option `allow_format_change`, off by default): QueryAccept takes the type, the
  sample's type sets the new size and the next packet carries it to the decoder as
  `AV_PKT_DATA_PARAM_CHANGE`; rawvideo follows and ffmpeg reconfigures its filter graph
  ("Reconfiguring filter graph because video parameters changed"). A command that scales
  to a fixed size (Vrecord's preview) runs on. Measured 2026-12-09
  (`dev-notes/switch-timing/live-switch-test.sh`, `vrecord-switch-test.sh` with the dev
  package): one 38 s ffmpeg capture through 3 switches, switch 0.97–1.09 s in the driver,
  last old frame → first new frame 1.26–1.93 s (includes the test rig's playout change
  and the 0.6 s detection), audio 37.9 s continuous, `audio pin: gaps=0`; Vrecord's
  preview: one start, 3 switches followed, 0 restarts. A receiver that answers S_OK but
  ignores the sample's media type would get frames of the other size: such a pin breaks
  the DirectShow contract (VMR/EVR and ffmpeg-ma honour it); other programs (OBS, VLC)
  not tested.
- **Unplug mid-stream**: the same monitor posts EC_ERRORABORT when libgvusb2 reports the
  device gone or every transfer dead, so the application ends instead of waiting
  forever for frames.
- The audio ADC runs on the stick's own clock, not locked to the video: measured
  ≈ 22 ppm slow against a DeckLink source; without the lock audio leads by > 40 ms
  after ~41 min. The lock (on by default) removes that. See §7.
- PAL rows 574–575 are black (bridge window ceiling, as on Linux; measured Y 16.0).
- **Right edge, columns 718–719, carry non-video data**: measured on PAL bars
  U = 255, V = 0, Y ≈ 94 (cols 708–717 are the blue bar: Y 34, U 214, V 113). 0xFF 0x00 is
  how a BT.656 EAV code starts, so the bridge's horizontal window (0x0110 start 0x0004,
  0x0114/0x0115 end 0x05a4) appears to end a few bytes late. It shows as a coloured line
  on the right edge and is illegal chroma in a limited-range file. The same registers are
  used on Linux. Next: try the window 4 bytes earlier (start / end), check both edges on
  bars. The left edge (cols 0–3: Y 31, 133, then 174) is the analog picture edge.
- The crossbar is on the capture filter, not a filter of its own: applications that
  search upstream for one (ffmpeg's crossbar options, AMCap's crossbar menu) do not see
  it; Vrecord does (it asks the filter). Input, controls and status: §5.
- 64-bit DLL only (32-bit applications need a 32-bit build).

## 9. Measurements (2026-12-08)

Source: Blackmagic Intensity Pro 4K analog outputs (composite + stereo audio) → GV-USB2
composite + line in; patterns from vrecord's ffmpeg (`smptebars`, `testsrc2`, 1 kHz).

| Test | Result |
|---|---|
| Raw capture (`gvusb2-capture`, 10 s PAL) | 232 frames, 0 drops / desyncs / overflows / iso / URB errors; WAV valid (MediaInfo + ffprobe: 10.290 s, 48 kHz 16-bit 2 ch) |
| PAL 75 % bars, contrast 0x80 (old default) | grey 221.8 (ref 180), **100 % white clipped at 254** (ref 235), black 15.4 |
| PAL 75 % bars, contrast 0x64 (new default) | grey 176.8, yellow 159.4, cyan 128.8, green 110.3, magenta 82.2, red 63.7, blue 34.2; white 231.6, black 15.5; U/V within 3 of reference |
| Audio | 1 kHz sine, −12 dBFS played → −17.1 dBFS peak / −20.2 dB RMS captured, clean (crest 3.1 dB) |
| ffmpeg dshow, explicit PAL UYVY, 20 s, FFV1 + PCM MKV | 499 frames, all 498 intervals 40.0 ms, MediaInfo "Constant 25.000 FPS", audio 20.000 s, colour tv / bt470bg / bt709 |
| ffmpeg dshow, no options (Auto) | standard detected (PAL), same results |
| Field order (idet) | PAL TFF 524/524, NTSC TFF 629/629 |
| A/V (flash + beep every 2 s, PAL) | audio +14.1 ms after video at start, drifting −0.4 ms per 18 s (≈ −22 ppm, §7) |
| NTSC (DeckLink 525i59.94) | auto-detected, 720x480 @ 29.97, 631 frames, 0 errors |
| Vrecord `--cli --scratch` preview 5 + record 20 (UVC) | PASS; FFV1 v3.4 720x576 4:2:2, 500 frames = 20.000 s, constant 25 fps, interlaced TFF, BT.601 PAL / BT.470BG / BT.709, PCM 24-bit 48 kHz 20.000 s |
| Repeated starts | 0 URB errors and 0 desyncs on clean starts; after a killed process one desync, 0 errors |

Not yet: by-hand confirmation in the Vrecord window, long captures (hours), S-Video,
a real VCR source, other PCs / USB controllers, libusbK on Interface 2.
