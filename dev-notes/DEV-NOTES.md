# GV-USB2-Universal — dev notes

Updated: 2026-12-03 (Linux native driver declared STABLE by the user; debug
register sysfs gated behind debug_regs=0. Earlier the same day: ALSA audio in the
native driver, PAL bridge V-window fix.)
Full session history: `logs/prompt-readme.md`.

## Current state (macOS) — 2026-12-10, branch `macos-port` (from `windows-port`)

- CLI on macOS 15.8.2 / Apple Silicon: `make` (Darwin: Homebrew include fix, V4L2 tools
  and kattach skipped), CMake unchanged; `gvusb2-capture` video + audio, 0 errors, PAL
  bars correct. No driver step: nothing claims 04bb:0532 on macOS.
- `src/macos`: CMIO camera extension (Swift, links libgvusb2 + static libusb), GV-USB2
  app (install / settings / preview), `gvusb2-cmio-selftest` (10/10 PASS) and
  `gvusb2-cmio-harness` (20/20 PASS). Details: docs/MACOS-DRIVER.md.
- Blocked on signing: the team used is a free Personal Team; Xcode refuses the System
  Extension capability. Installed behaviour (sandbox USB, CMIO registration, client apps)
  untested until a paid team builds it.
- gvusb2-capture `--frames N` was overshooting by up to ~6 frames (250 ms poll); now
  exact (limit enforced in the frame callback). All platforms.
- CLI audio starts ~1 s before video (lock wait); INSTALL-MACOS.md gives a trim step.
  A shared clock for both would fix it properly (all platforms).

## Current state (Windows) — 2026-12-08, branch `windows-port`, uncommitted

- Working on real hardware in automated tests (raw libgvusb2 capture, ffmpeg dshow, and
  VrecordQt6 `--cli` UVC recording; PAL + NTSC from a DeckLink analog out). Details and
  numbers: docs/WINDOWS-DRIVER.md; install: docs/INSTALL-WINDOWS.md. Not yet confirmed
  by hand in the VrecordQt6 window.
- Drivers: **libusbK on Interface 0** (WinUSB fails to start: alt 0 declares an interrupt
  endpoint with wMaxPacketSize 0 → code 10, STATUS_INVALID_PARAMETER), WinUSB on
  Interface 2 (libusbK there untested). Static libusb 1.0.30 **with our patch**
  (packaging/windows): stock libusb opens the WinUSB interface twice when a composite
  device mixes drivers → "access denied" with nothing else running.
- **Findings that apply to Linux too:**
  - TW9910 **contrast 0x80 is luma gain 1.28 and clips 100 % white** (PAL bars: grey
    221.8 vs 180, white 254). 0x64 = unity (grey 176.8, white 231.6). libgvusb2 default
    changed to 0x64; **the native driver still writes 0x80 (hw_init) and its V4L2
    contrast control defaults to 128** — change and re-test on Linux.
  - Right-edge columns 718–719 carry U=255 V=0 (looks like the start of a BT.656 EAV):
    bridge H window (0x0110 = 4, end 0x05a4) probably a few bytes late. Not fixed.
  - Audio is a byte stream (190/194-byte packets occur): never trim packets.
  - Stream start on an endpoint left at the streaming altsetting failed for ~1 s on
    Windows; libgvusb2 now does alt 0 → alt 5 per stream and alt 0 at stop (as the
    native driver).
- Open: by-hand VrecordQt6 test, long captures, S-Video, a VCR source, the right-edge
  window, IAMVideoProcAmp / crossbar, 32-bit DLL, upstreaming the libusb patch,
  committing (nothing committed yet).

## Current state (Linux)

- **STABLE (2026-12-03, user-confirmed).** The native driver (`src/linux/gvusb2.c`)
  is the supported Linux path: V4L2 video + ALSA audio in one module, used from
  OBS, ffmpeg and VrecordQt6. Not re-tested on hardware in the closing session
  (stick unplugged at the time). The evening's VDLOSS episode (decoder saw no sync
  on any pin while every register matched the locked dump) cleared outside
  software; the last suspect was a stick that needed a full USB power cycle.
