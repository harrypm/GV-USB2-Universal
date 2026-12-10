# GV-USB2-Universal — Implementation Plan

Updated: 2026-11-01. **Historical for Linux** (note added 2026-12-03).
Status at writing: research complete; repo scaffolded; no implementation started.

> **Linux has since changed course.** The shipped Linux path is the native V4L2 + ALSA
> kernel driver in `src/linux`, declared stable on 2026-12-03, not the userspace core +
> v4l2loopback sink this plan describes. See [LINUX-DRIVER.md](LINUX-DRIVER.md) and
> [INSTALL-LINUX.md](INSTALL-LINUX.md). The userspace plan below still applies to the
> Windows and macOS ports.

This is the working plan. Evidence and links live in
[research/existing-drivers.md](research/existing-drivers.md) and
[hardware/usb-protocol-notes.md](hardware/usb-protocol-notes.md).

## 1. Goal

An open-source, cross-platform (Linux / Windows / macOS) userspace driver for the
I-O DATA GV-USB2 that exposes it as a **normal system webcam** on each OS, plus a raw
capture CLI. No kernel drivers required on any OS.

## 2. Verified starting point

- Host (first target): Linux Mint, kernel `5.15.0-198-generic`. GV-USB2 confirmed
  attached via `lsusb` (`04bb:0532`). No `gvusb2` kernel module installed; no mainline
  driver exists in any kernel up to 7.1. `v4l2loopback` module already present.
  `/dev/video0` and `/dev/video1` are already used by a different (Hagibis) grabber,
  so the loopback device should be created at a free index (e.g. 9).
