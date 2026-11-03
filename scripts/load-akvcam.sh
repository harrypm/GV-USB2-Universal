#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
#
# Load the akvcam virtual-camera module with the GV-USB2 device config:
# ONE capture device (/dev/video4, "GV-USB2") enumerating the full
# native SD mode set (640x480 / 720x480 / 720x486 / 720x576 / 720x512 /
# 720x608), plus the output node (/dev/video10) gvusb2-webcam writes to.
#
#   sudo bash scripts/load-akvcam.sh          # load
#   sudo bash scripts/load-akvcam.sh unload   # unload
#
# akvcam replaces the v4l2loopback devices for this project (a loopback
# can only mirror ONE format, so it can never present a native format
# menu; akvcam enumerates a declared list like real hardware).

set -e

REPO="$(cd "$(dirname "$0")/.." && pwd)"
MODULE="$REPO/reference/akvcam/src/akvcam.ko"
CONFIG="$REPO/packaging/akvcam/gvusb2.ini"

# remember the running writer's command line so it can be restarted
# after a reload (the unload must kill it: the module can't be removed
# while a producer holds the output node)
WRITER_ARGS=""
if pgrep -f gvusb2-webcam >/dev/null 2>&1; then
    WRITER_ARGS="$(pgrep -a -f gvusb2-webcam | head -1 | sed 's/^[0-9]* \+\.\/gvusb2-webcam //')"
fi

if [ "${1:-}" = "unload" ]; then
    # stop producers/consumers first (clean exits)
    pkill -INT -f gvusb2-webcam 2>/dev/null || true
    sleep 1
    rmmod akvcam
    echo "akvcam unloaded."
    exit 0
fi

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
    # restart the writer if one was running before the reload
    if [ -n "$WRITER_ARGS" ] && [ "$(id -un)" != "root" -o -n "${SUDO_USER:-}" ]; then
        RUN_AS="${SUDO_USER:-$(id -un)}"
        echo "restarting writer: gvusb2-webcam $WRITER_ARGS"
        su - "$RUN_AS" -c "cd '$REPO' && setsid ./gvusb2-webcam $WRITER_ARGS \
> /dev/null 2>&1 < /dev/null &" || true
    fi
    v4l2-ctl -d /dev/video4 --list-formats-ext || true
else
    echo "akvcam devices did not appear — check dmesg" >&2
    exit 1
fi
