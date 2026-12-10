# GV-USB2 on macOS — how the driver works

Written 2026-12-10 alongside the first build (branch `macos-port`, from `windows-port`).
Install and use: [INSTALL-MACOS.md](INSTALL-MACOS.md). Device protocol:
[hardware/usb-protocol-notes.md](hardware/usb-protocol-notes.md). Windows counterpart:
[WINDOWS-DRIVER.md](WINDOWS-DRIVER.md).

**Status:** the capture path and the camera extension's code are verified against the
stick on macOS 15.8.2 (Apple Silicon) by two test tools (§7). The extension has **not yet
run installed**: installing it needs a team in the paid Apple Developer Program, and the
team this was built with is a free Personal Team (§6).

## 1. Shape

```
 any camera application (QuickTime, Photo Booth, OBS, ffmpeg -f avfoundation, Zoom ...)
   |  camera "GV-USB2": 720x576 @ 25 (PAL) / 720x480 @ 29.97 (NTSC), '2vuy' (UYVY)
   v
 Core Media I/O  ->  GVUSB2Camera.systemextension  (src/macos/Extension, Swift, sandboxed)
   |  opened only while a client streams (GVDeviceSource)
   v
 libgvusb2         (src/libgvusb2, C11, the same core as the Linux tools and Windows DLL)
   v
 libusb 1.0.30 (static, unpatched)  ->  IOKit (no kernel driver claims 04bb:0532)

 GV-USB2.app (src/macos/App): installs the extension, sets input + picture controls
 through custom CMIO properties, previews the camera. Applications don't need it running.

 gvusb2-capture (src/tools): raw UYVY + WAV capture from the command line, no install.
```

## 2. USB on macOS

- No kernel driver claims the GV-USB2's interfaces, so libusb opens and claims them
  directly: no Zadig step (Windows), no udev rule or module unload (Linux), no admin
  rights, no libusb patch. The video interface (0, altsetting 5, isoc 0x82) and the audio
  interface (2, isoc 0x84) both work; macOS's USB audio driver does not take interface 2.
- First runs, 2026-12-10: `gvusb2-capture` 10 s PAL free-run, 241 frames, 0 dropped / 0
  desyncs / 0 iso / 0 URB errors; 3 s line audio, 0 iso errors / 0 overruns; with SMPTE
  bars on composite, PAL detected and the picture correct (colour, full 576 lines).
