# GV-USB2 on Windows — install and use

Status (2026-12-08): **working on real hardware** (Windows 10 19045, PAL and NTSC from a
DeckLink analog output; ffmpeg 9.0.1 and VrecordQt6 `--cli` recordings verified with
ffprobe / MediaInfo — see [WINDOWS-DRIVER.md](WINDOWS-DRIVER.md) §9). PAL preview
confirmed by hand in the VrecordQt6 window. A PAL ↔ NTSC change of the source ends the
running capture (see "Standard changes" below).

The GV-USB2 is not a USB Video Class device, so Windows has no driver for it. This
project drives it from user space (libusb over the libusbK / WinUSB drivers) and exposes
it as two ordinary DirectShow capture devices:

| Device name         | What it is                                       |
|---------------------|--------------------------------------------------|
| `GV-USB2`           | video, with two inputs: Composite (yellow RCA) and S-Video |
| `GV-USB2 Audio`     | stereo line input, PCM 48 kHz 16-bit             |

Composite and S-Video are inputs of the one video device, as on Linux, not devices of
their own. The input is chosen in VrecordQt6's UVC tab (Device controls → Input) or in
any program that offers a crossbar / input choice, and is saved for every program; a
running capture switches within half a second. Programs with no input choice (plain
ffmpeg) use the last one chosen. (Builds before 2026-12-09 listed "GV-USB2 Composite"
and "GV-USB2 S-Video": installing this one removes them, so choose "GV-USB2" again in
programs that remembered the old name.)