- **Install (2026-12-03)**: `sudo ./scripts/setup-linux.sh` (deps for apt/dnf/zypper/
  pacman, old-module blacklist in /etc/modprobe.d/gvusb2.conf, DKMS install, Secure
  Boot MOK guidance, verify); `--check` (no root) / `--uninstall` / `--userspace`.
  `install-driver.sh` is now a wrapper (`--no-deps`). User guide: docs/INSTALL-LINUX.md.
  `--reload` = unbind + rmmod + load (PulseAudio pins the module via controlC while the
  stick is plugged in, so `modprobe -r`/refcnt checks are useless — found in the final
  inspection). Tested as root: `--reload` (unbind, rmmod, insmod, re-probe, clean dmesg).
  Tested non-root: --check/--help/error paths, capture-user detection, DKMS file-set
  build. The DKMS install path itself (dkms add/build/install, modprobe) has NOT been
  run on this host yet — the driver is still insmod-loaded (gone after reboot).
- **Final inspection (2026-12-03)**, on a locked PAL source, driver as committed in
  626d429: 40-frame capture 0 desyncs/overflows/iso/urb errors. **PAL = 287 lines per
  field** (rows 574-575 black) — closes the "288 on a locked source?" question.
  **Start-up defect FIXED same evening** (whole-frames-only rule in status_packet:
  begin at a frame-end marker, deliver only with both fields, RESYNC_MAX=8 safety net,
  new `partial=` counter in the stream-stopped line). Ten starts x 12 frames on locked
  PAL: before 5/120 incomplete frames (5 of 10 starts), after 0/120. Also OK: YUYV,
  audio alongside, unlocked input (frames still flow). NOT re-tested on NTSC (no
  source). Loaded build = this source (insmod, via `setup-linux.sh --reload`).
  **New observation**: after a capture on the unconnected S-Video input, switching
  back to Composite while idle left "no signal" for 12 s+ twice; a stream start locked
  it at once (LINUX-DRIVER.md §13). Not deterministic; suspect ACNTL1 power-down in
  hw_stream_off. Possibly related to the 2026-12-02 night VDLOSS episode — unproven. Other code-reading findings (S_INPUT/disconnect work race,
  bytesused after std change, no suspend handlers) listed in LINUX-DRIVER.md §13.
  /dev/videoN is not stable across reloads (video2 -> video0): use /dev/v4l/by-id.
  Vrecord test session log: clean streams; overflows only where the app's standard
  and the source disagreed (driver logged "source changed to ...").
- Debug sysfs (`regs` read/write, `bridge` dump) only with `debug_regs=1`
  (read-only param, default off): `sudo modprobe gvusb2 debug_regs=1`.

Older state entries below are kept as history.

- **STATE FUNCTIONING**: PAL capture pipeline runs end to end — user sees live
  colour bars at 720x576 @ 25 fps on the native V4L2 device (/dev/video2, reports
  PAL/UYVY/720x576) and via the userspace lib. Colour verified against source.