- Device protocol is fully extracted and source-verified (see hardware notes).
- Transport: **libusb-1.0** (isochronous support on all three OSes; Windows via WinUSB
  8.1+ backend). Pure-Rust `nusb` was evaluated and rejected for now — it has no
  isochronous support (open issue #47, PR #178 unmerged as of this research).
- Camera exposure per OS (all verified against working open-source examples):
  - Linux: `v4l2loopback` (already installed on the host)
  - Windows: `softcam` (MIT) DirectShow virtual camera; optional later
    `MFCreateVirtualCamera` media source (Windows 11 build 22000+ only)
  - macOS: CMIO Camera Extension (macOS 12.3+; DAL plugins are dead in macOS 14)

## 3. Architecture

```
                +--------------------+
                |     libgvusb2      |   C11, libusb-1.0, C ABI
                |   (capture core)   |   04bb:0532, STK1150 + TW9910,
                +----------+---------+   isochronous video, YUYV frames
                           |
         +-----------------+------------------+
         |                 |                  |
    Linux sink        Windows sink        macOS sink
    v4l2loopback      DirectShow          CMIO Camera
    writer (YUYV)     virtual camera      Extension (source +
         |            (softcam, YUY2)     sink streams)
         |                 |                  |
    /dev/videoN       "GV-USB2" camera    "GV-USB2" camera
```

Components:

- `libgvusb2` (C11, static or shared lib, C ABI): device discovery (`04bb:0532`),
  interface claiming, STK1150 bridge init (reset + register table), TW9910 programming
  via the bridge's I2C block (input select, standard, procamp), isochronous streaming
  and frame assembly (720x480 / 720x576 YUYV interlaced), optional audio capture
  (deferred).
- `gvusb2-webcam` CLI: `--standard ntsc|pal`, `--input composite|svideo`,
  `--brightness/--contrast/--saturation/--hue/--sharpness` (TW9910 procamp), sink
  selection, frame/drop statistics.
- Linux sink: v4l2loopback writer (YUYV passthrough, zero conversion).
- Windows sink: host app linking the core + softcam sender; feeds frames to a
  DirectShow camera device named "GV-USB2". softcam's sender format must be confirmed
  in Phase 3 (its example uses RGB24; YUYV->RGB24 conversion is trivially cheap at
  this resolution if needed). A Media Foundation virtual camera for Windows 11 modern
  apps (Windows Camera etc.) is a Phase 5+ option following the
  microsoft/Windows-Camera sample.
- macOS sink: CMIO Camera Extension with source + sink streams inside a signed app
  bundle, following the ldenoue/cameraextension and SimulatorCamera patterns.
  `yuvs` (YUYV byte order) is a native macOS camera format, so a zero-copy path is
  likely — to be confirmed in Phase 4.

Decisions and rationale:

- **Userspace, not kernel**: one codebase for three OSes; no kernel module signing
  anywhere; sidesteps the official Windows driver's HVCI problem entirely; the
  protocol needs only control + isochronous transfers, which libusb provides.
- **C11 + libusb-1.0**: isochronous is mandatory (video is a high-bandwidth isoc
  endpoint at 3072 B/microframe). libusb is the only cross-platform userspace USB
  library with proven iso support. C ABI lets every sink layer (C, C++/DirectShow,
  Swift/ObjC/CMIO, and even Rust bindings later) link the same core.
- **Audio deferred**: v1 goal is "show as a normal webcam". The audio endpoint
  protocol is already documented; on Linux the Isaac-Lozano kernel driver can provide
  ALSA audio in parallel if needed. Revisit per-OS virtual *microphone* plumbing in
  Phase 5.

## 4. Phases

### Phase 0 — research + repo (this session)

Deliverables: this repo (README, PLAN, research doc, hardware protocol notes, session
prompt log, LICENSE, .gitignore, `git init`). No commits unless requested.

### Phase 1 — Linux protocol bring-up

Goal: prove the userspace core captures identical-quality video to the known-good
kernel driver, on real hardware.

Status (2026-11-03): **userspace capture WORKS on real hardware** — 20 s
free-run capture: 500 frames at exactly 25 fps, every frame 829440 bytes,
zero desyncs/overflows/iso/urb errors, clean shutdown; ffprobe confirms
20.00 s / 165888 kb/s / 25 tbr. Byte order verified YUYV. Fixed along the
way: missing --pal/--ntsc flags, root-owned captures/ dir, and the
SWIOTLB constraint (this host's USB DMA caps a single usbfs URB at
256 KB; kernel-style 4x256-packet URBs fail — userspace now uses 16x64
packets/192 KB; this also explains the 0-byte kernel oracle and
invalidates the "no signal = no frames" theory). Remaining: real-signal
A/B (also answers the PAL crop question — the kernel driver's fixed
VACTIVE 0xf4 may truncate 576-line PAL), the timeout-guarded kernel
oracle (only with a signal attached), and Phase 2 loopback validation
(one root step pending).

- Build and load the Isaac-Lozano kernel driver against 5.15.0-198 as the **reference
  oracle** (it builds against 5.x as-is; kernels >= 7 need its PR #13):
  `git clone`, `make`, `sudo make load` (or insmod gvusb2-video.ko / gvusb2-sound.ko).
  Verify a `/dev/videoN` node appears and `ffplay /dev/videoN` shows video from the
  real signal source. Capture a reference dump with ffmpeg/v4l2-ctl.
- Enumerate the real device: `lsusb -v -d 04bb:0532` — confirm the interface /
  altsetting / endpoint map against the hardware notes (video: interface 0 altsetting
  with isoc IN 0x82 at wMaxPacketSize 0x1400; audio: interface 2 altsetting 1, 0x84).
- Implement `libgvusb2`: open device, claim interface 0, set altsetting 5, STK1150
  reset + init table, TW9910 init via I2C-over-USB, input select, stream start
  (bridge reg 0x0100 = 0xb3), 4 in-flight libusb isochronous transfers, packet
  parser (status/data framing), frame assembly.
- Implement `gvusb2-capture` CLI: dump raw YUYV to file/stdout + frame stats.
- The kernel driver and userspace cannot hold the device at once — unbind
  (`echo '<bus-port>:1.0' > /sys/bus/usb/drivers/gvusb2-vid/unbind`) or don't load
  the module while testing userspace.

Acceptance criteria (real hardware, real signal source):

- 5-minute capture: every frame exactly `720*576*2` bytes (PAL) or `720*480*2`
  (NTSC); frame count within 1% of duration x 25 (or 29.97).
- `ffplay -f rawvideo -pixel_format yuyv422 -video_size 720x576 -framerate 25
  out.yuv` shows stable, correctly-colored video (raw dumps are headerless — always
  pass explicit format flags; verify with `ffprobe` on the loopback/encoded side).
- A/B vs the kernel driver: same signal, same duration — dimensions, pixel format
  and fps match via ffprobe; visual side-by-side comparison shows equivalent quality.
- 10-minute soak: no usbfs errors, no memory growth, drop counter stable.

### Phase 2 — Linux webcam

Goal: GV-USB2 appears as a normal webcam to every Linux app.

Status (2026-11-03): **validated free-run end-to-end** — gvusb2-webcam
fed /dev/video9 (card label "GV-USB2", YUYV 720x576) with 362/362
frames written, 0 dropped, zero errors; a concurrent ffmpeg consumer
captured exactly 250 frames (207,360,000 bytes) with content
numerically identical to the direct capture (yuv_stats + ffprobe).
Remaining: the same round-trip against a real signal (visual + numeric
confirmation) and an OBS/browser enumeration check.

- v4l2loopback sink: `modprobe v4l2loopback video_nr=9 card_label="GV-USB2"
  max_width=720 max_height=576 exclusive_caps=1`; write YUYV frames via the V4L2
  write() interface from the CLI.
- CLI polish: `gvusb2-webcam --standard pal --input svideo --loopback /dev/video9`,
  procamp flags, SIGINT clean shutdown (stream stop reg 0x0100 = 0x33).
- udev rule for usbfs permissions:
  `SUBSYSTEM=="usb", ATTRS{idVendor}=="04bb", ATTRS{idProduct}=="0532", MODE="0660", GROUP="plugdev"`.
- Optional systemd user service.

Acceptance criteria:

- `v4l2-ctl -d /dev/video9 --list-formats-ext` shows YUYV 720x576 (and 720x480 for
  NTSC).
- `ffplay /dev/video9` stable; OBS "Video Capture Device" sees and displays
  "GV-USB2"; a browser getUserMedia test page (e.g. tshino's compare page or
  webrtc samples) enumerates and displays it.
- 30-minute soak with real content; fps reported by `ffprobe /dev/video9` matches
  the standard.

### Phase 3 — Windows webcam

> *(2026-12-08)* Done differently from the plan below: an own DirectShow source filter
> DLL (UYVY 4:2:2 + PCM audio, in-process, no host app) instead of softcam (RGB24 only,
> no audio); libusbK on Interface 0 (WinUSB cannot start there) and a patched static
> libusb. See [WINDOWS-DRIVER.md](WINDOWS-DRIVER.md).

- WinUSB binding for `04bb:0532`: development via Zadig (install WinUSB on the
  composite children); later a libwdi-based installer or self-signed INF; note the
  libusb wiki caveats (composite devices, Device Interface GUID registry entry).
- Build core with MSVC or MinGW (libusb via vcpkg or bundled DLL) + softcam host app
  registering the camera and feeding frames.
- Validate on real hardware + real signal: OBS and a browser (both DirectShow-based)
  enumerate "GV-USB2" and show stable video; check latency and CPU.
- Windows 11 `MFCreateVirtualCamera` media source is a Phase 5+ add-on (needs
  HKLM COM registration, admin, Frame Server access — see smourier/VCamSample notes).

### Phase 4 — macOS webcam

> *(2026-12-10, branch `macos-port`)* Step 1 done: the CLI works on macOS (libusb
> Darwin backend, no `set_configuration` needed; video + audio, 0 errors). The camera
> extension is a source-only CMIO extension that links libgvusb2 itself (no sink
> stream, no host process feeding it), with the GV-USB2 app for install and settings.
> Tested against the stick by a self-test and a harness; not yet installed, because the
> System Extension capability needs a paid team (free Personal Teams are refused). See
> [MACOS-DRIVER.md](MACOS-DRIVER.md).

- First: `gvusb2-capture` CLI on macOS (libusb Darwin backend — no kernel driver
  claims this device, so userspace access is direct; may need `set_configuration`).
  This validates macOS isochronous behavior before any extension work.
- Then: CMIO Camera Extension app (source + sink streams) following
  ldenoue/cameraextension (MIT) / SimulatorCamera patterns; app runs from
  /Applications, extension approved in System Settings.
- Development builds work with local signing; **distribution** requires Developer ID
  signing + notarization (Apple Developer Program, $99/yr).
- Validate in QuickTime Player and Zoom on real hardware.

### Phase 5 — polish

Packaging (deb / PKGBUILD / MSI / DMG), CI, optional deinterlace (bwdif/yadif) and
scale filter for the sink path (raw interlaced output shows comb artifacts in
progressive webcam apps — decide default via user question), audio capture paths
per OS, procamp UI/GUI tray app if wanted.

## 5. Risks and mitigations

- **WinUSB isochronous maturity** (libusb wiki: "support may not be that mature"):
  fall back to the libusbK or usbdk backends; worst case Windows uses a small
  kernel-assisted path. Validate early in Phase 3.
- **macOS libusb isochronous quirks**: validate with the capture CLI before any
  extension work (that's why Phase 4 is CLI-first).
- **Windows driver signing for distribution**: Zadig is acceptable for technical
  users; a properly signed INF needs a code-signing certificate (EV for
  driver-level). Document honestly; userspace core itself is unsigned-safe.
- **CMIO distribution friction**: needs Apple Developer Program + notarization;
  local development builds work without distribution signing.
- **Interlaced source in progressive webcam apps**: v1 exposes raw 480i/576i YUYV
  (faithful capture); optional deinterlace/scale at the sink in Phase 5.
- **High-bandwidth isochronous (~21 MB/s)**: must be on a hi-speed root port, not a
  hub; document prominently (the official Windows ecosystem has the same constraint).
- **Driver claim conflicts**: if the Isaac-Lozano kernel driver is loaded, userspace
  must unbind it first (and vice versa); handle/detect and print a clear error.
- **Upstream kernel driver bug**: the Isaac-Lozano I2C busy-wait loop never
  increments its attempt counter (infinite-loop bug) — our implementation must use a
  proper bounded poll with sleep.

## 6. Open questions (need user input before Phase 1)

- Audio: in scope for v1, or deferred past v1 as planned?
- OS priority after Linux: Windows or macOS next?
- Primary standard and real signal source for validation: PAL or NTSC, and which
  VCR/console/test generator will be used?
- Sink output: raw interlaced (default) vs deinterlaced/progressive at the sink?
- License: confirm dual BSD-3-Clause OR GPL-2.0-only (mirroring Isaac-Lozano).
- Windows/macOS test hardware available for Phases 3-4 (machines + Windows version
  / macOS version)?

## 7. References

See [research/existing-drivers.md](research/existing-drivers.md) for the full link
list.
