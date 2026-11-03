#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
#
# Load the kernel capture driver (reference/gvusb2-kernel/) AND the
# akvcam virtual-camera module for the hybrid capture path:
#
#   kernel driver  → captures full 576/480-line frames from the GV-USB2
#   akvcam         → ONE device with the native SD mode menu
#   webcam-kernel  → reads from the kernel V4L2 device, feeds akvcam
#
#   sudo bash scripts/load-akvcam.sh          # load both
#   sudo bash scripts/load-akvcam.sh unload   # unload both
#
# The kernel driver is patched: 16x64-packet URBs (SWIOTLB-safe) +
# bounded I2C busy-wait (no kernel wedge). It is NOT loaded by the
# safe-mode bring-up script (scripts/linux-bringup.sh) — only this
# script loads it, for the hybrid path.

set -e

REPO="$(cd "$(dirname "$0")/.." && pwd)"
MODULE="$REPO/reference/akvcam/src/akvcam.ko"
CONFIG="$REPO/packaging/akvcam/gvusb2.ini"
KDRV="$REPO/reference/gvusb2-kernel"

# remember the running writer's command line so it can be restarted
# after a reload (the unload must kill it: the module can't be removed
# while a producer holds the output node)
WRITER_ARGS=""
if pgrep -f 'gvusb2-webcam' >/dev/null 2>&1; then
    WRITER_ARGS="$(pgrep -a -f gvusb2-webcam | head -1 | sed 's/^[0-9]* \+\.\//')"
fi

if [ "${1:-}" = "unload" ]; then
    # stop producers/consumers first (clean exits)
    pkill -INT -f 'gvusb2-webcam' 2>/dev/null || true
    sleep 1
    rmmod gvusb2-video 2>/dev/null || true
    rmmod gvusb2-sound 2>/dev/null || true
    rmmod akvcam
    echo "kernel driver + akvcam unloaded."
    exit 0
fi

# ---- kernel capture driver (hybrid path source) ----
if ! grep -q '^gvusb2_video ' /proc/modules; then
    if [ ! -f "$KDRV/gvusb2-video.ko" ] || [ ! -f "$KDRV/gvusb2-sound.ko" ]; then
        echo "building kernel driver..."
        ( cd "$KDRV" && make )
    fi
    # stop any userspace tools holding the device
    pkill -INT -f 'gvusb2-' 2>/dev/null || true
    sleep 1
    # ALSA bind may fail -16 (no free index) — harmless, video works regardless
    insmod "$KDRV/gvusb2-sound.ko" 2>/dev/null || true
    insmod "$KDRV/gvusb2-video.ko"
    sleep 1
    if grep -q '^gvusb2_video ' /proc/modules; then
        echo "kernel capture driver loaded (full 576/480-line harvest)"
    else
        echo "ERROR: kernel driver failed to load — check dmesg" >&2
        exit 1
    fi
else
    echo "kernel capture driver already loaded"
fi

# ---- akvcam sink ----
if ! grep -q '^akvcam ' /proc/modules; then
    insmod "$MODULE" "config_file=$CONFIG"
fi
sleep 1

ok=1
[ -e /dev/video4 ] || ok=0
[ -e /dev/video10 ] || ok=0
if [ "$ok" = 1 ]; then
    echo "akvcam loaded: /dev/video4 (\"GV-USB2\", capture — 6 native SD modes)"
    echo "               /dev/video10 (\"GV-USB2 (output)\", producer side)"
    echo
    echo "kernel source device:"
    v4l2-ctl --list-devices 2>/dev/null | grep -A1 gvusb2 | head -4 || true
    echo
    echo "akvcam format menu:"
    v4l2-ctl -d /dev/video4 --list-formats-ext || true
    echo
    echo "Run the hybrid path:"
    echo "  ./gvusb2-webcam-kernel --mode 720x576"
else
    echo "akvcam devices did not appear — check dmesg" >&2
    exit 1
fi
