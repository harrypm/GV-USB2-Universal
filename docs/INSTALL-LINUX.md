# Installing the GV-USB2 driver on Linux

This guide installs the native GV-USB2 driver: one kernel module (`gvusb2`) that gives you

- a **video device** `/dev/videoN` named "GV-USB2": PAL 720x576 at 25 fps or NTSC
  720x480 at 29.97 fps, interlaced (top field first), Composite and S-Video inputs, and
- an **audio device**, the ALSA card `GVUSB2` (shows up in PipeWire/PulseAudio as "GV-USB2"):
  48 kHz stereo, 16-bit.

Any normal Linux capture software can use it. **[Vrecord](https://github.com/harrypm/vrecord)**
has native support for this driver and is the capture application it is tested with; OBS
Studio, ffmpeg and VLC work too.

The driver is installed with DKMS. DKMS rebuilds it for each new kernel you install, and
the driver loads automatically whenever you plug the GV-USB2 in.

## Contents

1. [Requirements](#requirements)
2. [Quick install](#quick-install)
3. [Check that it works](#check-that-it-works)
4. [Using the GV-USB2](#using-the-gv-usb2)
5. [Secure Boot](#secure-boot)
6. [Manual install](#manual-install)
7. [Driver options](#driver-options)
8. [Updating and uninstalling](#updating-and-uninstalling)
9. [Troubleshooting](#troubleshooting)
10. [Optional: userspace tools](#optional-userspace-tools)

## Requirements

- An I-O DATA GV-USB2 (USB ID `04bb:0532`).
- A **USB 2.0 hi-speed port** or faster. The stick streams about 21 MB/s, so a
  full-speed (12 Mbit/s) port or a weak hub won't work. A port directly on the computer is
  the safest choice.
- Linux kernel 5.15 or newer. Tested on Linux Mint 21.3 with kernel 5.15 (x86_64).
  Other kernels and distributions are expected to work but haven't been tested yet.
- A supported distribution: the installer handles Debian, Ubuntu and Linux Mint (apt),
  Fedora (dnf), openSUSE (zypper) and Arch (pacman). On other distributions, install the
  packages listed under [Manual install](#manual-install) yourself and run the installer
  with `--no-deps`.
- Administrator rights (`sudo`).

## Quick install

```bash
git clone https://github.com/harrypm/GV-USB2-Universal && cd GV-USB2-Universal
sudo ./scripts/setup-linux.sh
```

If packages are missing, your package manager may ask for confirmation; add `-y` to
answer yes automatically.

What it does:

1. **Checks** the source, and stops if something is capturing from the GV-USB2 right now.
2. **Installs packages** if any are missing: `dkms`, a C compiler and `make`, the kernel
   headers for your running kernel, `v4l-utils` and `alsa-utils` (plus `mokutil` where
   available).
3. **Removes conflicts**: it unloads the old Isaac-Lozano modules (`gvusb2_video`,
   `gvusb2_sound`) if they're loaded, and blocks them from loading again in
   `/etc/modprobe.d/gvusb2.conf`.
4. **Builds and installs** the driver through DKMS, replacing any earlier version, and
   loads it. An older driver keeps running until the new one has built.
5. **Verifies** the result and prints a report: driver, video node, audio card and input
   signal.

It's safe to run again at any time, for example after pulling a newer version of this
repository.

If you've just installed a new kernel, reboot into it **before** running the installer.
The kernel headers must match the kernel that's actually running.

## Check that it works

Plug in the GV-USB2 with a video source connected, then run (no `sudo` needed):

```bash
./scripts/setup-linux.sh --check
```

A working setup looks like this:

```
== Device ==
  [ok]   GV-USB2 on USB 3-1.3 at 480 Mbit/s
  [ok]   video: /dev/video2
         Video input : 0 (Composite: ok)
         Video Standard = 0x00000001
  [ok]   audio: ALSA card GVUSB2 (hw:GVUSB2)
```

The number in `/dev/videoN` can change when you replug the stick or reload the driver.
For saved settings and scripts, use the stable name instead:

```
/dev/v4l/by-id/usb-I-O_DATA_I-O_DATA_GV-USB2_000000000000001-video-index0
```

Then watch the picture and listen to the audio (replace `/dev/video2` with your node):

```bash
ffplay -f v4l2 -i /dev/video2
ffplay -f alsa -i hw:GVUSB2
```

If the PipeWire or PulseAudio desktop is already using the card, `hw:GVUSB2` reports
"busy". That's normal. Use `ffplay -f pulse -i default` and pick "GV-USB2" in your sound
settings, or capture it from your app as shown below.

## Using the GV-USB2

### Inputs, standard and picture controls

| Setting | What happens |
|---|---|
| Input | `Composite` (input 0) or `S-Video` (input 1). You can switch while capturing. |
| Standard (PAL/NTSC) | Detected automatically. When the source changes between PAL and NTSC, the driver notices during a capture or preview, within about a second. The picture size can't change mid-capture, so stop it, then start again. Between captures the driver doesn't watch the signal. |
| Pixel format | `UYVY` (native) or `YUYV` |
| Field order | Interlaced, **top field first**, for both PAL and NTSC |
| PAL picture | 574 of the 576 rows carry picture (287 lines per field). The bottom two rows are black: a limit of the hardware's capture window. |
| Controls | Brightness, Contrast, Saturation, Hue (0–255, default 128), Sharpness (0–15, default 0) |

From the command line:

```bash
v4l2-ctl -d /dev/video2 --list-inputs           # shows "no signal" if nothing is locked
v4l2-ctl -d /dev/video2 --set-input 1           # S-Video
v4l2-ctl -d /dev/video2 --set-standard pal      # or: ntsc (only while not streaming)
v4l2-ctl -d /dev/video2 --list-ctrls
v4l2-ctl -d /dev/video2 --set-ctrl saturation=140
```

### OBS Studio

1. Add a **Video Capture Device (V4L2)** source and pick **GV-USB2**.
2. Set Input to Composite or S-Video. For Video Format, pick UYVY 4:2:2. For Resolution,
   pick 720x576 for PAL or 720x480 for NTSC.
3. Add an **Audio Input Capture (PulseAudio/PipeWire)** source and pick **GV-USB2**.
4. Interlaced video: right-click the video source, choose **Deinterlacing**, pick
   **Yadif 2x**, and set the field order to **Top Field First**.

### ffmpeg (archival capture)

PAL, lossless FFV1 video and FLAC audio:

```bash
ffmpeg -f v4l2 -input_format uyvy422 -video_size 720x576 -framerate 25 -i /dev/video2 \
       -f alsa -channels 2 -sample_rate 48000 -i hw:GVUSB2 \
       -c:v ffv1 -level 3 -field_order tt -aspect 4:3 -c:a flac capture.mkv
```

For NTSC, use `-video_size 720x480 -framerate 30000/1001`. If PipeWire holds the card,
replace `-f alsa -i hw:GVUSB2` with `-f pulse -i <GV-USB2 source name>`.
`pactl list short sources` shows the name; it looks like
`alsa_input.usb-I-O_DATA_I-O_DATA_GV-USB2_000000000000001-00.stereo-fallback`.

### Vrecord

[Vrecord](https://github.com/harrypm/vrecord/releases) 1.2.0 or newer (its Qt6 application).

Set **Input Mode** to **UVC**. On the UVC tab, pick the GV-USB2 video device and the
**GVUSB2** audio device. The **Device controls** panel there covers input, standard,
picture controls and live signal status. Set the scan order to **top field first**, or
tick **Follow the input signal** to let Vrecord set it.

## Secure Boot

If Secure Boot is on, the kernel only loads modules signed with a key it trusts. The
installer recognises this and prints the steps if loading fails ("Key was rejected by
service" or "Required key not available"):

1. Enrol the DKMS signing key once:

   ```bash
   # Debian / Ubuntu / Mint
   sudo mokutil --import /var/lib/shim-signed/mok/MOK.der
   # Fedora, Arch and others using DKMS 3.x
   sudo mokutil --import /var/lib/dkms/mok.pub
   ```

   Choose a one-time password when asked.
2. Reboot. A blue **MOK management** screen appears: choose **Enroll MOK**, then
   **Continue**, then **Yes**, enter the password, and reboot.
3. Run `sudo modprobe gvusb2`, or run the installer again.

You only do this once. DKMS signs future rebuilds with the same key.

## Manual install

Use this if you don't want the installer to manage packages, or your distribution
isn't covered.

**1. Install the build dependencies** for your running kernel:

| Distribution | Command |
|---|---|
| Debian / Ubuntu / Mint | `sudo apt install dkms build-essential linux-headers-$(uname -r) v4l-utils alsa-utils` |
| Fedora | `sudo dnf install dkms gcc make kernel-devel-$(uname -r) v4l-utils alsa-utils` |
| openSUSE | `sudo zypper install dkms gcc make kernel-default-devel v4l-utils alsa-utils` |
| Arch | `sudo pacman -S --needed dkms base-devel linux-headers v4l-utils alsa-utils` (use `linux-lts-headers` etc. to match your kernel) |

**2. Then either** run `sudo ./scripts/setup-linux.sh --no-deps`, **or** do it by hand:

```bash
VER=$(sed -n 's/^PACKAGE_VERSION="\(.*\)"/\1/p' src/linux/dkms.conf)
sudo mkdir -p /usr/src/gvusb2-$VER
sudo cp src/linux/{gvusb2.c,Kbuild,Makefile,dkms.conf} /usr/src/gvusb2-$VER/
sudo dkms add     -m gvusb2 -v $VER
sudo dkms build   -m gvusb2 -v $VER
sudo dkms install -m gvusb2 -v $VER
sudo modprobe gvusb2
```

**Just trying it out, without DKMS** (lasts until you reboot or unload it):

```bash
make -C src/linux
sudo insmod src/linux/gvusb2.ko
```

## Driver options

Options go in `/etc/modprobe.d/gvusb2.conf`. The installer writes that file with the
options commented out. Stop any capture, then apply a change with:

```bash
sudo ./scripts/setup-linux.sh --reload
```

Use this instead of `modprobe -r gvusb2`. While the stick is plugged in, the desktop's
sound server (PulseAudio or PipeWire) keeps the audio card open, so a plain
`modprobe -r` answers "Module gvusb2 is in use". The reload detaches the device first.

| Option | Default | Meaning |
|---|---|---|
| `auto_std` | `1` | Detect PAL/NTSC and follow source changes automatically. `0` keeps whatever standard an app sets. |
| `debug_regs` | `0` | Developers only: adds `regs` (read/write) and `bridge` register dumps under `/sys/bus/usb/devices/<port>:1.0/`. |

Example: `options gvusb2 auto_std=0`

## Updating and uninstalling

**Update:** get the newer version of this repository, close any app using the GV-USB2,
and run `sudo ./scripts/setup-linux.sh` again. It replaces the installed version.

**Kernel updates** need nothing from you. DKMS rebuilds the driver when the new kernel's
headers are installed. That's automatic on Debian, Ubuntu, Mint and Fedora. On Arch,
keep `<your-kernel>-headers` installed.

**Uninstall:**

```bash
sudo ./scripts/setup-linux.sh --uninstall
```

This unloads the driver and removes the DKMS module, `/etc/modprobe.d/gvusb2.conf` and
the optional udev rule.

## Troubleshooting

Start with `./scripts/setup-linux.sh --check` and `sudo dmesg | grep -i gvusb2`.

| Symptom | Cause and fix |
|---|---|
| Installer says the GV-USB2 is capturing | It lists who: an app has the video device open (OBS, ffmpeg, a Vrecord preview, a browser), or audio is being recorded. A sound-settings window showing input levels counts too. Stop it and retry. |
| App can't find the device after a replug or reload | The `/dev/videoN` number changed. Pick the device again, or use the stable `/dev/v4l/by-id/…GV-USB2…` name. |
| "No signal" after switching inputs, although the source is playing | Seen occasionally after capturing on the other input. Start a preview or capture: the driver locks as soon as a stream starts. |
| `modprobe -r gvusb2` says "in use" | The sound server holds the audio card. Use `sudo ./scripts/setup-linux.sh --reload` or `--uninstall`. |
| "kernel headers for … are missing" | Install the headers package the message names. If you just upgraded the kernel, reboot first. |
| Build failed | Read `/var/lib/dkms/gvusb2/<version>/build/make.log`. Kernels older than 5.15 haven't been tested. |
| "Key was rejected by service" | Secure Boot: see [Secure Boot](#secure-boot). |
| No `/dev/videoN` after plugging in | Check `--check` lists the stick at 480 Mbit/s. Make sure the old modules aren't loaded (`lsmod \| grep gvusb2_`). Replug. |
| Black picture, input shows "no signal" | The decoder sees no sync. Check the cable is in the input you selected (Composite or S-Video) and the source is playing. If the stick has been on a long time across warm reboots, **unplug it for 10 seconds** to power-cycle it fully. Note that the status shown between captures is the one from the end of the last capture: start a preview to get the current one. |
| Picture rolls or is the wrong size | The source standard differs from the capture format. Stop the capture and start again: the driver has switched. Or set the standard by hand while not streaming. |
| Audio device "busy" | PipeWire/PulseAudio owns it. Capture through PipeWire/PulseAudio (source "GV-USB2") instead of `hw:GVUSB2`. |
| Audio distorts on loud passages | The source's line level is too hot for the GV-USB2's consumer-level input. Lower the output level at the source. |
| Video stutters or drops | Use a USB port directly on the computer, not a hub shared with other busy devices. |

When reporting a problem, include the output of `./scripts/setup-linux.sh --check`,
`sudo dmesg | grep -i gvusb2` and `uname -a`.

## Optional: userspace tools

The repository also contains a libusb-based capture path (`gvusb2-capture`,
`gvusb2-webcam` and the diagnostic tools) that works without the kernel driver. Most
people don't need it. To set it up:

```bash
sudo ./scripts/setup-linux.sh --userspace   # also installs the udev rule and builds the tools
```

This needs `libusb-1.0` development files (`libusb-1.0-0-dev` on Debian, Ubuntu and
Mint; `libusb1-devel` on Fedora and openSUSE). While the kernel driver owns the stick,
the userspace tools can't open it. Unload it first with `sudo modprobe -r gvusb2`.