Video modes: 720x576 @ 25 fps (PAL, 50i) and 720x480 @ 29.97 fps (NTSC, 59.94i), UYVY
4:2:2 (the stick's own format, untouched) or YUY2, interlaced top field first. With no
mode chosen the filter offers the standard it detects on the input.

Any DirectShow program can use them: ffmpeg (`-f dshow`), VrecordQt6 (UVC tab), OBS
("Video Capture Device"), AmaRecTV, VirtualDub. One program at a time (the stick has one
USB connection; a second program gets "device busy").

Do not install the official I-O DATA driver alongside: it owns the same interfaces.

## 1. Bind the USB drivers (once, needs admin)

Use [Zadig](https://zadig.akeo.ie/) 2.9 or newer (it is also shipped with MISRC).

1. Plug the GV-USB2 into a USB 2.0 port on the computer (not a hub).
2. Start Zadig and allow it to run as administrator.
3. Menu **Options → List All Devices** (tick it). Leave "Ignore Hubs or Composite
   Parents" ticked.
4. In the device list pick **I-O DATA GV-USB2 (Interface 0)**. Check that the USB ID
   boxes read `04BB` `0532` `00`.
5. Driver box (right of the green arrow): **libusbK**. Click **Install Driver** (or
   **Replace Driver**). Wait for "The driver was installed successfully".
   **Not WinUSB:** this interface's default setting declares an interrupt endpoint with
   a packet size of 0, WinUSB refuses to start on it (Device Manager: code 10,
   "This device cannot start").
6. Pick **I-O DATA GV-USB2 (Interface 2)** (USB ID `04BB` `0532` `02`) and install
   **WinUSB** (tested) or **libusbK** (expected to work, not tested yet). This one is
   the audio.
7. Leave **Interface 1** alone.

The binding stays with that stick on that USB port; another port may need steps 4–6
again.

## 2. Install the filters

From a build folder (see "Building" below), in PowerShell:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\windows\install-windows.ps1 -Build build
```

This copies `gvusb2-dshow.dll` and `gvusb2-capture.exe` to
`%LOCALAPPDATA%\Programs\GV-USB2-Universal` and registers the three devices for the
current user (no admin). For all users, run it from an elevated PowerShell with
`-Machine` (installs to `%ProgramFiles%\GV-USB2-Universal`).

Check everything at any time (changes nothing):

```powershell
powershell -ExecutionPolicy Bypass -File scripts\windows\install-windows.ps1 -Check
```

It reports the installed files, the registration, and the driver on Interface 0 and
Interface 2 — including a driver that is bound but could not start.

Remove: same script with `-Uninstall` (close every program using the stick first).

## 3. Use it

### VrecordQt6

Input mode **UVC**, UVC tab → video device **GV-USB2** (choosing it selects the audio
device **GV-USB2 Audio**), Device controls → Input **Composite** or **S-Video**. Pick the format **uyvy422**, the size **720x576** (PAL) or
**720x480** (NTSC) and the rate **25** or **29.97**, and scan **Interlaced (top field
first)** — measured: the stick delivers top field first for both standards. Choose the
size rather than Auto: vrecord takes the colour tags and the aspect from the size.

The same from VrecordQt6's command line (nothing saved to your settings):

```text
Vrecord.exe --cli --scratch --set DEVICE_INPUT_CHOICE=3 ^
  --set "UVC_VIDEO_DEVICE=GV-USB2" --set "UVC_AUDIO_DEVICE=GV-USB2 Audio" ^
  --set UVC_FORMAT_CHOICE=uyvy422 --set UVC_SIZE_CHOICE=720x576 --set UVC_FPS_CHOICE=25 ^
  --set "UVC_SCAN_CHOICE=Interlaced (top field first)" preview 5 ";" record 20
```

### ffmpeg

```text
ffmpeg -f dshow -list_devices true -i dummy
ffmpeg -f dshow -list_options true -i video="GV-USB2"
ffmpeg -f dshow -video_size 720x576 -framerate 25 -pixel_format uyvy422 ^
       -i video="GV-USB2":audio="GV-USB2 Audio" ^
       -c:v ffv1 -level 3 -c:a pcm_s16le capture.mkv
```

For NTSC: `-video_size 720x480 -framerate 30000/1001`.

### Without DirectShow

`gvusb2-capture.exe` (installed next to the DLL) talks to the stick directly — useful to
tell a driver problem from a DirectShow one:

```text
gvusb2-capture -t 10 -o clip.uyvy -a clip.wav
ffplay -f rawvideo -pixel_format uyvy422 -video_size 720x576 -framerate 25 clip.uyvy
```

### A/V sync on long tapes

The stick's audio is sampled on its own clock, not locked to the video. Measured on one
stick against a DeckLink reference: audio starts about 14 ms after the video and drifts
toward leading it by about 22 ppm — roughly 80 ms per hour, past the usual 40 ms
audio-lead tolerance after about 40 minutes. Each stick (and temperature, and source
deck) differs. For long captures, check sync at the end of the file and correct the
audio rate in post if needed; the numbers, the reason and the correction command are in
[WINDOWS-DRIVER.md](WINDOWS-DRIVER.md) §7. Locking the audio to the video inside the
filter is planned.

### Standard changes

When the source changes between PAL and NTSC (locked for about 0.6 s), the filter first
asks the application whether it takes the other frame size while running (a DirectShow
dynamic format change, `IPin::QueryAccept`):

- **It does** (ffmpeg-ma with `-f dshow -allow_format_change 1`, which VrecordQt6's
  preview uses): the capture switches to the new standard and runs on - about 1 s
  without new frames, no restart, audio uninterrupted (log: "the capture switched to
  NTSC 720x480 and runs on"). Tested 2026-12-09.
- **It does not** (stock ffmpeg, recordings, most programs): the filter ends the capture
  (log: "the source changed to NTSC while capturing PAL - ending the stream"), so a
  recording stops there rather than recording a torn picture. Start it again; with the
  size and rate on Auto it opens in the new standard.

Pulling the stick out mid-capture also ends the capture instead of leaving the
application waiting.

VrecordQt6: with the UVC size and rate on Auto and "Follow the input signal" on, the
preview follows PAL/NTSC without a restart (needs its ffmpeg-ma with vrecord patch 0102;
with an older one it restarts the preview instead). Choosing GV-USB2 selects GV-USB2
Audio, and Input Mode UVC shows the device controls under the input preview.

### Picture controls and signal

**Levels are calibrated** (2026-12-09): at the default controls (brightness 0, contrast
100, hue 0, saturation 128) the stick delivers Rec. 601 levels - black 16, white 235,
colour bars within 1-2 codes - on PAL, and on NTSC with its 7.5 IRE setup removed
(black 16 = 7.5 IRE). The controls are trims around that; leave them at the defaults
unless a tape needs it. Measurements: `dev-notes/levels/`. A brightness / contrast set
before this calibration (to make up for it) now pushes the picture off: reset it
(`uvc-reset` below).

The input (Composite / S-Video), brightness, contrast (default 100), hue, saturation and
sharpness are standard DirectShow
video controls: VrecordQt6's UVC tab shows them under **Device controls** (from the build
after 2026-12-09), and OBS / AMCap show them in the device's properties. They are saved
for your user and used by every application, and they change a running capture within
half a second, even when another program is the one capturing. The signal line
(locked / no signal, PAL or NTSC) is only known while something captures: the panel does
not open the stick to ask. From the command line:

```text
Vrecord.exe --cli --scratch uvc-devices ";" set "UVC_VIDEO_DEVICE=GV-USB2" ";" uvc-controls
Vrecord.exe --cli --scratch uvc-devices ";" set "UVC_VIDEO_DEVICE=GV-USB2" ";" uvc-controls input=S-Video contrast=110
Vrecord.exe --cli --scratch uvc-devices ";" set "UVC_VIDEO_DEVICE=GV-USB2" ";" uvc-reset
```

(`--scratch` keeps vrecord's own settings file untouched, but an input or control you set
is still saved for the device. `uvc-devices` first: it refreshes the device list, so
the `set` finds "GV-USB2" even when the settings remember an older name.)

## Troubleshooting

The filters log to `%LOCALAPPDATA%\GV-USB2-Universal\gvusb2-dshow.log` (device opened,
detected standard, signal state, frame and drop counts at stop, and every error).
ffmpeg only says "Could not run graph" — the log says why.

| Log says | Do |
|----------|----|
| `no usable driver` | Step 1 (Zadig): libusbK on Interface 0, libusbK or WinUSB on Interface 2. `-Check` shows which one is missing or failed to start |
| `not found (is it plugged in?)` | Plug it in; check Device Manager for "I-O DATA GV-USB2" |
| `device busy` / `access denied` | Another program has the stick: close it. The stick serves **one program at a time**, and two Vrecord windows count as two programs (seen 2026-12-09: a second window got only "I/O error" while the first one's preview held the stick). VrecordQt6 builds from 2026-12-09 on name the holder in the preview message ("GV-USB2 is in use by ffmpeg-ma.exe (PID …), started by Vrecord.exe (PID …)"). (A build linked with stock libusb gets this on its own when the two interfaces use different drivers — see Building) |
| nothing in the log, ffmpeg says `Could not find video device with name [GV-USB2 Composite]` | The device is called "GV-USB2" since the one-device driver (the input is chosen on the device). Choose it again in the application; an older Vrecord window still open may write the old name back to its settings |
| `start audio: ... no usable driver` | Interface 2 still needs a driver (video works without it) |
| `the source is 60 Hz (NTSC)` while capturing PAL | Pick 720x480 @ 29.97 (or the other way round) |
| `NO SIGNAL on the input` | Wrong input (Composite vs S-Video) or no source playing |

## Building

MSYS2 UCRT64 shell:

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,libusb} patch make
scripts/windows/build-libusb.sh build/libusb      # patched static libusb 1.0.30
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build
```

`build-libusb.sh` downloads libusb 1.0.30 (SHA-256 checked), applies
`packaging/windows/libusb-1.0.30-composite-subapi.patch` and builds it static. Stock
libusb (1.0.30 and master as of 2026-12-08) opens every WinUSB-like interface once per
driver type in use, so with libusbK on Interface 0 and WinUSB on Interface 2 it opens
Interface 2 twice and fails "access denied". CMake picks `build/libusb` up by itself
and warns when it links stock libusb.

The DLL and the tool are linked statically (libusb, winpthread, libgcc, libstdc++):
they need nothing from MSYS2 at run time.
