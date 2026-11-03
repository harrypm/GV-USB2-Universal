# Existing GV-USB2 drivers & software — research findings

Researched: 2026-11-01. All claims below are sourced; links included. This research
was done **before** writing any code, per project rules.

## 1. Official I-O DATA Windows driver (the only vendor-supported option)

- Product: <https://www.iodata.jp/product/av/capture/gv-usb2/> — official support is
  **Windows-only** (Windows 8.1/10/11, Japanese editions only; spec page states NTSC
  input, 720x480, MPEG-2 software encode via LightCapture).
- Driver packages v1.11 / 1.12 / 1.14 / 1.15. Installer is downloaded from I-O DATA's
  site **only after entering the device's serial number**, and the UI is Japanese.
- Driver internals (from archived v1.11 package at
  <http://ftp.oldskool.org/pub/drivers/I-O%20Data/GV-USB2/gvusb2_111/>):
  WDM kernel driver (`GVUSB2.X64.SYS` / `GVUSB2.X86.SYS`) plus DirectShow filters
  (`GVUSB2.C64.AX`, `GVUSB2.X64.AX`, ...), installed via `GVUSB2.INF` + `gvusb2.cat`
  + DPInst.
- DirectShow device names: "GV-USB2, Analog Capture" (video) and "GV-USB2, Analog
  WaveIn" (audio); working format string used by AmaRecTV users:
  `w=720, h=480, fps=29.97, fcc=YUY2, bit=16` (PAL users use `720x576 @ 25`).
  Sources: iotku setup guide <https://iotku.pw/gvusb2-guide/> and
  <https://aaproductions.net/gvusb2.htm>.
- Known issues (all documented by the user community):
  - **HVCI / memory-integrity conflicts** on Windows 10/11 (driver flagged as
    incompatible; clean reinstall of latest driver needed) —
    <https://sukegames.blog/commentary-capture-gvusb2hq/>
  - **Audio screeching** after some Windows 10/11 updates (multiple reports) —
    Isaac-Lozano issue #8 comments; aaproductions.net
  - **25/29.97 fps presets disappear** in driver >= 1.12 (must be typed manually;
    v1.11 unaffected) — aaproductions.net,
    <https://forum.videohelp.com/threads/410705-IO-Data-GV-USB2-Drivers>
  - Comma-decimal locale bug (29,97 breaks presets); installer fails with no audio
    output device connected — aaproductions.net
  - Driver archives (community mirrors, since the official site is serial-gated):
    oldskool.org FTP above, archive.org "gvusb2-install-mirror",
    files.videohelp.com mirror (forum thread above)
- No UVC compliance: the device cannot appear in modern camera frameworks without
  this WDM/DirectShow driver.
- **No open-source Windows replacement exists** (nothing found as of this research).

## 2. Linux

### Isaac-Lozano/GV-USB2-Driver (the key prior art)

- Repo: <https://github.com/Isaac-Lozano/GV-USB2-Driver> (2019, dual
  BSD-3-Clause/GPL-2.0, out-of-tree kernel modules)
- Provides **two modules**: `gvusb2-video` (V4L2 video capture, YUYV, NTSC 720x480 /
  PAL 720x576, composite/S-Video input select, procamp via TW9910 I2C) and
  `gvusb2-sound` (ALSA capture, S16LE 48 kHz stereo).
- Source files examined in this research: `gvusb2.h`, `gvusb2-regs.h`,
  `gvusb2-core.c`, `gvusb2-vid.c`, `gvusb2-v4l2.c`, `gvusb2-i2c.c`, `gvusb2-snd.c`,
  `Makefile`. The full extracted protocol lives in
  [../hardware/usb-protocol-notes.md](../hardware/usb-protocol-notes.md).
