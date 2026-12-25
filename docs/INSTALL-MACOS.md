# Installing the GV-USB2 driver on macOS

macOS has no driver for the GV-USB2 and leaves the stick to whatever program opens it.
That gives two ways to capture:

| | `gvusb2-capture` (command line) | "GV-USB2" camera (extension) |
|---|---|---|
| Use it in | **[Vrecord Qt6](https://github.com/harrypm/vrecord)**, Terminal, ffmpeg pipelines, scripts | Any camera application: QuickTime, Photo Booth, OBS, Zoom, `ffmpeg -f avfoundation` |
| Video | UYVY 4:2:2, raw or in a live Matroska stream, to a file or a pipe | 720x576 at 25 fps / 720x480 at 29.97 fps, UYVY ('2vuy') |
| Audio | Line input: in the stream (`--mkv`) or to a WAV file | Not yet (camera extensions carry video only) |
| Needs | Homebrew. No install, no admin password | Xcode and a **paid** Apple Developer Program membership to build it |
| State | Working | Code tested against the stick, **not yet tested installed** |

Vrecord Qt6 has native support for the first way: it runs `gvusb2-capture` itself and
shows the stick as a capture device with its controls. Start there unless you need the
stick in other camera applications.

Tested on macOS 15.8.2, Apple Silicon. How it works, with measurements:
[MACOS-DRIVER.md](MACOS-DRIVER.md).

## Contents

1. [Requirements](#requirements)
2. [Build](#build)
3. [Check that it works](#check-that-it-works)
4. [Vrecord Qt6](#vrecord-qt6)
5. [Command-line capture](#command-line-capture)
6. [Device controls](#device-controls)
7. [The "GV-USB2" camera](#the-gv-usb2-camera)
8. [Troubleshooting](#troubleshooting)
9. [Test tools (developers)](#test-tools-developers)

## Requirements

- An I-O DATA GV-USB2 (USB ID `04bb:0532`).
- A hi-speed USB connection that is not shared with other busy devices. The stick
  streams about 21 MB/s.
- [Homebrew](https://brew.sh/), for libusb and ffmpeg.
- Apple's command-line developer tools (`xcode-select --install`), for `make` and the
  compiler.

Only one program can use the stick at a time: stop a capture before starting another.

## Build

```bash
brew install libusb pkgconf ffmpeg
git clone https://github.com/harrypm/GV-USB2-Universal && cd GV-USB2-Universal
make                 # libgvusb2, gvusb2-capture and the diagnostic tools
make check           # offline tests, no device needed
```

There is nothing to install: no driver, no admin password. `gvusb2-capture` runs from
the folder it was built in.

## Check that it works

Plug in the GV-USB2 with a source playing on the composite input:

```bash
./gvusb2-capture --list      # one line per stick plugged in; opens nothing
./gvusb2-capture --detect    # PAL, NTSC or none (no signal)
./gvusb2-capture --mkv | ffplay -f matroska -vf yadif -     # watch and listen
```

## Vrecord Qt6

[Vrecord Qt6](https://github.com/harrypm/vrecord/releases) 1.2.0 or newer captures from
the stick with no camera extension, no driver and no Apple Developer membership.

**Setup.** Vrecord Qt6 lists the stick when it finds `gvusb2-capture` among its tools
and a stick is plugged in. Its packages do not include `gvusb2-capture` yet, so put the
one you built where Vrecord looks:

```bash
sudo cp gvusb2-capture /usr/local/bin/
```

Besides its own tool folders (for a source checkout: its `bin/` folder), Vrecord Qt6
looks on the `PATH`, then in `/opt/homebrew/bin` and `/usr/local/bin`. That list is read
from its source (`qt6/src/Platform.cpp`) and has not been tested with the packaged app
yet.

**Use.**

1. Set **Input Mode** to **UVC**.
2. On the UVC tab, pick the video device **GV-USB2**. That also picks **GV-USB2 Audio**,
   the line input.
3. Leave the size and rate on **Auto** to take the source's standard; the preview then
   follows a change between PAL and NTSC. 720x576 or 720x480 force PAL or NTSC.

Preview, scopes and recordings run through `gvusb2-capture --mkv`, piped into Vrecord's
ffmpeg. Recordings are flagged interlaced, top field first.

The UVC tab's **Device controls** are the stick's own: input (Composite / S-Video),
brightness, contrast, saturation, hue and sharpness. They change a running preview or
recording at once and stay for the next capture. The status line shows the signal:
locked or not, the standard captured, missing frames. From the command line:

```bash
VrecordQt6 --cli uvc-controls input=S-Video brightness=140
```

## Command-line capture

### Raw frames

```bash
./gvusb2-capture -t 10 -o clip.yuv                      # 10 s, standard detected from the source
./gvusb2-capture --pal -t 10 -o clip.yuv -a clip.wav    # with the line audio
./gvusb2-capture -i svideo --ntsc -n 300 -o clip.yuv    # S-Video, NTSC, 300 frames
./gvusb2-capture --help                                 # all options
```

The raw file is headerless packed UYVY, interlaced, top field first: 829,440 bytes per
PAL frame and 691,200 per NTSC frame. To view it:

```bash
ffplay -f rawvideo -pixel_format uyvy422 -video_size 720x576 -framerate 25 clip.yuv
```

Live preview of raw frames (for NTSC: `--ntsc`, `720x480`, `30000/1001`):

```bash
./gvusb2-capture --pal -o - | ffplay -f rawvideo -pixel_format uyvy422 \
    -video_size 720x576 -framerate 25 -vf yadif -
```

### Picture and sound in one stream (`--mkv`)

`--mkv` writes a live Matroska stream instead of raw frames: the picture (rawvideo UYVY,
flagged interlaced, top field first, 4:3, BT.601 colour) and the line input (PCM 48 kHz
stereo 16-bit), with timestamps. ffmpeg reads it from a pipe like any file, and the
capture stops when ffmpeg closes the pipe:

```bash
# watch and listen
./gvusb2-capture --mkv | ffplay -f matroska -vf yadif -

# record FFV1 / Matroska with the audio, in sync from the first frame
./gvusb2-capture --mkv | ffmpeg -f matroska -i - -t 60 \
    -c:v ffv1 -level 3 -g 1 -slices 24 -c:a pcm_s24le tape.mkv
```

Options: `--no-audio` (picture only), `--input svideo` (otherwise the input from the
shared controls, below), `--pal` / `--ntsc` (default: detected), `-o FILE` (a FIFO
works: it waits for its reader before taking the stick).

**Timestamps.** They are made the same way as in the Windows driver. The first frame and
the first audio chunks are anchored to the Mac's clock; after that, video counts frame
periods and audio counts samples. A dropped frame leaves a gap, never a shifted picture.
Time 0 is the start of the first frame; audio from before it is dropped to the sample.

**A/V sync on long tapes.** The audio and the picture run on different clocks (the
stick's crystal, the source's line rate). Measured on one stick, the audio drifts about
117 ms per hour against the picture, so on long tapes the sync is right at the start and
slips slowly. The same holds on Windows and Linux. See
[MACOS-DRIVER.md §8](MACOS-DRIVER.md#8-open-items).

### Raw video and a separate WAV

The older way, still there: raw frames to the pipe, the audio to a WAV file.

```bash
./gvusb2-capture --pal -t 60 -a tape.wav -o - | ffmpeg -f rawvideo \
    -pixel_format uyvy422 -video_size 720x576 -framerate 25 -i - \
    -vf setfield=tff -c:v ffv1 -level 3 tape-video.mkv
```

Here the audio starts about 1 s before the first video frame, because the video start
waits for the decoder to lock. Both stop together, so the difference in length is the
audio's lead. Trim it when muxing:

```bash
V=$(ffprobe -v error -show_entries format=duration -of csv=p=0 tape-video.mkv)
A=$(ffprobe -v error -show_entries format=duration -of csv=p=0 tape.wav)
OFF=$(echo "$A - $V" | bc -l | xargs printf '%.3f')      # e.g. 0.950
ffmpeg -i tape-video.mkv -ss "$OFF" -i tape.wav -map 0:v -map 1:a \
    -c:v copy -c:a flac -shortest tape.mkv
```

This aligns to within a frame or so. It is not a measured A/V sync; `--mkv` does the
alignment for you.

## Device controls

The stick serves one program at a time, but its controls do not need the stick.
`gvusb2-capture` shares them through two small files in
`~/Library/Application Support/GV-USB2-Universal/` (the Windows driver does the same
with the registry):

- **`controls`**: the device's settings, one `key=value` per line.

  | Key | Values | Default |
  |---|---|---|
  | `input` | `composite` or `svideo` | `composite` |
  | `brightness` | 0 to 255 | 128 |
  | `contrast` | 0 to 255 | 100 |
  | `saturation` | 0 to 255 | 128 |
  | `hue` | 0 to 255 | 128 |
  | `sharpness` | 0 to 15 | 0 |

  `gvusb2-capture` reads the file when it starts and again every 250 ms while it
  captures, and applies a change at once (its log says which). Any program may write it:
  write the whole file and rename it into place.
- **`status`**: written by the capturing `gvusb2-capture` every 250 ms, and once more
  when it stops (`streaming=0`). It holds the time (`time_ms`, ms since 1970), the `pid`,
  the `standard` captured, the `input`, the signal (`present`, `locked`, `is50hz` for the
  source's field rate, `raw` STATUS1), and `frames` / `missing`. Treat it as current for
  3 s after `time_ms`.

```bash
# S-Video, a little brighter, for this capture and the next ones
printf 'input=svideo\nbrightness=150\ncontrast=100\nsaturation=128\nhue=128\nsharpness=0\n' \
    > /tmp/c && mv /tmp/c ~/Library/Application\ Support/GV-USB2-Universal/controls
cat ~/Library/Application\ Support/GV-USB2-Universal/status
```

At the defaults the stick delivers Rec. 601 levels (black 16, white 235).

`--input` and the picture options (`--brightness` and the others) on the command line
win over the file for that capture. `--no-shared` neither reads the file nor writes the
status. `GVUSB2_SHARED_DIR` names another folder, for tests.

## The "GV-USB2" camera

A Core Media I/O camera extension that makes the stick a camera in every application.
Its code is tested against the stick, but it has **not been tested installed** yet:
installing it needs a paid developer team.

### Requirements

- macOS 13 or later, Xcode (built with 26.3), Homebrew `libusb`.
- **A team in the paid Apple Developer Program.** The app installs a system extension,
  and free Personal Teams can't sign one. Xcode says *"Personal development teams ...
  do not support the System Extension capability"*.

### Build and install

```bash
brew install libusb
cp src/macos/Config/Local.xcconfig.example src/macos/Config/Local.xcconfig
#   edit: DEVELOPMENT_TEAM = <your team ID>
#   and, unless you are on the project's team, GVUSB2_BUNDLE_ID = <an id of yours>
xcodebuild -project src/macos/GVUSB2.xcodeproj -scheme GV-USB2 -configuration Release \
    -derivedDataPath build/macos -allowProvisioningUpdates build
ditto build/macos/Build/Products/Release/GV-USB2.app /Applications/GV-USB2.app
open /Applications/GV-USB2.app
```

Or open `src/macos/GVUSB2.xcodeproj` in Xcode, pick your team under Signing &
Capabilities for the `GV-USB2` and `GVUSB2Camera` targets, and build `GV-USB2`.

In the app, click **Install / Update**. macOS asks for approval: in System Settings >
General > Login Items & Extensions > Camera Extensions, turn on **GV-USB2 Camera**. The
app's state line then shows "enabled".

The app must be in /Applications. macOS refuses to activate system extensions from
anywhere else.

### Use

With the stick plugged in, applications list a camera named **GV-USB2**. It appears and
disappears with the stick. It offers two formats, PAL 720x576 at 25 fps and NTSC 720x480
at 29.97 fps, and starts in the format of the source it last detected. Pick the format
that matches your source: a PAL source captured as NTSC (or the reverse) gives a wrong
picture, and the app's status line warns about it.

- **GV-USB2 app**: input (Composite / S-Video), brightness, contrast, saturation, hue and
  sharpness. Changes apply at once, also while another application is capturing, and
  are kept for every application. "Calibrated defaults" restores Rec. 601 levels. The
  preview shows the camera as any application sees it. The camera keeps its own
  settings: it does not use the shared `controls` file above yet.
- **ffmpeg** (not yet tested with the installed extension):

  ```bash
  ffmpeg -f avfoundation -list_devices true -i ""
  ffmpeg -f avfoundation -framerate 25 -video_size 720x576 -pixel_format uyvy422 \
      -i "GV-USB2" -vf setfield=tff -c:v ffv1 -level 3 out.mkv
  ```

  ffmpeg's avfoundation input defaults to 29.97 fps, so give `-framerate 25` for PAL.

The camera opens the stick only while an application captures from it. When no
application uses the camera, `gvusb2-capture` works as before.

### Uninstall

In the app, click **Uninstall**, then delete the app from /Applications.

## Troubleshooting

| Symptom | Cause and fix |
|---|---|
| "access denied", "device busy", "in use by another program" | Another program has the stick, for example a running `gvusb2-capture`, a Vrecord preview or the camera. Stop it. |
| "GV-USB2 not found (is it plugged in?)", or `--list` prints nothing | The stick isn't plugged in. |
| `--detect` says `none` | No signal: wrong input (composite or S-Video), or no source playing. |
| Vrecord Qt6 does not list GV-USB2 | It did not find `gvusb2-capture`, or no stick is plugged in. See [Vrecord Qt6](#vrecord-qt6). |
| No "GV-USB2" camera listed | The stick isn't plugged in (the camera appears only with it), or the extension is waiting for approval in System Settings. |

For the camera extension:

- Logs: `log stream --predicate 'subsystem == "gvusb2"' --level info`.
- Is the extension enabled? `systemextensionsctl list` should show
  `io.github.harrypm.gvusb2.camera` as `[activated enabled]`.

## Test tools (developers)

Both run from the build folder against a plugged-in stick, without installing anything
and with no team needed:

```bash
xcodebuild -project src/macos/GVUSB2.xcodeproj -scheme gvusb2-cmio-selftest \
    -derivedDataPath build/macos build
build/macos/Build/Products/Debug/gvusb2-cmio-selftest --seconds 6 --dump /tmp/f.yuv

xcodebuild -project src/macos/GVUSB2.xcodeproj -scheme gvusb2-cmio-harness \
    -derivedDataPath build/macos build
build/macos/Build/Products/Debug/gvusb2-cmio-harness
```

`gvusb2-cmio-selftest` checks the extension's frame path (rate, pixel format, format
descriptions, byte-exact copies, timestamps). `gvusb2-cmio-harness` drives the
extension's provider, device and stream code (presence, standard probe, properties,
streaming, live controls, format and input changes, stop). Each ends with
`RESULT PASS` or `RESULT FAIL`. Most checks need a source on composite; a PAL source is
best.

After editing `src/macos/project.yml`, regenerate the project with
`brew install xcodegen && (cd src/macos && xcodegen generate)`.
