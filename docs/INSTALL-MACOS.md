# GV-USB2 on macOS — install and use

Status as of 2026-12-10. How it works and measurements:
[MACOS-DRIVER.md](MACOS-DRIVER.md).

There are two ways to capture:

| | Command-line capture | "GV-USB2" camera (extension) |
|---|---|---|
| Use it in | Terminal, ffmpeg pipelines, scripts, **vrecord** (UVC input) | any camera app: QuickTime, Photo Booth, OBS, Zoom, `ffmpeg -f avfoundation` |
| Video | raw UYVY 4:2:2 (to a file or a pipe) | 720x576 @ 25 / 720x480 @ 29.97, UYVY ('2vuy') |
| Audio | line input: in the stream (`--mkv`) or to a WAV file | not yet (camera extensions are video only) |
| Needs | Homebrew, no install, no admin | Xcode and a **paid** Apple Developer Program membership to build it |
| Status | working (tested 2026-12-10) | code tested against the stick, **not yet tested installed** |

Tested on macOS 15.8.2, Apple Silicon. Only one program can use the stick at a time:
quit a capture before starting another.

## 1. Command-line capture

```bash
brew install libusb pkgconf ffmpeg
git clone https://github.com/harrypm/GV-USB2-Universal && cd GV-USB2-Universal
make                 # libgvusb2 + gvusb2-capture and the diagnostic tools
make check           # offline test, no device needed
```

No driver install: macOS leaves the stick to whatever program opens it.

```bash
./gvusb2-capture -t 10 -o clip.yuv          # 10 s, standard detected from the source
./gvusb2-capture --pal -t 10 -o clip.yuv -a clip.wav    # with the line audio
./gvusb2-capture -i svideo --ntsc -n 300 -o clip.yuv    # S-Video, NTSC, 300 frames
./gvusb2-capture --help                     # all options (controls, stats ...)
```

The raw file is headerless packed UYVY: 829,440 bytes per PAL frame and 691,200 per
NTSC frame, interlaced, top field first. To view it:

```bash
ffplay -f rawvideo -pixel_format uyvy422 -video_size 720x576 -framerate 25 clip.yuv
```

Live preview (NTSC: `--ntsc`, `720x480`, `30000/1001`):

```bash
./gvusb2-capture --pal -o - | ffplay -f rawvideo -pixel_format uyvy422 \
    -video_size 720x576 -framerate 25 -vf yadif -
```

### Picture and sound in one stream (`--mkv`)

`--mkv` writes a live Matroska stream instead of raw frames: the picture (rawvideo
UYVY, flagged interlaced, top field first, 4:3, BT.601 colour) and the line input (PCM
48 kHz stereo 16-bit) with timestamps. ffmpeg reads it from a pipe like any file, and the
capture stops when ffmpeg closes the pipe:

```bash
# watch and listen
./gvusb2-capture --mkv | ffplay -f matroska -vf yadif -

# record FFV1 / Matroska with the audio, in sync from the first frame
./gvusb2-capture --mkv | ffmpeg -f matroska -i - -t 60 \
    -c:v ffv1 -level 3 -g 1 -slices 24 -c:a pcm_s24le tape.mkv
```

