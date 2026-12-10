# GV-USB2-Universal

Cross-platform (Linux / Windows / macOS) open-source driver for the **I-O DATA GV-USB2**
analog video capture device, exposing it as a **normal system webcam** on each OS, plus a
raw capture CLI.

> **Status (2026-12-03): Linux native driver STABLE.** `src/linux/gvusb2.c` is a
> native V4L2 + ALSA kernel driver: `/dev/videoN` (PAL 720x576 @ 25 fps / NTSC
> 720x480 @ 29.97 fps, UYVY, top field first, automatic standard detection,
> composite + S-Video inputs) and ALSA card "GVUSB2" (S16LE 48 kHz stereo).
> Works in OBS, ffmpeg and VrecordQt6. Install: `sudo ./scripts/setup-linux.sh`
> ([Linux install guide](docs/INSTALL-LINUX.md), [driver internals](docs/LINUX-DRIVER.md)). The userspace `libgvusb2` + `gvusb2-capture`
> / `gvusb2-webcam` path and the diagnostic toolset remain available. Next
> milestones: VBI (720x608/512), Windows and macOS ports. See
> [docs/PLAN.md](docs/PLAN.md) and [dev-notes/DEV-NOTES.md](dev-notes/DEV-NOTES.md).
>
> **Windows (2026-12-08, branch `windows-port`): working on real hardware in automated
> tests.** DirectShow capture devices "GV-USB2" (inputs Composite / S-Video, picture
> controls) and "GV-USB2 Audio" (UYVY 4:2:2 untouched, PCM 48 kHz) over libusb with libusbK / WinUSB
> bound by Zadig; PAL and NTSC, auto standard, constant-frame-rate timestamps, top
> field first; recorded by ffmpeg and by VrecordQt6 (UVC mode); PAL preview confirmed
> by hand in the VrecordQt6 window. [Install](docs/INSTALL-WINDOWS.md) ·
> [how it works + measurements](docs/WINDOWS-DRIVER.md).
>
> **macOS (2026-12-10, branch `macos-port`): command-line capture working; camera
> extension written and tested against the stick, not yet installed.** `gvusb2-capture`
> records UYVY video + WAV line audio with no driver install (macOS leaves the stick to
> libusb). The Core Media I/O camera extension "GV-USB2" (PAL / NTSC, UYVY '2vuy',
> input + picture controls in the GV-USB2 app) passes its frame-path self-test and a
> harness that drives its provider / device / stream code against the stick. Installing
> it needs a paid Apple Developer Program team (free Personal Teams cannot sign system
> extensions). [Install](docs/INSTALL-MACOS.md) ·
> [how it works + measurements](docs/MACOS-DRIVER.md).

## The device

- USB ID: `04bb:0532` (I-O DATA "GV-USB2", vendor-class device — **not** USB Video Class,
  so it needs a driver to appear as a camera anywhere)
- Silicon: STK1150 USB bridge (register-compatible with the STK1160; no public datasheet
  for the STK1150) + Toshiba TW9910 NTSC/PAL video decoder at I2C address `0x44`
- Video output: 8-bit YUV 4:2:2 (UYVY on the wire), interlaced: 720x480 @ 29.97 fps
  (NTSC, 59.94i) or 720x576 @ 25 fps (PAL, 50i — works in practice and in existing
  drivers despite the official spec listing NTSC only)
- Audio output: raw S16LE, 48 kHz stereo, on a second isochronous USB endpoint
- Inputs: composite + S-Video, stereo RCA line-in
- Bandwidth: high-bandwidth isochronous (~21 MB/s) — plug into a hi-speed root port,
  not a hub

## Why this project

- **Windows**: only the official I-O DATA driver exists. WDM kernel driver + DirectShow
  filters, Japanese-only installer gated behind the device serial number, last updated
  2022, with known problems (HVCI/memory-integrity conflicts, audio screeching after
  some Windows updates, 25/29.97 fps presets missing in driver >= 1.12).
- **Linux**: only an unmaintained 2019 out-of-tree kernel driver
  (Isaac-Lozano/GV-USB2-Driver). No mainline kernel driver exists in any kernel version
  up to 7.1. A Rust kernel RFC (July 2026) is audio-only and unmerged.