- The default transfer geometry (16 transfers x 64 packets) needs no tuning here (the
  256 KB limit was the Linux machine's SWIOTLB).
- The extension and its test tools link Homebrew's static `libusb-1.0.a`. It is arm64
  only and built for macOS 15 (the linker warns about objects newer than the 13.0
  deployment target). A distributable build needs libusb built universal with
  `MACOSX_DEPLOYMENT_TARGET=13.0` (§8).

## 3. The camera extension (src/macos/Extension)

A Core Media I/O camera extension (macOS 12.3+), the replacement for DAL plug-ins (which
macOS 14 no longer loads). It runs as a system extension in its own sandbox with
`com.apple.security.device.usb`, and links libgvusb2 itself, so applications get the
stick's frames from it directly, with no helper process.

- **Provider** (`GVProviderSource`): adds the "GV-USB2" device while a stick is plugged in
  and removes it when the stick is pulled, like a USB webcam. Presence is polled once a
  second from libusb's device list (`GVPresence`), which opens no device, so command-line
  tools can use the stick while the extension watches.
- **Device** (`GVDeviceSource`): stable device and stream UUIDs, so applications remember
  the camera across runs and replugs. Transport type USB, model "I-O DATA GV-USB2".
  - The stick is opened only while a client streams, as on Windows. Start = open, set up
    with the client's standard and the saved input, apply the saved controls, stream
    (measured: 915–972 ms, most of it the decoder lock wait). Stop = close.
  - **Standard probe**: when the stick appears and nothing streams, the device is opened
    for up to 1.5 s to detect the source's standard; that format becomes the active one,
    so applications that take the active format get the right raster. The last standard
    seen is kept.
  - **Monitor** while streaming, once a second: `gvusb2_check_stream`, and the input
    signal (changes are logged and shown in the status). If every transfer has died
    while the stick is still plugged in, the device is closed and reopened every 2 s
    until frames flow again.
  - All libgvusb2 calls run on one serial queue. Input and controls apply live while
    streaming.
- **Stream** (`GVStreamSource`): two formats, in this order: PAL 720x576 @ 25 and NTSC
  720x480 @ 29.97 (exact frame durations 1/25, 1001/30000). Changing the active format
  while streaming restarts the stick in the new standard.
- **Frames** (`GVFrameStream`, `GVVideoMode`): `kCVPixelFormatType_422YpCbCr8` ('2vuy')
  is UYVY, the stick's wire format, so each frame is a row-by-row copy into an
  IOSurface-backed pixel buffer, with no conversion. Every buffer carries the picture's
  description, and the format description is made from such a buffer, so the two always
  match. The description: 2 fields, temporal top field first; BT.601 matrix; video range
  ('2vuy'); EBU 3213 (PAL) / SMPTE C (NTSC) primaries; BT.709 transfer; pixel aspect
  16:15 (PAL) / 8:9 (NTSC), which gives a 4:3 picture from 720 pixels.
- **Timestamps** (`GVFrameClock`): host time (`clockType .hostTime`). A frame's time is
  `anchor + seq x period`, where `seq` is libgvusb2's frame-period counter. The anchor
  comes from the first arrival minus one period (a frame is complete when it arrives) and
  is then steered by 1 % of each frame's error, so drift between the stick's crystal and
  the host clock never builds up. An error over 4 periods re-anchors and is sent as a
  `.time` discontinuity; a jump in `seq` is sent as `.sampleDropped`. Measured spacing:
  39.996–40.003 ms (mean 39.998) over 148 PAL frames.
- **Settings**: custom stream properties, `4cc_<code>_glob_0000`, with string values:
  `inpt` (composite / svideo), `brgt`, `cntr`, `satu`, `hue_`, `shrp` (libgvusb2's
  calibrated trims: 128 / 100 / 128 / 128 / 0 = Rec. 601 levels) and the read-only `stat`
  (one status line). The extension keeps them in its own user defaults, so every
  application gets them, as with the Windows registry settings.
- **Logging**: unified log, subsystem `gvusb2`.

## 4. The app (src/macos/App)

`GV-USB2.app`, SwiftUI, sandboxed:

- **Install / Update** and **Uninstall**: `OSSystemExtensionRequest` activation and
  deactivation (always replaces an installed version), plus a properties request for the
  state line (version, enabled, waiting for approval). It warns when it isn't running from
  /Applications, where macOS requires it to be.
- **Camera**: the status line, input (Composite / S-Video), and sliders for the five
  controls, read and written as the CMIO properties of §3 through the CoreMediaIO C API
  (`CMIOObjectGetPropertyData` / `CMIOObjectSetPropertyData` on the camera's stream).
- **Preview**: an `AVCaptureSession` on the "GV-USB2" device, with a format picker. It
  sees the camera the way any application does.

## 5. Build

`src/macos/project.yml` (XcodeGen) generates `src/macos/GVUSB2.xcodeproj`. Both are
committed. Targets: `gvusb2` (static libgvusb2), `GVUSB2Camera` (system extension, bundle
named after its identifier as macOS requires), `GV-USB2` (app, embeds the extension in
`Contents/Library/SystemExtensions`), and the test tools `gvusb2-cmio-selftest` and
`gvusb2-cmio-harness` (ad-hoc signed, run from the build folder). `Config/Base.xcconfig`
holds the bundle identifier (`io.github.harrypm.gvusb2`) and libusb prefix;
`Config/Local.xcconfig` (not committed) holds `DEVELOPMENT_TEAM`.

The command-line tools also build with the Makefile (macOS skips the V4L2 tools and
`gvusb2-kattach`) and with CMake, unchanged.

## 6. Signing — what installing needs

- The app needs `com.apple.developer.system-extension.install`, a restricted entitlement
  that only a provisioning profile can grant. Xcode, 2026-12-10, with a free Personal
  Team: *"Cannot create a Mac App Development provisioning profile for
  "io.github.harrypm.gvusb2". Personal development teams, including "…", do not support
  the System Extension capability."* An Apple Developer Program membership (paid)
  removes this; the project then builds with `-allowProvisioningUpdates`.
- macOS activates system extensions only from an app in /Applications, and the user
  approves a new one once in System Settings > General > Login Items & Extensions >
  Camera Extensions.
- The camera extension's Mach service name is `$(TeamIdentifierPrefix)<extension id>`,
  and the same string is the extension's app group (a camera extension requires this).
- Distribution to other Macs: Developer ID signing and notarization (also part of the
  paid program).
- Without the paid program, the only way to load an extension is to switch off System
  Integrity Protection and AMFI checks. That is not suitable for an archive workstation,
  so it isn't documented as an install route.

## 7. Verification

**`gvusb2-cmio-selftest`** runs the extension's capture code (`GVDevice`, `GVFrameStream`,
`GVVideoMode`, `GVFrameClock`) outside the sandbox. PAL bars, 6 s, 10/10 PASS: 148 frames
(1 s lock wait, then 25 fps), healthy stream, every frame a sample buffer, '2vuy'
720x576, the advertised format description on every sample and matching its image
buffer, interlace and colour attachments present, pixel buffers byte-identical to the
delivered frames, timestamps increasing with a mean spacing of 39.998 ms. The `--dump`
pictures show the bars correctly.

**`gvusb2-cmio-harness`** runs the extension's provider, device and stream objects (all of
`Extension/` except the service start), driven the way Core Media I/O drives them, with
`send()` going to a stream with no client attached. 20/20 PASS:

