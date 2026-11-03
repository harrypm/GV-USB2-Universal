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

if modprobe v4l2loopback "video_nr=$NR" "card_label=$LABEL" 2>/dev/null; then
    :
else
    echo "modprobe needs root. Run:" >&2
    echo "  sudo modprobe v4l2loopback video_nr=$NR card_label=\"$LABEL\"" >&2
    exit 1
fi

if [ -e "$DEV" ]; then
    echo "created $DEV (card label \"$LABEL\")"
else
    echo "$DEV did not appear after modprobe" >&2
    exit 1
fi
