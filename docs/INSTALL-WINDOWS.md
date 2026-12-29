# Installing the GV-USB2 driver on Windows

The GV-USB2 is not a USB Video Class device, so Windows has no driver for it. This
project drives it from user space (libusb on the libusbK / WinUSB drivers) and gives you
two ordinary DirectShow capture devices:

| Device name     | What it is                                                         |
|-----------------|--------------------------------------------------------------------|
| `GV-USB2`       | Video, with two inputs: Composite (yellow RCA) and S-Video         |
| `GV-USB2 Audio` | Stereo line input, PCM 48 kHz 16-bit                               |

Video modes: 720x576 at 25 fps (PAL, 50i) and 720x480 at 29.97 fps (NTSC, 59.94i), UYVY
4:2:2 (the stick's own format, untouched) or YUY2, interlaced, top field first. With no
mode chosen, the device offers the standard it detects on the input.

Any DirectShow program can use them. **[Vrecord](https://github.com/harrypm/vrecord)**
has native support for this driver and is the capture application it is tested with;
ffmpeg (`-f dshow`) is tested too. OBS ("Video Capture Device"), AmaRecTV and VirtualDub
list the same devices.

How it works, with measurements: [WINDOWS-DRIVER.md](WINDOWS-DRIVER.md).

## Contents

1. [Requirements](#requirements)
2. [Step 1: bind the USB drivers](#step-1-bind-the-usb-drivers)
3. [Step 2: download or build](#step-2-download-or-build)
4. [Step 3: install the capture devices](#step-3-install-the-capture-devices)
5. [Check that it works](#check-that-it-works)
6. [Using the GV-USB2](#using-the-gv-usb2)
7. [Standard changes (PAL / NTSC)](#standard-changes-pal--ntsc)
8. [A/V sync on long tapes](#av-sync-on-long-tapes)
9. [Updating and uninstalling](#updating-and-uninstalling)
10. [Troubleshooting](#troubleshooting)

## Requirements

- An I-O DATA GV-USB2 (USB ID `04bb:0532`).
- 64-bit Windows. Tested on Windows 10 (build 19045); other versions are expected to
  work but haven't been tested yet.
- A **USB 2.0 port on the computer**, not a hub. The stick streams about 21 MB/s.
- Administrator rights once, for the USB driver step.
- Nothing else for the [release download](https://github.com/harrypm/GV-USB2-Universal/releases/latest). To build it yourself:
  [MSYS2](https://www.msys2.org/).
- **Not** the official I-O DATA driver: it owns the same USB interfaces. Uninstall it
  first.

The capture devices are 64-bit: a 32-bit capture program does not see them.

## Step 1: bind the USB drivers

Once per stick and USB port, with [Zadig](https://zadig.akeo.ie/) 2.9 or newer.

1. Plug the GV-USB2 into a USB 2.0 port on the computer.
2. Start Zadig and allow it to run as administrator.
3. Tick **Options → List All Devices**. Leave "Ignore Hubs or Composite Parents"
   ticked.
4. In the device list, pick **I-O DATA GV-USB2 (Interface 0)**. The USB ID boxes read
   `04BB` `0532` `00`.
5. In the driver box (right of the green arrow), choose **libusbK** and click **Install
   Driver** (or **Replace Driver**). Wait for "The driver was installed successfully".
6. Pick **I-O DATA GV-USB2 (Interface 2)** (USB ID `04BB` `0532` `02`) and install
   **WinUSB**. This interface is the audio.
7. Leave **Interface 1** alone.

Interface 0 needs libusbK, not WinUSB: WinUSB refuses to start on it (Device Manager
shows code 10, "This device cannot start"). The reason is in
[WINDOWS-DRIVER.md §2](WINDOWS-DRIVER.md#2-usb-drivers--why-libusbk-on-interface-0). On
Interface 2, WinUSB is the tested choice; libusbK is expected to work but hasn't been
tested.

The binding belongs to that stick on that USB port. On another port, repeat steps 4 to 6.

## Step 2: download or build

### Download

From the [latest release](https://github.com/harrypm/GV-USB2-Universal/releases/latest), download
`GV-USB2-Universal-<version>-windows-x64.zip`, right-click it and choose **Extract All**.
The folder holds `gvusb2-dshow.dll`, `gvusb2-capture.exe`, `install-windows.ps1`, a
README with these steps, the licences and `SHA256SUMS.txt`. The release page's
`SHA256SUMS.txt` has the zip's checksum; `Get-FileHash <zip>` in PowerShell shows yours.

### Build it yourself

In an **MSYS2 UCRT64** shell, from the top folder of this repository:

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,libusb} patch make
scripts/windows/build-libusb.sh build/libusb      # patched static libusb 1.0.30
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build                            # offline tests, no device needed
```

This gives `build/gvusb2-dshow.dll` and `build/gvusb2-capture.exe`. Both are linked
statically (libusb, winpthread, libgcc, libstdc++) and need nothing from MSYS2 at run
time.

`build-libusb.sh` downloads libusb 1.0.30 (SHA-256 checked), applies
`packaging/windows/libusb-1.0.30-composite-subapi.patch` and builds it static. The patch
is needed: with libusbK on Interface 0 and WinUSB on Interface 2, stock libusb opens
Interface 2 twice and fails with "access denied"
([WINDOWS-DRIVER.md §3](WINDOWS-DRIVER.md#3-the-libusb-patch)). CMake picks
`build/libusb` up by itself and warns when it links stock libusb instead.

## Step 3: install the capture devices

In PowerShell, in the folder extracted from the release zip:

```powershell
powershell -ExecutionPolicy Bypass -File .\install-windows.ps1
```

If you built it yourself, from the top folder of this repository instead:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\windows\install-windows.ps1 -Build build
```

This copies `gvusb2-dshow.dll` and `gvusb2-capture.exe` to
`%LOCALAPPDATA%\Programs\GV-USB2-Universal` and registers the two devices for the
current user. It needs no administrator rights.

To install for all users instead, run it from an elevated PowerShell with `-Machine`. It
then installs to `%ProgramFiles%\GV-USB2-Universal`.

## Check that it works

```powershell
powershell -ExecutionPolicy Bypass -File .\install-windows.ps1 -Check
```

(In a checkout of this repository: `scripts\windows\install-windows.ps1 -Check`.) This
changes nothing. It reports the installed files, the registered devices, the chosen
video input, and the USB driver on Interface 0 and Interface 2, including a driver that
is bound but could not start.

Then, with a source playing, list the devices and record ten seconds with ffmpeg:

```text
ffmpeg -f dshow -list_devices true -i dummy
ffmpeg -f dshow -video_size 720x576 -framerate 25 -pixel_format uyvy422 ^
       -i video="GV-USB2":audio="GV-USB2 Audio" -t 10 ^
       -c:v ffv1 -level 3 -c:a pcm_s16le test.mkv
```

For NTSC: `-video_size 720x480 -framerate 30000/1001`.

## Using the GV-USB2

One program at a time: the stick has one USB connection, and a second program gets
"device busy". Two windows of the same program count as two.

### Vrecord

[Vrecord](https://github.com/harrypm/vrecord/releases) 1.2.0 or newer (its Qt6 application).

1. Set **Input Mode** to **UVC**.
2. On the UVC tab, pick the video device **GV-USB2**. Choosing it selects the audio
   device **GV-USB2 Audio**.
3. Under **Device controls**, set **Input** to **Composite** or **S-Video**.
4. For a recording, pick the format **uyvy422**, the size **720x576** (PAL) or
   **720x480** (NTSC), the rate **25** or **29.97**, and the scan **Interlaced (top field
   first)**. Choose the size rather than Auto: Vrecord takes the colour tags and the
   aspect from the size.

The device controls sit under the input preview. With the size and rate on **Auto** and
**Follow the input signal** on, the preview follows a PAL / NTSC change of the source
without a restart.

The same from Vrecord's command line (nothing is saved to your settings):

```text
Vrecord.exe --cli --scratch --set DEVICE_INPUT_CHOICE=3 ^
  --set "UVC_VIDEO_DEVICE=GV-USB2" --set "UVC_AUDIO_DEVICE=GV-USB2 Audio" ^
  --set UVC_FORMAT_CHOICE=uyvy422 --set UVC_SIZE_CHOICE=720x576 --set UVC_FPS_CHOICE=25 ^
  --set "UVC_SCAN_CHOICE=Interlaced (top field first)" preview 5 ";" record 20
```

### ffmpeg

```text
ffmpeg -f dshow -list_options true -i video="GV-USB2"
ffmpeg -f dshow -video_size 720x576 -framerate 25 -pixel_format uyvy422 ^
       -i video="GV-USB2":audio="GV-USB2 Audio" ^
       -c:v ffv1 -level 3 -c:a pcm_s16le capture.mkv
```

ffmpeg has no input choice: it captures from the input chosen last (see below).

### Without DirectShow

`gvusb2-capture.exe`, installed next to the DLL, talks to the stick directly. Use it to
tell a driver problem from a DirectShow one:

```text
gvusb2-capture -t 10 -o clip.uyvy -a clip.wav
ffplay -f rawvideo -pixel_format uyvy422 -video_size 720x576 -framerate 25 clip.uyvy
```

### Input, picture controls and signal

Composite and S-Video are inputs of the one video device, not devices of their own. The
input and the picture controls (brightness, contrast, hue, saturation, sharpness) are
standard DirectShow controls:

- Vrecord shows them on the UVC tab under **Device controls**. OBS and AMCap show
  them in the device's properties.
- They are saved for your user and used by every program.
- A change reaches a running capture within half a second, even when another program is
  the one capturing.
- A program with no input choice (plain ffmpeg) uses the input chosen last.

**Levels are calibrated.** At the default controls (brightness 0, contrast 100, hue 0,
saturation 128) the stick delivers Rec. 601 levels: black 16, white 235, colour bars
within 1 to 2 codes. That holds on PAL, and on NTSC with its 7.5 IRE setup removed
(black 16 = 7.5 IRE). The controls are trims around that, so leave them at the defaults
unless a tape needs it. Measurements: [dev-notes/levels/](../dev-notes/levels/README.md).

The signal line (locked or no signal, PAL or NTSC) is only known while something
captures: the controls panel does not open the stick to ask.

From Vrecord's command line:

```text
Vrecord.exe --cli --scratch uvc-devices ";" set "UVC_VIDEO_DEVICE=GV-USB2" ";" uvc-controls
Vrecord.exe --cli --scratch uvc-devices ";" set "UVC_VIDEO_DEVICE=GV-USB2" ";" uvc-controls input=S-Video contrast=110
Vrecord.exe --cli --scratch uvc-devices ";" set "UVC_VIDEO_DEVICE=GV-USB2" ";" uvc-reset
```

`--scratch` keeps Vrecord's own settings file untouched, but an input or control you set
is still saved for the device. `uvc-devices` comes first because it refreshes the device
list. `uvc-reset` puts the controls back to the calibrated defaults.

## Standard changes (PAL / NTSC)

When the source changes between PAL and NTSC and the new signal has been locked for
about 0.6 s, the device asks the capturing program whether it takes the other frame size
while running (a DirectShow dynamic format change, `IPin::QueryAccept`):

- **The program accepts** (Vrecord's preview, or its ffmpeg-ma with
  `-f dshow -allow_format_change 1`): the capture switches to the new standard and runs
  on. There is about 1 s without new frames, no restart, and the audio is uninterrupted.
  The log says "the capture switched to NTSC 720x480 and runs on".
- **The program does not** (stock ffmpeg, recordings, most programs): the device ends the
  capture, so a recording stops there instead of recording a torn picture. The log says
  "the source changed to NTSC while capturing PAL - ending the stream". Start again: with
  the size and rate on Auto it opens in the new standard.

Pulling the stick out during a capture also ends the capture, instead of leaving the
program waiting.

## A/V sync on long tapes

The stick samples its audio on its own clock, not locked to the video. Measured on one
stick against a DeckLink reference: the audio starts about 14 ms after the video and
drifts toward leading it by about 22 ppm. That is roughly 80 ms per hour, and passes the
usual 40 ms audio-lead tolerance after about 40 minutes. Each stick differs, and so do
temperature and the source deck.

With the lock below switched off, check sync at the end of a long file and correct the
audio rate afterwards if needed. The numbers, the reason and the correction command are
in [WINDOWS-DRIVER.md §7](WINDOWS-DRIVER.md#7-av-timing-offset-and-drift).

**The driver locks the audio to the video (on by default).** It converts the audio to
the video clock while capturing, so the two do not drift apart and no correction is
needed afterwards. Measured on a stick: an hour in PAL held sync within 0.18 ms, an hour
in NTSC within 0.016 ms ([AV-LOCK.md](AV-LOCK.md)). `gvusb2-dshow.log` shows
`lock to the video clock: resample` when a capture starts and, about 23 s in,
`audio lock: locked` with the correction in ppm.

To turn it off (the audio then comes as the stick samples it, with the drift above):

```powershell
reg add "HKCU\Software\GV-USB2-Universal" /v AudioLock /t REG_DWORD /d 0 /f
```

To turn it on again, delete the value or set it to `1`. It takes effect the next time a
capture starts.

## Updating and uninstalling

**Update:** close every program using the GV-USB2, then get the newer version
([Step 2](#step-2-download-or-build)) and install it
([Step 3](#step-3-install-the-capture-devices)). The installer replaces the installed
files. The USB driver binding from Step 1 stays.

**Uninstall:** close every program using the stick, then:

```powershell
powershell -ExecutionPolicy Bypass -File .\install-windows.ps1 -Uninstall
```

(Or `scripts\windows\install-windows.ps1 -Uninstall` in a checkout.)

Add `-Machine` (elevated) if you installed for all users. This unregisters the devices
and removes the installed folder. The libusbK / WinUSB binding from Step 1 is separate
and stays. To remove it too, uninstall the two GV-USB2 interfaces in Device Manager with
"Delete the driver software for this device" ticked.

## Troubleshooting

Start with the `-Check` report. The devices also log to
`%LOCALAPPDATA%\GV-USB2-Universal\gvusb2-dshow.log`: device opened, detected standard,
signal state, frame and drop counts at stop, and every error. ffmpeg only says "Could not
run graph"; the log says why.

| The log or the program says | Cause and fix |
|---|---|
| `no usable driver` | [Step 1](#step-1-bind-the-usb-drivers): libusbK on Interface 0, WinUSB on Interface 2. `-Check` shows which one is missing or failed to start. |
| `not found (is it plugged in?)` | Plug the stick in. Device Manager should list "I-O DATA GV-USB2". |
| `device busy` / `access denied` / "I/O error" | Another program has the stick: close it. The stick serves one program at a time, and two Vrecord windows count as two programs. Vrecord names the program holding it in the preview message. |
| `device busy` with nothing else running | A build of your own linked stock libusb. Build the patched one ([Step 2](#build-it-yourself)), or use the release download. |
| `start audio: ... no usable driver` | Interface 2 still needs a driver. Video works without it. |
| `the source is 60 Hz (NTSC)` while capturing PAL | Pick 720x480 at 29.97, or the other way round. |
| `NO SIGNAL on the input` | Wrong input (Composite or S-Video), or no source playing. |
| `Could not find video device with name [GV-USB2 Composite]`, nothing in the log | The device is called "GV-USB2"; the input is chosen on the device. An early build listed one device per input. Choose "GV-USB2" again in the program. |
| `-Check` lists "old device still registered: GV-USB2 S-Video" | An early build registered it. Run the installer again. |
| The installer cannot replace a file | A program still has the DLL loaded. Close every program using the GV-USB2 and run it again. |
| The picture is too bright or too dark at the defaults | A brightness or contrast set before the levels were calibrated. Reset the controls (`uvc-reset`, or the defaults in the program's device properties). |

When reporting a problem, include the `-Check` output and `gvusb2-dshow.log`.