- (superseded: was "NOT production ready") (2026-12-03) The PAL "480 of 576 lines" cause was the
  bridge V window: end reg 0x0116/0x0117 fixed at 0xf2 (240 lines/field). Now PAL
  uses V end 0x0121 (mainline stk1160's PAL value) -> ~286 lines/field measured on a
  free-running (no-signal) decoder; all 576 rows carry data. 0x0121 is a HARD
  CEILING: any end >= 0x0122 (incl. 2 + 288) makes the bridge send no video at all
  (0 frames, no errors). Full 288/field on a LOCKED source still unverified.
- Native V4L2 driver `src/linux/gvusb2.c` (own code, not the reference clone):
  /dev/videoN, auto standard via 500 ms STATUS1 poll, `scripts/install-driver.sh`
  (DKMS, not installed on this host — load with insmod).
- **Audio (2026-12-03)**: same module claims interface 2 (usb_driver_claim_interface
  from the video probe) and registers ALSA card "GVUSB2" (hw:GVUSB2, PipeWire source
  "GV-USB2"). Raw S16LE 48 kHz stereo, no headers; isoc 0x84, bInterval 4 = 1 ms,
  192 B/packet; 8 URBs x 8 packets. PCM open = altsetting 1 + ADC init (0x0002|=0x30,
  0x0000 bits 0x30=0x10, 0x0500=0, 0x050c=1); close = altsetting 0. Card holds a
  v4l2_dev ref (private_free) so an open PCM survives unplug. Verified: 20 s capture
  = 20.03 s wall, 0 errors; audio+video together 0 errors; port reset mid-recording
  -> arecord "No such device", clean re-probe, no kernel warnings. Live input was a
  1 kHz tone CLIPPED at +/-32767 (LE decode confirmed: smooth edges) — source level
  vs ADC gain not yet determined.
- Field order now V4L2_FIELD_INTERLACED_TB (first field lands on even lines, both
  standards; plain INTERLACED implied bottom-first for NTSC).
- Native kernel driver (reference clone, patched): default standard PAL_B,
  mask-based resolution (any 625/50 = 720x576), stream-start crop = proven
  sequence (13/f4/12/d2 + 07&=0x0f), isoc debug counters (urbs/pkts/data/status/
  frames/ovf/bytes) with per-frame dmesg print + 100-URB heartbeat.
- Kernel iso path intermittently delivers ZERO URB completions (seen all evening
  after the 15:16 boot's userspace/kernel interleaving; cold-boot kernel capture
  streams at 480 lines). Userspace on identical device state streams perfectly.
  Root cause NOT identified — needs usbmon-level capture next.
- DEVICE WEDGE PATTERN (user session lockups): the probe's 750-register dump
  wedges the bridge control path (reads fail -110 from reg ~0x048f up) when the
  device has been iso-streaming recently. Two occurrences (22:18, 23:09).
  Recovery: physical power cycle; `gvusb2-kattach --reset` revived it once.
  RULE: kill consumers by PID, reset via kattach, THEN reload the module.
- New tools: `gvusb2-line-test` (PAL-only live register phases + lines/frame +
  PNG snapshots), `gvusb2-kattach` (hand device back to kernel driver / port
  reset, no root).
- Userspace lib: `GVUSB2_AUDIO_ALT=1` hook replicates the kernel sound driver's
  interface-2 altsetting select — A/B tested, NO effect on line delivery.
- SDT register 0x1c bit7 (0x97 in kernel sessions) is READ-ONLY status, not a
  control (write-tested).

## Cleanup pass (2026-12-02)

- libgvusb2: libusb error codes from open() are now mapped to GVUSB2_ERR_*
  (previously leaked raw negative libusb codes); stats are batched per
  transfer instead of 3 mutex round-trips per iso packet; transfers that
  fail transiently are resubmitted (previously one bad URB was retired for
  good, shrinking the in-flight pool); GVUSB2_DEBUG read once at open.
  Re-verified on hardware: PAL 25 fps, 0 desyncs/errors, identical output
  to the previous build (A/B).
- gvusb2-webcam now uses webcam-shared.h (was a ~200-line copy).
  Fixes: `-s/--pal/--ntsc` were silently ignored (mode always won);
  `--sink loopback` could not override akvcam auto-detect; spurious
  "adjusted format" warning on every akvcam start; `munmap(.., 0)` leaked
  all mappings; RGB24 conversion for akvcam was full-range math on
  limited-range video (lifted blacks, dim whites) — now BT.601 limited
  range, integer.
- gvusb2-webcam-kernel: poll() on the source instead of a 1 ms sleep loop.
- Makefile: one pattern rule for tools, auto header deps (-MMD).
  The stray tracked `gvusb2-webcam-kernel` binary was untracked.
- Disk: deleted ~2.15 GB of intermediate .yuv experiment dumps (captures/
  v2-v6, warm/deepbuf/reorder, akv_*, root loopback/nosignal dumps).
  KEPT: captures/pal_cvbs_live.yuv (colour-verified live EBU bars),
  captures/ref_kernel_pal.yuv (kernel-oracle reference), all PNG/JPG/log
  evidence.
- Hardware re-check today had a black input (Y~16): pipeline verified,
  picture not. Re-check akvcam colours on live bars (RGB range changed).

## NTSC fix + auto standard (2026-12-02, third part)

- **NTSC had never worked on the userspace path** (same on 6c18588 and every
  later build): with a real NTSC source the bridge sent one status packet then
  only empty iso packets. "NTSC complete" above was never validated against a
  real 60 Hz source. Cause: set_std's mainline crop window (VDELAY 0x12 /
  VACTIVE 0xf0 / HDELAY 0x0f / HACTIVE 0xd0). Fix: NTSC stream start writes
  the kernel's constants (CROP_HI&=0x0f, 08=13, 09=f4, 0a=12, 0b=d2) — live
  result: 29.97 fps, 60 status/s, 691200 B/frame, 100% bars correct colours.
  PAL keeps NOT applying them (that override is what broke PAL).