- **macOS**: nothing at all. Community requests have been open since 2021
  (Isaac-Lozano issue #8); users are stuck with unstable VM passthrough workarounds.

## Architecture

On Linux the shipped path is the native kernel driver (`src/linux`). The original
plan below, one userspace core with per-OS camera sinks, remains the route for
Windows and macOS:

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
    (any V4L2 app)    (OBS/Zoom/etc.)     (QuickTime/Zoom/etc.)

    gvusb2-webcam — one CLI per OS driving the core + local sink
```

Rationale and alternatives are documented in [docs/PLAN.md](docs/PLAN.md).

## Install on Linux

```bash
sudo ./scripts/setup-linux.sh          # installs deps, builds + installs the driver (DKMS), verifies
./scripts/setup-linux.sh --check       # status report: driver, /dev/videoN, ALSA card, signal
```

The GV-USB2 then appears as a "GV-USB2" video device and a "GV-USB2" / `hw:GVUSB2`
audio device in OBS, ffmpeg, VLC and VrecordQt6, and the driver loads by itself on
every plug-in. Usage, Secure Boot, manual steps, options and troubleshooting:
**[docs/INSTALL-LINUX.md](docs/INSTALL-LINUX.md)**.

### Userspace tools (developers, optional)

```bash
sudo apt install build-essential pkg-config libusb-1.0-0-dev
make                                   # libgvusb2.a + all tools
make check                             # offline unit tests (no device needed)
./gvusb2-capture --pal -t 10 -o out.yuv
./gvusb2-webcam --mode 720x576         # akvcam if loaded, else v4l2loopback
```

These open the stick through libusb, so unload the kernel driver first
(`sudo modprobe -r gvusb2`). One-time setup (udev rule):
`sudo ./scripts/setup-linux.sh --userspace`.

## Install on macOS

```bash
brew install libusb pkgconf
make && ./gvusb2-capture --pal -t 10 -o clip.yuv -a clip.wav
```

The "GV-USB2" camera for all apps (Xcode + paid developer team):
**[docs/INSTALL-MACOS.md](docs/INSTALL-MACOS.md)**.

## Repository layout

- `docs/INSTALL-LINUX.md` — Linux install and usage guide
- `docs/LINUX-DRIVER.md` — technical description of the native Linux driver
- `scripts/setup-linux.sh` — Linux autosetup (install / `--check` / `--uninstall`)
- `src/linux/` — native V4L2 + ALSA kernel driver (DKMS)
- `src/windows/dshow/` — Windows DirectShow capture filters
  ([docs/WINDOWS-DRIVER.md](docs/WINDOWS-DRIVER.md))
- `src/macos/` — macOS camera extension, its app and test tools (Xcode / XcodeGen;
  [docs/MACOS-DRIVER.md](docs/MACOS-DRIVER.md), [docs/INSTALL-MACOS.md](docs/INSTALL-MACOS.md))
- `docs/PLAN.md` — full implementation plan, phases, acceptance criteria, risks
- `docs/research/existing-drivers.md` — every existing driver/software option found,
  with links and known issues
- `docs/hardware/usb-protocol-notes.md` — the extracted, source-verified USB protocol
  (control transfers, register map, I2C block, endpoint/framing details)
- `logs/prompt-readme.md` — full session log: all inputs, commands, outputs, decisions
- `dev-notes/DEV-NOTES.md` — current state, verified findings, gotchas, next steps

## Roadmap summary

- Phase 0 (done): research, repo, docs
- Phase 1: Linux protocol bring-up (userspace capture core, validated against the
  Isaac-Lozano kernel driver as reference oracle)
- Phase 2: Linux webcam via v4l2loopback — superseded by the native V4L2 + ALSA
  kernel driver (stable 2026-12-03, `scripts/setup-linux.sh`)
- Phase 3: Windows webcam via WinUSB + DirectShow virtual camera
- Phase 4: macOS webcam via CMIO Camera Extension — CLI capture working; extension
  written and tested against the stick, install pending a paid developer team
  (branch `macos-port`)
- Phase 5: packaging, CI, optional deinterlace/scale, audio

## Hardware validation setup

Real-hardware validation (per project rules — no "works on my machine" claims) requires:

- A GV-USB2 plugged into a **USB 2.0 hi-speed root port** (not a hub)
- A real analog signal source: VCR, games console, or test-pattern generator
  (composite or S-Video), NTSC or PAL per the standard under test
- First host: the Linux Mint 5.15 machine used for this research (device confirmed
  attached via `lsusb`)

## License (proposed — confirm before first code release)

Dual-licensed under **BSD 3-Clause OR GPL-2.0-only**, mirroring
[Isaac-Lozano/GV-USB2-Driver](https://github.com/Isaac-Lozano/GV-USB2-Driver), from which
this project's device protocol documentation derives. See [LICENSE](LICENSE).

## Acknowledgments

- **Isaac Lozano** — the 2019 Linux kernel driver whose source provided the complete,
  verified device protocol used by this project
- **tshino** — [softcam](https://github.com/tshino/softcam), the MIT-licensed DirectShow
  virtual camera library planned for the Windows sink
- The GV-USB2 user community (aaproductions.net, iotku guide, VideoHelp forum members)
  who documented the official Windows driver's behavior and quirks
- **Colin Braun** — ongoing (2026) Rust kernel driver RFC work for this device
