#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
#
# Create the v4l2loopback device used by gvusb2-webcam.
# Needs root once (to load the module); the device node itself is
# accessible to the 'video' group afterwards.
#
# Usage: scripts/setup-loopback.sh [video_nr] [card_label]

set -e

NR="${1:-9}"
LABEL="${2:-GV-USB2}"
DEV="/dev/video$NR"

if [ -e "$DEV" ]; then
    echo "$DEV already exists — nothing to do."
    exit 0
fi

if ! modprobe v4l2loopback video_nr=4,5,6,7,8,9 \
    card_label="GV-USB2 640x480,GV-USB2 720x480,GV-USB2 720x486,GV-USB2 720x576,GV-USB2 720x512,GV-USB2 720x608" 2>/dev/null; then
    echo "modprobe needs root. Run:" >&2
    echo "  sudo modprobe v4l2loopback video_nr=4,5,6,7,8,9 card_label=\"GV-USB2 640x480,GV-USB2 720x480,GV-USB2 720x486,GV-USB2 720x576,GV-USB2 720x512,GV-USB2 720x608"" >&2
    exit 1
fi

ok=1
for n in 4 5 6 7 8 9; do
    [ -e "/dev/video$n" ] || ok=0
done
if [ "$ok" = 1 ]; then
    echo "created /dev/video4..9 — GV-USB2 native SD mode set"
else
    echo "loopback devices did not appear" >&2
    exit 1
fi
