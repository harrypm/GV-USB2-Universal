# Changelog

## Unreleased (1.1.0)

### VBI lines

- VBI frame mode: 720x608 (PAL) and 720x512 (NTSC), the 16 VBI lines of each field as 32
  rows above the picture (the D-10 / IMX rasters). See [VBI lines](README.md#vbi-lines).
- Windows: the DirectShow device lists the two sizes after the normal ones (UYVY and
  YUY2), so a program that does not ask for a size still gets the picture.
- `gvusb2-capture --vbi` (raw or `--mkv`; Matroska display aspect 24:19 PAL, 5:4 NTSC).
- Linux kernel driver and macOS camera extension: the same frames (not yet tested on a
  stick).
- `gvusb2-vbi-probe` checks the mode on a stick; `tests/test-vbi.c` without one.
- Tested on Windows in PAL and NTSC: VITC read from every frame, WSS on line 23 (PAL).

## 1.0.0 - 2026-12-29

First release. Drivers for the I-O DATA GV-USB2 (USB `04bb:0532`) on Linux, Windows and
macOS: PAL 720x576 at 25 fps and NTSC 720x480 at 29.97 fps, interlaced, top field first,
8-bit 4:2:2 UYVY as the stick delivers it; Composite and S-Video inputs; stereo line
audio, 48 kHz 16-bit. Release notes with the setup steps:
[docs/releases/v1.0.0.md](docs/releases/v1.0.0.md).

### Linux

- Kernel driver `gvusb2`: a V4L2 video device "GV-USB2" and an ALSA card `GVUSB2`.
  UYVY or YUYV, PAL / NTSC detected, Composite / S-Video, picture controls.
- `scripts/setup-linux.sh`: installs the packages it needs (Debian, Ubuntu, Linux Mint,
  Fedora, openSUSE, Arch), builds and installs the driver through DKMS, replaces an
  earlier version, verifies; `--check`, `--reload`, `--uninstall`.
- Tested on Linux Mint 21.3, kernel 5.15, x86_64.

### Windows

- DirectShow capture devices **GV-USB2** (Composite and S-Video as its inputs) and
  **GV-USB2 Audio**, in user space on libusb (libusbK on Interface 0, WinUSB on
  Interface 2) with a patched static libusb 1.0.30.
- UYVY or YUY2. The input and the picture controls are standard DirectShow controls,
  saved for the user and applied to a running capture.
- A PAL / NTSC change of the source switches a running capture when the program accepts
  the new format, and ends the stream when it does not. Unplugging ends the capture.
- Audio locked to the video clock by default, so long captures hold sync (an hour
  measured within 0.18 ms in PAL and 0.016 ms in NTSC); gaps in the audio stream are
  filled. Off with `AudioLock` = 0.
- Installer for the current user without administrator rights (`-Machine` for all
  users), with `-Check` and `-Uninstall`.
- Prebuilt download: `GV-USB2-Universal-1.0.0-windows-x64.zip`.
- Tested on Windows 10, build 19045.

### macOS

- `gvusb2-capture`: captures with no driver install, raw UYVY or a live Matroska stream
  with the audio, to a file or a pipe. Vrecord uses it directly.
- Core Media I/O camera extension "GV-USB2": written and tested against the stick, not
  yet tested installed (signing needs a paid Apple Developer Program team).
- Tested on macOS 15.8.2, Apple Silicon.

### All systems

- `libgvusb2`, the user-space core (Windows, macOS, tools).
- Calibrated levels on Windows and macOS: at the default controls, Rec. 601 black 16 and
  white 235, on PAL and on NTSC with its 7.5 IRE setup removed.
- `gvusb2-capture` (`--audio-lock off|resample|slip`, `--mkv`, `--detect`, `--list`).

### Known limits

See [README.md](README.md#known-limits): no VBI capture yet (planned for 1.1.0), the
audio lock is Windows-only, the stick now and then swaps the left and right audio
channels until it is unplugged, and the test coverage is one PC per system and one
stick.