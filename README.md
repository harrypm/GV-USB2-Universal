# GV-USB2-Universal

Open-source driver for the **I-O DATA GV-USB2** analog video capture stick (composite and
S-Video in, stereo line audio) on **Linux, Windows and macOS**. It makes the stick an
ordinary capture device on each system, so capture software gets its 8-bit 4:2:2 UYVY picture
untouched, with the 48 kHz 16-bit audio.

<p align="center">
  <a href="https://github.com/harrypm/vrecord"><img src="docs/images/vrecord-gv-usb2-windows.png" alt="Vrecord on Windows previewing the GV-USB2: the stick's picture on the left with its device controls (input, standard, signal lock, brightness, contrast, hue, saturation, sharpness) underneath, the playout that feeds it on the right" width="900"></a>
</p>
<p align="center"><sub>
  <a href="https://github.com/harrypm/vrecord">Vrecord</a> previewing the GV-USB2 on Windows, with the stick's device controls under the picture. The source is SMPTE bars played out to the stick's composite input.
</sub></p>

> **Capture app: [Vrecord](https://github.com/harrypm/vrecord).** Vrecord is the
> first-party capture application for this driver. It is open source and has native
> support for the driver on all three systems: Linux, Windows and macOS.
> [Capture with Vrecord](#capture-with-vrecord) ·
> [Download Vrecord](https://github.com/harrypm/vrecord/releases)

## Status

| System | What you get | State | Guides |
|---|---|---|---|
| **Linux** | Kernel driver: a V4L2 video device and an ALSA audio card, installed with DKMS | Stable. Tested on Linux Mint 21.3, kernel 5.15, x86_64 | [Install](docs/INSTALL-LINUX.md) · [How it works](docs/LINUX-DRIVER.md) |
| **Windows** | DirectShow capture devices **GV-USB2** and **GV-USB2 Audio** | Working on real hardware. Tested on Windows 10 (build 19045) | [Install](docs/INSTALL-WINDOWS.md) · [How it works](docs/WINDOWS-DRIVER.md) |
| **macOS** | `gvusb2-capture`: capture with no driver install, used directly by Vrecord | Working. Tested on macOS 15.8.2, Apple Silicon | [Install](docs/INSTALL-MACOS.md) · [How it works](docs/MACOS-DRIVER.md) |
| | **GV-USB2** camera for every application (Core Media I/O camera extension) | Written and tested against the stick. Not yet tested installed: signing it needs a paid Apple Developer Program team | [Install](docs/INSTALL-MACOS.md#the-gv-usb2-camera) |

**Download:** the [latest release](https://github.com/harrypm/GV-USB2-Universal/releases/latest) has a ready-made Windows package. Linux and
macOS build from this repository (on Linux the installer does it for you); see
[Install](#install). Changes per version: [CHANGELOG.md](CHANGELOG.md).

## Capture with Vrecord

[Vrecord](https://github.com/harrypm/vrecord) is open-source capture software for
videotape transfer: live input preview, scopes, level meters, and recording to
preservation formats. It has **native support for this driver on Linux, Windows and
macOS**, and it is the application the driver is developed and tested with. The support
is in **Vrecord 1.2.0 and newer** (its Qt6 application):
[releases](https://github.com/harrypm/vrecord/releases).

With the GV-USB2, Vrecord gives you:

- **The stick's controls in the app.** Input (Composite / S-Video), standard,
  brightness, contrast, saturation, hue and sharpness sit under the preview, with a
  signal line (locked or not, PAL or NTSC). A change reaches a running preview or
  recording.
- **Follow the input signal.** A source that changes between PAL and NTSC is followed.
  On Windows the running preview switches without a restart.
- **Scopes.** Waveform monitor, vectorscope and RGB parade on the stick's picture. The
  driver's levels were calibrated with them (see [The signal](#the-signal)).
- **VBI lines.** The 720x608 (PAL) and 720x512 (NTSC) sizes show the VBI lines above
  the picture and record them, from Vrecord 1.3.0 (see [VBI lines](#vbi-lines)).
- **Recordings flagged as the stick delivers them:** interlaced, top field first.
- **A busy stick explained.** The stick serves one program at a time; on Windows,
  Vrecord names the program holding it.

Setup, per system:

| System | In Vrecord | Steps |
|---|---|---|
| Linux | Input Mode **UVC**, video device **GV-USB2**, audio device **GVUSB2** | [INSTALL-LINUX.md](docs/INSTALL-LINUX.md#vrecord) |
| Windows | Input Mode **UVC**, video device **GV-USB2** (choosing it selects **GV-USB2 Audio**) | [INSTALL-WINDOWS.md](docs/INSTALL-WINDOWS.md#vrecord) |
| macOS | Input Mode **UVC**, **GV-USB2** and **GV-USB2 Audio**. Vrecord runs `gvusb2-capture` itself: no driver, no admin password, no Apple Developer membership | [INSTALL-MACOS.md](docs/INSTALL-MACOS.md#vrecord) |

On macOS, Vrecord's packages do not include `gvusb2-capture` yet: build it
([Install](#macos)) and copy it to where Vrecord looks for its tools, as the
[guide](docs/INSTALL-MACOS.md#vrecord) shows.

Vrecord is a separate project with its own licence and issue tracker.

## Install

### Linux

```bash
git clone https://github.com/harrypm/GV-USB2-Universal && cd GV-USB2-Universal
sudo ./scripts/setup-linux.sh        # installs packages, builds and installs the driver (DKMS), verifies
./scripts/setup-linux.sh --check     # report: driver, /dev/videoN, ALSA card, input signal
```

The installer handles Debian, Ubuntu and Linux Mint, Fedora, openSUSE and Arch. The
driver then loads by itself on every plug-in and is rebuilt for each new kernel. Secure
Boot, manual install, driver options and troubleshooting:
**[docs/INSTALL-LINUX.md](docs/INSTALL-LINUX.md)**.

### Windows

1. Bind the USB drivers once with [Zadig](https://zadig.akeo.ie/) (needs admin):
   **libusbK** on Interface 0, **WinUSB** on Interface 2.
2. Download `GV-USB2-Universal-<version>-windows-x64.zip` from the
   [latest release](https://github.com/harrypm/GV-USB2-Universal/releases/latest) and extract it (right-click, **Extract All**).
3. Install the capture devices for your user (no admin), in PowerShell in the extracted
   folder:

   ```powershell
   powershell -ExecutionPolicy Bypass -File .\install-windows.ps1
   ```

Do not install the official I-O DATA driver alongside: it owns the same USB interfaces.
Building it yourself (MSYS2), each step in full, the `-Check` report and
troubleshooting: **[docs/INSTALL-WINDOWS.md](docs/INSTALL-WINDOWS.md)**.

### macOS

```bash
brew install libusb pkgconf ffmpeg
git clone https://github.com/harrypm/GV-USB2-Universal && cd GV-USB2-Universal
make
./gvusb2-capture --mkv | ffplay -f matroska -vf yadif -     # watch and listen
```

No driver install: macOS leaves the stick to the program that opens it. Recording
through ffmpeg, the shared device controls, use in Vrecord, and the camera
extension (Xcode and a paid developer team):
**[docs/INSTALL-MACOS.md](docs/INSTALL-MACOS.md)**.

## Other capture software

- **Linux**: any V4L2 + ALSA program. The guide has settings for ffmpeg and OBS Studio.
- **Windows**: any DirectShow program. Tested with Vrecord and ffmpeg (`-f dshow`);
  OBS, AmaRecTV and VirtualDub list the same two devices.
- **macOS**: `gvusb2-capture` writes raw UYVY or a live Matroska stream (`--mkv`) to a
  file or a pipe, for ffmpeg and scripts.

## The signal

- **Video**: 720x576 at 25 fps (PAL, 50i) or 720x480 at 29.97 fps (NTSC, 59.94i), 8-bit
  4:2:2 UYVY as the stick delivers it, interlaced, top field first. Linux and Windows
  also offer YUYV / YUY2. With the VBI lines on top: 720x608 (PAL) or 720x512 (NTSC),
  see [VBI lines](#vbi-lines).
- **Audio**: PCM, 48 kHz, stereo, 16-bit. On Windows it is locked to the picture's
  clock by default, so long captures hold sync (an hour measured: within 0.2 ms); see
  [AV-LOCK.md](docs/AV-LOCK.md).
- **Inputs**: Composite and S-Video, switchable during a capture.
- **Standard**: PAL or NTSC, detected from the source.
- **Picture controls**: brightness, contrast, saturation, hue, sharpness.
- **Levels**: on Windows and macOS the default controls give Rec. 601 levels (black 16,
  white 235), on PAL and on NTSC with its 7.5 IRE setup removed. Measurements:
  [dev-notes/levels/](dev-notes/levels/README.md). The Linux kernel driver does not have
  this calibration yet (see [Roadmap](#roadmap)).

## VBI lines

Above each field's picture, a video signal carries lines that are not picture: the
vertical blanking interval (VBI). Tapes keep timecode (VITC), closed captions, teletext,
widescreen signalling (WSS) and test signals there. The VBI frame mode delivers them with
the picture, as 32 extra rows on top of each frame: the 16 VBI lines of each field,
alternating between the fields. This is the D-10 / IMX archive raster.

**New in 1.1.0, not released yet:** the 1.0.0 package does not have it. Until 1.1.0 is
out, build from this repository ([Install](#install)).

| Standard | Frame | Rows 0-31 (VBI) | Below them |
|---|---|---|---|
| PAL | 720x608 | lines 7-22 and 320-335 | the 576-line picture |
| NTSC | 720x512 | lines 7-22 and 270-285 | the 480-line picture |

<p align="center">
  <img src="docs/images/vrecord-gv-usb2-vbi-pal.png" alt="Vrecord's input preview of the GV-USB2 at 720x608: a PAL test card, with a strip of VBI lines above it whose dashes are the VITC timecode" width="440">
  <img src="docs/images/vrecord-gv-usb2-vbi-ntsc.png" alt="Vrecord's input preview of the GV-USB2 at 720x512: NTSC colour bars, with a strip of VBI lines above them" width="440">
</p>
<p align="center"><sub>
  Vrecord on Windows at 720x608 (PAL test card) and 720x512 (NTSC bars). The strip above
  each picture is the VBI; the rows of dashes are the VITC timecode.
  <a href="docs/images/vrecord-gv-usb2-vbi-pal.mp4">Watch a 15-second PAL recording</a>
  (MP4, 2.5 MB): Vrecord's access file with the VBI rows kept. ffmpeg's <code>readvitc</code>
  reads a timecode from each of its 371 frames.
</sub></p>

How to get it:

- **Windows**: choose the size 720x608 (PAL) or 720x512 (NTSC) on the **GV-USB2**
  DirectShow device. They are listed after the normal sizes, so a program that does not
  ask for a size still gets the plain picture.
- **Vrecord** (1.3.0 and newer): Input Mode **UVC**, size **720x608** or **720x512**. The
  preview shows the VBI rows and the recording keeps them. The access MP4 leaves them out
  unless "Leave the VBI lines out of the access MP4" is off.
- **`gvusb2-capture --vbi`**: raw UYVY or `--mkv`, on every system. This is how Vrecord
  captures on macOS.
- **Linux**: set the V4L2 format to 720x608 or 720x512, for example
  `v4l2-ctl -d /dev/videoN --set-fmt-video=width=720,height=608,pixelformat=UYVY`. Written
  but not yet tested on a stick.
- **macOS camera extension**: offers the two VBI frames; not yet tested installed.

Tested on Windows with a test-card generator on the composite input, in PAL and NTSC,
through DirectShow, raw and Matroska capture. The VITC was decoded from every frame and
counted up by one each time (ffmpeg's `readvitc` agrees), on lines 19/21 and 332/334 in
PAL and 14/16 and 277/279 in NTSC. In PAL the WSS was on line 23, the first picture line
(row 32). Not tested yet: closed captions, S-Video, the Linux driver and macOS.

## Known limits

- **USB**: use a USB 2.0 hi-speed port on the computer, not a hub. The stick streams
  about 21 MB/s.
- **One program at a time** on Windows and macOS: a second program gets "device busy".
- **Audio is locked to the picture on Windows only.** The stick samples audio on its own
  clock: about 80 to 120 ms of drift per hour on the stick tested. On Windows the driver
  converts it to the picture's clock (on by default). On Linux and macOS, and on Windows
  with the lock switched off, check sync at the end of a long capture; the numbers and
  the correction are in
  [WINDOWS-DRIVER.md §7](docs/WINDOWS-DRIVER.md#7-av-timing-offset-and-drift).
- **Left and right swapped, now and then.** The stick sometimes delivers the two audio
  channels the other way round, from one capture on, until it is unplugged. Seen a few
  times in about 200 test captures; the cause is in the stick and not known yet
  ([AV-LOCK.md](docs/AV-LOCK.md#27-december-where-the-audio-went)).
- **A PAL / NTSC change of the source during a recording ends it** (Windows), or needs a
  stop and start (Linux). Start again and it opens in the new standard.
- **Interlaced only**: frames are delivered as the stick sends them. Deinterlace in the
  capture or playback software.
- **VBI lines: tested on Windows only**, in PAL and NTSC on the composite input. Closed
  captions, S-Video, the Linux driver and macOS are not tested yet (see [VBI lines](#vbi-lines)).
- **Test coverage is narrow so far**: one Linux distribution and kernel, one Windows PC,
  one Mac, one stick. The Windows test list still has long (hours) captures, a VCR
  source and other PCs open
  ([WINDOWS-DRIVER.md §9](docs/WINDOWS-DRIVER.md#9-measurements-2026-12-08)). Reports
  from other setups are welcome.

Per-system limits: [Linux](docs/LINUX-DRIVER.md#13-known-limits) ·
[Windows](docs/WINDOWS-DRIVER.md#8-known-limits) ·
[macOS](docs/MACOS-DRIVER.md#8-open-items).

## The device

- USB ID `04bb:0532`, I-O DATA "GV-USB2". It is a vendor-class device, **not** USB Video
  Class, so no system has a driver for it out of the box.
- Silicon: STK1150 USB bridge (register-compatible with the STK1160; no public datasheet
  for the STK1150) and a Techwell (Intersil) TW9910 NTSC/PAL video decoder at I2C
  address `0x44`.
- Video on the wire: 8-bit YUV 4:2:2 (UYVY), interlaced. PAL works in practice and in
  the existing drivers, although the official specification lists NTSC only.
- Audio on the wire: raw S16LE, 48 kHz stereo, on a second isochronous USB endpoint.
- Connectors: composite, S-Video, stereo RCA line in.

The USB protocol as extracted and verified:
[docs/hardware/usb-protocol-notes.md](docs/hardware/usb-protocol-notes.md).

## How it works

```
                    I-O DATA GV-USB2  (04bb:0532)
                 STK1150 USB bridge + TW9910 decoder
                                 |
        +------------------------+------------------------+
        |                        |                        |
      Linux                   Windows                   macOS
        |                        |                        |
  gvusb2 kernel module       libgvusb2                libgvusb2
  (src/linux, DKMS)          on libusb                on libusb
        |                    (libusbK / WinUSB)           |
        |                        |              +---------+---------+
  /dev/videoN (V4L2)       gvusb2-dshow.dll     |                   |
  ALSA card GVUSB2         DirectShow devices   gvusb2-capture      camera extension
        |                  "GV-USB2" and        raw UYVY or         "GV-USB2" (CMIO),
        |                  "GV-USB2 Audio"      Matroska stream     not yet tested
        |                        |              |                   installed
        +------------------------+--------------+
                                 |
          Vrecord, ffmpeg, OBS and other capture software
```

- **Linux** has a native kernel driver: one module for video (V4L2) and audio (ALSA).
- **Windows and macOS** run in user space on `libgvusb2`, the C capture core (libusb,
  C ABI). Windows wraps it in DirectShow capture filters that load inside the capturing
  program; macOS uses the `gvusb2-capture` tool, and a camera extension for other apps.
- `libgvusb2` and its tools also build on Linux, for development and diagnostics.

## Repository layout

| Path | What |
|---|---|
| `docs/INSTALL-LINUX.md`, `INSTALL-WINDOWS.md`, `INSTALL-MACOS.md` | Install and use, per system |
| `docs/LINUX-DRIVER.md`, `WINDOWS-DRIVER.md`, `MACOS-DRIVER.md` | How each driver works, with measurements and known limits |
| `docs/hardware/usb-protocol-notes.md` | The USB protocol: control transfers, register map, I2C, endpoints and framing |
| `docs/research/existing-drivers.md` | Every existing driver and software option found, with links and known issues |
| `docs/PLAN.md` | The original implementation plan (kept as history) |
| `src/linux/` | Linux kernel driver (V4L2 + ALSA, DKMS) |
| `src/libgvusb2/` | Capture core for user space (C11, libusb-1.0) |
| `src/windows/dshow/` | Windows DirectShow capture filters |
| `src/macos/` | macOS camera extension, its app and test tools (Xcode / XcodeGen) |
| `src/tools/` | `gvusb2-capture` and the diagnostic tools |
| `scripts/` | `setup-linux.sh`, `windows/install-windows.ps1`, helpers |
| `packaging/` | udev rule, the libusb patch for Windows, akvcam config |
| `tests/` | Offline unit tests (no device needed) |
| `docs/LICENSING.md`, `docs/ACKNOWLEDGMENTS.md` | Licence details and credits |
| `dev-notes/` | Current state, findings, level calibration and switch timing measurements |
| `logs/prompt-readme.md` | Session log: inputs, commands, outputs, decisions |

## Building and tests

```bash
# Linux and macOS: needs a C compiler, make, pkg-config and libusb-1.0 (dev package)
make            # libgvusb2.a, gvusb2-capture and the diagnostic tools
make check      # offline unit tests, no device needed
```

Windows uses CMake in MSYS2 UCRT64 (see [Install](#windows)); `ctest --test-dir build`
runs the same offline tests.

On Linux the user-space tools open the stick through libusb, so unload the kernel
driver first (`sudo modprobe -r gvusb2`). One-time udev rule:
`sudo ./scripts/setup-linux.sh --userspace`.

## Roadmap

- **VBI lines**: test closed captions, S-Video, the Linux kernel driver and macOS.
- **Audio locked to the video clock on Linux and macOS.** On Windows it is on by default
  (an hour each in PAL and NTSC held 0.18 and 0.016 ms). The lock is in the library and
  runs on macOS with `gvusb2-capture --audio-lock resample`, but the gaps in the audio
  stream it relies on being filled are filled on Windows only, and nothing has been
  measured there. See [AV-LOCK.md](docs/AV-LOCK.md).
- **Linux**: the Rec. 601 level calibration in the kernel driver. It still starts with
  contrast 128, where the user-space core now uses calibrated values per standard.
- **macOS**: install and test the camera extension with a paid developer team; a Core
  Audio device for the line input; a signed and notarized package.
- **Packaging**: a prebuilt macOS build (Windows has one since 1.0.0), packages for Linux
  distributions, and CI in this repository.

## Why this project

- **Windows**: only the official I-O DATA driver exists. It is a WDM kernel driver with
  DirectShow filters and a Japanese-only installer gated behind the device serial
  number, last updated in 2022, with known problems (HVCI / memory-integrity conflicts,
  audio screeching after some Windows updates, the 25 / 29.97 fps presets missing in
  driver 1.12 and later).
- **Linux**: only an unmaintained 2019 out-of-tree kernel driver
  ([Isaac-Lozano/GV-USB2-Driver](https://github.com/Isaac-Lozano/GV-USB2-Driver)). No
  mainline kernel driver exists in any kernel version up to 7.1. A Rust kernel RFC
  (July 2026) is audio-only and unmerged.
- **macOS**: nothing at all. Requests have been open since 2021 (Isaac-Lozano issue #8);
  users were left with unstable VM passthrough.

Details and links: [docs/research/existing-drivers.md](docs/research/existing-drivers.md).

## Licence and acknowledgments

GPL-3.0-or-later. Details, and the licence of the Linux kernel driver:
[docs/LICENSING.md](docs/LICENSING.md). Credits:
[docs/ACKNOWLEDGMENTS.md](docs/ACKNOWLEDGMENTS.md).