How the timestamps are made (the same way as the Windows DirectShow filter): the first
frame and the first audio chunks are anchored to the Mac's clock, then video counts
frame periods (a dropped frame leaves a gap, never a shifted picture) and audio counts
samples. Time 0 is the start of the first frame; audio from before it is dropped to the
sample. The audio and the picture run on different clocks (the stick's crystal, the
source's line rate): measured on this stick, the audio drifts ~117 ms per hour against
the picture, so on long tapes the sync is right at the start and slips slowly (the same
holds on Windows and Linux; see MACOS-DRIVER.md §8). Other options: `--no-audio` (picture only), `--input svideo` (else the shared
controls' input, below), `--pal` / `--ntsc`
(default: detected), `-o FILE` (a FIFO works: it waits for its reader before taking the
stick).

Two more options are for programs that drive the stick:

```bash
./gvusb2-capture --list      # one line per stick plugged in; opens nothing (safe while capturing)
./gvusb2-capture --detect    # PAL, NTSC or none (no signal); exit 1 if it cannot open the stick
```

### Device controls, shared between programs

The stick serves one program at a time, but its controls do not need it. As the
Windows filter does with the registry, `gvusb2-capture` shares them through two small
files in `~/Library/Application Support/GV-USB2-Universal/`:

- `controls`: the device's settings, one `key=value` per line: `input` (`composite` or
  `svideo`), `brightness` (0..255, default 128), `contrast` (0..255, default 100),
  `saturation` (0..255, default 128), `hue` (0..255, default 128), `sharpness` (0..15,
  default 0). `gvusb2-capture` reads it when it starts and again every 250 ms while it
  captures, and applies a change at once (its log says which). Any program may write
  it; write the whole file and rename it into place.
- `status`: written by the capturing `gvusb2-capture` every 250 ms and once more when it
  stops (`streaming=0`): the time (`time_ms`, ms since 1970), its `pid`, the `standard`
  it captures in, the `input`, the signal (`present`, `locked`, `is50hz` for the
  source's field rate, `raw` STATUS1), and `frames` / `missing`. Treat it as current for
  3 s after `time_ms`.

```bash
# S-Video, a little brighter, for this capture and the next ones
printf 'input=svideo\nbrightness=150\ncontrast=100\nsaturation=128\nhue=128\nsharpness=0\n' \
    > /tmp/c && mv /tmp/c ~/Library/Application\ Support/GV-USB2-Universal/controls
cat ~/Library/Application\ Support/GV-USB2-Universal/status
```

`--input` and the picture options (`--brightness` ...) given on the command line win
over the file for that capture. `--no-shared` neither reads the file nor writes the
status. `GVUSB2_SHARED_DIR` names another folder (tests).

### In vrecord (no extension needed)

vrecord's Qt6 app on macOS lists the stick on the UVC tab when it finds
`gvusb2-capture` among its tools (for a checkout: its `bin/` folder) and a stick is
plugged in: **GV-USB2** for video, **GV-USB2 Audio** for the line input (picked with the
video). Preview, scopes and recordings run through `gvusb2-capture --mkv`, piped into
vrecord's ffmpeg. Size and rate on Auto take the source's standard (and the preview
follows a change between PAL and NTSC); 720x576 or 720x480 force PAL or NTSC.
Recordings are flagged interlaced, top field first. No admin password, no driver, no
Apple Developer membership.

vrecord's packages do not include `gvusb2-capture` yet. Besides its own tool folders,
VrecordQt6 1.2.0 looks for it on the `PATH`, then in `/opt/homebrew/bin` and
`/usr/local/bin` (read from its source, `qt6/src/Platform.cpp`; not yet tested with the
packaged app), so `sudo cp gvusb2-capture /usr/local/bin/` should be enough.

The UVC tab's **Device controls** are the stick's: the input (Composite / S-Video),
brightness, contrast, saturation, hue and sharpness write the shared `controls` file, so
they change a running preview or recording at once and stay for the next capture; the
status line shows the signal (locked or not, the standard captured, missing frames)
from the `status` file. The command line does the same:
`VrecordQt6 --cli uvc-controls input=S-Video brightness=140`.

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

## 2. The "GV-USB2" camera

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

(Or open `src/macos/GVUSB2.xcodeproj` in Xcode, pick your team under Signing &
Capabilities for the `GV-USB2` and `GVUSB2Camera` targets, and build `GV-USB2`.)

In the app, click **Install / Update**. macOS asks for approval: System Settings >
General > Login Items & Extensions > Camera Extensions, turn on **GV-USB2 Camera**. The
app's state line then shows "enabled".

The app must be in /Applications. macOS refuses to activate system extensions from
anywhere else.

### Use

With the stick plugged in, applications list a camera named **GV-USB2**. It appears and
disappears with the stick. It offers two formats, PAL 720x576 @ 25 and NTSC 720x480 @
29.97, and starts in the format of the source it last detected. Pick the format that
matches your source: a PAL source captured as NTSC (or the reverse) gives a wrong
picture, and the app's status line warns about it.

- **GV-USB2 app**: input (Composite / S-Video), brightness, contrast, saturation, hue and
  sharpness. Changes apply at once, also while another application is capturing, and
  are kept for every application. "Calibrated defaults" restores Rec. 601 levels. The
  preview shows the camera as any application sees it.
- **ffmpeg** (not yet tested with the installed extension):

  ```bash
  ffmpeg -f avfoundation -list_devices true -i ""
  ffmpeg -f avfoundation -framerate 25 -video_size 720x576 -pixel_format uyvy422 \
      -i "GV-USB2" -vf setfield=tff -c:v ffv1 -level 3 out.mkv
  ```

  ffmpeg's avfoundation input defaults to 29.97 fps, so give `-framerate 25` for PAL.

The application opens the stick only while it captures. When no application uses the
camera, `gvusb2-capture` works as before.

### Uninstall

In the app, **Uninstall**, then delete the app from /Applications.

### Troubleshooting

- Logs: `log stream --predicate 'subsystem == "gvusb2"' --level info`.
- Is the extension enabled? `systemextensionsctl list` should show
  `io.github.harrypm.gvusb2.camera` as `[activated enabled]`.
- "could not start: open: access denied": another program has the stick, for example a
  running `gvusb2-capture`.
- No camera listed: the stick isn't plugged in (the camera appears only with it), or the
  extension is waiting for approval.

## 3. Test tools (developers)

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
