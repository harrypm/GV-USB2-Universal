#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
#
# One-shot root-privilege bring-up for GV-USB2-Universal Linux validation.
#
#   sudo bash scripts/linux-bringup.sh [--oracle] [loopback_nr]
#
# DEFAULT (safe, fast — cannot hang):
#   1. installs the udev rule so the GV-USB2 usbfs node is accessible to
#      your user (plugdev); after this, the tools run without sudo
#   2. creates the v4l2loopback device for gvusb2-webcam
#
# --oracle (optional): additionally loads the reference kernel driver
#   and grabs a short reference capture. History: on 2026-11-02 the
#   unpatched upstream driver's unbounded I2C busy-wait plus a no-signal
#   DQBUF block wedged the module permanently (reboot required — see
#   prompt-readme.md incident log). The reference clone is now patched
#   and the capture runs under a hard timeout — but only use --oracle
#   WITH A REAL SIGNAL CONNECTED, otherwise the capture times out and
#   is skipped.
#
# Everything afterwards (gvusb2-capture, gvusb2-webcam, ffplay, OBS)
# runs as a normal user.

set -e

ORACLE=0
if [ "${1:-}" = "--oracle" ]; then
    ORACLE=1
    shift
fi
NR="${1:-9}"

REPO="$(cd "$(dirname "$0")/.." && pwd)"
CAPS="$REPO/captures"
KDRV="$REPO/reference/gvusb2-kernel"
mkdir -p "$CAPS"
# this script runs as root — hand the captures dir to the invoking user
# (a root-owned captures/ dir blocks user-mode runs; hit on 2026-11-03)
if [ -n "${SUDO_USER:-}" ]; then
    chown -R "$SUDO_USER" "$CAPS" 2>/dev/null || true
fi

echo "== 1/2: udev rule (user access to the GV-USB2) =="
install -m 0644 "$REPO/packaging/udev/99-gvusb2.rules" \
    /etc/udev/rules.d/99-gvusb2.rules
udevadm control --reload-rules
udevadm trigger --subsystem-match=usb --action=add
sleep 1
echo "udev rule installed and re-triggered."

echo
echo "== 2/2: v4l2loopback device for gvusb2-webcam =="
if [ ! -e /dev/video4 ]; then
    # native SD mode set: one labeled device per resolution (OBS lists
    # them natively); exclusive_caps dropped 2026-11-03 — wedge-prone
    modprobe v4l2loopback video_nr=4,5,6,7,8,9 \
        card_label="GV-USB2 640x480,GV-USB2 720x480,GV-USB2 720x486,GV-USB2 720x576,GV-USB2 720x512,GV-USB2 720x608"
fi
echo "loopback devices: /dev/video4..9 — GV-USB2 native SD mode set"

if [ "$ORACLE" -eq 0 ]; then
    echo
    echo "Root steps done (safe mode — kernel driver NOT loaded)."
    echo "Now, as your normal user:"
    echo "  cd $REPO"
    echo "  ./gvusb2-capture --pal --frames 250 -o captures/userspace_pal.yuv"
    echo "  python3 scripts/yuv_stats.py captures/userspace_pal.yuv -H 576"
    echo "  ./gvusb2-webcam --pal          # then: ffplay /dev/video$NR"
    echo
    echo "(For the kernel-driver A/B oracle, connect a real signal and"
    echo " re-run with: sudo bash scripts/linux-bringup.sh --oracle)"
    exit 0
fi

echo
echo "== oracle: reference kernel driver capture (timeout-guarded) =="

# kill any leftover consumer AND our userspace tools (they hold the
# device via usbfs and would block the kernel driver's probe), then
# refuse to start if modules are loaded
pkill -INT -f v4l2-ctl 2>/dev/null || true
pkill -INT -f 'gvusb2-' 2>/dev/null || true   # any of our tools holding the device
sleep 1
# wait for them to exit (clean INT shutdown)
for i in 1 2 3 4 5; do
    pgrep -f 'gvusb2-' >/dev/null || break
    sleep 1
done
if grep -q '^gvusb2_' /proc/modules; then
    echo "ERROR: gvusb2 modules are already loaded (possibly stuck)." >&2
    echo "If they refuse to unload, reboot first, then retry." >&2
    exit 1
fi

if [ ! -f "$KDRV/gvusb2-video.ko" ] || [ ! -f "$KDRV/gvusb2-sound.ko" ]; then
    echo "building reference kernel driver against $(uname -r)..."
    ( cd "$KDRV" && make )
fi

dmesg -c > /dev/null 2>&1 || true
# ALSA bind may fail (-16) if all sound-card indices are taken; the
# video side works regardless, so don't abort on it.
insmod "$KDRV/gvusb2-sound.ko" || true
insmod "$KDRV/gvusb2-video.ko"
sleep 1
dmesg > "$CAPS/kernel_driver_dmesg.log" 2>/dev/null || true
echo "kernel driver dmesg saved to captures/kernel_driver_dmesg.log"

VIDDEV="$(v4l2-ctl --list-devices 2>/dev/null | \
    awk '/^gvusb2/{getline; gsub(/^[ \t]+/,""); print; exit}')"
if [ -z "$VIDDEV" ]; then
    echo "ERROR: kernel driver did not create a video device." >&2
    echo "See captures/kernel_driver_dmesg.log" >&2
    rmmod gvusb2-video gvusb2-sound 2>/dev/null || true
    exit 1
fi
echo "kernel driver video device: $VIDDEV"
v4l2-ctl --list-devices > "$CAPS/v4l2_devices_with_kernel_driver.txt" || true

echo "capturing up to 250 PAL frames (90 s hard timeout)..."
# NOTE: the kernel driver exposes UYVY. Without an input signal the
# device may deliver no complete frames — the timeout prevents the
# infinite DQBUF wait that caused the 2026-11-02 incident.
timeout -k 10 -s INT 90 v4l2-ctl -d "$VIDDEV" \
    --set-standard=pal \
    --set-fmt-video=width=720,height=576,pixelformat=UYVY \
    --stream-mmap=4 --stream-count=250 \
    --stream-to="$CAPS/ref_kernel_pal.yuv" || true

ORACLE_BYTES="$(stat -c %s "$CAPS/ref_kernel_pal.yuv" 2>/dev/null || echo 0)"
FRAME=829440
if [ "$ORACLE_BYTES" -lt "$FRAME" ]; then
    echo "WARNING: oracle captured only $ORACLE_BYTES bytes (< 1 frame)." >&2
    echo "Most likely no input signal is connected — oracle skipped." >&2
    echo "Connect a real signal and re-run with --oracle." >&2
else
    echo "oracle capture: $ORACLE_BYTES bytes" \
         "($((ORACLE_BYTES / FRAME)) frames)"
fi

echo
echo "== oracle: unloading the kernel driver =="
rmmod gvusb2-video gvusb2-sound || true
sleep 1
if grep -q '^gvusb2_' /proc/modules; then
    echo "ERROR: modules did not unload cleanly — check dmesg;" >&2
    echo "if stuck in 'Unloading' state, reboot before anything else." >&2
    exit 1
fi
echo "unloaded cleanly."