| Check | Result |
|---|---|
| camera added for the plugged-in stick | yes |
| standard probe | "PAL source on Composite"; active format PAL |
| properties | 2 formats; index + frame duration; input "composite", brightness "128"; status read-only |
| streaming | 75 frames in 3 s, 720x576 |
| live brightness 128 → 200 | luma 94.9 → 165.7, value kept |
| PAL → NTSC while streaming | restarted at 720x480; 50 frames in 2 s (the PAL source keeps 25 fps); warning in status |
| back to PAL | yes |
| input → S-Video → Composite while streaming | "no signal", then "signal locked, 50 Hz" again |
| stop | status "idle"; the stick opens again (released) |

Not yet verified (needs the installed extension): the sandbox's USB access through
libusb, registration with Core Media I/O, and capture in client applications (QuickTime,
OBS, ffmpeg avfoundation, the app's preview).

## 8. Open items

1. Install and test the extension with a paid team: QuickTime / Photo Booth / OBS /
   `ffmpeg -f avfoundation`, the app's settings and preview, unplug and replug while
   streaming.
2. Audio: camera extensions carry video only. The route for a "GV-USB2 Audio" input is a
   Core Audio HAL plug-in (AudioServerPlugIn) on libgvusb2's audio API, linked to the
   camera with `CMIOExtensionPropertyDeviceLinkedCoreAudioDeviceUID`. Until then:
   `gvusb2-capture -a`.
3. Distribution: build libusb universal (arm64 + x86_64) with a 13.0 deployment target;
   Developer ID signing, notarization, a DMG or pkg.
4. Standard mismatch: the client chooses the format. If a source of the other standard is
   connected, the status warns, but frames still come at the source's rate, so the
   timestamps re-anchor (`.time` discontinuities). Windows ends such a capture; whether
   the extension should switch format or stop is not decided.
5. Interlaced frames, as on the other platforms (no deinterlace option).