- **Auto standard** (default in capture + webcam): gvusb2_detect_standard()
  (lock, then STATUS1 DET50 -> PAL/NTSC; works whatever standard is set).
  Webcam follows mid-stream changes (2 polls ~1 s debounce): stop, retune,
  re-route to the matching sink (loopback: 720x480 = /dev/video5, 720x576 =
  /dev/video7), restart. Capture stops on a mid-stream change (raw dump can't
  change frame size). --pal/--ntsc/--mode disable switching (warn only).
  Mid-stream switching NOT yet hardware-tested (needs a source change).
- OBS showed no device because no sink module was loaded (v4l2loopback /
  akvcam) and gvusb2-webcam was not running — the GV-USB2 is not UVC.
- GVUSB2_DEBUG's 1536-register bridge dump hung >60 s (killed) — avoid it
  after streaming; it matches the documented wedge pattern.

## Robustness pass (2026-12-02, second part)

- **Delivery thread**: the user callback no longer runs on the libusb event
  thread. Triple buffering (deliver.c): a slow consumer costs frames (newest
  wins, `stats.cb_dropped`), never USB packets. Callback contract updated in
  gvusb2.h (don't stop streaming from inside it).
- **Unplug detection**: `gvusb2_check_stream()` -> GVUSB2_ERR_DISCONNECTED (new
  code) / GVUSB2_ERR_USB when all transfers died. capture/webcam poll it and
  exit 1. HW-tested via `gvusb2-kattach --reset` mid-capture: detected in
  ~250 ms, device fine afterwards.
- **Signal status**: `gvusb2_get_signal()` (present/locked/is_50hz from
  STATUS1). Tools warn on no signal / unlocked / PAL-vs-NTSC mismatch and show
  `signal=` in stats lines. I2C transactions now serialised (i2c_lock) so
  polling is safe alongside control writes.
- **Exact rates**: `gvusb2_get_format()` now fills a `gvusb2_format`:
  NTSC 30000/1001 = 29.97 fps "59.94i", PAL 25/1 "50i" (was integer 30/25).
- **Tests**: `make check` — tests/test-assembler.c (weave, split lines,
  overflow, desync, short packets, worker drop/no-alias) and
  tests/test-webcam-shared.c (BT.601 RGB, 640 scaling, VBI black tail).
  Mutation-checked; clean under ASan/UBSan and TSan; live TSan capture clean.
- Makefile: `override CFLAGS +=` so `make CFLAGS=...` keeps include paths.
- Known (pre-existing, same on old build): capturing a PAL source with
  `--ntsc` yields 0 frames; the tools now warn about the mismatch up front.

## Verified findings (hard data)

- Wire format is **UYVY** (chroma at even byte offsets, luma at odd). Kernel driver's
  label was right; earlier "YUYV" verdict (from dead-chroma free-run data) was wrong —
  with live chroma the variance test flips. All tools now default UYVY.
- Chroma death root cause: register *timing*. The kernel streams seconds after probe;
  by then the TW9910 has locked and clamps the crop constants
  itself (13->12, f4->f0, 12->0a, d2->d0). Writing crop regs pre-lock either sticks
  unclamped (480-line NTSC-geometry delivery) or breaks the window entirely (0 frames
  when writing the clamped values directly). Fix in our port: lock poll + 700 ms
  settle before streaming. (Correction 2026-12-02: the poll tested STATUS1 bit0,
  which is DET50, not HLOCK — so on PAL the 700 ms settle alone did the work. It
  now waits for real HLOCK+VLOCK; PAL output A/B-identical.)
- TW9910 STATUS1 (0x01), verified live: bit7 VDLOSS, bit6 HLOCK, bit5 SLOCK,
  bit4 FIELD, bit3 VLOCK, bit1 MONO, bit0 DET50. 0x69 = locked PAL source.
- Mux0 = composite (only live input; scan verified). Input select INFORM (0x02) mask 0x3c.
- Bridge reg 0x0103 (VBI) has no effect on delivered line count (swept 0x00-0x80).
- Audio-ADC init (GPIO 0x30 + I2S enable) is NOT the line-count or chroma cause
  (kernel oracle runs without it — its ALSA bind fails -16 — and still gets 576 lines).
- Host constraint: SWIOTLB caps single usbfs URB DMA mapping at 256 KB → default
  16 transfers x 64 iso packets (192 KB/URB). Upstream kernel 4x256 (768 KB) URBs
  fail submission on this host ("swiotlb buffer is full").

## Known issues / gotchas

- (2026-12-02) The NTSC "complete" claim was wrong until the NTSC crop fix
  above; NTSC 720x480 is now verified on a real source.
- (RESOLVED 2026-12-03 — see Current state: bridge V end 0xf2 -> 0x0121. The
  "unreadable harvest window" below was simply reg 0x0116/0x0117.)
  **480 of 576 PAL lines delivered** in our pipeline (240/field); kernel delivers 576
  (288/field, VBI-inclusive). INVESTIGATED TO EXHAUSTION 2026-11-03: crop override
  removal, kernel-clamped values, settle time, SDT sweep, bridge 0x0103 sweep,
  audio-init removal, warm-chip, init reorder, 8.3 MB in-flight buffering — all
  eliminated. Full TW9910 + bridge register dumps are IDENTICAL between sessions;
  wire rate differs (17.3 vs 20.7 MB/s) — the device itself truncates per-field
  lines based on an UNREADABLE/write-only harvest-window state. The kernel's extra
  rows contain VBI-ish near-black lines -> the missing 96 lines belong to the VBI
  pin-mode family (user: 720x608 PAL / 720x512 NTSC) — queued with the post-audio
  VBI work. Interim: PAL stays 576 with broadcast-black tail; NTSC (480) complete.
- v4l2loopback 5.15.216 + exclusive_caps=1 wedges (advertises neither capture nor
  output caps) on abnormal session ends. Fixed by module reload; exclusive_caps now
  dropped from all scripts. Teardown discipline: consumers close BEFORE the producer.
- The tune console (gvusb2-tune) cannot exit on SIGINT while blocked in fgets
  (stdin pipe held open) — kill the feeder process for EOF exit.
- Isaac-Lozano upstream bugs patched in our reference clone: unbounded I2C busy-wait
  (kernel wedge — reboot required), 4x256 URB geometry (SWIOTLB failure).

## Next steps (user-directed order)

0. **Driver follow-ups from the final inspection** (before/alongside Windows): ~~re-test
   the whole-frame rule on an NTSC source~~ done 2026-12-04 (0/240 incomplete, 33.365 ms,
   300 frames + audio clean); **signal status frozen while idle** (root cause of the
   input-switch "no signal" and the S-Video false lock, confirmed 2026-12-04: decoder
   powered down by hw_stream_off; also +3.3 s start after a 2-3 frame stream) — fix:
   keep ACNTL1 powered when idle or power up before wait_lock, and make wait_lock
   time-based; cancel status work in gvusb2_release; run
   the DKMS install path once (`sudo ./scripts/setup-linux.sh`); MODULE_VERSION.
1. **PAL/NTSC resolution output** — DONE as far as the bridge allows: locked PAL source
   measured at 287 lines/field (V end 0x0121 ceiling), rows 574-575 black. The 288th
   line would need the VBI pin mode (item 2).
2. ~~Audio capture~~ done in the native driver 2026-12-03 (check clipping with a
   known-level source; userspace lib still has no audio) — then VBI pin mode (user: hardware supports 720x608 PAL /
   720x512 NTSC with VBI) — bridge reg beyond 0x0103, TBD.
3. Windows port (WinUSB + softcam DirectShow), macOS port (CMIO extension).
4. Optional: no-signal slate for gvusb2-webcam; OBS control surface (v4l2loopback
   exposes no V4L2 controls — CLI flags only; Windows softcam emulates controls).

## File map

- `src/libgvusb2/` — core (reg.c/i2c.c/stk1150.c/tw9910.c/stream.c/core.c)
- `src/libgvusb2/assemble.c` (packets -> frames), `deliver.c` (triple buffer
  + callback thread), `stream.c` (libusb transfers, start/stop/health)
- `tests/` — offline unit tests (`make check`)
- `src/tools/tool-common.h` — signal/unplug reporting for capture + webcam
- `src/tools/` — capture, webcam, tune console, mux/sdt/chroma/vbi sweeps;
  `webcam-shared.h` = mode table, transform, akvcam/loopback sinks (both
  webcam tools)
- `reference/gvusb2-kernel/` — patched Isaac-Lozano clone (oracle; gitignored)
- `scripts/setup-linux.sh` — Linux installer / checker; `docs/INSTALL-LINUX.md` — guide
- `docs/LINUX-DRIVER.md` — technical description of src/linux/gvusb2.c (keep in sync
  with driver changes)
- `scripts/` — bringup (safe/oracle), loopback setup/reload, yuv_stats, luma_ascii
- `docs/` — PLAN.md, research, hardware protocol notes
- `logs/prompt-readme.md` — full session log
