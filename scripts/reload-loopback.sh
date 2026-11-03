#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
#
# Reload the v4l2loopback module. Fixes the wedged state where the
# device advertises NEITHER capture nor output caps (v4l2-ctl --all
# shows caps 0x05200000 with no video bits), making both producers
# (VIDIOC_S_FMT EINVAL) and consumers ("Not a video capture device")
# fail. Observed 2026-11-03 after a consumer was SIGINT-killed
# mid-stream with exclusive_caps=1 on v4l2loopback 5.15.216.
#
# Run with sudo:
#   sudo bash scripts/reload-loopback.sh [video_nr]

set -e
NR="${1:-9}"

if grep -q '^v4l2loopback ' /proc/modules; then
    # stop our users first (open fds would block rmmod); let them exit
    # cleanly — never SIGKILL consumers of this module
    pkill -INT -f gvusb2-webcam 2>/dev/null || true
    pkill -INT -f 'ffplay' 2>/dev/null || true
    sleep 1
    rmmod v4l2loopback
fi

# exclusive_caps dropped 2026-11-03: its dynamic caps flipping
# wedged the module three times tonight on abnormal session ends
# (v4l2loopback 5.15.216). Static caps are stable; OBS lists the
# device either way.
modprobe v4l2loopback "video_nr=$NR" card_label="GV-USB2"

if [ -e "/dev/video$NR" ]; then
    echo "reloaded: /dev/video$NR (card label \"GV-USB2\")"
else
    echo "/dev/video$NR did not appear" >&2
    exit 1
fi