- Kernel compatibility: builds against 5.x as-is (Nix packaged it on 5.10:
  <https://github.com/NixOS/nixpkgs/pull/109560>); **fails on kernel >= 7**
  (vb2 `wait_prepare`/`wait_finish` removed) — fixed by its PR #13; issue #14 tracks.
- Known upstream bug found during this research: the I2C busy-wait in
  `gvusb2-i2c.c` never increments its attempt counter → potential infinite loop.
- Host note: builds fine for this project's 5.15 kernel; useful as the Phase 1
  reference oracle.

### Mainline kernel: no driver

- <https://linux-hardware.org/?id=usb:04bb-0532> — LKDDb shows **no driver for
  04bb:0532 in any Linux kernel version up to 7.1**.
- Verified on the project host: no `gvusb2` module present under
  `/lib/modules/5.15.0-198-generic`.

### Rust kernel RFC (in flight, not merged)

- Colin Braun, July 2026: "[RFC PATCH 4/4] media: add gv-usb2 audio capture driver"
  — a Rust driver for the GV-USB2 (**audio endpoint only**, exposed via debugfs; no
  V4L2 yet), built on new Rust USB/URB abstractions:
  <https://lists.openwall.net/linux-kernel/2026/07/12/722>
- Confirms: STK1150 bridge ("registers mostly the same as the STK1160's"), USB ID
  `04bb:0532`, audio on **interface 2, altsetting 1, isochronous endpoint 4**,
  256-byte max audio packets, ADC init via vendor control transfers.
- Thread also mentions a competing (reportedly AI-generated) gvusb2 kernel effort by
  another author — nothing further identified; revisit if kernel-upstream
  coordination ever matters.

## 3. macOS

- **Nothing exists.** I-O DATA officially supports Japanese Windows only.
- Isaac-Lozano/GV-USB2-Driver issue #8 "Mac Driver?" (open since 2021):
  <https://github.com/Isaac-Lozano/GV-USB2-Driver/issues/8> — Apple-silicon users
  stuck with Parallels/UTM Windows VMs, which are unstable for USB passthrough
  capture.
- This project's userspace approach (libusb + CMIO Camera Extension) would be the
  first native option.

## 4. Virtual-webcam plumbing (per OS)

### Linux

- **v4l2loopback** — the standard kernel loopback video device; already installed on
  the project host (`/lib/modules/5.15.0-198-generic/.../v4l2loopback.ko`). Apps open
  the loopback node like any webcam. Repo: <https://github.com/umlaeute/v4l2loopback>.

### Windows

- **softcam** (tshino, MIT) — <https://github.com/tshino/softcam>. A DLL implementing
  a DirectShow "Video Input Device" filter + a sender API
  (`scCreateCamera` / `scSendFrame`); any DirectShow camera app (OBS, Zoom, browsers)
  sees it as a camera. Example uses RGB24 — confirm supported formats in Phase 3.
- **Media Foundation Virtual Camera** — `MFCreateVirtualCamera`
  (<https://learn.microsoft.com/en-us/windows/win32/api/mfvirtualcamera/nf-mfvirtualcamera-mfcreatevirtualcamera>),
  **Windows 11 build 22000+ only**. Official sample:
  <https://github.com/microsoft/Windows-Camera/tree/master/Samples/VirtualCamera>;
  community sample: <https://github.com/smourier/VCamSample> (notes HKLM COM
  registration + Frame Server service access requirements). Needed for modern
  Windows 11 apps (Windows Camera app); DirectShow covers most capture/webcam apps.
- **akvirtualcamera** (GPL-3.0) — <https://github.com/webcamoid/akvirtualcamera> —
  does DirectShow (Windows) + CMIO (macOS) in one project; alternative to softcam +
  custom CMIO work, but GPL-3-only licensing would force GPL-3 on the combined work
  (incompatible with the proposed dual BSD/GPL-2 core license). Noted, not chosen.

### macOS

- **CMIO Camera Extensions** (macOS 12.3+) are the only supported path; DAL plugins
  are deprecated and dead as of macOS 14
  (<https://github.com/lvsti/CoreMediaIO-DAL-Example> README explains this clearly).
- Working open-source examples:
  - <https://github.com/ldenoue/cameraextension> (Swift, MIT; source + sink stream
    pattern — the template to follow)
  - <https://github.com/daily-co/daily-virtual-camera> (MIT-ish template)
  - <https://github.com/dautovri/SimulatorCamera> (2026, MIT; modern, thorough
    CMIOExtension sink-stream implementation with CLI control — good reference)
- Distribution requires: app bundle in /Applications, Developer ID signing +
  notarization (Apple Developer Program, $99/yr); development builds work locally.

## 5. Userspace USB transport options

- **libusb-1.0** — chosen. Isochronous support: Linux (usbfs), macOS (Darwin/IOKit
  backend), Windows via WinUSB (Windows 8.1+), libusbK, or usbdk backends. Windows
  wiki page with caveats (iso "may not be that mature", composite-device notes,
  Device Interface GUID registry requirement):
  <https://github.com/libusb/libusb/wiki/Windows>
- **nusb** (pure Rust) — rejected for now: isochronous transfers not implemented
  (open issue <https://github.com/kevinmehall/nusb/issues/47>; PR #178 Linux-only
  iso draft, unmerged as of Dec 2025). Revisit if it lands.
- **Zadig / libwdi** for installing WinUSB on Windows without a signed INF:
  <https://github.com/pbatard/libwdi> (libwdi, LGPL-3; Zadig is its GUI).

## 6. Community knowledge base (Windows workflow quirks)

- iotku English setup guide (AmaRecTV/OBS, LAGS codec, format strings):
  <https://iotku.pw/gvusb2-guide/>
- aaproductions.net GV-USB2 page (driver versions, HVCI, fps glitch, locale bugs,
  procamp recommendations: brightness 128, sharpness 0):
  <https://aaproductions.net/gvusb2.htm>
- VideoHelp thread (driver version experiences, mirrors):
  <https://forum.videohelp.com/threads/410705-IO-Data-GV-USB2-Drivers>

## Summary table (text form)

- Windows: official WDM/DirectShow driver only; open-source replacement: **none** →
  this project
- Linux: Isaac-Lozano out-of-tree kernel driver (V4L2+ALSA); mainline: **none** →
  this project adds a userspace webcam path that also serves Windows/macOS
- macOS: **nothing at all** → this project
- "Normal webcam" exposure: v4l2loopback / softcam(+MF later) / CMIO extension
