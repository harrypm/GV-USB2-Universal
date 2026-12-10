# GV-USB2 on macOS — install and use

Branch `macos-port`, 2026-12-10. How it works and measurements:
[MACOS-DRIVER.md](MACOS-DRIVER.md).

There are two ways to capture:

| | Command-line capture | "GV-USB2" camera (extension) |
|---|---|---|
| Use it in | Terminal, ffmpeg pipelines, scripts | any camera app: QuickTime, Photo Booth, OBS, Zoom, `ffmpeg -f avfoundation` |
| Video | raw UYVY 4:2:2 (to a file or a pipe) | 720x576 @ 25 / 720x480 @ 29.97, UYVY ('2vuy') |
| Audio | line input to a WAV file | not yet (camera extensions are video only) |
| Needs | Homebrew, no install, no admin | Xcode and a **paid** Apple Developer Program membership to build it |
| Status | working (tested 2026-12-10) | code tested against the stick, **not yet tested installed** |

Tested on macOS 15.8.2, Apple Silicon. Only one program can use the stick at a time:
quit a capture before starting another.

## 1. Command-line capture

```bash
brew install libusb pkgconf ffmpeg
git clone https://github.com/harrypm/GV-USB2-Universal && cd GV-USB2-Universal
git checkout macos-port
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

### Recording to FFV1 / Matroska with audio

```bash
./gvusb2-capture --pal -t 60 -a tape.wav -o - | ffmpeg -f rawvideo \
    -pixel_format uyvy422 -video_size 720x576 -framerate 25 -i - \
    -vf setfield=tff -c:v ffv1 -level 3 tape-video.mkv
```

The audio starts about 1 s before the first video frame, because the video start waits
for the decoder to lock. Both stop together, so the difference in length is the audio's
lead. Trim it when muxing:

```bash
V=$(ffprobe -v error -show_entries format=duration -of csv=p=0 tape-video.mkv)
A=$(ffprobe -v error -show_entries format=duration -of csv=p=0 tape.wav)
OFF=$(echo "$A - $V" | bc -l | xargs printf '%.3f')      # e.g. 0.950
ffmpeg -i tape-video.mkv -ss "$OFF" -i tape.wav -map 0:v -map 1:a \
    -c:v copy -c:a flac -shortest tape.mkv
```

This aligns to within a frame or so. It is not a measured A/V sync.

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
