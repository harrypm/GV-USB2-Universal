#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
#
# Install the native GV-USB2 V4L2 driver (src/linux) via DKMS so it is
# rebuilt on kernel updates and autoloads when the stick is plugged in.
#
#   sudo bash scripts/install-driver.sh            install / update
#   sudo bash scripts/install-driver.sh uninstall  remove
set -euo pipefail
REPO="$(cd "$(dirname "$0")/.." && pwd)"
NAME=gvusb2
VER="$(sed -n 's/^PACKAGE_VERSION="\(.*\)"/\1/p' "$REPO/src/linux/dkms.conf")"
SRC="/usr/src/$NAME-$VER"

[ "$(id -u)" = 0 ] || { echo "run with sudo" >&2; exit 1; }

remove() {
    modprobe -r "$NAME" 2>/dev/null || true
    if dkms status -m "$NAME" -v "$VER" 2>/dev/null | grep -q .; then
        dkms remove -m "$NAME" -v "$VER" --all
    fi
    rm -rf "$SRC"
}

if [ "${1:-}" = uninstall ]; then
    remove
    echo "gvusb2 driver removed."
    exit 0
fi

# the old reference modules (scripts/load-akvcam.sh) claim the same device
for m in gvusb2_video gvusb2_sound; do
    if grep -q "^$m " /proc/modules; then
        echo "unloading old reference module $m"
        rmmod "$m"
    fi
done

remove
mkdir -p "$SRC"
cp "$REPO"/src/linux/{gvusb2.c,Kbuild,Makefile,dkms.conf} "$SRC"/
dkms add -m "$NAME" -v "$VER"
dkms build -m "$NAME" -v "$VER"
dkms install -m "$NAME" -v "$VER"
modprobe "$NAME"
sleep 3
echo
v4l2-ctl --list-devices 2>/dev/null | grep -A1 "GV-USB2" || \
    echo "module loaded; plug in the GV-USB2 (or check dmesg | grep gvusb2)"
